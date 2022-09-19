#include "native_drag_drop.h"

#include "ui_format.h"

#include "demo_limits.h"

#include "catalog_builder.h"
#include "flp_parser.h"
#include "midi_export.h"
#include "midi_pattern_table_model.h"
#include "sample_table_model.h"
#include "score_export.h"

#include <QAbstractItemView>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QContextMenuEvent>
#include <QDir>
#include <QDrag>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QGuiApplication>
#include <QMenu>
#include <QMimeData>
#include <QMessageBox>
#include <QProcess>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace catalog = session_atlas::catalog;
namespace flp = session_atlas::flp;
namespace midi = session_atlas::midi;
namespace score = session_atlas::score;

namespace {

using session_atlas::ui::text;

// -=-=- drag cache and serialization helpers (score export, state JSON, URL generation) -=-=-

struct MidiDragCacheEntry {
    // key-based cache: if notes_json or note_count changes, the score is stale and must regenerate
    std::size_t notes_json_bytes = 0;
    std::size_t notes_json_hash = 0;
    std::size_t note_count = 0;
    std::string updated_at;
    QList<QUrl> urls;
};

QString safeFilePart(QString value, const QString& fallback) {
    value = value.trimmed();
    if (value.isEmpty()) {
        value = fallback;
    }
    // strip illegal Windows filename chars so the drag export doesn't fail with invalid path errors
    value.replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|]+)")), QStringLiteral("_"));
    value.replace(QRegularExpression(QStringLiteral(R"(\s+)")), QStringLiteral(" "));
    if (value.size() > 80) {
        value = value.left(80).trimmed();
    }
    return value.isEmpty() ? fallback : value;
}

QString withSuffix(QString path, const QString& suffix) {
    if (!path.isEmpty() && !suffix.isEmpty() && QFileInfo(path).suffix().isEmpty()) {
        path += QStringLiteral(".") + suffix;
    }
    return path;
}

QString saveFileName(QWidget* parent, const QString& title, const QString& suggestedName, const QString& filter, const QString& suffix) {
    auto path = QFileDialog::getSaveFileName(parent, title, suggestedName, filter);
    return withSuffix(path, suffix);
}

void showSaveFailure(QWidget* parent, const QString& label) {
    QMessageBox::warning(parent, QStringLiteral("Save failed"), QStringLiteral("Could not save %1.").arg(label));
}

bool writeBytes(const QString& outputPath, const QByteArray& bytes) {
    if (outputPath.isEmpty() || bytes.isEmpty()) {
        return false;
    }
    if (QFileInfo::exists(outputPath) && !QFile::remove(outputPath)) {
        return false;
    }
    QFile file(outputPath);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (file.write(bytes) != bytes.size()) {
        file.remove();
        return false;
    }
    return true;
}

bool copyFile(const QString& sourcePath, const QString& outputPath) {
    if (sourcePath.isEmpty() || outputPath.isEmpty()) {
        return false;
    }
    const QFileInfo source(sourcePath);
    if (!source.exists() || !source.isFile()) {
        return false;
    }
    const QFileInfo destination(outputPath);
    if (source.absoluteFilePath() == destination.absoluteFilePath()) {
        return true;
    }
    if (destination.exists() && !QFile::remove(destination.absoluteFilePath())) {
        return false;
    }
    return QFile::copy(source.absoluteFilePath(), destination.absoluteFilePath());
}

QString dragExportDirectory() {
    auto base = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    if (base.isEmpty()) {
        base = QDir::tempPath();
    }
    const auto path = QDir(base).filePath(QStringLiteral("SessionAtlasDragExports"));
    QDir().mkpath(path);
    return path;
}

void cleanupStaleDragExports() {
    // DAWs may read dropped files after QDrag returns; clean on later drags
    static qint64 lastCleanupMsecs = 0;
    const auto now = QDateTime::currentDateTimeUtc();
    if (lastCleanupMsecs != 0 && now.toMSecsSinceEpoch() - lastCleanupMsecs < 60 * 60 * 1000) {
        return;
    }
    lastCleanupMsecs = now.toMSecsSinceEpoch();

    QDir dir(dragExportDirectory());
    const auto cutoff = now.addDays(-2);
    const auto files = dir.entryInfoList(QStringList{QStringLiteral("*.mid"), QStringLiteral("*.fsc"), QStringLiteral("*.fst"), QStringLiteral("*.wav")},
                                         QDir::Files | QDir::NoSymLinks,
                                         QDir::Time | QDir::Reversed);
    constexpr int kKeepNewestExports = 1000;
    int index = 0;
    for (const auto& file : files) {
        const bool tooOld = file.lastModified().toUTC() < cutoff;
        const bool aboveCap = index >= kKeepNewestExports;
        if (tooOld || aboveCap) {
            QFile::remove(file.absoluteFilePath());
        }
        ++index;
    }
}

QString uniqueDragPath(const QString& baseName, const QString& suffix) {
    cleanupStaleDragExports();
    const auto stamp = QString::number(QDateTime::currentMSecsSinceEpoch());
    const auto name = QStringLiteral("%1_%2.%3").arg(safeFilePart(baseName, QStringLiteral("session_atlas_midi")), stamp, suffix);
    return QDir(dragExportDirectory()).filePath(name);
}

QHash<qint64, MidiDragCacheEntry>& midiDragCache() {
    static QHash<qint64, MidiDragCacheEntry> cache;
    if (cache.size() > 1000) {
        cache.clear();
    }
    return cache;
}

bool urlsStillExist(const QList<QUrl>& urls) {
    if (urls.isEmpty()) {
        return false;
    }
    for (const auto& url : urls) {
        if (!QFileInfo::exists(url.toLocalFile())) {
            return false;
        }
    }
    return true;
}

QString bundledExecutablePath(const QString& name) {
    const auto appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir(appDir).filePath(name),
        QDir(appDir).filePath(QStringLiteral("bin/%1").arg(name)),
        QDir(appDir).filePath(QStringLiteral("_internal/%1").arg(name)),
        QDir(appDir).filePath(QStringLiteral("_internal/bin/%1").arg(name)),
    };
    // bundled first, avoids PATH hijack
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
    return QStandardPaths::findExecutable(name);
}

QString ffmpegExecutable() {
    return bundledExecutablePath(QStringLiteral("ffmpeg.exe"));
}

QString ffprobeExecutable() {
    return bundledExecutablePath(QStringLiteral("ffprobe.exe"));
}

std::optional<double> audioDurationSeconds(const QString& path) {
    const auto ffprobe = ffprobeExecutable();
    if (ffprobe.isEmpty()) {
        return std::nullopt;
    }
    QProcess process;
    process.setProgram(ffprobe);
    process.setArguments({
        QStringLiteral("-v"),
        QStringLiteral("error"),
        QStringLiteral("-show_entries"),
        QStringLiteral("format=duration"),
        QStringLiteral("-of"),
        QStringLiteral("default=noprint_wrappers=1:nokey=1"),
        path,
    });
    process.start();
    if (!process.waitForFinished(5000) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        return std::nullopt;
    }
    bool ok = false;
    const double seconds = QString::fromUtf8(process.readAllStandardOutput()).trimmed().toDouble(&ok);
    if (!ok || seconds <= 0.0 || !std::isfinite(seconds)) {
        return std::nullopt;
    }
    return seconds;
}

