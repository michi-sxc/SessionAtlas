#include "native_browser_delegates.h"

#include "ui_format.h"

#include "app_icons.h"
#include "app_theme.h"
#include "midi_pattern_table_model.h"
#include "native_preview_controller.h"
#include "sample_table_model.h"
#include "waveform_rendering.h"

#include <QApplication>
#include <QCache>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace catalog = session_atlas::catalog;

namespace {

constexpr int kMaxMidiRollPaintNotes = 2400;
constexpr std::size_t kMaxMidiRollPaintJsonBytes = 2u * 1024u * 1024u;
constexpr int kBrowserPreviewCacheKb = 128 * 1024;
constexpr int kPillGap = 10;

struct MidiRollNote {
    double startRatio = 0.0;
    double widthRatio = 0.0;
    int pitch = 60;
    double velocity = 0.0;
};

struct MidiRollCache {
    std::size_t jsonBytes = 0;
    std::size_t noteCount = 0;
    double durationTicks = 0.0;
    int pitchMin = 36;
    int pitchMax = 96;
    bool dense = false;
    QVector<MidiRollNote> notes;
};

using session_atlas::ui::text;

QString samplePath(const catalog::SampleRow& row) {
    return text(row.resolved_path.empty() ? row.sample_path : row.resolved_path);
}

QString sampleStatus(const catalog::SampleRow& row) {
    if (row.found_count > 0) {
        return QStringLiteral("Found");
    }
    if (row.missing_count > 0) {
        return QStringLiteral("Missing");
    }
    if (row.unresolved_count > 0) {
        return QStringLiteral("Unverified");
    }
    return QStringLiteral("Unchecked");
}

QColor sampleStatusColor(const catalog::SampleRow& row) {
    if (row.found_count > 0) {
        return app_theme::success();
    }
    if (row.missing_count > 0) {
        return app_theme::error();
    }
    if (row.unresolved_count > 0) {
        return app_theme::warning();
    }
    return app_theme::mutedText();
}

using ThemeRole = app_theme::ColorRole;

QColor themeColor(ThemeRole role) {
    return app_theme::color(role);
}

QColor themeAlpha(ThemeRole role, int alpha) {
    auto color = themeColor(role);
    color.setAlpha(alpha);
    return color;
}

QString fileNameFromPath(const QString& path, const QString& fallback) {
    const auto slash = std::max(path.lastIndexOf(QLatin1Char('/')), path.lastIndexOf(QLatin1Char('\\')));
    const auto name = slash >= 0 ? path.mid(slash + 1) : path;
    return name.isEmpty() ? fallback : name;
}

QRect cardRect(const QStyleOptionViewItem& option) {
    return option.rect.adjusted(6, 6, -6, -6);
}

QRect samplePlayRect(const QRect& card) {
    return QRect(card.right() - 41, card.top() + 12, 28, 28);
}

QRect sampleDetailsRect(const QRect& card) {
    return QRect(card.right() - 74, card.top() + 12, 28, 28);
}

QRect listPreviewRect(const QRect& cell) {
    return QRect(cell.left() + 6, cell.center().y() - 10, 24, 20);
}

QRect sampleWaveformRect(const QRect& card) {
    return QRect(card.left() + 14, card.top() + 94, card.width() - 28, std::max(40, card.height() - 94 - 28));
}

QRect midiPlayRect(const QRect& card) {
    return QRect(card.right() - 41, card.top() + 12, 28, 28);
}

QRect midiDetailsRect(const QRect& card) {
    return QRect(card.right() - 74, card.top() + 12, 28, 28);
}

QRect midiRollRect(const QRect& card) {
    const int top = card.top() + 94;
    const int bottom = card.bottom() - 32;
    return QRect(card.left() + 14, top, card.width() - 28, std::max(58, bottom - top + 1));
}

QRect midiRollGridRect(const QRect& roll) {
    return roll.adjusted(3, 3, -3, -3);
}

QRect midiFooterRect(const QRect& card) {
    return QRect(card.left() + 14, card.bottom() - 24, card.width() - 28, 18);
}

QCache<QString, QPixmap>& browserPreviewCache() {
    static QCache<QString, QPixmap> cache(kBrowserPreviewCacheKb);
    return cache;
}

template <typename Renderer>
void drawCachedPreview(QPainter* painter,
                       const QRect& target,
                       QString key,
                       qreal dpr,
                       Renderer&& renderer) {
    if (!painter || !target.isValid()) {
        return;
    }
    dpr = std::max<qreal>(1.0, dpr);
    key += QStringLiteral(":%1x%2:%3")
               .arg(target.width())
               .arg(target.height())
               .arg(static_cast<int>(std::lround(dpr * 100.0)));
    auto& cache = browserPreviewCache();
    if (const auto* cached = cache.object(key)) {
        painter->drawPixmap(target.topLeft(), *cached);
        return;
    }

    const QSize physicalSize(std::max(1, static_cast<int>(std::ceil(target.width() * dpr))),
                             std::max(1, static_cast<int>(std::ceil(target.height() * dpr))));
    QPixmap rendered(physicalSize);
    rendered.setDevicePixelRatio(dpr);
    rendered.fill(Qt::transparent);
    QPainter cachePainter(&rendered);
    renderer(cachePainter, QRect(QPoint(), target.size()));
    cachePainter.end();
    painter->drawPixmap(target.topLeft(), rendered);

    // bounded cache, previews are the scroll hot path
    const int costKb = std::max(1, physicalSize.width() * physicalSize.height() * 4 / 1024);
    cache.insert(key, new QPixmap(std::move(rendered)), costKb);
}

// Flat card: one border step, accent only while it plays
void drawRoundedPanel(QPainter* painter, const QRect& rect, bool selected, bool active) {
    const QRectF box = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);
    painter->setPen(QPen(active ? themeColor(ThemeRole::Accent) : selected ? themeColor(ThemeRole::BorderStrong) : themeColor(ThemeRole::Border), 1.0));
    painter->setBrush(selected ? app_theme::mix(themeColor(ThemeRole::TableBase), themeColor(ThemeRole::TextPrimary), 0.04) : themeColor(ThemeRole::TableBase));
    painter->drawRoundedRect(box, 6.0, 6.0);
}