double playlistClipSeconds(const flp::PlaylistPreview& preview, const flp::PlaylistClip& clip) {
    const double ppq = preview.ppq == 0 ? 96.0 : static_cast<double>(preview.ppq);
    const double tempo = std::clamp(preview.tempo_bpm.value_or(120.0), 1.0, 999.0);
    return std::max(0.001, static_cast<double>(std::max<std::uint32_t>(1, clip.length_ticks)) * 60.0 / (tempo * ppq));
}

double audioClipChannelGain(const flp::PlaylistPreview& preview, const flp::PlaylistClip& clip) {
    const auto found = std::find_if(preview.channels.begin(), preview.channels.end(), [&clip](const flp::PlaylistChannel& channel) {
        return channel.id == clip.source_id;
    });
    if (found == preview.channels.end()) {
        return 1.0;
    }
    return std::clamp(static_cast<double>(found->volume) / 10000.0, 0.0, 1.6);
}

const flp::PlaylistChannel* audioClipChannel(const flp::PlaylistPreview& preview, const flp::PlaylistClip& clip) {
    const auto found = std::find_if(preview.channels.begin(), preview.channels.end(), [&clip](const flp::PlaylistChannel& channel) {
        return channel.id == clip.source_id;
    });
    return found == preview.channels.end() ? nullptr : &*found;
}

bool audioClipNeedsTimeStretch(const flp::PlaylistChannel* channel) {
    if (!channel) {
        return false;
    }
    return channel->stretch_time != 0 || channel->stretch_multiplier_raw != 0;
}

QStringList atempoFilters(double factor) {
    QStringList filters;
    if (!std::isfinite(factor) || factor <= 0.0) {
        return filters;
    }
    // ffmpeg atempo only accepts 0.5..2.0 per stage - chain multiple filters for bigger ratios
    while (factor < 0.5) {
        filters.push_back(QStringLiteral("atempo=0.5"));
        factor /= 0.5;
    }
    while (factor > 2.0) {
        filters.push_back(QStringLiteral("atempo=2.0"));
        factor /= 2.0;
    }
    filters.push_back(QStringLiteral("atempo=%1").arg(QString::number(std::clamp(factor, 0.5, 2.0), 'f', 6)));
    return filters;
}

bool renderPlaylistAudioClipSlice(const flp::PlaylistPreview& preview, const flp::PlaylistClip& clip, const QString& samplePath, const QString& outputPath) {
    const auto ffmpeg = ffmpegExecutable();
    const auto sourceDuration = audioDurationSeconds(samplePath);
    if (ffmpeg.isEmpty() || !sourceDuration || *sourceDuration <= 0.0) {
        return false;
    }

    const auto* channel = audioClipChannel(preview, clip);
    const auto [rangeBegin, rangeEnd] = flp::playlist_audio_clip_source_range(clip, channel, *sourceDuration * 1000.0);
    const double startSeconds = std::clamp(rangeBegin, 0.0, 1.0) * *sourceDuration;
    const double endSeconds = std::clamp(rangeEnd, rangeBegin + 0.0001, 1.0) * *sourceDuration;
    const double sourceSeconds = std::max(0.001, endSeconds - startSeconds);
    const double targetSeconds = playlistClipSeconds(preview, clip);
    const double tempoFactor = audioClipNeedsTimeStretch(channel) ? std::clamp(sourceSeconds / std::max(0.001, targetSeconds), 0.05, 20.0) : 1.0;
    const double gain = audioClipChannelGain(preview, clip) * std::clamp(std::isfinite(clip.gain) ? static_cast<double>(clip.gain) : 1.0, 0.0, 8.0);

    QStringList filters;
    if (std::abs(tempoFactor - 1.0) > 0.015) {
        filters.append(atempoFilters(tempoFactor));
    }
    if (std::abs(gain - 1.0) > 0.001) {
        filters.push_back(QStringLiteral("volume=%1").arg(QString::number(gain, 'f', 6)));
    }
    if (channel && channel->reverse) {
        filters.push_back(QStringLiteral("areverse"));
    }
    if (channel && channel->reverse_polarity) {
        filters.push_back(QStringLiteral("volume=-1"));
    }

    QFile::remove(outputPath);
    QProcess process;
    process.setProgram(ffmpeg);
    QStringList args{
        QStringLiteral("-nostdin"),
        QStringLiteral("-hide_banner"),
        QStringLiteral("-v"),
        QStringLiteral("error"),
        QStringLiteral("-y"),
        QStringLiteral("-ss"),
        QString::number(startSeconds, 'f', 6),
        QStringLiteral("-i"),
        samplePath,
        QStringLiteral("-t"),
        QString::number(sourceSeconds, 'f', 6),
        QStringLiteral("-vn"),
    };
    if (!filters.isEmpty()) {
        args.push_back(QStringLiteral("-filter:a"));
        args.push_back(filters.join(QLatin1Char(',')));
    }
    args << QStringLiteral("-acodec")
         << QStringLiteral("pcm_s16le")
         << QStringLiteral("-ac")
         << QStringLiteral("2")
         << QStringLiteral("-ar")
         << QStringLiteral("44100")
         << outputPath;
    process.setArguments(args);
    process.start();
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished(1000);
        QFile::remove(outputPath);
        return false;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 || !QFileInfo::exists(outputPath)) {
        QFile::remove(outputPath);
        return false;
    }
    return QFileInfo(outputPath).size() > 44;
}

bool midiDragCacheMatches(const MidiDragCacheEntry& cache, const catalog::MidiPatternRow& row) {
    if (!urlsStillExist(cache.urls)
        || cache.note_count != row.pattern.note_count
        || cache.updated_at != row.updated_at) {
        return false;
    }
    if (row.pattern.notes_json.empty() || row.pattern.notes_json == "[]") {
        return true;
    }
    return cache.notes_json_bytes == row.pattern.notes_json.size()
        && cache.notes_json_hash == std::hash<std::string>{}(row.pattern.notes_json);
}

int jsonInt(const QJsonObject& object, const char* key, int fallback) {
    const auto value = object.value(QLatin1String(key));
    if (value.isDouble()) {
        return static_cast<int>(std::round(value.toDouble()));
    }
    return fallback;
}

std::optional<flp::MidiPattern> toMidiPattern(const catalog::MidiPatternRow& row) {
    const auto notesDocument = QJsonDocument::fromJson(QByteArray::fromStdString(row.pattern.notes_json));
    const auto notes = notesDocument.array();
    if (notes.isEmpty()) {
        return std::nullopt;
    }

    flp::MidiPattern pattern;
    pattern.pattern_id = row.pattern.pattern_id;
    pattern.pattern_name = row.pattern.pattern_name.empty() ? row.group_name : row.pattern.pattern_name;
    pattern.note_count = row.pattern.note_count;
    pattern.channel_count = row.pattern.channel_count;
    pattern.duration_ticks = row.pattern.duration_ticks;
    pattern.duration_beats = row.pattern.duration_beats;
    pattern.pitch_min = row.pattern.pitch_min;
    pattern.pitch_max = row.pattern.pitch_max;
    pattern.key_signature = row.pattern.key_signature;
    pattern.key_root = row.pattern.key_root;
    pattern.key_mode = row.pattern.key_mode;
    pattern.key_confidence = row.pattern.key_confidence;

    const auto channelsDocument = QJsonDocument::fromJson(QByteArray::fromStdString(row.pattern.channels_json));
    for (const auto& value : channelsDocument.array()) {
        const auto object = value.toObject();
        flp::ChannelInfo channel;
        channel.id = static_cast<std::uint16_t>(std::clamp(jsonInt(object, "id", 0), 0, 65535));
        channel.name = object.value(QLatin1String("name")).toString().toStdString();
        pattern.channels.push_back(std::move(channel));
    }

    std::set<std::uint16_t> channelsWithNotes;
    for (const auto& value : notes) {
        const auto object = value.toObject();
        if (object.isEmpty()) {
            continue;
        }
        flp::Note note;
        note.start_tick = static_cast<std::uint32_t>(std::max(0, jsonInt(object, "start_tick", 0)));
        note.flags = static_cast<std::uint16_t>(std::clamp(jsonInt(object, "flags", 0), 0, 65535));
        note.channel = static_cast<std::uint16_t>(std::clamp(jsonInt(object, "channel", 0), 0, 65535));
        note.duration_ticks = static_cast<std::uint32_t>(std::max(1, jsonInt(object, "duration_ticks", 1)));
        note.pitch = static_cast<std::uint16_t>(std::clamp(jsonInt(object, "pitch", 60), 0, 127));
        note.group = static_cast<std::uint16_t>(std::clamp(jsonInt(object, "group", 0), 0, 65535));
        note.note = object.value(QLatin1String("note")).toString().toStdString();
        note.fine_pitch = static_cast<std::uint8_t>(std::clamp(jsonInt(object, "fine_pitch", 120), 0, 240));
        note.note_repeat = static_cast<std::uint8_t>(std::clamp(jsonInt(object, "note_repeat", 0), 0, 255));
        note.release = static_cast<std::uint8_t>(std::clamp(jsonInt(object, "release", 64), 0, 128));
        note.midi_channel = static_cast<std::uint8_t>(std::clamp(jsonInt(object, "midi_channel", 0), 0, 15));
        note.pan = static_cast<std::uint8_t>(std::clamp(jsonInt(object, "pan", 64), 0, 128));
        note.velocity = static_cast<std::uint8_t>(std::clamp(jsonInt(object, "velocity", 100), 0, 128));
        note.mod_x = static_cast<std::uint8_t>(std::clamp(jsonInt(object, "mod_x", 128), 0, 255));
        note.mod_y = static_cast<std::uint8_t>(std::clamp(jsonInt(object, "mod_y", 128), 0, 255));
        channelsWithNotes.insert(note.channel);
        pattern.notes.push_back(note);
    }

    if (pattern.notes.empty()) {
        return std::nullopt;
    }
    if (pattern.channels.empty()) {
        for (const auto channelId : channelsWithNotes) {
            pattern.channels.push_back(flp::ChannelInfo{channelId, "Channel " + std::to_string(static_cast<unsigned int>(channelId) + 1U)});
        }
    }
    return pattern;
}

std::optional<catalog::MidiPatternRow> rowWithMidiNotes(catalog::MidiPatternRow row) {
    // old catalogs used wrong note offsets, force one fresh parse on export
    if (!row.pattern.notes_json.empty() && row.pattern.notes_json != "[]"
        && row.pattern.notes_json.find("\"midi_channel\"") != std::string::npos) {
        return row;
    }
    if (row.path.empty() || row.pattern.note_count == 0) {
        return std::nullopt;
    }

    // List queries skip heavy note JSON; reparse only when an export needs it
    try {
        flp::ParseOptions parseOptions;
        parseOptions.keep_events = false;
        parseOptions.include_text_events = false;
        parseOptions.include_embedded_strings = false;
        parseOptions.include_plugin_details = false;
        parseOptions.include_note_names = false;
        const auto metadata = flp::parse_file(std::filesystem::path(text(row.path).toStdWString()), parseOptions);
        catalog::BuildEntryOptions buildOptions;
        buildOptions.include_midi_note_json = true;
        const auto entry = catalog::build_entry(metadata, buildOptions);
        for (const auto& pattern : entry.midi_patterns) {
            if (pattern.pattern_id == row.pattern.pattern_id) {
                row.pattern = pattern;
                return row;
            }
        }
    } catch (...) {
    }
    return std::nullopt;
}

bool isScorePrefixEvent(std::uint8_t id) {
    return id == 28 || id == 37 || id == 159 || id == 169 || id == 172 || id == 199;
}

template <typename Events>
std::vector<score::ScorePrefixEvent> scorePrefixEvents(const Events& events) {
    std::vector<score::ScorePrefixEvent> result;
    for (const auto& event : events) {
        if (event.id == 29) {
            break;
        }
        if (isScorePrefixEvent(event.id)) {
            result.push_back(score::ScorePrefixEvent{event.id, event.raw});
        }
    }
    return result;
}

score::ScoreExportOptions catalogScoreOptions(const catalog::MidiPatternRow& row) {
    score::ScoreExportOptions options;
    options.ppq = row.pattern.ppq == 0 ? 96 : row.pattern.ppq;
    options.fl_version = row.fl_version;
    if (row.path.empty()) {
        return options;
    }

    try {
        flp::ParseOptions parseOptions;
        parseOptions.keep_events = true;
        parseOptions.include_text_events = false;
        parseOptions.include_embedded_strings = false;
        parseOptions.include_plugin_details = false;
        parseOptions.include_note_names = false;
        parseOptions.include_catalog_records = false;
        parseOptions.include_event_labels = false;
        const auto metadata = flp::parse_file(std::filesystem::path(text(row.path).toStdWString()), parseOptions);
        options.ppq = metadata.header.ppq == 0 ? options.ppq : metadata.header.ppq;
        options.fl_version = metadata.project.fl_version.empty() ? options.fl_version : metadata.project.fl_version;
        options.fl_build = metadata.project.fl_build;
        if (metadata.header.channel_count != 0) {
            options.header_channel_count = metadata.header.channel_count;
        }
        options.prefix_events = scorePrefixEvents(metadata.events);
    } catch (...) {
    }
    return options;
}

score::ScoreExportOptions playlistScoreOptions(const flp::PlaylistPreview& preview) {
    score::ScoreExportOptions options;
    options.ppq = preview.ppq == 0 ? 96 : preview.ppq;
    options.fl_version = preview.fl_version;
    options.fl_build = preview.fl_build;
    if (preview.header_channel_count != 0) {
        options.header_channel_count = preview.header_channel_count;
    }
    options.prefix_events = scorePrefixEvents(preview.mixer.preset_prefix_events);
    return options;
}

QString channelName(const flp::MidiPattern& pattern, std::uint16_t channelId) {
    for (const auto& channel : pattern.channels) {
        if (channel.id == channelId && !channel.name.empty()) {
            return text(channel.name);
        }
    }
    return QStringLiteral("Track %1").arg(static_cast<unsigned int>(channelId) + 1U);
}

QString channelName(const flp::PlaylistPreview& preview, std::uint16_t channelId) {
    for (const auto& channel : preview.channels) {
        if (channel.id == channelId && !channel.name.empty()) {
            return text(channel.name);
        }
    }
    return QStringLiteral("Track %1").arg(static_cast<unsigned int>(channelId) + 1U);
}