// Square icon button; the play button turns into a filled stop while previewing
void drawIconButton(QPainter* painter, const QRect& rect, app_icons::Icon icon, bool active) {
    const QRectF box = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);
    painter->setPen(QPen(active ? themeColor(ThemeRole::Accent) : themeColor(ThemeRole::BorderStrong), 1.0));
    painter->setBrush(active ? themeColor(ThemeRole::Accent) : themeColor(ThemeRole::Glass));
    painter->drawRoundedRect(box, 4.0, 4.0);
    const QColor glyph = active ? themeColor(ThemeRole::Background) : themeColor(ThemeRole::TextPrimary);
    app_icons::paint(*painter, icon, QRectF(box.center().x() - 7.0, box.center().y() - 7.0, 14.0, 14.0), glyph);
}

void drawButton(QPainter* painter, const QRect& rect, const QString& label, bool active) {
    Q_UNUSED(label);
    drawIconButton(painter, rect, active ? app_icons::Icon::Stop : app_icons::Icon::Play, active);
}

// Plain metadata row; the first value leads, the rest are secondary
void drawMetaRow(QPainter* painter, const QRect& rect, const QStringList& values, const QColor& statusDot = QColor()) {
    painter->save();
    int x = rect.left();
    if (statusDot.isValid()) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(statusDot);
        painter->drawEllipse(QPointF(x + 4.0, rect.center().y() + 0.5), 3.5, 3.5);
        x += 14;
    }
    for (int index = 0; index < values.size(); ++index) {
        painter->setPen(index == 0 ? themeColor(ThemeRole::TextPrimary) : themeColor(ThemeRole::TextSecondary));
        const int width = painter->fontMetrics().horizontalAdvance(values[index]);
        if (x + width > rect.right()) {
            break;
        }
        painter->drawText(QRect(x, rect.top(), width + 2, rect.height()), Qt::AlignVCenter | Qt::AlignLeft, values[index]);
        x += width + 18;
    }
    painter->restore();
}

void drawListPreviewButton(QPainter* painter, const QRect& rect, bool active) {
    QPainterPath path;
    path.addRoundedRect(rect, 6, 6);
    painter->fillPath(path, active ? themeAlpha(ThemeRole::Error, 190) : themeColor(ThemeRole::Accent));
    painter->setPen(QPen(active ? themeAlpha(ThemeRole::Error, 235) : themeColor(ThemeRole::Background), 1));
    painter->drawPath(path);
    painter->setPen(Qt::NoPen);
    painter->setBrush(active ? themeColor(ThemeRole::TextPrimary) : themeColor(ThemeRole::Background));
    if (active) {
        painter->drawRect(QRect(rect.center().x() - 4, rect.center().y() - 4, 8, 8));
        return;
    }

    QPolygon triangle;
    triangle << QPoint(rect.center().x() - 3, rect.center().y() - 5)
             << QPoint(rect.center().x() - 3, rect.center().y() + 5)
             << QPoint(rect.center().x() + 6, rect.center().y());
    painter->drawPolygon(triangle);
}

void drawPreviewTableCell(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index, bool active) {
    QStyleOptionViewItem styled(option);
    styled.text = QStringLiteral("        ") + index.data(Qt::DisplayRole).toString();
    QApplication::style()->drawControl(QStyle::CE_ItemViewItem, &styled, painter, styled.widget);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    drawListPreviewButton(painter, listPreviewRect(option.rect), active);
    painter->restore();
}

void drawSecondaryButton(QPainter* painter, const QRect& rect, const QString& label) {
    Q_UNUSED(label);
    drawIconButton(painter, rect, app_icons::Icon::Details, false);
}

void drawGrid(QPainter* painter, const QRect& rect) {
    const auto preview = app_theme::previewPalette();
    QPainterPath path;
    path.addRoundedRect(rect, 8, 8);
    painter->fillPath(path, preview.surface);
    painter->setClipPath(path);
    painter->setPen(QPen(preview.waveformGrid, 1));
    for (int i = 1; i < 8; ++i) {
        const int x = rect.left() + i * rect.width() / 8;
        painter->drawLine(x, rect.top(), x, rect.bottom());
    }
    painter->setPen(QPen(preview.waveformMidline, 1));
    for (int i = 1; i < 4; ++i) {
        const int y = rect.top() + i * rect.height() / 4;
        painter->drawLine(rect.left(), y, rect.right(), y);
    }
    painter->setClipping(false);
}

void drawPlayhead(QPainter* painter, const QRectF& rect, double progress) {
    const auto preview = app_theme::previewPalette();
    const double x = rect.left() + std::clamp(progress, 0.0, 1.0) * std::max(0.0, rect.width() - 1.0);
    painter->setPen(QPen(preview.playhead, 2));
    painter->drawLine(QPointF(x, rect.top() + 2), QPointF(x, rect.bottom() - 2));
    painter->setPen(QPen(preview.playheadGlow, 6));
    painter->drawLine(QPointF(x, rect.top() + 2), QPointF(x, rect.bottom() - 2));
}

void drawWaveform(QPainter* painter,
                  const QRect& rect,
                  const SampleWaveform* waveform,
                  bool loading,
                  bool failed,
                  double progress,
                  bool active) {
    drawGrid(painter, rect);
    QPainterPath clip;
    clip.addRoundedRect(rect, 8, 8);
    painter->setClipPath(clip);

    if (waveform && !waveform->peaks.isEmpty()) {
        const int columns = std::clamp(rect.width(), 2, std::min<int>(512, waveform->peaks.size()));
        const auto columnData = session_atlas::ui::resampleWaveformColumns(*waveform,
                                                                            columns,
                                                                            0.0,
                                                                            static_cast<double>(waveform->peaks.size()));
        double minBrightness = 1.0;
        double maxBrightness = 0.0;
        for (const auto& column : columnData) {
            if (column.peak > 0.0002 || column.rms > 0.0002) {
                minBrightness = std::min(minBrightness, column.brightness);
                maxBrightness = std::max(maxBrightness, column.brightness);
            }
        }
        const double brightnessRange = std::max(0.0001, maxBrightness - minBrightness);
        const double normalizer = std::max(0.0001, static_cast<double>(waveform->display_normalizer));
        const double step = static_cast<double>(rect.width()) / static_cast<double>(columns);
        const double center = rect.center().y();
        QColor lastColor;
        bool hasLastColor = false;
        painter->setPen(Qt::NoPen);
        for (int column = 0; column < columns; ++column) {
            const auto& data = columnData[static_cast<std::size_t>(column)];
            if (data.peak <= 0.0002 && data.rms <= 0.0002) {
                continue;
            }
            const double halfHeight = std::max(0.8,
                                               session_atlas::ui::displayWaveformAmplitude(data.peak, normalizer)
                                                   * rect.height() * 0.46);
            const double brightness = (data.brightness - minBrightness) / brightnessRange;
            const auto color = session_atlas::ui::waveformFrequencyColor(brightness, false, active ? 232 : 198);
            if (!hasLastColor || color != lastColor) {
                painter->setBrush(color);
                lastColor = color;
                hasLastColor = true;
            }
            const double x = rect.left() + static_cast<double>(column) * step;
            painter->drawRect(QRectF(x, center - halfHeight, std::max(1.0, step + 0.45), std::max(1.2, halfHeight * 2.0)));
        }
    } else {
        painter->setClipping(false);
        painter->setPen(themeColor(ThemeRole::TextMuted));
        painter->drawText(rect,
                          Qt::AlignCenter,
                          failed ? QStringLiteral("Waveform unavailable")
                                 : loading ? QStringLiteral("Loading waveform...") : QStringLiteral("Waveform queued"));
    }
    painter->setClipping(false);
    if (active) {
        drawPlayhead(painter, rect, progress);
    }
}