QList<QUrl> sampleUrlsForIndexes(const SampleTableModel* model, const QModelIndexList& indexes) {
    QList<QUrl> urls;
    QSet<int> rows;
    for (const auto& index : indexes) {
        rows.insert(index.row());
    }
    for (const auto row : rows) {
        const auto* item = model ? model->rowAt(row) : nullptr;
        if (!item) {
            continue;
        }
        const auto path = text(item->resolved_path.empty() ? item->sample_path : item->resolved_path);
        if (!path.isEmpty() && QFileInfo::exists(path)) {
            urls.push_back(QUrl::fromLocalFile(QFileInfo(path).absoluteFilePath()));
        }
    }
    return urls;
}

QList<QUrl> midiUrlsForIndexes(const MidiPatternTableModel* model, const QModelIndexList& indexes) {
    QList<QUrl> urls;
    QSet<int> rows;
    for (const auto& index : indexes) {
        rows.insert(index.row());
    }
    for (const auto row : rows) {
        const auto* item = model ? model->rowAt(row) : nullptr;
        if (!item) {
            continue;
        }
        const auto cacheKey = static_cast<qint64>(item->id);
        if (cacheKey > 0) {
            const auto cached = midiDragCache().find(cacheKey);
            if (cached != midiDragCache().end() && midiDragCacheMatches(cached.value(), *item)) {
                for (const auto& url : cached.value().urls) {
                    urls.push_back(url);
                }
                continue;
            }
        }

        const auto detailedRow = rowWithMidiNotes(*item);
        if (!detailedRow) {
            continue;
        }
        const auto pattern = toMidiPattern(*detailedRow);
        if (!pattern) {
            continue;
        }

        auto options = catalogScoreOptions(*detailedRow);
        const auto baseName = QStringLiteral("%1_%2").arg(text(detailedRow->group_name), text(pattern->pattern_name.empty() ? detailedRow->file_name : pattern->pattern_name));
        QList<QUrl> rowUrls;
        const auto fullPath = uniqueDragPath(baseName, QStringLiteral("fsc"));
        try {
            score::write_score_file(std::filesystem::path(fullPath.toStdWString()), *pattern, options);
            rowUrls.push_back(QUrl::fromLocalFile(fullPath));
        } catch (...) {
        }

        std::set<std::uint16_t> sourceChannels;
        for (const auto& note : pattern->notes) {
            sourceChannels.insert(note.channel);
        }
        for (const auto channelId : sourceChannels) {
            auto trackOptions = options;
            trackOptions.source_channel_filter = channelId;
            const auto trackPath = uniqueDragPath(QStringLiteral("%1_%2").arg(baseName, channelName(*pattern, channelId)), QStringLiteral("fsc"));
            try {
                score::write_score_file(std::filesystem::path(trackPath.toStdWString()), *pattern, trackOptions);
                rowUrls.push_back(QUrl::fromLocalFile(trackPath));
            } catch (...) {
            }
        }

        if (!rowUrls.isEmpty()) {
            if (cacheKey > 0) {
                midiDragCache().insert(cacheKey, MidiDragCacheEntry{
                    detailedRow->pattern.notes_json.size(),
                    std::hash<std::string>{}(detailedRow->pattern.notes_json),
                    detailedRow->pattern.note_count,
                    detailedRow->updated_at,
                    rowUrls,
                });
            }
            for (const auto& url : rowUrls) {
                urls.push_back(url);
            }
        }
    }
    return urls;
}

std::optional<flp::MidiPattern> toMidiPattern(const flp::PlaylistPattern& source, const flp::PlaylistPreview* preview = nullptr) {
    if (source.notes.empty()) {
        return std::nullopt;
    }
    flp::MidiPattern pattern;
    pattern.pattern_id = source.id;
    pattern.pattern_name = source.name.empty() ? "Pattern " + std::to_string(source.id) : source.name;
    pattern.duration_ticks = source.duration_ticks;
    pattern.note_count = source.notes.size();
    pattern.pitch_min = source.pitch_min;
    pattern.pitch_max = source.pitch_max;
    pattern.notes = source.notes;
    std::set<std::uint16_t> sourceChannels;
    for (const auto& note : pattern.notes) {
        sourceChannels.insert(note.channel);
    }
    for (const auto channelId : sourceChannels) {
        const auto label = preview ? channelName(*preview, channelId).toStdString()
                                   : "Channel " + std::to_string(static_cast<unsigned int>(channelId) + 1U);
        pattern.channels.push_back(flp::ChannelInfo{channelId, label});
    }
    pattern.channel_count = pattern.channels.size();
    return pattern;
}

QList<QUrl> playlistPatternUrls(const flp::PlaylistPreview& preview, const flp::PlaylistPattern& source) {
    QList<QUrl> urls;
    const auto pattern = toMidiPattern(source, &preview);
    if (!pattern) {
        return urls;
    }
    auto options = playlistScoreOptions(preview);
    const auto projectName = QString::fromStdWString(preview.path.stem().wstring());
    const auto baseName = QStringLiteral("%1_%2").arg(projectName.isEmpty() ? QStringLiteral("playlist") : projectName, text(pattern->pattern_name));
    const auto fullPath = uniqueDragPath(baseName, QStringLiteral("fsc"));
    try {
        score::write_score_file(std::filesystem::path(fullPath.toStdWString()), *pattern, options);
        urls.push_back(QUrl::fromLocalFile(fullPath));
    } catch (...) {
    }

    std::set<std::uint16_t> sourceChannels;
    for (const auto& note : pattern->notes) {
        sourceChannels.insert(note.channel);
    }
    for (const auto channelId : sourceChannels) {
        auto trackOptions = options;
        trackOptions.source_channel_filter = channelId;
        const auto trackPath = uniqueDragPath(QStringLiteral("%1_%2").arg(baseName, channelName(*pattern, channelId)), QStringLiteral("fsc"));
        try {
            score::write_score_file(std::filesystem::path(trackPath.toStdWString()), *pattern, trackOptions);
            urls.push_back(QUrl::fromLocalFile(trackPath));
        } catch (...) {
        }
    }
    return urls;
}

QList<QUrl> playlistPatternChannelUrls(const flp::PlaylistPreview& preview, const flp::PlaylistPattern& source, std::uint16_t channelId) {
    QList<QUrl> urls;
    const auto pattern = toMidiPattern(source, &preview);
    if (!pattern) {
        return urls;
    }
    const auto hasNotes = std::any_of(pattern->notes.begin(), pattern->notes.end(), [channelId](const flp::Note& note) {
        return note.channel == channelId;
    });
    if (!hasNotes) {
        return urls;
    }
    auto options = playlistScoreOptions(preview);
    options.source_channel_filter = channelId;
    const auto projectName = QString::fromStdWString(preview.path.stem().wstring());
    const auto baseName = QStringLiteral("%1_%2_%3").arg(projectName.isEmpty() ? QStringLiteral("playlist") : projectName,
                                                          text(pattern->pattern_name),
                                                          channelName(*pattern, channelId));
    const auto path = uniqueDragPath(baseName, QStringLiteral("fsc"));
    try {
        score::write_score_file(std::filesystem::path(path.toStdWString()), *pattern, options);
        urls.push_back(QUrl::fromLocalFile(path));
    } catch (...) {
    }
    return urls;
}