void drawCachedWaveform(QPainter* painter,
                        const QStyleOptionViewItem& option,
                        const QRect& rect,
                        const QString& previewId,
                        const SampleWaveform* waveform,
                        bool loading,
                        bool failed,
                        double progress,
                        bool active) {
    const auto state = waveform ? reinterpret_cast<quintptr>(waveform) : loading ? 1u : failed ? 2u : 0u;
    const auto key = QStringLiteral("sample-wave:%1:%2:%3:%4")
                         .arg(static_cast<qulonglong>(qHash(previewId)))
                         .arg(static_cast<qulonglong>(state))
                         .arg(static_cast<qulonglong>(waveform ? waveform->peaks.size() : 0))
                         .arg(app_theme::themeKey(app_theme::currentTheme()));
    drawCachedPreview(painter,
                      rect,
                      key,
                      option.widget ? option.widget->devicePixelRatioF() : 1.0,
                      [waveform, loading, failed](QPainter& cachePainter, const QRect& cacheRect) {
                          drawWaveform(&cachePainter, cacheRect, waveform, loading, failed, 0.0, false);
                      });
    if (active) {
        drawPlayhead(painter, rect, progress);
    }
}

std::optional<double> jsonNumber(const QJsonObject& object, const char* key) {
    const auto value = object.value(QLatin1String(key));
    if (value.isDouble()) {
        return value.toDouble();
    }
    return std::nullopt;
}

bool isBlackMidiKey(int pitch) {
    const int note = ((pitch % 12) + 12) % 12;
    return note == 1 || note == 3 || note == 6 || note == 8 || note == 10;
}

std::pair<int, int> midiPitchRange(const catalog::MidiPatternRow& row) {
    int pitchMin = row.pattern.pitch_min.value_or(36);
    int pitchMax = row.pattern.pitch_max.value_or(96);
    if (pitchMax <= pitchMin) {
        pitchMin = 36;
        pitchMax = 96;
    }
    pitchMin = (std::clamp(pitchMin - 4, 0, 127) / 12) * 12;
    pitchMax = std::min(127, ((std::clamp(pitchMax + 4, 0, 127) / 12) + 1) * 12 - 1);
    while (pitchMax - pitchMin + 1 < 24) {
        if (pitchMin > 0) {
            --pitchMin;
        }
        if (pitchMax < 127) {
            ++pitchMax;
        }
    }
    return {pitchMin, pitchMax};
}

double midiDurationTicks(const catalog::MidiPatternRow& row) {
    double durationTicks = std::max<double>(1.0, row.pattern.duration_ticks);
    if (durationTicks <= 1.0 && row.pattern.duration_beats > 0.0) {
        durationTicks = row.pattern.duration_beats * std::max<int>(24, row.pattern.ppq == 0 ? 96 : row.pattern.ppq);
    }
    return durationTicks;
}

bool midiRollCacheMatches(const MidiRollCache& cache, const catalog::MidiPatternRow& row) {
    const auto [pitchMin, pitchMax] = midiPitchRange(row);
    // check all inputs that affect the cached note layout - miss one and the roll draws stale data
    return cache.jsonBytes == row.pattern.notes_json.size()
           && cache.noteCount == row.pattern.note_count
           && std::abs(cache.durationTicks - midiDurationTicks(row)) < 0.001
           && cache.pitchMin == pitchMin
           && cache.pitchMax == pitchMax;
}

MidiRollCache buildMidiRollCache(const catalog::MidiPatternRow& row) {
    MidiRollCache cache;
    cache.jsonBytes = row.pattern.notes_json.size();
    cache.noteCount = row.pattern.note_count;
    cache.durationTicks = midiDurationTicks(row);
    const auto [pitchMin, pitchMax] = midiPitchRange(row);
    cache.pitchMin = pitchMin;
    cache.pitchMax = pitchMax;
    // 2MB cap: parsing huge JSON during paint blocks the UI thread, skip to dense heatmap fallback
    cache.dense = row.pattern.notes_json.size() > kMaxMidiRollPaintJsonBytes;
    if (cache.dense) {
        return cache;
    }

    const auto document = QJsonDocument::fromJson(QByteArray::fromStdString(row.pattern.notes_json));
    const auto notes = document.array();
    if (notes.isEmpty()) {
        return cache;
    }

    // preview is ~300px wide, more notes add cost not detail
    cache.notes.reserve(std::min<qsizetype>(notes.size(), kMaxMidiRollPaintNotes));
    int parsed = 0;
    for (const auto& value : notes) {
        if (++parsed > kMaxMidiRollPaintNotes) {
            break;
        }
        const auto note = value.toObject();
        const auto startTick = jsonNumber(note, "start_tick").value_or(jsonNumber(note, "start").value_or(0.0) * std::max<int>(24, row.pattern.ppq == 0 ? 96 : row.pattern.ppq));
        const auto durationTick = std::max(1.0, jsonNumber(note, "duration_ticks").value_or(jsonNumber(note, "duration").value_or(0.25) * std::max<int>(24, row.pattern.ppq == 0 ? 96 : row.pattern.ppq)));
        const auto pitch = std::clamp(static_cast<int>(std::lround(jsonNumber(note, "pitch").value_or(60.0))), 0, 127);
        const auto velocity = std::clamp(jsonNumber(note, "velocity").value_or(96.0) / 127.0, 0.15, 1.0);
        cache.notes.push_back(MidiRollNote{
            std::clamp(startTick / cache.durationTicks, 0.0, 1.0),
            std::clamp(durationTick / cache.durationTicks, 0.002, 1.0),
            pitch,
            velocity,
        });
    }
    return cache;
}

const MidiRollCache& midiRollCacheForRow(const catalog::MidiPatternRow& row) {
    static QHash<qint64, MidiRollCache> cacheById;
    // 2000 cap: browsing thousands of patterns would otherwise leak memory forever
    if (cacheById.size() > 2000) {
        cacheById.clear();
    }

    const auto key = static_cast<qint64>(row.id);
    auto cached = cacheById.find(key);
    if (cached != cacheById.end() && midiRollCacheMatches(cached.value(), row)) {
        return cached.value();
    }

    cached = cacheById.insert(key, buildMidiRollCache(row));
    return cached.value();
}

void drawMidiRoll(QPainter* painter, const QRect& rect, const catalog::MidiPatternRow& row, double progress, bool active) {
    const auto preview = app_theme::previewPalette();
    QPainterPath surface;
    surface.addRoundedRect(rect, 8, 8);
    painter->fillPath(surface, preview.surface);
    QPainterPath clip;
    clip.addRoundedRect(rect, 8, 8);
    painter->setClipPath(clip);

    const auto& cache = midiRollCacheForRow(row);
    const QRectF inner = QRectF(rect).adjusted(3, 3, -3, -3);
    const QRectF noteRect = inner;
    if (cache.dense) {
        painter->setClipping(false);
        painter->setPen(preview.emptyText);
        painter->drawText(rect, Qt::AlignCenter, session_atlas::ui::countText(row.pattern.note_count, QStringLiteral("note"), QStringLiteral("notes")));
        if (active) {
            drawPlayhead(painter, noteRect, progress);
        }
        return;
    }

    const int pitchCount = std::max(1, cache.pitchMax - cache.pitchMin + 1);
    const double rowHeight = noteRect.height() / static_cast<double>(pitchCount);

    painter->setPen(Qt::NoPen);
    for (int pitch = cache.pitchMax; pitch >= cache.pitchMin; --pitch) {
        const double y = noteRect.top() + static_cast<double>(cache.pitchMax - pitch) * rowHeight;
        const bool cPitch = pitch % 12 == 0;
        painter->fillRect(QRectF(noteRect.left(), y, noteRect.width(), std::ceil(rowHeight) + 0.5),
                          isBlackMidiKey(pitch) ? preview.rowBlack : cPitch ? preview.rowRoot : preview.rowWhite);
    }

    painter->setPen(QPen(preview.gridBar, 0.55));
    for (int i = 1; i < 16; ++i) {
        const double x = noteRect.left() + noteRect.width() * i / 16.0;
        painter->drawLine(QPointF(x, noteRect.top()), QPointF(x, noteRect.bottom()));
    }
    painter->setPen(QPen(preview.gridBar, 0.85));
    for (int i = 1; i < 4; ++i) {
        const double x = noteRect.left() + noteRect.width() * i / 4.0;
        painter->drawLine(QPointF(x, noteRect.top()), QPointF(x, noteRect.bottom()));
    }
    for (int pitch = cache.pitchMax; pitch >= cache.pitchMin; --pitch) {
        const double y = noteRect.top() + static_cast<double>(cache.pitchMax - pitch) * rowHeight;
        painter->setPen(QPen(pitch % 12 == 0 ? preview.rowRootLine : preview.rowLine, pitch % 12 == 0 ? 1.05 : 0.8));
        painter->drawLine(QPointF(noteRect.left(), y), QPointF(noteRect.right(), y));
    }

    painter->setPen(Qt::NoPen);
    if (cache.notes.isEmpty()) {
        const bool waitingForDetails = row.pattern.note_count > 0 && (row.pattern.notes_json.empty() || row.pattern.notes_json == "[]");
        painter->setClipping(false);
        painter->setPen(preview.emptyText);
        painter->drawText(rect, Qt::AlignCenter, waitingForDetails ? QStringLiteral("Loading actual notes...") : QStringLiteral("No notes"));
        if (active) {
            drawPlayhead(painter, noteRect, progress);
        }
        return;
    }

    const int noteCount = cache.notes.size();
    const bool densePaint = noteCount > 900 || rowHeight < 4.0;
    painter->setRenderHint(QPainter::Antialiasing, !densePaint);
    painter->setPen(Qt::NoPen);
    for (int index = 0; index < noteCount; ++index) {
        const auto& note = cache.notes[index];
        const double x = std::floor(noteRect.left() + note.startRatio * noteRect.width()) + 0.5;
        const double w = std::clamp(note.widthRatio * noteRect.width(), densePaint ? 2.0 : 4.0, noteRect.width());
        const double y = noteRect.top() + static_cast<double>(cache.pitchMax - std::clamp(note.pitch, cache.pitchMin, cache.pitchMax)) * rowHeight;
        const double h = std::max(2.0, rowHeight - (densePaint ? 1.0 : 2.0));
        const int alpha = static_cast<int>((densePaint ? 118 : 150) + note.velocity * (densePaint ? 96 : 92));
        const QRectF block(x,
                           y + std::max(0.5, (rowHeight - h) * 0.5),
                           std::min(w, noteRect.right() - x),
                           h);
        if (block.width() <= 0.5) {
            continue;
        }
        auto noteColor = preview.noteTop;
        noteColor.setAlpha(std::min(245, alpha));
        painter->setBrush(noteColor);
        if (densePaint) {
            painter->drawRect(block);
        } else {
            auto shadow = preview.noteShadow;
            shadow.setAlpha(135);
            painter->setBrush(shadow);
            painter->drawRoundedRect(block.adjusted(1.0, 1.0, 1.0, 1.0), 3.0, 3.0);
            painter->setBrush(noteColor);
            painter->drawRoundedRect(block, 3.0, 3.0);
        }
    }

    painter->setClipping(false);
    if (active) {
        drawPlayhead(painter, noteRect, progress);
    }
}