void appendU16(QByteArray& data, std::uint16_t value) {
    data.append(static_cast<char>(value & 0xFF));
    data.append(static_cast<char>((value >> 8) & 0xFF));
}

void appendU32(QByteArray& data, std::uint32_t value) {
    data.append(static_cast<char>(value & 0xFF));
    data.append(static_cast<char>((value >> 8) & 0xFF));
    data.append(static_cast<char>((value >> 16) & 0xFF));
    data.append(static_cast<char>((value >> 24) & 0xFF));
}

void appendVarint(QByteArray& data, std::uint64_t value) {
    do {
        std::uint8_t byte = static_cast<std::uint8_t>(value & 0x7F);
        value >>= 7;
        if (value != 0) {
            byte |= 0x80;
        }
        data.append(static_cast<char>(byte));
    } while (value != 0);
}

QByteArray rawBytes(const std::vector<std::uint8_t>& raw) {
    return QByteArray(reinterpret_cast<const char*>(raw.data()), static_cast<qsizetype>(raw.size()));
}

QByteArray asciiTextEvent(const QString& value) {
    auto raw = value.toUtf8();
    raw.append('\0');
    return raw;
}

QByteArray utf16TextEvent(const QString& value) {
    QByteArray raw;
    const auto text = value.toStdWString();
    raw.reserve(static_cast<qsizetype>((text.size() + 1) * 2));
    for (const auto ch : text) {
        appendU16(raw, static_cast<std::uint16_t>(ch));
    }
    appendU16(raw, 0);
    return raw;
}

void appendFlpEvent(QByteArray& data, std::uint8_t id, const QByteArray& raw) {
    data.append(static_cast<char>(id));
    if (id < 192) {
        const qsizetype fixedLength = id < 64 ? 1 : (id < 128 ? 2 : 4);
        data.append(raw.left(fixedLength));
        if (id == 172 && raw.size() > fixedLength) {
            data.append(raw.mid(fixedLength));
        }
        return;
    }
    appendVarint(data, static_cast<std::uint64_t>(raw.size()));
    data.append(raw);
}

bool containsEvent(const std::vector<flp::RawFlpEvent>& events, std::uint8_t id) {
    return std::any_of(events.begin(), events.end(), [id](const flp::RawFlpEvent& event) {
        return event.id == id;
    });
}

QString mixerEffectName(const flp::MixerEffectSlot& effect) {
    if (!effect.display_name.empty()) {
        return text(effect.display_name);
    }
    if (!effect.name.empty()) {
        return text(effect.name);
    }
    if (!effect.internal_name.empty()) {
        return text(effect.internal_name);
    }
    return QStringLiteral("Slot %1").arg(effect.index + 1);
}

void appendMixerParamRecord(QByteArray& raw, std::uint8_t id, std::uint16_t channelData, std::int32_t value) {
    appendU32(raw, 0);
    raw.append(static_cast<char>(id));
    raw.append('\x1f');
    appendU16(raw, channelData);
    appendU32(raw, static_cast<std::uint32_t>(value));
}

QByteArray synthesizedMixerParams(const flp::MixerTrack& track) {
    QByteArray raw;
    const std::uint16_t baseChannel = 8192;
    for (int slot = 0; slot < 10; ++slot) {
        const auto found = std::find_if(track.slot_states.begin(), track.slot_states.end(), [slot](const flp::MixerSlotState& state) {
            return state.index == slot;
        });
        const bool enabled = found == track.slot_states.end() ? true : found->enabled;
        const int mix = found == track.slot_states.end() ? 12800 : found->mix_level;
        appendMixerParamRecord(raw, 0, static_cast<std::uint16_t>(baseChannel + slot), enabled ? 1 : 0);
        appendMixerParamRecord(raw, 1, static_cast<std::uint16_t>(baseChannel + slot), mix);
    }
    appendMixerParamRecord(raw, 192, baseChannel, track.volume);
    appendMixerParamRecord(raw, 193, baseChannel, track.pan);
    appendMixerParamRecord(raw, 194, baseChannel, track.stereo_separation);
    appendMixerParamRecord(raw, 208, baseChannel, 0);
    appendMixerParamRecord(raw, 209, baseChannel, 0);
    appendMixerParamRecord(raw, 210, baseChannel, 0);
    appendMixerParamRecord(raw, 216, baseChannel, 5777);
    appendMixerParamRecord(raw, 217, baseChannel, 33145);
    appendMixerParamRecord(raw, 218, baseChannel, 55825);
    appendMixerParamRecord(raw, 224, baseChannel, 17500);
    appendMixerParamRecord(raw, 225, baseChannel, 17500);
    appendMixerParamRecord(raw, 226, baseChannel, 17500);
    return raw;
}

void appendPresetPrefix(QByteArray& payload, const flp::PlaylistPreview& preview) {
    bool wroteVersion = false;
    bool wroteBuild = false;
    bool wroteLicensed = false;
    bool wroteStateMarker = false;
    for (const auto& event : preview.mixer.preset_prefix_events) {
        appendFlpEvent(payload, event.id, rawBytes(event.raw));
        wroteVersion = wroteVersion || event.id == 199;
        wroteBuild = wroteBuild || event.id == 159;
        wroteLicensed = wroteLicensed || event.id == 28;
        wroteStateMarker = wroteStateMarker || event.id == 37;
    }
    if (!wroteVersion && !preview.fl_version.empty()) {
        appendFlpEvent(payload, 199, asciiTextEvent(text(preview.fl_version)));
    }
    if (!wroteBuild && preview.fl_build) {
        QByteArray raw;
        appendU32(raw, *preview.fl_build);
        appendFlpEvent(payload, 159, raw);
    }
    if (!wroteLicensed) {
        appendFlpEvent(payload, 28, QByteArray(1, '\x01'));
    }
    if (!wroteStateMarker) {
        appendFlpEvent(payload, 37, QByteArray(1, '\x01'));
    }
}

QByteArray fstFileBytes(const flp::PlaylistPreview& preview, std::uint16_t format, std::uint16_t fallbackChannelCount, const QByteArray& payload) {
    if (payload.isEmpty()) {
        return {};
    }
    QByteArray file;
    file.append("FLhd", 4);
    appendU32(file, 6);
    appendU16(file, format);
    appendU16(file, preview.header_channel_count != 0 ? preview.header_channel_count : fallbackChannelCount);
    appendU16(file, preview.ppq == 0 ? 96 : preview.ppq);
    file.append("FLdt", 4);
    appendU32(file, static_cast<std::uint32_t>(payload.size()));
    file.append(payload);
    return file;
}

QByteArray mixerTrackStateBytes(const flp::PlaylistPreview& preview, const flp::MixerTrack& track) {
    QByteArray payload;
    appendPresetPrefix(payload, preview);
    if (!containsEvent(track.preset_events, 204) && !track.name.empty()) {
        appendFlpEvent(payload, 204, utf16TextEvent(text(track.name)));
    }
    for (const auto& event : track.preset_events) {
        appendFlpEvent(payload, event.id, rawBytes(event.raw));
    }
    const QByteArray params = track.mixer_params_raw.empty() ? synthesizedMixerParams(track) : rawBytes(track.mixer_params_raw);
    appendFlpEvent(payload, 225, params);

    return fstFileBytes(preview, 64, static_cast<std::uint16_t>(std::clamp<std::size_t>(track.effects.size() + 1, 1, 1024)), payload);
}