void drawCachedMidiRoll(QPainter* painter,
                        const QStyleOptionViewItem& option,
                        const QRect& rect,
                        const catalog::MidiPatternRow& row,
                        double progress,
                        bool active) {
    const auto key = QStringLiteral("midi-roll:%1:%2:%3:%4:%5")
                         .arg(static_cast<qlonglong>(row.id))
                         .arg(reinterpret_cast<quintptr>(row.pattern.notes_json.data()))
                         .arg(static_cast<qulonglong>(row.pattern.notes_json.size()))
                         .arg(static_cast<qulonglong>(row.pattern.note_count))
                         .arg(app_theme::themeKey(app_theme::currentTheme()));
    drawCachedPreview(painter,
                      rect,
                      key,
                      option.widget ? option.widget->devicePixelRatioF() : 1.0,
                      [&row](QPainter& cachePainter, const QRect& cacheRect) {
                          drawMidiRoll(&cachePainter, cacheRect, row, 0.0, false);
                      });
    if (active) {
        drawPlayhead(painter, QRectF(rect).adjusted(3, 3, -3, -3), progress);
    }
}

QString elided(const QFontMetrics& metrics, const QString& value, int width) {
    return metrics.elidedText(value, Qt::ElideMiddle, std::max(20, width));
}

int responsiveCardWidth(const QObject* parent, int minimumWidth) {
    const auto* view = qobject_cast<const QListView*>(parent);
    return view && view->gridSize().width() > 0
               ? std::max(minimumWidth, view->gridSize().width() - view->spacing() * 2)
               : minimumWidth;
}

}  // namespace

SampleCardDelegate::SampleCardDelegate(const SampleTableModel* model, QObject* parent) : QStyledItemDelegate(parent), model_(model) {}

void SampleCardDelegate::setPreviewController(NativePreviewController* controller) {
    controller_ = controller;
}

QSize SampleCardDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const {
    return QSize(responsiveCardWidth(parent(), 330), 190);
}

void SampleCardDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    const auto* row = model_ ? model_->rowAt(index.row()) : nullptr;
    if (!row) {
        return;
    }

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    const auto card = cardRect(option);
    const auto id = previewId(index.row());
    const bool active = controller_ && controller_->isPlaying(id);
    drawRoundedPanel(painter, card, option.state & QStyle::State_Selected, active);

    drawButton(painter, samplePlayRect(card), active ? QStringLiteral("Stop") : QStringLiteral("Preview"), active);
    drawSecondaryButton(painter, sampleDetailsRect(card), QStringLiteral("Details"));

    QFont titleFont = option.font;
    titleFont.setBold(true);
    painter->setFont(titleFont);
    painter->setPen(themeColor(ThemeRole::TextPrimary));
    const auto path = samplePath(*row);
    const auto title = fileNameFromPath(path, text(row->sample_path));
    painter->drawText(QRect(card.left() + 14, card.top() + 12, card.width() - 104, 24), Qt::AlignVCenter | Qt::AlignLeft, elided(QFontMetrics(titleFont), title, card.width() - 104));

    painter->setFont(option.font);
    const QRect metaRect(card.left() + 14, card.top() + 44, card.width() - 28, 20);
    const auto projects = session_atlas::ui::countText(row->project_families, QStringLiteral("project"), QStringLiteral("projects"));
    if (row->similarity_score) {
        drawMetaRow(painter, metaRect, {QStringLiteral("%1% match").arg(*row->similarity_score, 0, 'f', 1),
                                        QStringLiteral("%1 together").arg(static_cast<qulonglong>(row->similarity_cooccurrence_projects)),
                                        projects});
    } else {
        drawMetaRow(painter, metaRect, {sampleStatus(*row),
                                        session_atlas::ui::countText(row->reference_count, QStringLiteral("ref"), QStringLiteral("refs")),
                                        projects},
                    sampleStatusColor(*row));
    }

    const auto* waveform = controller_ ? controller_->sampleWaveformDetail(id) : nullptr;
    const bool loadingWaveform = controller_ && controller_->isSampleWaveformPending(id);
    const bool failedWaveform = controller_ && controller_->isSampleWaveformFailed(id);
    drawCachedWaveform(painter,
                       option,
                       sampleWaveformRect(card),
                       id,
                       waveform,
                       loadingWaveform,
                       failedWaveform,
                       controller_ ? controller_->progress() : 0.0,
                       active);
    painter->setFont(option.font);
    painter->setPen(themeColor(ThemeRole::TextSecondary));
    painter->drawText(QRect(card.left() + 14, card.bottom() - 22, card.width() - 28, 18),
                      Qt::AlignVCenter | Qt::AlignLeft,
                      elided(QFontMetrics(option.font), path, card.width() - 28));
    painter->restore();
}