QByteArray mixerEffectStateBytes(const flp::PlaylistPreview& preview, const flp::MixerEffectSlot& effect) {
    if (effect.preset_events.empty()) {
        return {};
    }
    QByteArray payload;
    appendPresetPrefix(payload, preview);
    for (const auto& event : effect.preset_events) {
        appendFlpEvent(payload, event.id, rawBytes(event.raw));
    }
    return fstFileBytes(preview, 48, 5, payload);
}

QString channelStateName(const flp::PlaylistChannel& channel) {
    if (!channel.name.empty()) {
        return text(channel.name);
    }
    return QStringLiteral("Channel %1").arg(static_cast<unsigned int>(channel.id) + 1U);
}

QByteArray channelStateBytes(const flp::PlaylistPreview& preview, const flp::PlaylistChannel& channel) {
    if (channel.preset_events.empty()) {
        return {};
    }
    QByteArray payload;
    appendPresetPrefix(payload, preview);
    QByteArray channelNew;
    appendU16(channelNew, static_cast<std::uint16_t>(std::clamp<std::uint32_t>(channel.id, 0, 65535)));
    appendFlpEvent(payload, 64, channelNew);
    if (!containsEvent(channel.preset_events, 203) && !channel.name.empty()) {
        appendFlpEvent(payload, 203, utf16TextEvent(text(channel.name)));
    }
    const bool hasRoutingWord = containsEvent(channel.preset_events, 104);
    auto appendRoutingWord = [&]() {
        if (!channel.mixer_track) {
            return;
        }
        QByteArray route;
        appendU16(route, static_cast<std::uint16_t>(std::clamp<std::int32_t>(*channel.mixer_track, 0, 65535)));
        appendFlpEvent(payload, 104, route);
    };
    for (const auto& event : channel.preset_events) {
        appendFlpEvent(payload, event.id, rawBytes(event.raw));
        if (!hasRoutingWord && event.id == 70) {
            appendRoutingWord();
        }
    }
    if (!hasRoutingWord && !containsEvent(channel.preset_events, 70)) {
        appendRoutingWord();
    }
    const auto fallbackChannelCount = static_cast<std::uint16_t>(std::clamp<std::uint32_t>(channel.id + 1U, 1U, 65535U));
    return fstFileBytes(preview, 32, fallbackChannelCount, payload);
}

QList<QUrl> mixerTrackStateUrls(const flp::PlaylistPreview& preview, const flp::MixerTrack& track) {
    QList<QUrl> urls;
    const auto projectName = QString::fromStdWString(preview.path.stem().wstring());
    const auto baseName = QStringLiteral("%1_%2").arg(projectName.isEmpty() ? QStringLiteral("mixer") : projectName, text(track.name.empty() ? ("Insert " + std::to_string(track.index)) : track.name));
    const auto path = uniqueDragPath(baseName, QStringLiteral("fst"));
    const auto bytes = mixerTrackStateBytes(preview, track);
    if (!writeBytes(path, bytes)) {
        return urls;
    }
    urls.push_back(QUrl::fromLocalFile(path));
    return urls;
}

QList<QUrl> mixerEffectStateUrls(const flp::PlaylistPreview& preview, const flp::MixerEffectSlot& effect) {
    QList<QUrl> urls;
    const auto projectName = QString::fromStdWString(preview.path.stem().wstring());
    const auto baseName = QStringLiteral("%1_%2").arg(projectName.isEmpty() ? QStringLiteral("plugin") : projectName, mixerEffectName(effect));
    const auto path = uniqueDragPath(baseName, QStringLiteral("fst"));
    const auto bytes = mixerEffectStateBytes(preview, effect);
    if (!writeBytes(path, bytes)) {
        return urls;
    }
    urls.push_back(QUrl::fromLocalFile(path));
    return urls;
}

QList<QUrl> channelStateUrls(const flp::PlaylistPreview& preview, const flp::PlaylistChannel& channel) {
    QList<QUrl> urls;
    const auto projectName = QString::fromStdWString(preview.path.stem().wstring());
    const auto baseName = QStringLiteral("%1_%2").arg(projectName.isEmpty() ? QStringLiteral("channel") : projectName, channelStateName(channel));
    const auto path = uniqueDragPath(baseName, QStringLiteral("fst"));
    const auto bytes = channelStateBytes(preview, channel);
    if (!writeBytes(path, bytes)) {
        return urls;
    }
    urls.push_back(QUrl::fromLocalFile(path));
    return urls;
}

QModelIndexList indexesForDrag(QModelIndexList indexes, const QModelIndex& currentIndex) {
    if (indexes.isEmpty() && currentIndex.isValid()) {
        indexes.push_back(currentIndex);
    }
    return indexes;
}

QString defaultSaveDirectory() {
    auto path = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (path.isEmpty()) {
        path = QDir::homePath();
    }
    return path.isEmpty() ? QDir::currentPath() : path;
}

QModelIndex contextIndex(QAbstractItemView* view, const QPoint& position) {
    auto index = view->indexAt(position);
    if (!index.isValid()) {
        index = view->currentIndex();
    }
    if (index.isValid()) {
        view->setCurrentIndex(index);
    }
    return index;
}

QString samplePath(const catalog::SampleRow& row) {
    return text(row.resolved_path.empty() ? row.sample_path : row.resolved_path);
}

QString suggestedSamplePath(const catalog::SampleRow& row) {
    const QFileInfo info(samplePath(row));
    const auto fileName = info.fileName().isEmpty() ? QStringLiteral("sample.wav") : info.fileName();
    return QDir(defaultSaveDirectory()).filePath(fileName);
}

QString suggestedMidiPath(const catalog::MidiPatternRow& row) {
    return QDir(defaultSaveDirectory()).filePath(suggestedCatalogMidiFileName(row));
}

bool showSampleContextMenu(QWidget* parent, QAbstractItemView* view, const SampleTableModel* model, QContextMenuEvent* event) {
    const auto index = contextIndex(view, event->pos());
    const auto* row = model && index.isValid() ? model->rowAt(index.row()) : nullptr;
    if (!row) {
        return false;
    }
    const auto sourcePath = samplePath(*row);
    QMenu menu(parent);
    auto* similarAction = menu.addAction(QStringLiteral("Find Similar Samples"));
    menu.addSeparator();
    auto* saveAction = menu.addAction(QStringLiteral("Save sample as..."));
    saveAction->setEnabled(QFileInfo::exists(sourcePath));
    menu.addSeparator();
    auto* copyPathAction = menu.addAction(QStringLiteral("Copy Sample Path"));
    auto* copyResolvedAction = menu.addAction(QStringLiteral("Copy Resolved Path"));
    copyResolvedAction->setEnabled(!row->resolved_path.empty());
    const auto selected = menu.exec(event->globalPos());
    if (selected == similarAction) {
        return true;
    } else if (selected == saveAction) {
        const auto outputPath = saveFileName(parent, QStringLiteral("Save sample as"), suggestedSamplePath(*row), QStringLiteral("All files (*.*)"), QFileInfo(sourcePath).suffix());
        if (!outputPath.isEmpty() && !savePlaylistSampleAs(sourcePath, outputPath)) {
            showSaveFailure(parent, QStringLiteral("sample"));
        }
    } else if (selected == copyPathAction) {
        QGuiApplication::clipboard()->setText(text(row->sample_path));
    } else if (selected == copyResolvedAction) {
        QGuiApplication::clipboard()->setText(text(row->resolved_path));
    }
    return false;
}