bool SampleCardDelegate::editorEvent(QEvent* event, QAbstractItemModel*, const QStyleOptionViewItem& option, const QModelIndex& index) {
    if (event->type() != QEvent::MouseButtonRelease) {
        return false;
    }
    auto* mouse = static_cast<QMouseEvent*>(event);
    if (mouse->button() != Qt::LeftButton) {
        return false;
    }
    const auto card = cardRect(option);
    if (samplePlayRect(card).contains(mouse->position().toPoint())) {
        emit previewClicked(index.row(), 0.0);
        return true;
    }
    if (sampleDetailsRect(card).contains(mouse->position().toPoint())) {
        emit detailsClicked(index.row());
        return true;
    }
    const auto waveform = sampleWaveformRect(card);
    if (waveform.contains(mouse->position().toPoint())) {
        const double ratio = static_cast<double>(mouse->position().toPoint().x() - waveform.left()) / std::max(1, waveform.width());
        emit previewClicked(index.row(), std::clamp(ratio, 0.0, 0.98));
        return true;
    }
    return false;
}

QString SampleCardDelegate::previewId(int row) const {
    const auto* item = model_ ? model_->rowAt(row) : nullptr;
    if (!item) {
        return {};
    }
    return QStringLiteral("sample:%1").arg(samplePath(*item));
}

SampleTablePreviewDelegate::SampleTablePreviewDelegate(const SampleTableModel* model, QObject* parent)
    : QStyledItemDelegate(parent), model_(model) {}

void SampleTablePreviewDelegate::setPreviewController(NativePreviewController* controller) {
    controller_ = controller;
}

void SampleTablePreviewDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    drawPreviewTableCell(painter, option, index, controller_ && controller_->isPlaying(previewId(index.row())));
}

bool SampleTablePreviewDelegate::editorEvent(QEvent* event,
                                             QAbstractItemModel*,
                                             const QStyleOptionViewItem& option,
                                             const QModelIndex& index) {
    if (event->type() != QEvent::MouseButtonRelease) {
        return false;
    }
    auto* mouse = static_cast<QMouseEvent*>(event);
    if (mouse->button() != Qt::LeftButton || !listPreviewRect(option.rect).contains(mouse->position().toPoint())) {
        return false;
    }
    emit previewClicked(index.row(), 0.0);
    return true;
}

QString SampleTablePreviewDelegate::previewId(int row) const {
    const auto* item = model_ ? model_->rowAt(row) : nullptr;
    if (!item) {
        return {};
    }
    return QStringLiteral("sample:%1").arg(samplePath(*item));
}

MidiPatternCardDelegate::MidiPatternCardDelegate(const MidiPatternTableModel* model, QObject* parent) : QStyledItemDelegate(parent), model_(model) {}

void MidiPatternCardDelegate::setPreviewController(NativePreviewController* controller) {
    controller_ = controller;
}

QSize MidiPatternCardDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const {
    return QSize(responsiveCardWidth(parent(), 330), 220);
}

void MidiPatternCardDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    const auto* row = model_ ? model_->rowAt(index.row()) : nullptr;
    if (!row) {
        return;
    }

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    const auto card = cardRect(option);
    const auto id = previewId(index.row());
    const bool active = controller_ && controller_->isPlaying(id);
    drawRoundedPanel(painter, card, option.state & QStyle::State_Selected, active);

    drawButton(painter, midiPlayRect(card), active ? QStringLiteral("Stop") : QStringLiteral("Preview"), active);
    drawSecondaryButton(painter, midiDetailsRect(card), QStringLiteral("Details"));

    QFont titleFont = option.font;
    titleFont.setBold(true);
    painter->setFont(titleFont);
    painter->setPen(themeColor(ThemeRole::TextPrimary));
    const auto title = text(row->pattern.pattern_name.empty() ? row->group_name : row->pattern.pattern_name);
    painter->drawText(QRect(card.left() + 14, card.top() + 12, card.width() - 104, 24), Qt::AlignVCenter | Qt::AlignLeft, elided(QFontMetrics(titleFont), title, card.width() - 104));

    painter->setFont(option.font);
    painter->setPen(themeColor(ThemeRole::TextMuted));
    painter->drawText(QRect(card.left() + 14, card.top() + 34, card.width() - 104, 20), Qt::AlignVCenter | Qt::AlignLeft, elided(QFontMetrics(option.font), text(row->group_name), card.width() - 104));

    const auto key = row->pattern.key_signature.empty() || row->pattern.key_signature == "Unknown" ? QStringLiteral("No key") : text(row->pattern.key_signature);
    const auto tempo = row->pattern.tempo_bpm ? QStringLiteral("%1 BPM").arg(*row->pattern.tempo_bpm, 0, 'f', 1) : QStringLiteral("No tempo");
    const QRect metaRect(card.left() + 14, card.top() + 62, card.width() - 28, 20);
    const auto notes = session_atlas::ui::countText(row->pattern.note_count, QStringLiteral("note"), QStringLiteral("notes"));
    if (row->similarity_score) {
        const auto shift = !row->similarity_semitone_shift || *row->similarity_semitone_shift == 0
                               ? QStringLiteral("same key")
                               : QStringLiteral("%1%2 st")
                                     .arg(*row->similarity_semitone_shift > 0 ? QStringLiteral("+") : QString())
                                     .arg(*row->similarity_semitone_shift);
        drawMetaRow(painter, metaRect, {QStringLiteral("%1% match").arg(*row->similarity_score, 0, 'f', 1), shift, notes});
    } else {
        drawMetaRow(painter, metaRect, {key, tempo, notes});
    }

    drawCachedMidiRoll(painter, option, midiRollRect(card), *row, controller_ ? controller_->progress() : 0.0, active);
    painter->setPen(themeColor(ThemeRole::TextMuted));
    painter->drawText(midiFooterRect(card), Qt::AlignVCenter | Qt::AlignLeft, elided(QFontMetrics(option.font), text(row->file_name), card.width() - 28));
    painter->restore();
}

bool MidiPatternCardDelegate::editorEvent(QEvent* event, QAbstractItemModel*, const QStyleOptionViewItem& option, const QModelIndex& index) {
    if (event->type() != QEvent::MouseButtonRelease) {
        return false;
    }
    auto* mouse = static_cast<QMouseEvent*>(event);
    if (mouse->button() != Qt::LeftButton) {
        return false;
    }
    const auto card = cardRect(option);
    if (midiPlayRect(card).contains(mouse->position().toPoint())) {
        emit previewClicked(index.row(), 0.0);
        return true;
    }
    if (midiDetailsRect(card).contains(mouse->position().toPoint())) {
        emit detailsClicked(index.row());
        return true;
    }
    const auto roll = midiRollRect(card);
    const auto grid = midiRollGridRect(roll);
    if (grid.contains(mouse->position().toPoint())) {
        const double ratio = static_cast<double>(mouse->position().toPoint().x() - grid.left()) / std::max(1, grid.width());
        emit previewClicked(index.row(), std::clamp(ratio, 0.0, 0.98));
        return true;
    }
    return false;
}

QString MidiPatternCardDelegate::previewId(int row) const {
    const auto* item = model_ ? model_->rowAt(row) : nullptr;
    if (!item) {
        return {};
    }
    return QStringLiteral("midi:%1").arg(item->id);
}

MidiPatternTablePreviewDelegate::MidiPatternTablePreviewDelegate(const MidiPatternTableModel* model, QObject* parent)
    : QStyledItemDelegate(parent), model_(model) {}

void MidiPatternTablePreviewDelegate::setPreviewController(NativePreviewController* controller) {
    controller_ = controller;
}

void MidiPatternTablePreviewDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    drawPreviewTableCell(painter, option, index, controller_ && controller_->isPlaying(previewId(index.row())));
}

bool MidiPatternTablePreviewDelegate::editorEvent(QEvent* event,
                                                  QAbstractItemModel*,
                                                  const QStyleOptionViewItem& option,
                                                  const QModelIndex& index) {
    if (event->type() != QEvent::MouseButtonRelease) {
        return false;
    }
    auto* mouse = static_cast<QMouseEvent*>(event);
    if (mouse->button() != Qt::LeftButton || !listPreviewRect(option.rect).contains(mouse->position().toPoint())) {
        return false;
    }
    emit previewClicked(index.row(), 0.0);
    return true;
}

QString MidiPatternTablePreviewDelegate::previewId(int row) const {
    const auto* item = model_ ? model_->rowAt(row) : nullptr;
    if (!item) {
        return {};
    }
    return QStringLiteral("midi:%1").arg(item->id);
}