void showMidiContextMenu(QWidget* parent, QAbstractItemView* view, const MidiPatternTableModel* model, QContextMenuEvent* event) {
    const auto index = contextIndex(view, event->pos());
    const auto* row = model && index.isValid() ? model->rowAt(index.row()) : nullptr;
    if (!row) {
        return;
    }
    QMenu menu(parent);
    auto* saveAction = menu.addAction(QStringLiteral("Save MIDI as..."));
    saveAction->setEnabled(row->pattern.note_count > 0);
    menu.addSeparator();
    auto* copyProjectPathAction = menu.addAction(QStringLiteral("Copy Project Path"));
    auto* copyPatternNameAction = menu.addAction(QStringLiteral("Copy Pattern Name"));
    const auto selected = menu.exec(event->globalPos());
    if (selected == saveAction) {
        const auto outputPath = saveFileName(parent, QStringLiteral("Save MIDI as"), suggestedMidiPath(*row), QStringLiteral("MIDI files (*.mid)"), QStringLiteral("mid"));
        if (!outputPath.isEmpty() && !saveCatalogMidiPatternAs(*row, outputPath)) {
            showSaveFailure(parent, QStringLiteral("MIDI file"));
        }
    } else if (selected == copyProjectPathAction) {
        QGuiApplication::clipboard()->setText(text(row->path));
    } else if (selected == copyPatternNameAction) {
        QGuiApplication::clipboard()->setText(text(row->pattern.pattern_name));
    }
}

void startUrlDrag(QWidget* source, const QList<QUrl>& urls, Qt::DropActions supportedActions) {
    if (session_atlas::demo::enabled || urls.isEmpty()) {
        return;
    }
    auto* mime = new QMimeData;
    mime->setUrls(urls);
    QStringList paths;
    for (const auto& url : urls) {
        paths.push_back(url.toLocalFile());
    }
    mime->setText(paths.join(QStringLiteral("\n")));
    auto* drag = new QDrag(source);
    drag->setMimeData(mime);
    auto actions = supportedActions;
    if (!(actions & (Qt::CopyAction | Qt::MoveAction | Qt::LinkAction))) {
        actions = Qt::CopyAction;
    }
    actions |= Qt::CopyAction;
    drag->exec(actions, Qt::CopyAction);
}

}  // namespace

// -=-=- save-as functions: samples, MIDI patterns, mixer/channel states -=-=-

bool savePlaylistSampleAs(const QString& samplePath, const QString& outputPath) {
    return copyFile(samplePath, outputPath);
}

bool savePlaylistPatternAs(const flp::PlaylistPreview& preview, const flp::PlaylistPattern& source, const QString& outputPath) {
    const auto pattern = toMidiPattern(source, &preview);
    if (!pattern || outputPath.isEmpty()) {
        return false;
    }
    midi::MidiExportOptions options;
    options.ppq = preview.ppq == 0 ? 96 : preview.ppq;
    options.tempo_bpm = preview.tempo_bpm.value_or(120.0);
    options.time_sig_numerator = preview.time_sig_numerator == 0 ? 4 : preview.time_sig_numerator;
    options.time_sig_denominator = preview.time_sig_denominator == 0 ? 4 : preview.time_sig_denominator;
    options.title = pattern->pattern_name;
    try {
        midi::write_midi_file(std::filesystem::path(outputPath.toStdWString()), *pattern, options);
        return true;
    } catch (...) {
        return false;
    }
}

bool savePlaylistPatternChannelAs(const flp::PlaylistPreview& preview, const flp::PlaylistPattern& source, std::uint16_t channelId, const QString& outputPath) {
    const auto pattern = toMidiPattern(source, &preview);
    if (!pattern || outputPath.isEmpty()) {
        return false;
    }
    const auto hasNotes = std::any_of(pattern->notes.begin(), pattern->notes.end(), [channelId](const flp::Note& note) {
        return note.channel == channelId;
    });
    if (!hasNotes) {
        return false;
    }
    midi::MidiExportOptions options;
    options.ppq = preview.ppq == 0 ? 96 : preview.ppq;
    options.tempo_bpm = preview.tempo_bpm.value_or(120.0);
    options.time_sig_numerator = preview.time_sig_numerator == 0 ? 4 : preview.time_sig_numerator;
    options.time_sig_denominator = preview.time_sig_denominator == 0 ? 4 : preview.time_sig_denominator;
    options.source_channel_filter = channelId;
    options.title = pattern->pattern_name;
    try {
        midi::write_midi_file(std::filesystem::path(outputPath.toStdWString()), *pattern, options);
        return true;
    } catch (...) {
        return false;
    }
}

QString suggestedCatalogMidiFileName(const catalog::MidiPatternRow& row) {
    const auto name = row.pattern.pattern_name.empty() ? text(row.file_name) : text(row.pattern.pattern_name);
    return safeFilePart(name, QStringLiteral("pattern")) + QStringLiteral(".mid");
}

bool saveCatalogMidiPatternAs(const catalog::MidiPatternRow& row, const QString& outputPath) {
    if (outputPath.isEmpty()) {
        return false;
    }
    const auto detailedRow = rowWithMidiNotes(row);
    if (!detailedRow) {
        return false;
    }
    const auto pattern = toMidiPattern(*detailedRow);
    if (!pattern) {
        return false;
    }
    midi::MidiExportOptions options;
    options.ppq = detailedRow->pattern.ppq == 0 ? 96 : detailedRow->pattern.ppq;
    options.tempo_bpm = detailedRow->pattern.tempo_bpm.value_or(120.0);
    options.title = pattern->pattern_name;
    try {
        midi::write_midi_file(std::filesystem::path(outputPath.toStdWString()), *pattern, options);
        return true;
    } catch (...) {
        return false;
    }
}

bool saveMixerTrackStateAs(const flp::PlaylistPreview& preview, const flp::MixerTrack& track, const QString& outputPath) {
    return writeBytes(outputPath, mixerTrackStateBytes(preview, track));
}

bool saveMixerEffectStateAs(const flp::PlaylistPreview& preview, const flp::MixerEffectSlot& effect, const QString& outputPath) {
    return writeBytes(outputPath, mixerEffectStateBytes(preview, effect));
}

bool saveChannelStateAs(const flp::PlaylistPreview& preview, const flp::PlaylistChannel& channel, const QString& outputPath) {
    return writeBytes(outputPath, channelStateBytes(preview, channel));
}

// -=-=- drag-export functions: generate temp files + QUrls for external DAW drop -=-=-

void startPlaylistSampleDrag(QWidget* source, const QString& samplePath, Qt::DropActions supportedActions) {
    const QFileInfo info(samplePath);
    if (samplePath.isEmpty() || !info.exists()) {
        return;
    }
    startUrlDrag(source, {QUrl::fromLocalFile(info.absoluteFilePath())}, supportedActions);
}

void startPlaylistAudioClipDrag(QWidget* source,
                                const flp::PlaylistPreview& preview,
                                const flp::PlaylistClip& clip,
                                const QString& samplePath,
                                bool renderAudibleSlice,
                                Qt::DropActions supportedActions) {
    const QFileInfo info(samplePath);
    if (samplePath.isEmpty() || !info.exists()) {
        return;
    }
    if (renderAudibleSlice) {
        const auto baseName = QStringLiteral("%1_slice").arg(info.completeBaseName().isEmpty() ? QStringLiteral("audio_clip") : info.completeBaseName());
        const auto slicePath = uniqueDragPath(baseName, QStringLiteral("wav"));
        if (renderPlaylistAudioClipSlice(preview, clip, info.absoluteFilePath(), slicePath)) {
            startUrlDrag(source, {QUrl::fromLocalFile(slicePath)}, supportedActions);
            return;
        }
    }
    startUrlDrag(source, {QUrl::fromLocalFile(info.absoluteFilePath())}, supportedActions);
}

void startPlaylistPatternDrag(QWidget* source, const flp::PlaylistPreview& preview, const flp::PlaylistPattern& pattern, Qt::DropActions supportedActions) {
    startUrlDrag(source, playlistPatternUrls(preview, pattern), supportedActions);
}

void startPlaylistPatternChannelDrag(QWidget* source,
                                     const flp::PlaylistPreview& preview,
                                     const flp::PlaylistPattern& pattern,
                                     std::uint16_t channelId,
                                     Qt::DropActions supportedActions) {
    startUrlDrag(source, playlistPatternChannelUrls(preview, pattern, channelId), supportedActions);
}

void startMixerTrackStateDrag(QWidget* source, const flp::PlaylistPreview& preview, const flp::MixerTrack& track, Qt::DropActions supportedActions) {
    startUrlDrag(source, mixerTrackStateUrls(preview, track), supportedActions);
}

void startMixerEffectStateDrag(QWidget* source, const flp::PlaylistPreview& preview, const flp::MixerEffectSlot& effect, Qt::DropActions supportedActions) {
    startUrlDrag(source, mixerEffectStateUrls(preview, effect), supportedActions);
}

void startChannelStateDrag(QWidget* source, const flp::PlaylistPreview& preview, const flp::PlaylistChannel& channel, Qt::DropActions supportedActions) {
    startUrlDrag(source, channelStateUrls(preview, channel), supportedActions);
}

ResponsiveGridListView::ResponsiveGridListView(QWidget* parent) : QListView(parent) {
    // stable viewport width, keeps every batch on one grid
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setResizeMode(QListView::Fixed);
    setItemAlignment(Qt::AlignLeft | Qt::AlignTop);
}

void ResponsiveGridListView::setResponsiveGridSize(const QSize& minimumGridSize) {
    minimum_grid_size_ = minimumGridSize;
    setResizeMode(QListView::Fixed);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    updateResponsiveGrid();
}

bool ResponsiveGridListView::viewportEvent(QEvent* event) {
    const bool handled = QListView::viewportEvent(event);
    if (event && event->type() == QEvent::Resize && !grid_update_queued_) {
        grid_update_queued_ = true;
        QTimer::singleShot(0, this, [this]() {
            grid_update_queued_ = false;
            updateResponsiveGrid();
        });
    }
    return handled;
}

void ResponsiveGridListView::wheelEvent(QWheelEvent* event) {
    if (!event || !verticalScrollBar()) {
        QListView::wheelEvent(event);
        return;
    }
    const int delta = !event->pixelDelta().isNull()
                          ? event->pixelDelta().y()
                          : static_cast<int>(std::llround(static_cast<double>(event->angleDelta().y()) * 0.45));
    if (delta == 0) {
        QListView::wheelEvent(event);
        return;
    }
    // pixel wheel, avoids row-sized jumps
    verticalScrollBar()->setValue(verticalScrollBar()->value() - delta);
    event->accept();
}

void ResponsiveGridListView::updateResponsiveGrid() {
    if (updating_grid_ || !viewport() || minimum_grid_size_.width() <= 0 || minimum_grid_size_.height() <= 0) {
        return;
    }
    const int availableWidth = std::max(1, viewport()->width());
    const int columns = std::max(1, availableWidth / minimum_grid_size_.width());
    const QSize gridSize(std::max(minimum_grid_size_.width(), availableWidth / columns), minimum_grid_size_.height());
    if (gridSize != QListView::gridSize()) {
        updating_grid_ = true;
        if (horizontalScrollBar()) {
            horizontalScrollBar()->setValue(0);
        }
        QListView::setGridSize(gridSize);
        // batched mode can keep stale rows unless layout restarts here
        doItemsLayout();
        updating_grid_ = false;
    }
}

DragSampleListView::DragSampleListView(QWidget* parent) : ResponsiveGridListView(parent) {}

void DragSampleListView::setSampleModel(const SampleTableModel* model) {
    sample_model_ = model;
}

void DragSampleListView::startDrag(Qt::DropActions supportedActions) {
    startUrlDrag(this, sampleUrlsForIndexes(sample_model_, indexesForDrag(selectedIndexes(), currentIndex())), supportedActions);
}

void DragSampleListView::contextMenuEvent(QContextMenuEvent* event) {
    if (showSampleContextMenu(this, this, sample_model_, event)) {
        emit findSimilarRequested();
    }
}

DragSampleTableView::DragSampleTableView(QWidget* parent) : QTableView(parent) {}

void DragSampleTableView::setSampleModel(const SampleTableModel* model) {
    sample_model_ = model;
}

void DragSampleTableView::startDrag(Qt::DropActions supportedActions) {
    startUrlDrag(this, sampleUrlsForIndexes(sample_model_, indexesForDrag(selectedIndexes(), currentIndex())), supportedActions);
}

void DragSampleTableView::contextMenuEvent(QContextMenuEvent* event) {
    if (showSampleContextMenu(this, this, sample_model_, event)) {
        emit findSimilarRequested();
    }
}

DragMidiPatternListView::DragMidiPatternListView(QWidget* parent) : ResponsiveGridListView(parent) {}

void DragMidiPatternListView::setMidiPatternModel(const MidiPatternTableModel* model) {
    midi_model_ = model;
}

void DragMidiPatternListView::startDrag(Qt::DropActions supportedActions) {
    startUrlDrag(this, midiUrlsForIndexes(midi_model_, indexesForDrag(selectedIndexes(), currentIndex())), supportedActions);
}

void DragMidiPatternListView::contextMenuEvent(QContextMenuEvent* event) {
    showMidiContextMenu(this, this, midi_model_, event);
}

DragMidiPatternTableView::DragMidiPatternTableView(QWidget* parent) : QTableView(parent) {}

void DragMidiPatternTableView::setMidiPatternModel(const MidiPatternTableModel* model) {
    midi_model_ = model;
}

void DragMidiPatternTableView::startDrag(Qt::DropActions supportedActions) {
    startUrlDrag(this, midiUrlsForIndexes(midi_model_, indexesForDrag(selectedIndexes(), currentIndex())), supportedActions);
}

void DragMidiPatternTableView::contextMenuEvent(QContextMenuEvent* event) {
    showMidiContextMenu(this, this, midi_model_, event);
}
