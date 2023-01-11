#include "native_preview_controller.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <tuple>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmsystem.h>
#include <objbase.h>
#include <propidl.h>

namespace {
// -=-=- waveform constants and audio decoding helpers (ffmpeg, Media Foundation, WAV, Ogg) -=-=-

// waveform worker caps: 2 workers, 128 queued, 512 cached - tune these if preview feels sluggish or RAM spikes
constexpr int kMaxWaveformCacheEntries = 512;
constexpr int kMaxWaveformQueueEntries = 128;
constexpr int kMaxWaveformWorkers = 2;
constexpr int kWaveformPeakCount = 8192;
constexpr int kWaveformMaxPeakCount = 32768;
constexpr int kWaveformDecodeSeconds = 180;
constexpr int kWaveformScanStrideFrames = 32;
constexpr unsigned long kShutdownThreadWaitMs = 1500;
constexpr std::size_t kMaxSamplePreviewPcmBytes = 64u * 1024u * 1024u;

// scale peaks with sample length so long samples don't look jagged when zoomed in
// target ~256 frames per peak: 10s@44.1k → 8192 (min), 2min → ~20672, 5min → 32768 (max)
int scaledPeakCount(unsigned long long frameCount) {
    if (frameCount == 0) {
        return kWaveformPeakCount;
    }
    return std::clamp(static_cast<int>(frameCount / 256), kWaveformPeakCount, kWaveformMaxPeakCount);
}

qint64 boundedSamplePreviewMs(qint64 remainingMs, unsigned long long bytesPerSecond) {
    const auto maxMs = static_cast<qint64>((static_cast<unsigned long long>(kMaxSamplePreviewPcmBytes) * 1000ull)
                                           / std::max(1ull, bytesPerSecond));
    return std::max<qint64>(1, std::min(remainingMs, maxMs));
}

template <typename T>
void releaseCom(T*& pointer) {
    if (pointer) {
        pointer->Release();
        pointer = nullptr;
    }
}

QString systemErrorText(HRESULT code) {
    wchar_t* message = nullptr;
    const auto length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                       nullptr,
                                       static_cast<DWORD>(code),
                                       MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                       reinterpret_cast<LPWSTR>(&message),
                                       0,
                                       nullptr);
    if (length > 0 && message) {
        QString result = QString::fromWCharArray(message).trimmed();
        LocalFree(message);
        return result;
    }
    return QStringLiteral("HRESULT 0x%1").arg(static_cast<quint32>(code), 8, 16, QChar(QLatin1Char('0')));
}

QString winmmErrorText(MMRESULT code) {
    wchar_t buffer[256] = {};
    if (waveOutGetErrorTextW(code, buffer, static_cast<UINT>(std::size(buffer))) == MMSYSERR_NOERROR) {
        return QString::fromWCharArray(buffer);
    }
    if (midiOutGetErrorTextW(code, buffer, static_cast<UINT>(std::size(buffer))) == MMSYSERR_NOERROR) {
        return QString::fromWCharArray(buffer);
    }
    return QStringLiteral("WinMM error %1").arg(static_cast<unsigned int>(code));
}

float waveformBrightnessWeight(float peak, float rms) {
    return std::max(0.001f, std::max(rms, peak * 0.35f));
}

SampleWaveformLevel buildNextWaveformLevel(const QVector<float>& peaks,
                                           const QVector<float>& rms,
                                           const QVector<float>& brightness,
                                           int sourceBinsPerPoint) {
    SampleWaveformLevel level;
    if (peaks.isEmpty()) {
        return level;
    }

    const qsizetype levelSize = (peaks.size() + 1) / 2;
    level.peaks = QVector<float>(levelSize, 0.0f);
    level.rms = QVector<float>(levelSize, 0.0f);
    level.brightness = QVector<float>(levelSize, 0.0f);
    level.source_bins_per_point = std::max(1, sourceBinsPerPoint) * 2;

    for (qsizetype levelIndex = 0; levelIndex < levelSize; ++levelIndex) {
        const qsizetype first = levelIndex * 2;
        const qsizetype last = std::min(first + 2, peaks.size());
        float peak = 0.0f;
        float sumSquares = 0.0f;
        float brightnessSum = 0.0f;
        float brightnessWeight = 0.0f;
        int count = 0;
        for (qsizetype sourceIndex = first; sourceIndex < last; ++sourceIndex) {
            const float sourcePeak = std::clamp(peaks[sourceIndex], 0.0f, 1.0f);
            const float sourceRms = rms.size() == peaks.size() ? std::clamp(rms[sourceIndex], 0.0f, 1.0f) : sourcePeak;
            const float sourceBrightness = brightness.size() == peaks.size() ? std::clamp(brightness[sourceIndex], 0.0f, 1.0f) : 0.0f;
            const float weight = waveformBrightnessWeight(sourcePeak, sourceRms);
            peak = std::max(peak, sourcePeak);
            sumSquares += sourceRms * sourceRms;
            brightnessSum += sourceBrightness * weight;
            brightnessWeight += weight;
            ++count;
        }
        level.peaks[levelIndex] = peak;
        level.rms[levelIndex] = count > 0 ? std::sqrt(sumSquares / static_cast<float>(count)) : peak;
        level.brightness[levelIndex] = brightnessWeight > 0.0f ? brightnessSum / brightnessWeight : 0.0f;
    }

    return level;
}

void buildWaveformMipLevels(SampleWaveform& waveform) {
    waveform.mip_levels.clear();
    if (waveform.peaks.size() <= 1) {
        return;
    }

    const QVector<float>* peaks = &waveform.peaks;
    const QVector<float>* rms = &waveform.rms;
    const QVector<float>* brightness = &waveform.brightness;
    int sourceBinsPerPoint = 1;
    while (peaks && peaks->size() > 1) {
        SampleWaveformLevel level = buildNextWaveformLevel(*peaks, *rms, *brightness, sourceBinsPerPoint);
        if (level.peaks.isEmpty()) {
            break;
        }
        waveform.mip_levels.push_back(std::move(level));
        const auto& stored = waveform.mip_levels.back();
        peaks = &stored.peaks;
        rms = &stored.rms;
        brightness = &stored.brightness;
        sourceBinsPerPoint = stored.source_bins_per_point;
    }
}

template <typename WaveformCache>
void trimWaveformCache(WaveformCache& cache, QHash<QString, quint64>& lastUsed, const QString& keepId) {
    while (cache.size() > kMaxWaveformCacheEntries && !cache.isEmpty()) {
        auto victim = cache.end();
        quint64 oldest = std::numeric_limits<quint64>::max();
        for (auto it = cache.begin(); it != cache.end(); ++it) {
            if (it.key() == keepId) {
                continue;
            }
            const auto lastAccess = lastUsed.value(it.key(), 0);
            if (victim == cache.end() || lastAccess < oldest) {
                victim = it;
                oldest = lastAccess;
            }
        }
        if (victim == cache.end()) {
            return;
        }
        lastUsed.remove(victim.key());
        cache.erase(victim);
    }
}

struct WavInfo {
    quint16 format = 0;
    quint16 channels = 0;
    quint32 sampleRate = 0;
    quint16 blockAlign = 0;
    quint16 bitsPerSample = 0;
    qint64 dataOffset = 0;
    qint64 dataSize = 0;
};

constexpr quint16 kLinearPcmWavFormat = WAVE_FORMAT_PCM;
constexpr quint16 kLinearFloatWavFormat = WAVE_FORMAT_IEEE_FLOAT;
constexpr quint16 kImageLineOggWavFormat = 0x674f;

bool isLinearWavFormat(const WavInfo& info) {
    return info.format == kLinearPcmWavFormat || info.format == kLinearFloatWavFormat;
}

struct WaveformAccumulator {
    SampleWaveform waveform;
    QVector<float> brightness_sum;
    QVector<float> brightness_weight;
    QVector<int> counts;

    explicit WaveformAccumulator(int peakCount) {
        const int size = std::max(16, peakCount);
        waveform.peaks = QVector<float>(size, 0.0f);
        waveform.rms = QVector<float>(size, 0.0f);
        waveform.brightness = QVector<float>(size, 0.0f);
        brightness_sum = QVector<float>(size, 0.0f);
        brightness_weight = QVector<float>(size, 0.0f);
        counts = QVector<int>(size, 0);
    }

    void add(unsigned long long frameIndex,
             unsigned long long frameCount,
             float monoSample,
             float peakAmplitude,
             std::optional<float> nextMonoSample = std::nullopt) {
        if (frameCount == 0 || waveform.peaks.isEmpty()) {
            return;
        }
        const auto bin = std::min<int>(waveform.peaks.size() - 1,
                                       static_cast<int>((frameIndex * static_cast<unsigned long long>(waveform.peaks.size())) / frameCount));
        const float amplitude = std::clamp(peakAmplitude, 0.0f, 1.0f);
        const float sample = std::clamp(monoSample, -1.0f, 1.0f);
        waveform.peaks[bin] = std::max(waveform.peaks[bin], amplitude);
        waveform.rms[bin] += amplitude * amplitude;
        counts[bin] += 1;
        if (nextMonoSample.has_value()) {
            // Keep the color proxy tied to adjacent audio frames even when peak scanning is sparse.
            const float nextSample = std::clamp(*nextMonoSample, -1.0f, 1.0f);
            brightness_sum[bin] += std::abs(nextSample - sample);
            brightness_weight[bin] += std::max(std::abs(sample), 0.015f);
        }
    }

    SampleWaveform finish() {
        bool hasAudio = false;
        float strongest = 0.0f;
        float mean = 0.0f;
        float brightnessSum = 0.0f;
        float brightnessWeight = 0.0f;
        for (qsizetype index = 0; index < waveform.peaks.size(); ++index) {
            if (counts[index] > 0) {
                waveform.rms[index] = std::sqrt(waveform.rms[index] / static_cast<float>(counts[index]));
                const float ratio = brightness_sum[index] / std::max(0.0001f, brightness_weight[index]);
                waveform.brightness[index] = std::pow(std::clamp(ratio * 0.5f, 0.0f, 1.0f), 0.55f);
            }
            hasAudio = hasAudio || waveform.peaks[index] > 0.0001f;
            strongest = std::max(strongest, waveform.peaks[index]);
            mean += waveform.peaks[index];
            const float weight = std::max(0.001f, waveform.rms[index]);
            brightnessSum += waveform.brightness[index] * weight;
            brightnessWeight += weight;
        }
        mean /= static_cast<float>(std::max<qsizetype>(1, waveform.peaks.size()));
        waveform.display_normalizer = std::min(std::max(strongest, 0.035f),
                                               std::max(0.025f, std::max(strongest * 0.36f, mean * 3.2f)));
        waveform.average_brightness = brightnessSum / std::max(0.0001f, brightnessWeight);
        if (!hasAudio) {
            return SampleWaveform{};
        }
        buildWaveformMipLevels(waveform);
        return std::move(waveform);
    }
};

quint16 le16(const char* data) {
    return static_cast<quint16>(static_cast<unsigned char>(data[0]))
           | static_cast<quint16>(static_cast<unsigned char>(data[1]) << 8);
}

quint32 le32(const char* data) {
    return static_cast<quint32>(static_cast<unsigned char>(data[0]))
           | (static_cast<quint32>(static_cast<unsigned char>(data[1])) << 8)
           | (static_cast<quint32>(static_cast<unsigned char>(data[2])) << 16)
           | (static_cast<quint32>(static_cast<unsigned char>(data[3])) << 24);
}

bool parseWavInfo(QFile& file, WavInfo& info) {
    if (!file.seek(0)) {
        return false;
    }
    const auto header = file.read(12);
    if (header.size() != 12 || std::memcmp(header.constData(), "RIFF", 4) != 0 || std::memcmp(header.constData() + 8, "WAVE", 4) != 0) {
        return false;
    }

    bool haveFormat = false;
    bool haveData = false;
    while (!file.atEnd()) {
        const auto chunkHeader = file.read(8);
        if (chunkHeader.size() != 8) {
            break;
        }
        const auto chunkSize = static_cast<qint64>(le32(chunkHeader.constData() + 4));
        const auto chunkDataOffset = file.pos();
        if (std::memcmp(chunkHeader.constData(), "fmt ", 4) == 0) {
            const auto formatData = file.read(std::min<qint64>(chunkSize, 40));
            if (formatData.size() < 16) {
                return false;
            }
            info.format = le16(formatData.constData());
            info.channels = le16(formatData.constData() + 2);
            info.sampleRate = le32(formatData.constData() + 4);
            info.blockAlign = le16(formatData.constData() + 12);
            info.bitsPerSample = le16(formatData.constData() + 14);
            if (info.format == WAVE_FORMAT_EXTENSIBLE && formatData.size() >= 26) {
                info.format = le16(formatData.constData() + 24);
            }
            haveFormat = true;
        } else if (std::memcmp(chunkHeader.constData(), "data", 4) == 0) {
            info.dataOffset = chunkDataOffset;
            info.dataSize = chunkSize;
            haveData = true;
        }

        const auto next = chunkDataOffset + chunkSize + (chunkSize & 1);
        if (!file.seek(next)) {
            break;
        }
        if (haveFormat && haveData) {
            break;
        }
    }

    if (!haveFormat || !haveData || info.channels == 0 || info.sampleRate == 0 || info.bitsPerSample == 0) {
        return false;
    }
    if (info.blockAlign == 0) {
        info.blockAlign = static_cast<quint16>((static_cast<quint32>(info.channels) * info.bitsPerSample + 7U) / 8U);
    }
    return info.blockAlign > 0;
}

std::optional<QByteArray> embeddedOggWavPayload(const QString& path) {
    QFile file(QFileInfo(path).absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }

    WavInfo info;
    // Image-Line uses a custom RIFF wrapper around Ogg Vorbis for some exports
    // kImageLineOggWavFormat identifies that vendor-specific format tag
    if (!parseWavInfo(file, info) || info.format != kImageLineOggWavFormat || info.dataSize <= 4
        || info.dataSize > std::numeric_limits<qsizetype>::max() || !file.seek(info.dataOffset)) {
        return std::nullopt;
    }

    auto payload = file.read(info.dataSize);
    if (payload.size() != info.dataSize || !payload.startsWith("OggS")) {
        return std::nullopt;
    }
    return payload;
}

bool isEmbeddedOggWav(const QString& path) {
    QFile file(QFileInfo(path).absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }

    WavInfo info;
    return parseWavInfo(file, info) && info.format == kImageLineOggWavFormat;
}

float wavSampleValue(const char* frame, const WavInfo& info, quint16 channel) {
    const auto bytesPerSample = std::max<quint16>(1, static_cast<quint16>(info.bitsPerSample / 8));
    const auto* sample = frame + static_cast<std::size_t>(channel) * bytesPerSample;
    if (info.format == WAVE_FORMAT_IEEE_FLOAT) {
        if (info.bitsPerSample == 32) {
            float value = 0.0f;
            std::memcpy(&value, sample, sizeof(value));
            return std::clamp(value, -1.0f, 1.0f);
        }
        if (info.bitsPerSample == 64) {
            double value = 0.0;
            std::memcpy(&value, sample, sizeof(value));
            return static_cast<float>(std::clamp(value, -1.0, 1.0));
        }
        return 0.0f;
    }
    if (info.bitsPerSample == 8) {
        return (static_cast<int>(static_cast<unsigned char>(sample[0])) - 128) / 128.0f;
    }
    if (info.bitsPerSample == 16) {
        const auto value = static_cast<std::int16_t>(le16(sample));
        return std::clamp(static_cast<float>(value) / 32768.0f, -1.0f, 1.0f);
    }
    if (info.bitsPerSample == 24) {
        std::int32_t value = static_cast<std::int32_t>(static_cast<unsigned char>(sample[0]))
                             | (static_cast<std::int32_t>(static_cast<unsigned char>(sample[1])) << 8)
                             | (static_cast<std::int32_t>(static_cast<unsigned char>(sample[2])) << 16);
        if ((value & 0x00800000) != 0) {
            value |= 0xFF000000;
        }
        return std::clamp(static_cast<float>(value) / 8388608.0f, -1.0f, 1.0f);
    }
    if (info.bitsPerSample == 32) {
        const auto value = static_cast<std::int32_t>(le32(sample));
        return std::clamp(static_cast<float>(static_cast<double>(value) / 2147483648.0), -1.0f, 1.0f);
    }
    return 0.0f;
}

std::int16_t wavSampleInt16(const char* frame, const WavInfo& info, quint16 channel) {
    const auto value = std::clamp(wavSampleValue(frame, info, channel), -1.0f, 1.0f);
    return static_cast<std::int16_t>(std::lrint(value * 32767.0f));
}

SampleWaveform decodeWaveformFromWav(const QString& path, int peakCount) {
    QFile file(QFileInfo(path).absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    WavInfo info;
    if (!parseWavInfo(file, info) || !isLinearWavFormat(info)) {
        return {};
    }

    const auto totalFrames = static_cast<unsigned long long>(info.dataSize / info.blockAlign);
    if (totalFrames == 0) {
        return {};
    }
    const auto adjustedPeakCount = scaledPeakCount(totalFrames);
    const auto maxFrames = totalFrames;
    const auto stride = std::max<unsigned long long>(1, std::min<unsigned long long>(kWaveformScanStrideFrames, maxFrames / std::max<int>(1, adjustedPeakCount * 24)));
    WaveformAccumulator accumulator(adjustedPeakCount);
    if (!file.seek(info.dataOffset)) {
        return {};
    }
    const auto frameSummary = [&info](const char* frameData, float& mono, float& amplitude) {
        amplitude = 0.0f;
        mono = 0.0f;
        for (quint16 channel = 0; channel < info.channels; ++channel) {
            const float sample = wavSampleValue(frameData, info, channel);
            amplitude = std::max(amplitude, std::abs(sample));
            mono += sample;
        }
        mono /= static_cast<float>(info.channels);
    };
    const auto framesPerChunk = std::min<unsigned long long>(maxFrames, std::max<unsigned long long>(8192, stride * 1024));
    QByteArray frames;
    unsigned long long chunkStartFrame = 0;
    while (chunkStartFrame < maxFrames) {
        const auto requestedFrames = std::min<unsigned long long>(framesPerChunk, maxFrames - chunkStartFrame);
        frames.resize(static_cast<qsizetype>(requestedFrames * info.blockAlign));
        const auto bytesRead = file.read(frames.data(), frames.size());
        const auto framesRead = bytesRead > 0 ? static_cast<unsigned long long>(bytesRead / info.blockAlign) : 0ull;
        if (framesRead == 0) {
            break;
        }

        const auto firstScanFrame = ((chunkStartFrame + stride - 1) / stride) * stride;
        const auto chunkEndFrame = chunkStartFrame + framesRead;
        for (auto frameIndex = firstScanFrame; frameIndex < chunkEndFrame; frameIndex += stride) {
            const auto localFrame = frameIndex - chunkStartFrame;
            const auto* frameData = frames.constData() + static_cast<qsizetype>(localFrame * info.blockAlign);
            float amplitude = 0.0f;
            float mono = 0.0f;
            frameSummary(frameData, mono, amplitude);
            std::optional<float> nextMono;
            if (localFrame + 1 < framesRead) {
                float nextAmplitude = 0.0f;
                float adjacentMono = 0.0f;
                frameSummary(frameData + info.blockAlign, adjacentMono, nextAmplitude);
                nextMono = adjacentMono;
            }
            accumulator.add(frameIndex, maxFrames, mono, amplitude, nextMono);
        }

        chunkStartFrame += framesRead;
        if (framesRead < requestedFrames) {
            break;
        }
    }
    auto waveform = accumulator.finish();
    waveform.duration_ms = static_cast<float>(totalFrames * 1000.0 / static_cast<double>(info.sampleRate));
    return waveform;
}

int jsonInt(const QJsonObject& object, const char* key, int fallback) {
    const auto value = object.value(QLatin1String(key));
    if (value.isDouble()) {
        return static_cast<int>(std::lround(value.toDouble()));
    }
    return fallback;
}

qint64 noteTickValue(const QJsonObject& object, const char* tickKey, const char* beatKey, double ppq, qint64 fallback) {
    const auto tickValue = object.value(QLatin1String(tickKey));
    if (tickValue.isDouble()) {
        return std::max<qint64>(0, static_cast<qint64>(std::llround(tickValue.toDouble())));
    }
    const auto beatValue = object.value(QLatin1String(beatKey));
    if (beatValue.isDouble()) {
        return std::max<qint64>(0, static_cast<qint64>(std::llround(beatValue.toDouble() * ppq)));
    }
    return fallback;
}

unsigned int shortMessage(unsigned int status, unsigned int data1, unsigned int data2) {
    return (status & 0xffu) | ((data1 & 0x7fu) << 8u) | ((data2 & 0x7fu) << 16u);
}

constexpr unsigned int kDrumMidiChannel = 9;
constexpr std::array<unsigned int, 15> kMelodicMidiChannels{0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 11, 12, 13, 14, 15};

enum class DrumRole {
    None,
    Kit,
    Kick,
    Snare,
    Clap,
    ClosedHat,
    OpenHat,
    Ride,
    Crash,
    Tom,
    Perc,
};

struct PreviewMidiNote {
    qint64 startTick = 0;
    qint64 endTick = 0;
    int pitch = 60;
    int velocity = 96;
    int sourceChannel = 0;
};

struct PreviewPitchUsage {
    int pitch = 0;
    int count = 0;
    qint64 totalDurationTicks = 0;
};

struct PreviewChannelUsage {
    int sourceChannel = 0;
    int noteCount = 0;
    int shortNotes = 0;
    qint64 totalDurationTicks = 0;
    qint64 totalPitch = 0;
    std::map<int, PreviewPitchUsage> pitches;
};

struct MidiPreviewProfile {
    unsigned int outputChannel = 0;
    int program = 0;
    bool drums = false;
    std::map<int, int> drumPitchMap;
};

bool containsAny(const QString& text, std::initializer_list<const char*> tokens) {
    for (const auto* token : tokens) {
        if (text.contains(QLatin1String(token), Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}

QHash<int, QString> midiChannelLabels(const std::string& channelsJson) {
    QHash<int, QString> labels;
    const auto document = QJsonDocument::fromJson(QByteArray::fromStdString(channelsJson));
    const auto channels = document.array();
    for (const auto& value : channels) {
        const auto channel = value.toObject();
        const int id = jsonInt(channel, "id", -1);
        if (id < 0) {
            continue;
        }
        const auto name = channel.value(QLatin1String("name")).toString().trimmed();
        labels.insert(id, name.isEmpty() ? QStringLiteral("Channel %1").arg(id + 1) : name);
    }
    return labels;
}

QString channelLabel(const QHash<int, QString>& labels, int sourceChannel) {
    const auto found = labels.find(sourceChannel);
    if (found != labels.end()) {
        return *found;
    }
    return QStringLiteral("Channel %1").arg(sourceChannel + 1);
}

DrumRole drumRoleFromLabel(const QString& label) {
    if (containsAny(label, {"kick", "bd ", "bass drum"})) {
        return DrumRole::Kick;
    }
    if (containsAny(label, {"snare", " sd", "rimshot"})) {
        return DrumRole::Snare;
    }
    if (containsAny(label, {"clap"})) {
        return DrumRole::Clap;
    }
    if (containsAny(label, {"closed hat", "closedhat", "chh", "hat closed"})) {
        return DrumRole::ClosedHat;
    }
    if (containsAny(label, {"open hat", "openhat", "ohh", "hat open"})) {
        return DrumRole::OpenHat;
    }
    if (containsAny(label, {"hi hat", "hihat", "hat"})) {
        return DrumRole::ClosedHat;
    }
    if (containsAny(label, {"ride"})) {
        return DrumRole::Ride;
    }
    if (containsAny(label, {"crash", "cymbal", "china"})) {
        return DrumRole::Crash;
    }
    if (containsAny(label, {"tom"})) {
        return DrumRole::Tom;
    }
    if (containsAny(label, {"perc", "percussion", "shaker", "tambourine"})) {
        return DrumRole::Perc;
    }
    if (containsAny(label, {"drum", "kit", "kontakt", "battery", "fpc", "ezdrummer", "superior drummer", "addictive drums", "maschine", "bfd"})) {
        return DrumRole::Kit;
    }
    return DrumRole::None;
}

int gmDrumPitch(DrumRole role) {
    switch (role) {
        case DrumRole::Kick: return 36;
        case DrumRole::Snare: return 38;
        case DrumRole::Clap: return 39;
        case DrumRole::ClosedHat: return 42;
        case DrumRole::OpenHat: return 46;
        case DrumRole::Ride: return 51;
        case DrumRole::Crash: return 49;
        case DrumRole::Tom: return 45;
        case DrumRole::Perc: return 54;
        case DrumRole::None:
        case DrumRole::Kit:
            break;
    }
    return 38;
}

bool drumLikeUsage(const PreviewChannelUsage& usage, double ppq) {
    if (usage.noteCount < 8 || usage.pitches.size() < 3) {
        return false;
    }
    const double averageDuration = static_cast<double>(usage.totalDurationTicks) / static_cast<double>(std::max(1, usage.noteCount));
    const double shortRatio = static_cast<double>(usage.shortNotes) / static_cast<double>(std::max(1, usage.noteCount));
    return shortRatio >= 0.70 && averageDuration <= ppq * 0.75;
}

int fallbackDrumPitch(int sourcePitch, int kickPitch, int snarePitch, int hatPitch, const PreviewPitchUsage& usage, int maxCount) {
    if (sourcePitch == kickPitch) {
        return 36;
    }
    if (sourcePitch == snarePitch) {
        return 38;
    }
    if (sourcePitch == hatPitch) {
        return 42;
    }
    if (sourcePitch <= kickPitch + 3) {
        return 35;
    }
    if (sourcePitch <= snarePitch + 3) {
        return 40;
    }
    if (sourcePitch >= 70) {
        return usage.count >= std::max(2, maxCount / 8) ? 51 : 49;
    }
    if (sourcePitch > hatPitch + 6) {
        return 49;
    }
    if (sourcePitch >= hatPitch) {
        return 46;
    }
    return 45;
}

std::map<int, int> namedDrumPitchMap(const PreviewChannelUsage& usage, DrumRole role) {
    std::map<int, int> result;
    const int targetPitch = gmDrumPitch(role);
    for (const auto& pitchEntry : usage.pitches) {
        result[pitchEntry.first] = targetPitch;
    }
    return result;
}

std::map<int, int> kitDrumPitchMap(const PreviewChannelUsage& usage) {
    std::map<int, int> result;
    if (usage.pitches.empty()) {
        return result;
    }

    std::vector<PreviewPitchUsage> ranked;
    ranked.reserve(usage.pitches.size());
    for (const auto& pitchEntry : usage.pitches) {
        ranked.push_back(pitchEntry.second);
    }
    std::sort(ranked.begin(), ranked.end(), [](const PreviewPitchUsage& left, const PreviewPitchUsage& right) {
        if (left.count != right.count) {
            return left.count > right.count;
        }
        return left.pitch < right.pitch;
    });

    const int maxCount = ranked.front().count;
    const int minUsefulCount = std::max(2, maxCount / 8);
    int kickPitch = -1;
    for (const auto& pitch : ranked) {
        if (pitch.count < minUsefulCount) {
            continue;
        }
        if (kickPitch < 0 || pitch.pitch < kickPitch) {
            kickPitch = pitch.pitch;
        }
    }
    if (kickPitch < 0) {
        kickPitch = ranked.front().pitch;
    }

    int snarePitch = -1;
    for (const auto& pitch : ranked) {
        if (pitch.pitch == kickPitch || pitch.count < minUsefulCount) {
            continue;
        }
        if (pitch.pitch <= kickPitch + 18 && (snarePitch < 0 || pitch.count > usage.pitches.at(snarePitch).count)) {
            snarePitch = pitch.pitch;
        }
    }
    if (snarePitch < 0) {
        for (const auto& pitch : ranked) {
            if (pitch.pitch != kickPitch) {
                snarePitch = pitch.pitch;
                break;
            }
        }
    }

    int hatPitch = -1;
    for (const auto& pitch : ranked) {
        if (pitch.pitch != kickPitch && pitch.pitch != snarePitch) {
            hatPitch = pitch.pitch;
            break;
        }
    }

    // one VST kit channel, many pitches: rank-map to a stable GM kit
    for (const auto& [sourcePitch, pitchUsage] : usage.pitches) {
        result[sourcePitch] = fallbackDrumPitch(sourcePitch, kickPitch, snarePitch, hatPitch, pitchUsage, maxCount);
    }
    return result;
}

int gmProgramForLabel(const QString& label, const PreviewChannelUsage& usage) {
    if (containsAny(label, {"ezbass", "808", "sub bass", "bass"})) {
        return 33;
    }
    if (containsAny(label, {"piano", "keys", "keyboard"})) {
        return 0;
    }
    if (containsAny(label, {"metal", "hellrazer", "distortion guitar", "soldano"})) {
        return 30;
    }
    if (containsAny(label, {"guitar", "ample"})) {
        return containsAny(label, {"acoustic"}) ? 24 : 27;
    }
    if (containsAny(label, {"violin"})) {
        return 40;
    }
    if (containsAny(label, {"cello"})) {
        return 42;
    }
    if (containsAny(label, {"string", "orchestra"})) {
        return 48;
    }
    if (containsAny(label, {"choir", "vocal", "voice"})) {
        return 52;
    }
    if (containsAny(label, {"brass", "trumpet", "horn"})) {
        return 61;
    }
    if (containsAny(label, {"flute", "woodwind"})) {
        return 73;
    }
    if (containsAny(label, {"bell", "mallet"})) {
        return 14;
    }
    if (containsAny(label, {"pad"})) {
        return 88;
    }
    if (containsAny(label, {"lead", "synth", "serum", "spire", "sylenth", "nexus"})) {
        return 81;
    }

    const double averagePitch = static_cast<double>(usage.totalPitch) / static_cast<double>(std::max(1, usage.noteCount));
    return averagePitch > 0.0 && averagePitch < 48.0 ? 33 : 0;
}

std::map<int, MidiPreviewProfile> buildMidiPreviewProfiles(const session_atlas::catalog::MidiPatternRow& row,
                                                           const std::map<int, PreviewChannelUsage>& usages,
                                                           double ppq) {
    std::map<int, MidiPreviewProfile> profiles;
    const auto labels = midiChannelLabels(row.pattern.channels_json);
    std::size_t melodicIndex = 0;
    for (const auto& [sourceChannel, usage] : usages) {
        const auto label = channelLabel(labels, sourceChannel);
        const auto drumRole = drumRoleFromLabel(label);
        const bool explicitDrum = drumRole != DrumRole::None && drumRole != DrumRole::Kit;
        const bool drums = explicitDrum || (drumRole == DrumRole::Kit && drumLikeUsage(usage, ppq));

        MidiPreviewProfile profile;
        if (drums) {
            profile.drums = true;
            profile.outputChannel = kDrumMidiChannel;
            profile.drumPitchMap = explicitDrum ? namedDrumPitchMap(usage, drumRole) : kitDrumPitchMap(usage);
        } else {
            profile.outputChannel = kMelodicMidiChannels[melodicIndex % kMelodicMidiChannels.size()];
            profile.program = gmProgramForLabel(label, usage);
            ++melodicIndex;
        }
        profiles.emplace(sourceChannel, std::move(profile));
    }
    return profiles;
}

int playbackPitch(const MidiPreviewProfile& profile, int sourcePitch) {
    if (!profile.drums) {
        return sourcePitch;
    }
    if (const auto found = profile.drumPitchMap.find(sourcePitch); found != profile.drumPitchMap.end()) {
        return found->second;
    }
    return std::clamp(sourcePitch, 35, 81);
}

qint64 propVariantDuration100ns(const PROPVARIANT& value) {
    if (value.vt == VT_UI8) {
        return static_cast<qint64>(value.uhVal.QuadPart);
    }
    if (value.vt == VT_I8) {
        return static_cast<qint64>(value.hVal.QuadPart);
    }
    return 0;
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

std::optional<qint64> ffprobeDurationMs(const QString& path) {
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
    const auto seconds = QString::fromUtf8(process.readAllStandardOutput()).trimmed().toDouble(&ok);
    if (!ok || seconds <= 0.0) {
        return std::nullopt;
    }
    return std::max<qint64>(1, static_cast<qint64>(std::llround(seconds * 1000.0)));
}

struct DecodedPcm {
    std::vector<std::uint8_t> pcm;
    qint64 duration_ms = 0;
    qint64 start_ms = 0;
    qint64 play_ms = 0;
    UINT32 channels = 2;
    UINT32 sample_rate = 44100;
    UINT32 bits_per_sample = 16;
    UINT32 block_align = 4;
    UINT32 average_bytes_per_second = 176400;
};

std::optional<DecodedPcm> decodePreviewPcmWithFfmpeg(const QString& path, double startRatio, QString* errorMessage = nullptr) {
    const auto ffmpeg = ffmpegExecutable();
    if (ffmpeg.isEmpty()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("ffmpeg.exe was not found. Put ffmpeg.exe next to the app or on PATH for OGG/Opus preview support.");
        }
        return std::nullopt;
    }

    DecodedPcm decoded;
    decoded.channels = 2;
    decoded.sample_rate = 44100;
    decoded.bits_per_sample = 16;
    decoded.block_align = decoded.channels * (decoded.bits_per_sample / 8);
    decoded.average_bytes_per_second = decoded.sample_rate * decoded.block_align;
    const bool needsDurationProbe = startRatio > 0.001;
    // start clicks dont need a whole ffprobe process first
    decoded.duration_ms = needsDurationProbe ? ffprobeDurationMs(path).value_or(30000) : 30000;
    decoded.start_ms = static_cast<qint64>(std::llround(std::clamp(startRatio, 0.0, 0.98) * static_cast<double>(decoded.duration_ms)));
    const auto remainingMs = std::max<qint64>(50, decoded.duration_ms - decoded.start_ms);
    decoded.play_ms = boundedSamplePreviewMs(remainingMs, decoded.average_bytes_per_second);
    const auto embeddedOgg = embeddedOggWavPayload(path);

    QProcess process;
    process.setProgram(ffmpeg);
    QStringList arguments = {
        QStringLiteral("-nostdin"),
        QStringLiteral("-hide_banner"),
        QStringLiteral("-v"),
        QStringLiteral("error"),
    };
    if (embeddedOgg) {
        arguments.push_back(QStringLiteral("-f"));
        arguments.push_back(QStringLiteral("ogg"));
        arguments.push_back(QStringLiteral("-i"));
        arguments.push_back(QStringLiteral("pipe:0"));
    } else {
        arguments.push_back(QStringLiteral("-i"));
        arguments.push_back(path);
    }
    arguments.append({
        QStringLiteral("-ss"),
        QString::number(decoded.start_ms / 1000.0, 'f', 3),
        QStringLiteral("-t"),
        QString::number(decoded.play_ms / 1000.0, 'f', 3),
        QStringLiteral("-vn"),
        QStringLiteral("-f"),
        QStringLiteral("s16le"),
        QStringLiteral("-acodec"),
        QStringLiteral("pcm_s16le"),
        QStringLiteral("-ac"),
        QString::number(decoded.channels),
        QStringLiteral("-ar"),
        QString::number(decoded.sample_rate),
        QStringLiteral("pipe:1"),
    });
    process.setArguments(arguments);
    process.start();
    if (embeddedOgg) {
        process.write(*embeddedOgg);
        process.closeWriteChannel();
    }
    if (!process.waitForFinished(15000)) {
        process.kill();
        process.waitForFinished(1000);
        if (errorMessage) {
            *errorMessage = QStringLiteral("Timed out while decoding audio with ffmpeg.");
        }
        return std::nullopt;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        if (errorMessage) {
            const auto stderrText = QString::fromUtf8(process.readAllStandardError()).trimmed();
            *errorMessage = stderrText.isEmpty() ? QStringLiteral("ffmpeg could not decode this audio file.") : stderrText;
        }
        return std::nullopt;
    }

    const auto output = process.readAllStandardOutput();
    if (output.isEmpty()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("ffmpeg decoded an empty audio preview.");
        }
        return std::nullopt;
    }
    decoded.pcm.resize(static_cast<std::size_t>(output.size()));
    std::memcpy(decoded.pcm.data(), output.constData(), static_cast<std::size_t>(output.size()));
    const auto alignedSize = decoded.pcm.size() - (decoded.pcm.size() % decoded.block_align);
    decoded.pcm.resize(alignedSize);
    if (decoded.pcm.empty()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Decoded audio preview is too short.");
        }
        return std::nullopt;
    }
    decoded.play_ms = std::max<qint64>(1, static_cast<qint64>((static_cast<unsigned long long>(decoded.pcm.size()) * 1000ull) / decoded.average_bytes_per_second));
    if (!needsDurationProbe) {
        decoded.duration_ms = decoded.play_ms;
    }
    return decoded;
}

SampleWaveform decodeWaveformWithFfmpeg(const QString& path, int peakCount) {
    const auto ffmpeg = ffmpegExecutable();
    if (ffmpeg.isEmpty()) {
        return {};
    }

    constexpr int sampleRate = 44100;
    const auto embeddedOgg = embeddedOggWavPayload(path);
    QProcess process;
    process.setProgram(ffmpeg);
    QStringList arguments = {
        QStringLiteral("-nostdin"),
        QStringLiteral("-hide_banner"),
        QStringLiteral("-v"),
        QStringLiteral("error"),
    };
    if (embeddedOgg) {
        arguments.push_back(QStringLiteral("-f"));
        arguments.push_back(QStringLiteral("ogg"));
        arguments.push_back(QStringLiteral("-i"));
        arguments.push_back(QStringLiteral("pipe:0"));
    } else {
        arguments.push_back(QStringLiteral("-i"));
        arguments.push_back(path);
    }
    arguments.append({
        QStringLiteral("-t"),
        QString::number(kWaveformDecodeSeconds),
        QStringLiteral("-vn"),
        QStringLiteral("-f"),
        QStringLiteral("s16le"),
        QStringLiteral("-acodec"),
        QStringLiteral("pcm_s16le"),
        QStringLiteral("-ac"),
        QStringLiteral("1"),
        QStringLiteral("-ar"),
        QString::number(sampleRate),
        QStringLiteral("pipe:1"),
    });
    process.setArguments(arguments);
    process.start();
    if (embeddedOgg) {
        process.write(*embeddedOgg);
        process.closeWriteChannel();
    }
    if (!process.waitForFinished(20000) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        process.kill();
        process.waitForFinished(1000);
        return {};
    }

    const auto output = process.readAllStandardOutput();
    const auto frameCount = output.size() / static_cast<qsizetype>(sizeof(std::int16_t));
    if (frameCount <= 0) {
        return {};
    }

    const auto adjustedPeakCount = scaledPeakCount(static_cast<unsigned long long>(frameCount));
    WaveformAccumulator accumulator(adjustedPeakCount);
    const auto* samples = reinterpret_cast<const std::int16_t*>(output.constData());
    const auto stride = std::max<qsizetype>(1, std::min<qsizetype>(kWaveformScanStrideFrames, frameCount / std::max<int>(1, adjustedPeakCount * 24)));
    for (qsizetype frame = 0; frame < frameCount; frame += stride) {
        const float sample = std::clamp(static_cast<float>(samples[frame]) / 32768.0f, -1.0f, 1.0f);
        std::optional<float> nextSample;
        if (frame + 1 < frameCount) {
            nextSample = std::clamp(static_cast<float>(samples[frame + 1]) / 32768.0f, -1.0f, 1.0f);
        }
        accumulator.add(static_cast<unsigned long long>(frame), static_cast<unsigned long long>(frameCount), sample, std::abs(sample), nextSample);
    }
    auto waveform = accumulator.finish();
    waveform.duration_ms = static_cast<float>(frameCount * 1000.0 / static_cast<double>(sampleRate));
    return waveform;
}

SampleWaveform decodeWaveform(const QString& path, int peakCount) {
    // fallback chain: ffmpeg (ogg/opus) -> native WAV parser -> Media Foundation -> ffmpeg again
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("ogg") || suffix == QStringLiteral("opus")) {
        auto ffmpegWaveform = decodeWaveformWithFfmpeg(path, peakCount);
        if (!ffmpegWaveform.isEmpty()) {
            return ffmpegWaveform;
        }
    }

    if (QFileInfo(path).suffix().compare(QStringLiteral("wav"), Qt::CaseInsensitive) == 0) {
        auto wavWaveform = decodeWaveformFromWav(path, peakCount);
        if (!wavWaveform.isEmpty()) {
            return wavWaveform;
        }
    }

    const auto coResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitializeCom = SUCCEEDED(coResult);
    if (FAILED(coResult) && coResult != RPC_E_CHANGED_MODE) {
        return {};
    }

    const auto startupResult = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(startupResult)) {
        if (uninitializeCom) {
            CoUninitialize();
        }
        return {};
    }

    IMFSourceReader* reader = nullptr;
    IMFMediaType* requestedType = nullptr;
    IMFMediaType* currentType = nullptr;
    auto result = MFCreateSourceReaderFromURL(QFileInfo(path).absoluteFilePath().toStdWString().c_str(), nullptr, &reader);
    if (FAILED(result)) {
        MFShutdown();
        if (uninitializeCom) {
            CoUninitialize();
        }
        return decodeWaveformWithFfmpeg(path, peakCount);
    }

    reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    result = reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    if (SUCCEEDED(result)) {
        result = MFCreateMediaType(&requestedType);
    }
    if (SUCCEEDED(result)) {
        result = requestedType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    }
    if (SUCCEEDED(result)) {
        result = requestedType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    }
    if (SUCCEEDED(result)) {
        result = requestedType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    }
    if (SUCCEEDED(result)) {
        result = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, requestedType);
    }
    releaseCom(requestedType);
    if (FAILED(result)) {
        releaseCom(reader);
        MFShutdown();
        if (uninitializeCom) {
            CoUninitialize();
        }
        return decodeWaveformWithFfmpeg(path, peakCount);
    }

    result = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &currentType);
    UINT32 channels = 0;
    UINT32 sampleRate = 0;
    UINT32 blockAlign = 0;
    if (SUCCEEDED(result)) {
        currentType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        currentType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sampleRate);
        currentType->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &blockAlign);
    }
    releaseCom(currentType);
    if (FAILED(result) || channels == 0 || sampleRate == 0) {
        releaseCom(reader);
        MFShutdown();
        if (uninitializeCom) {
            CoUninitialize();
        }
        return decodeWaveformWithFfmpeg(path, peakCount);
    }
    if (blockAlign == 0) {
        blockAlign = channels * sizeof(std::int16_t);
    }

    PROPVARIANT durationValue;
    PropVariantInit(&durationValue);
    qint64 duration100ns = 0;
    if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &durationValue))) {
        duration100ns = propVariantDuration100ns(durationValue);
    }
    PropVariantClear(&durationValue);

    const auto maxFramesFromDuration = duration100ns > 0 ? static_cast<unsigned long long>((static_cast<long double>(duration100ns) / 10000000.0L) * sampleRate) : 0ull;
    const auto maxFrames = std::max<unsigned long long>(1, std::min<unsigned long long>(
                                                               maxFramesFromDuration > 0 ? maxFramesFromDuration : static_cast<unsigned long long>(sampleRate) * kWaveformDecodeSeconds,
                                                               static_cast<unsigned long long>(sampleRate) * kWaveformDecodeSeconds));
    const auto adjustedPeakCount = scaledPeakCount(maxFrames);
    WaveformAccumulator accumulator(adjustedPeakCount);
    unsigned long long frameIndex = 0;
    unsigned long long logicalFrameIndex = 0;

    while (frameIndex < maxFrames) {
        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        IMFSample* sample = nullptr;
        result = reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &streamIndex, &flags, &timestamp, &sample);
        if (FAILED(result) || (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
            releaseCom(sample);
            break;
        }
        if (!sample) {
            continue;
        }

        IMFMediaBuffer* buffer = nullptr;
        result = sample->ConvertToContiguousBuffer(&buffer);
        if (SUCCEEDED(result) && buffer) {
            BYTE* data = nullptr;
            DWORD maxLength = 0;
            DWORD currentLength = 0;
            result = buffer->Lock(&data, &maxLength, &currentLength);
            if (SUCCEEDED(result) && data && currentLength >= blockAlign) {
                const auto frames = currentLength / blockAlign;
                for (DWORD frame = 0; frame < frames && frameIndex < maxFrames; frame += kWaveformScanStrideFrames, frameIndex += kWaveformScanStrideFrames) {
                    const auto* samples = reinterpret_cast<const std::int16_t*>(data + frame * blockAlign);
                    int amplitude = 0;
                    float mono = 0.0f;
                    for (UINT32 channel = 0; channel < channels; ++channel) {
                        const float sampleValue = std::clamp(static_cast<float>(samples[channel]) / 32768.0f, -1.0f, 1.0f);
                        amplitude = std::max(amplitude, static_cast<int>(std::abs(samples[channel])));
                        mono += sampleValue;
                    }
                    std::optional<float> nextMono;
                    if (frame + 1 < frames) {
                        const auto* adjacentSamples = reinterpret_cast<const std::int16_t*>(data + (frame + 1) * blockAlign);
                        float adjacentMono = 0.0f;
                        for (UINT32 channel = 0; channel < channels; ++channel) {
                            adjacentMono += std::clamp(static_cast<float>(adjacentSamples[channel]) / 32768.0f, -1.0f, 1.0f);
                        }
                        nextMono = adjacentMono / static_cast<float>(channels);
                    }
                    logicalFrameIndex = std::min<unsigned long long>(frameIndex, maxFrames - 1);
                    accumulator.add(logicalFrameIndex,
                                    maxFrames,
                                    mono / static_cast<float>(channels),
                                    static_cast<float>(amplitude) / 32768.0f,
                                    nextMono);
                }
            }
            if (SUCCEEDED(result)) {
                buffer->Unlock();
            }
        }
        releaseCom(buffer);
        releaseCom(sample);
    }

    releaseCom(reader);
    MFShutdown();
    if (uninitializeCom) {
        CoUninitialize();
    }

    auto waveform = accumulator.finish();
    if (duration100ns > 0) {
        waveform.duration_ms = static_cast<float>(duration100ns / 10000.0);
    } else if (sampleRate > 0) {
        waveform.duration_ms = static_cast<float>(maxFrames * 1000.0 / static_cast<double>(sampleRate));
    }
    return waveform;
}

}  // namespace

// -=-=- NativePreviewController: sample decode (Media Foundation + ffmpeg) + WinMM MIDI playback + waveform workers -=-=-

NativePreviewController::NativePreviewController(QObject* parent) : QObject(parent) {
    timer_.setInterval(16);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, &NativePreviewController::tick);
    warmUpSampleOutputs();
}

NativePreviewController::~NativePreviewController() {
    stop();
    sample_waveform_queue_.clear();
    pending_sample_waveforms_.clear();
    // drain waveform threads FIRST - they may still call back into us via invokeMethod
    const auto pendingWaveformThreads = waveform_threads_;
    waveform_threads_.clear();
    for (QThread* thread : pendingWaveformThreads) {
        thread->disconnect(this);
        thread->requestInterruption();
        thread->quit();
    }
    for (QThread* thread : pendingWaveformThreads) {
        if (!thread->wait(kShutdownThreadWaitMs)) {
            thread->terminate();
            thread->wait();
        }
        delete thread;
    }
    shutdownSampleOutput();
    shutdownMidiOutput();
    shutdownMediaFoundation();
}

const QString& NativePreviewController::activeId() const noexcept {
    return active_id_;
}

double NativePreviewController::progress() const noexcept {
    return progress_;
}

bool NativePreviewController::isPlaying(const QString& id) const noexcept {
    return !id.isEmpty() && active_id_ == id && mode_ != Mode::None;
}

const QVector<float>* NativePreviewController::sampleWaveform(const QString& id) const {
    const auto* waveform = sampleWaveformDetail(id);
    return waveform ? &waveform->peaks : nullptr;
}

const SampleWaveform* NativePreviewController::sampleWaveformDetail(const QString& id) const {
    const auto cached = sample_waveform_cache_.find(id);
    if (cached == sample_waveform_cache_.end()) {
        return nullptr;
    }
    sample_waveform_last_used_.insert(id, ++sample_waveform_access_counter_);
    return &(*cached);
}

bool NativePreviewController::isSampleWaveformPending(const QString& id) const {
    return pending_sample_waveforms_.contains(id);
}

bool NativePreviewController::isSampleWaveformFailed(const QString& id) const {
    return failed_sample_waveforms_.contains(id);
}

bool NativePreviewController::requestSampleWaveform(const QString& id, const QString& path, bool prioritize) {
    if (id.isEmpty()
        || path.isEmpty()
        || sample_waveform_cache_.contains(id)
        || failed_sample_waveforms_.contains(id)) {
        return false;
    }
    if (pending_sample_waveforms_.contains(id)) {
        if (prioritize) {
            const auto existing = std::find_if(sample_waveform_queue_.begin(),
                                               sample_waveform_queue_.end(),
                                               [&id](const auto& request) { return request.first == id; });
            if (existing != sample_waveform_queue_.end()) {
                const auto request = *existing;
                sample_waveform_queue_.erase(existing);
                sample_waveform_queue_.push_front(request);
                startNextSampleWaveformRequest();
            }
        }
        return false;
    }
    if (!prioritize && sample_waveform_queue_.size() >= kMaxWaveformQueueEntries) {
        return false;
    }
    // Clicked previews may evict old off-screen prefetches
    while (sample_waveform_queue_.size() >= kMaxWaveformQueueEntries && !sample_waveform_queue_.isEmpty()) {
        const auto dropped = sample_waveform_queue_.back();
        sample_waveform_queue_.pop_back();
        pending_sample_waveforms_.remove(dropped.first);
    }
    pending_sample_waveforms_.insert(id);
    if (prioritize) {
        sample_waveform_queue_.push_front(qMakePair(id, path));
    } else {
        sample_waveform_queue_.push_back(qMakePair(id, path));
    }
    startNextSampleWaveformRequest();
    return true;
}

// -=-=- public playback API: samples and MIDI patterns -=-=-

bool NativePreviewController::playSample(const QString& id, const QString& path, double startRatio) {
    if (isPlaying(id) && startRatio <= 0.001) {
        stop();
        return true;
    }

    stop();
    if (id.isEmpty() || path.isEmpty()) {
        emitPlaybackError(QStringLiteral("No sample path is available for preview."));
        return false;
    }
    if (!QFileInfo::exists(path)) {
        emitPlaybackError(QStringLiteral("Sample file was not found: %1").arg(path));
        return false;
    }
    if (!openDecodedSample(path, startRatio)) {
        return false;
    }

    active_id_ = id;
    mode_ = Mode::Sample;
    elapsed_.restart();
    progress_ = active_duration_ms_ > 0 ? static_cast<double>(active_start_ms_) / static_cast<double>(active_duration_ms_) : 0.0;
    last_progress_emit_ms_ = 0;
    timer_.start();
    emit playbackChanged(active_id_);
    emit progressChanged(active_id_, progress_);
    return true;
}

void NativePreviewController::prepareMidiPattern(const QString& id, const session_atlas::catalog::MidiPatternRow& row) {
    if (id.isEmpty() || midi_clip_cache_.contains(id) || row.pattern.notes_json.empty() || row.pattern.notes_json == "[]") {
        return;
    }
    auto built = buildMidiClip(row, false);
    if (built) {
        midi_clip_cache_.insert(id, *built);
    }
}

bool NativePreviewController::playMidiPattern(const QString& id, const session_atlas::catalog::MidiPatternRow& row, double startRatio) {
    if (isPlaying(id) && startRatio <= 0.001) {
        stop();
        return true;
    }

    stop();
    if (id.isEmpty()) {
        emitPlaybackError(QStringLiteral("No MIDI pattern is selected."));
        return false;
    }

    auto cached = midi_clip_cache_.find(id);
    if (cached == midi_clip_cache_.end()) {
        auto built = buildMidiClip(row);
        if (!built) {
            return false;
        }
        cached = midi_clip_cache_.insert(id, *built);
    }

    midi_events_ = cached->events;
    active_duration_ms_ = cached->duration_ms;
    active_start_ms_ = static_cast<qint64>(std::llround(std::clamp(startRatio, 0.0, 0.98) * static_cast<double>(active_duration_ms_)));
    active_play_ms_ = std::min<qint64>(30000, std::max<qint64>(50, active_duration_ms_ - active_start_ms_));
    midi_event_index_ = 0;
    while (midi_event_index_ < midi_events_.size() && midi_events_[midi_event_index_].atMs < active_start_ms_) {
        ++midi_event_index_;
    }

    if (!ensureMidiOutput()) {
        resetState();
        return false;
    }
    auto* handle = reinterpret_cast<HMIDIOUT>(midi_out_);
    for (const auto message : cached->setup_messages) {
        midiOutShortMsg(handle, static_cast<DWORD>(message));
    }

    std::vector<MidiEvent> scheduledEvents;
    scheduledEvents.reserve(static_cast<std::size_t>(midi_events_.size() - midi_event_index_));
    const auto playEndMs = active_start_ms_ + active_play_ms_;
    for (qsizetype i = midi_event_index_; i < midi_events_.size(); ++i) {
        if (midi_events_[i].atMs <= playEndMs) {
            scheduledEvents.push_back(midi_events_[i]);
        }
    }

    midi_stop_requested_.store(false, std::memory_order_release);
    active_id_ = id;
    mode_ = Mode::Midi;
    elapsed_.restart();
    progress_ = active_duration_ms_ > 0 ? static_cast<double>(active_start_ms_) / static_cast<double>(active_duration_ms_) : 0.0;
    last_progress_emit_ms_ = 0;
    timer_.start();

    const auto startMs = active_start_ms_;
    midi_thread_ = std::thread([this, handle, events = std::move(scheduledEvents), startMs, playEndMs]() {
        timeBeginPeriod(1);
        const auto origin = std::chrono::steady_clock::now() - std::chrono::milliseconds(startMs);
        for (const auto& event : events) {
            if (event.atMs < startMs || event.atMs > playEndMs) {
                continue;
            }
            const auto target = origin + std::chrono::milliseconds(event.atMs);
            while (!midi_stop_requested_.load(std::memory_order_acquire)) {
                const auto now = std::chrono::steady_clock::now();
                if (now + std::chrono::milliseconds(2) < target) {
                    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(target - now);
                    std::this_thread::sleep_for(std::min(std::chrono::milliseconds(2), remaining));
                    continue;
                }
                if (now < target) {
                    Sleep(0);
                    continue;
                }
                break;
            }
            if (midi_stop_requested_.load(std::memory_order_acquire)) {
                break;
            }
            midiOutShortMsg(handle, static_cast<DWORD>(event.message));
        }
        timeEndPeriod(1);
    });

    emit playbackChanged(active_id_);
    emit progressChanged(active_id_, progress_);
    return true;
}

// -=-=- playback state management (stop, reset, tick) -=-=-

void NativePreviewController::stop() {
    const bool hadPlayback = mode_ != Mode::None || !active_id_.isEmpty();
    timer_.stop();
    closeSample();
    closeMidi();
    resetState();
    if (hadPlayback) {
        emit playbackChanged(QString());
    }
}

void NativePreviewController::tick() {
    if (mode_ == Mode::None || active_duration_ms_ <= 0) {
        return;
    }

    const auto elapsedMs = mode_ == Mode::Sample ? samplePlaybackMs() : (elapsed_.isValid() ? elapsed_.elapsed() : 0);
    const auto currentMs = active_start_ms_ + elapsedMs;
    progress_ = std::clamp(static_cast<double>(currentMs) / static_cast<double>(active_duration_ms_), 0.0, 1.0);

    // 50ms throttle: without it, progressChanged floods the UI thread at 60fps for no reason
    if (last_progress_emit_ms_ < 0 || elapsedMs - last_progress_emit_ms_ >= 50 || elapsedMs >= active_play_ms_ || progress_ >= 0.999) {
        last_progress_emit_ms_ = elapsedMs;
        emit progressChanged(active_id_, progress_);
    }
    if (elapsedMs >= active_play_ms_ || progress_ >= 0.999) {
        stop();
    }
}

qint64 NativePreviewController::samplePlaybackMs() const {
    const qint64 clockMs = elapsed_.isValid() ? elapsed_.elapsed() : 0;
    if (!sample_out_ || sample_output_average_bytes_per_second_ == 0) {
        return clockMs;
    }
    MMTIME position{};
    position.wType = TIME_BYTES;
    if (waveOutGetPosition(reinterpret_cast<HWAVEOUT>(sample_out_), &position, sizeof(position)) != MMSYSERR_NOERROR || position.wType != TIME_BYTES) {
        return clockMs;
    }
    const auto deviceMs = static_cast<qint64>(static_cast<unsigned long long>(position.u.cb) * 1000ull / sample_output_average_bytes_per_second_);
    // A device that stops reporting must not hold the playhead forever
    constexpr qint64 kStalledDeviceGraceMs = 2000;
    return clockMs - deviceMs > kStalledDeviceGraceMs ? clockMs - kStalledDeviceGraceMs : deviceMs;
}

void NativePreviewController::resetState() {
    active_id_.clear();
    mode_ = Mode::None;
    progress_ = 0.0;
    active_start_ms_ = 0;
    active_duration_ms_ = 0;
    active_play_ms_ = 0;
    last_progress_emit_ms_ = -1;
    midi_events_.clear();
    midi_event_index_ = 0;
}

// -=-=- WinMM sample playback (open, close, decode via MF or ffmpeg) -=-=-

void NativePreviewController::closeSample() {
    if (sample_out_) {
        auto* output = reinterpret_cast<HWAVEOUT>(sample_out_);
        // waveOut still owns the PCM pointer until reset + unprepare
        waveOutReset(output);
        if (sample_header_prepared_ && sample_header_) {
            waveOutUnprepareHeader(output, sample_header_, sizeof(WAVEHDR));
            sample_header_prepared_ = false;
        }
    }
    delete sample_header_;
    sample_header_ = nullptr;
    sample_pcm_.clear();
}

// The first open after launch takes around a second while Windows brings up the audio stack, and it
// would land on the UI thread with the first preview. Do it here, for the formats samples mostly use.
void NativePreviewController::warmUpSampleOutputs() {
    QPointer<NativePreviewController> controller(this);
    auto* thread = QThread::create([controller]() {
        std::vector<IdleOutput> opened;
        for (const std::uint32_t sampleRate : {44100u, 48000u}) {
            for (const std::uint16_t channels : {std::uint16_t{2}, std::uint16_t{1}}) {
                WAVEFORMATEX format{};
                format.wFormatTag = WAVE_FORMAT_PCM;
                format.nChannels = channels;
                format.nSamplesPerSec = sampleRate;
                format.wBitsPerSample = 16;
                format.nBlockAlign = static_cast<WORD>(channels * sizeof(std::int16_t));
                format.nAvgBytesPerSec = sampleRate * format.nBlockAlign;
                HWAVEOUT output = nullptr;
                if (waveOutOpen(&output, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR) {
                    opened.push_back(IdleOutput{output, channels, sampleRate});
                }
            }
        }
        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller, opened = std::move(opened)]() {
            if (controller) {
                controller->idle_sample_outputs_.insert(controller->idle_sample_outputs_.end(), opened.begin(), opened.end());
            }
        }, Qt::QueuedConnection);
    });
    startWaveformThread(thread);
    thread->start();
}

void NativePreviewController::shutdownSampleOutput() {
    closeSample();
    for (const auto& idle : idle_sample_outputs_) {
        waveOutClose(reinterpret_cast<HWAVEOUT>(idle.handle));
    }
    idle_sample_outputs_.clear();
    if (!sample_out_) {
        return;
    }
    auto* output = reinterpret_cast<HWAVEOUT>(sample_out_);
    waveOutClose(output);
    sample_out_ = nullptr;
    sample_output_format_valid_ = false;
}

bool NativePreviewController::startSampleOutputBuffer(std::uint16_t formatTag,
                                                      std::uint16_t channels,
                                                      std::uint32_t sampleRate,
                                                      std::uint16_t bitsPerSample,
                                                      std::uint16_t blockAlign,
                                                      std::uint32_t averageBytesPerSecond) {
    if (sample_pcm_.empty() || channels == 0 || sampleRate == 0 || bitsPerSample == 0 || blockAlign == 0 || averageBytesPerSecond == 0) {
        emitPlaybackError(QStringLiteral("Decoded audio format is invalid."));
        return false;
    }
    const bool sameFormat = sample_out_
                            && sample_output_format_valid_
                            && sample_output_format_tag_ == formatTag
                            && sample_output_channels_ == channels
                            && sample_output_sample_rate_ == sampleRate
                            && sample_output_bits_per_sample_ == bitsPerSample
                            && sample_output_block_align_ == blockAlign
                            && sample_output_average_bytes_per_second_ == averageBytesPerSecond;
    if (!sameFormat && sample_out_) {
        auto* output = reinterpret_cast<HWAVEOUT>(sample_out_);
        waveOutReset(output);
        if (sample_header_prepared_ && sample_header_) {
            waveOutUnprepareHeader(output, sample_header_, sizeof(WAVEHDR));
            sample_header_prepared_ = false;
        }
        delete sample_header_;
        sample_header_ = nullptr;
        // Keep it open for the next sample in this format; a handful covers any library
        constexpr std::size_t kMaxIdleOutputs = 8;
        if (sample_output_format_tag_ == WAVE_FORMAT_PCM && sample_output_bits_per_sample_ == 16 && idle_sample_outputs_.size() < kMaxIdleOutputs) {
            idle_sample_outputs_.push_back(IdleOutput{sample_out_, sample_output_channels_, sample_output_sample_rate_});
        } else {
            waveOutClose(output);
        }
        sample_out_ = nullptr;
        sample_output_format_valid_ = false;
    }
    if (!sample_out_ && formatTag == WAVE_FORMAT_PCM && bitsPerSample == 16) {
        const auto idle = std::find_if(idle_sample_outputs_.begin(), idle_sample_outputs_.end(), [&](const IdleOutput& candidate) {
            return candidate.channels == channels && candidate.sample_rate == sampleRate;
        });
        if (idle != idle_sample_outputs_.end()) {
            sample_out_ = idle->handle;
            idle_sample_outputs_.erase(idle);
            sample_output_format_valid_ = true;
            sample_output_format_tag_ = formatTag;
            sample_output_channels_ = channels;
            sample_output_sample_rate_ = sampleRate;
            sample_output_bits_per_sample_ = bitsPerSample;
            sample_output_block_align_ = blockAlign;
            sample_output_average_bytes_per_second_ = averageBytesPerSecond;
        }
    }
    if (!sample_out_) {
        WAVEFORMATEX format;
        std::memset(&format, 0, sizeof(format));
        format.wFormatTag = static_cast<WORD>(formatTag);
        format.nChannels = static_cast<WORD>(channels);
        format.nSamplesPerSec = sampleRate;
        format.wBitsPerSample = static_cast<WORD>(bitsPerSample);
        format.nBlockAlign = static_cast<WORD>(blockAlign);
        format.nAvgBytesPerSec = averageBytesPerSecond;

        HWAVEOUT output = nullptr;
        const auto openCode = waveOutOpen(&output, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL);
        if (openCode != MMSYSERR_NOERROR) {
            sample_pcm_.clear();
            emitPlaybackError(QStringLiteral("Could not open audio output for sample preview: %1").arg(winmmErrorText(openCode)));
            return false;
        }
        sample_out_ = output;
        sample_output_format_valid_ = true;
        sample_output_format_tag_ = formatTag;
        sample_output_channels_ = channels;
        sample_output_sample_rate_ = sampleRate;
        sample_output_bits_per_sample_ = bitsPerSample;
        sample_output_block_align_ = blockAlign;
        sample_output_average_bytes_per_second_ = averageBytesPerSecond;
    }

    auto* output = reinterpret_cast<HWAVEOUT>(sample_out_);
    sample_header_ = new WAVEHDR{};
    sample_header_->lpData = reinterpret_cast<LPSTR>(sample_pcm_.data());
    sample_header_->dwBufferLength = static_cast<DWORD>(sample_pcm_.size());
    const auto prepareCode = waveOutPrepareHeader(output, sample_header_, sizeof(WAVEHDR));
    if (prepareCode != MMSYSERR_NOERROR) {
        closeSample();
        emitPlaybackError(QStringLiteral("Could not prepare sample preview buffer: %1").arg(winmmErrorText(prepareCode)));
        return false;
    }
    sample_header_prepared_ = true;

    const auto writeCode = waveOutWrite(output, sample_header_, sizeof(WAVEHDR));
    if (writeCode != MMSYSERR_NOERROR) {
        closeSample();
        emitPlaybackError(QStringLiteral("Could not start sample preview playback: %1").arg(winmmErrorText(writeCode)));
        return false;
    }
    return true;
}

// -=-=- WinMM MIDI playback (threaded event scheduler) -=-=-

void NativePreviewController::closeMidi() {
    if (!midi_out_) {
        stopMidiThread();
        return;
    }
    midi_stop_requested_.store(true, std::memory_order_release);
    stopMidiNotes();
    auto* handle = reinterpret_cast<HMIDIOUT>(midi_out_);
    midiOutReset(handle);
    stopMidiThread();
    stopMidiNotes();
    midiOutReset(handle);
}

void NativePreviewController::stopMidiThread() {
    midi_stop_requested_.store(true, std::memory_order_release);
    if (midi_thread_.joinable()) {
        midi_thread_.join();
    }
}

void NativePreviewController::stopMidiNotes() {
    if (!midi_out_) {
        return;
    }
    for (unsigned int channel = 0; channel < 16; ++channel) {
        sendMidiMessage(shortMessage(0xB0u | channel, 120, 0));
        sendMidiMessage(shortMessage(0xB0u | channel, 123, 0));
    }
}

bool NativePreviewController::ensureMidiOutput() {
    if (midi_out_) {
        return true;
    }

    HMIDIOUT handle = nullptr;
    const auto openCode = midiOutOpen(&handle, MIDI_MAPPER, 0, 0, CALLBACK_NULL);
    if (openCode != MMSYSERR_NOERROR) {
        emitPlaybackError(QStringLiteral("Could not open Windows MIDI output: %1").arg(winmmErrorText(openCode)));
        return false;
    }
    midi_out_ = handle;
    return true;
}

void NativePreviewController::shutdownMidiOutput() {
    stopMidiThread();
    if (!midi_out_) {
        return;
    }
    auto* handle = reinterpret_cast<HMIDIOUT>(midi_out_);
    stopMidiNotes();
    midiOutReset(handle);
    midiOutClose(handle);
    midi_out_ = nullptr;
}

void NativePreviewController::emitPlaybackError(const QString& message) {
    emit errorOccurred(message);
}

// -=-=- waveform worker thread pool (decode + peak extraction in background) -=-=-

void NativePreviewController::finishSampleWaveformRequest(const QString& id, SampleWaveform waveform) {
    pending_sample_waveforms_.remove(id);
    sample_waveform_workers_running_ = std::max(0, sample_waveform_workers_running_ - 1);
    if (!waveform.isEmpty()) {
        sample_waveform_last_used_.insert(id, ++sample_waveform_access_counter_);
        sample_waveform_cache_.insert(id, std::move(waveform));
        trimWaveformCache(sample_waveform_cache_, sample_waveform_last_used_, id);
    } else {
        failed_sample_waveforms_.insert(id);
    }
    emit sampleWaveformChanged(id);
    startNextSampleWaveformRequest();
}

void NativePreviewController::startWaveformThread(QThread* thread) {
    waveform_threads_.append(thread);
    connect(thread, &QThread::finished, this, [this, thread]() {
        waveform_threads_.removeOne(thread);
        thread->deleteLater();
    });
}

void NativePreviewController::startNextSampleWaveformRequest() {
    while (sample_waveform_workers_running_ < kMaxWaveformWorkers && !sample_waveform_queue_.isEmpty()) {
        const auto request = sample_waveform_queue_.front();
        sample_waveform_queue_.pop_front();
        ++sample_waveform_workers_running_;
        QPointer<NativePreviewController> controller(this);

        auto* thread = QThread::create([controller, id = request.first, path = request.second]() mutable {
            auto waveform = decodeWaveform(path, kWaveformPeakCount);
            if (!controller) {
                return;
            }
            QMetaObject::invokeMethod(controller.data(), [controller, id, waveform = std::move(waveform)]() mutable {
                if (!controller) {
                    return;
                }
                controller->finishSampleWaveformRequest(id, std::move(waveform));
            }, Qt::QueuedConnection);
        });
        startWaveformThread(thread);
        thread->start();
    }
}

bool NativePreviewController::initializeMediaFoundation() {
    if (media_foundation_started_) {
        return true;
    }

    const auto coResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(coResult)) {
        com_initialized_ = true;
    } else if (coResult != RPC_E_CHANGED_MODE) {
        emitPlaybackError(QStringLiteral("Could not initialize COM for audio preview: %1").arg(systemErrorText(coResult)));
        return false;
    }

    const auto mfResult = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(mfResult)) {
        if (com_initialized_) {
            CoUninitialize();
            com_initialized_ = false;
        }
        emitPlaybackError(QStringLiteral("Could not initialize Media Foundation audio preview: %1").arg(systemErrorText(mfResult)));
        return false;
    }

    media_foundation_started_ = true;
    return true;
}

void NativePreviewController::shutdownMediaFoundation() {
    if (media_foundation_started_) {
        MFShutdown();
        media_foundation_started_ = false;
    }
    if (com_initialized_) {
        CoUninitialize();
        com_initialized_ = false;
    }
}

bool NativePreviewController::openDecodedWavSample(const QString& path, double startRatio) {
    QFile file(QFileInfo(path).absoluteFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    WavInfo info;
    if (!parseWavInfo(file, info) || !isLinearWavFormat(info) || info.channels == 0 || info.channels > 32) {
        return false;
    }

    const auto totalFrames = static_cast<unsigned long long>(info.dataSize / info.blockAlign);
    if (totalFrames == 0) {
        return false;
    }
    active_duration_ms_ = std::max<qint64>(1, static_cast<qint64>((totalFrames * 1000ull) / std::max<quint32>(1, info.sampleRate)));
    active_start_ms_ = static_cast<qint64>(std::llround(std::clamp(startRatio, 0.0, 0.98) * static_cast<double>(active_duration_ms_)));
    const auto startFrame = std::min<unsigned long long>(totalFrames - 1, static_cast<unsigned long long>((static_cast<long double>(active_start_ms_) * info.sampleRate) / 1000.0L));
    const auto remainingFrames = totalFrames - startFrame;
    const auto outputBlockAlign = static_cast<std::size_t>(info.channels) * sizeof(std::int16_t);
    // PCM stays resident for waveOut playback - avoid loading huge files whole
    const auto maxPreviewFrames = std::max<unsigned long long>(1, kMaxSamplePreviewPcmBytes / outputBlockAlign);
    const auto framesToRead = std::max<unsigned long long>(1, std::min<unsigned long long>(remainingFrames, maxPreviewFrames));
    if (!file.seek(info.dataOffset + static_cast<qint64>(startFrame * info.blockAlign))) {
        return false;
    }

    sample_pcm_.clear();
    const bool rawPcm16 = info.format == kLinearPcmWavFormat && info.bitsPerSample == 16 && info.blockAlign == outputBlockAlign;
    if (rawPcm16) {
        // hot path: no per-sample conversion
        sample_pcm_.resize(static_cast<std::size_t>(framesToRead * outputBlockAlign));
        const auto bytesRead = file.read(reinterpret_cast<char*>(sample_pcm_.data()), static_cast<qint64>(sample_pcm_.size()));
        const auto alignedBytes = bytesRead > 0
                                      ? static_cast<std::size_t>(bytesRead) - (static_cast<std::size_t>(bytesRead) % outputBlockAlign)
                                      : 0u;
        sample_pcm_.resize(alignedBytes);
    } else {
        sample_pcm_.reserve(static_cast<std::size_t>(framesToRead * outputBlockAlign));
        QByteArray input;
        const quint64 framesPerChunk = 4096;
        input.resize(static_cast<qsizetype>(std::min<quint64>(framesPerChunk * info.blockAlign, std::numeric_limits<qsizetype>::max())));

        unsigned long long framesRead = 0;
        while (framesRead < framesToRead) {
            const auto wantedFrames = std::min<unsigned long long>(framesPerChunk, framesToRead - framesRead);
            const auto wantedBytes = static_cast<qint64>(wantedFrames * info.blockAlign);
            const auto bytesRead = file.read(input.data(), wantedBytes);
            if (bytesRead < static_cast<qint64>(info.blockAlign)) {
                break;
            }
            const auto actualFrames = static_cast<unsigned long long>(bytesRead / info.blockAlign);
            for (unsigned long long frameIndex = 0; frameIndex < actualFrames; ++frameIndex) {
                const auto* frame = input.constData() + static_cast<std::size_t>(frameIndex * info.blockAlign);
                for (quint16 channel = 0; channel < info.channels; ++channel) {
                    const auto sample = static_cast<std::uint16_t>(wavSampleInt16(frame, info, channel));
                    sample_pcm_.push_back(static_cast<std::uint8_t>(sample & 0xFFu));
                    sample_pcm_.push_back(static_cast<std::uint8_t>((sample >> 8) & 0xFFu));
                }
            }
            framesRead += actualFrames;
            if (static_cast<unsigned long long>(bytesRead) < wantedFrames * info.blockAlign) {
                break;
            }
        }
    }

    if (sample_pcm_.empty()) {
        return false;
    }
    active_play_ms_ = std::max<qint64>(1, static_cast<qint64>((static_cast<unsigned long long>(sample_pcm_.size()) * 1000ull)
                                                             / std::max<unsigned long long>(1, static_cast<unsigned long long>(info.sampleRate) * outputBlockAlign)));

    return startSampleOutputBuffer(WAVE_FORMAT_PCM,
                                   info.channels,
                                   info.sampleRate,
                                   16,
                                   static_cast<std::uint16_t>(outputBlockAlign),
                                   info.sampleRate * static_cast<std::uint32_t>(outputBlockAlign));
}

bool NativePreviewController::openFfmpegDecodedSample(const QString& path, double startRatio) {
    QString message;
    auto decoded = decodePreviewPcmWithFfmpeg(path, startRatio, &message);
    if (!decoded) {
        if (!message.isEmpty()) {
            emitPlaybackError(message);
        }
        return false;
    }

    active_duration_ms_ = decoded->duration_ms;
    active_start_ms_ = decoded->start_ms;
    active_play_ms_ = decoded->play_ms;
    sample_pcm_ = std::move(decoded->pcm);

    return startSampleOutputBuffer(WAVE_FORMAT_PCM,
                                   static_cast<std::uint16_t>(decoded->channels),
                                   decoded->sample_rate,
                                   static_cast<std::uint16_t>(decoded->bits_per_sample),
                                   static_cast<std::uint16_t>(decoded->block_align),
                                   decoded->average_bytes_per_second);
}

bool NativePreviewController::openDecodedSample(const QString& path, double startRatio) {
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("wav")) {
        if (openDecodedWavSample(path, startRatio)) {
            return true;
        }
        if (isEmbeddedOggWav(path)) {
            // MF plays these as a tiny fake clip, use the real ogg payload
            return openFfmpegDecodedSample(path, startRatio);
        }
    }
    if ((suffix == QStringLiteral("ogg") || suffix == QStringLiteral("opus")) && openFfmpegDecodedSample(path, startRatio)) {
        return true;
    }
    if (!initializeMediaFoundation()) {
        if (openDecodedWavSample(path, startRatio) || openFfmpegDecodedSample(path, startRatio)) {
            return true;
        }
        emitPlaybackError(QStringLiteral("Could not initialize Windows audio decoding."));
        return false;
    }

    IMFSourceReader* reader = nullptr;
    IMFMediaType* requestedType = nullptr;
    IMFMediaType* currentType = nullptr;
    const auto absolutePath = QFileInfo(path).absoluteFilePath().toStdWString();

    auto result = MFCreateSourceReaderFromURL(absolutePath.c_str(), nullptr, &reader);
    if (FAILED(result)) {
        const auto mediaFoundationMessage = systemErrorText(result);
        if (openFfmpegDecodedSample(path, startRatio)) {
            return true;
        }
        emitPlaybackError(QStringLiteral("Could not open sample preview decoder: %1").arg(mediaFoundationMessage));
        return false;
    }

    reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE);
    result = reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE);
    if (FAILED(result)) {
        releaseCom(reader);
        if (openFfmpegDecodedSample(path, startRatio)) {
            return true;
        }
        emitPlaybackError(QStringLiteral("This file does not contain a playable audio stream."));
        return false;
    }

    result = MFCreateMediaType(&requestedType);
    if (SUCCEEDED(result)) {
        result = requestedType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    }
    if (SUCCEEDED(result)) {
        result = requestedType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    }
    if (SUCCEEDED(result)) {
        result = requestedType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    }
    if (SUCCEEDED(result)) {
        result = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, requestedType);
    }
    if (FAILED(result)) {
        releaseCom(requestedType);
        releaseCom(reader);
        const auto mediaFoundationMessage = systemErrorText(result);
        if (openFfmpegDecodedSample(path, startRatio)) {
            return true;
        }
        emitPlaybackError(QStringLiteral("Could not configure audio decoder for sample preview: %1").arg(mediaFoundationMessage));
        return false;
    }
    releaseCom(requestedType);

    result = reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &currentType);
    if (FAILED(result)) {
        releaseCom(reader);
        const auto mediaFoundationMessage = systemErrorText(result);
        if (openFfmpegDecodedSample(path, startRatio)) {
            return true;
        }
        emitPlaybackError(QStringLiteral("Could not read decoded audio format: %1").arg(mediaFoundationMessage));
        return false;
    }

    UINT32 channels = 0;
    UINT32 sampleRate = 0;
    UINT32 bitsPerSample = 0;
    UINT32 blockAlign = 0;
    UINT32 averageBytesPerSecond = 0;
    currentType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
    currentType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sampleRate);
    currentType->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bitsPerSample);
    currentType->GetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, &blockAlign);
    currentType->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &averageBytesPerSecond);
    releaseCom(currentType);

    if (channels == 0 || sampleRate == 0 || bitsPerSample == 0) {
        releaseCom(reader);
        if (openFfmpegDecodedSample(path, startRatio)) {
            return true;
        }
        emitPlaybackError(QStringLiteral("Decoded audio format is invalid."));
        return false;
    }
    if (blockAlign == 0) {
        blockAlign = std::max<UINT32>(1, channels * bitsPerSample / 8);
    }
    if (averageBytesPerSecond == 0) {
        averageBytesPerSecond = std::max<UINT32>(1, sampleRate * blockAlign);
    }

    PROPVARIANT durationValue;
    PropVariantInit(&durationValue);
    qint64 duration100ns = 0;
    if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &durationValue))) {
        duration100ns = propVariantDuration100ns(durationValue);
    }
    PropVariantClear(&durationValue);

    active_duration_ms_ = duration100ns > 0 ? std::max<qint64>(1, duration100ns / 10000) : ffprobeDurationMs(path).value_or(30000);
    active_start_ms_ = static_cast<qint64>(std::llround(std::clamp(startRatio, 0.0, 0.98) * static_cast<double>(active_duration_ms_)));

    PROPVARIANT startValue;
    PropVariantInit(&startValue);
    startValue.vt = VT_I8;
    startValue.hVal.QuadPart = active_start_ms_ * 10000;
    const auto seekResult = reader->SetCurrentPosition(GUID_NULL, startValue);
    PropVariantClear(&startValue);
    if (FAILED(seekResult) && active_start_ms_ > 0) {
        releaseCom(reader);
        if (openFfmpegDecodedSample(path, startRatio)) {
            return true;
        }
        emitPlaybackError(QStringLiteral("Could not seek this audio file for preview: %1").arg(systemErrorText(seekResult)));
        return false;
    }

    const auto remainingMs = std::max<qint64>(50, active_duration_ms_ - active_start_ms_);
    active_play_ms_ = boundedSamplePreviewMs(remainingMs, averageBytesPerSecond);
    const auto maxBytes = std::min<std::size_t>(
        kMaxSamplePreviewPcmBytes,
        static_cast<std::size_t>((static_cast<unsigned long long>(averageBytesPerSecond) * static_cast<unsigned long long>(active_play_ms_)) / 1000ull));
    sample_pcm_.clear();
    sample_pcm_.reserve(maxBytes);

    while (sample_pcm_.size() < maxBytes) {
        DWORD streamIndex = 0;
        DWORD flags = 0;
        LONGLONG timestamp = 0;
        IMFSample* sample = nullptr;
        result = reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &streamIndex, &flags, &timestamp, &sample);
        if (FAILED(result)) {
            releaseCom(reader);
            emitPlaybackError(QStringLiteral("Could not decode sample preview audio: %1").arg(systemErrorText(result)));
            return false;
        }
        if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
            break;
        }
        if (!sample) {
            continue;
        }

        IMFMediaBuffer* buffer = nullptr;
        result = sample->ConvertToContiguousBuffer(&buffer);
        if (SUCCEEDED(result) && buffer) {
            BYTE* data = nullptr;
            DWORD maxLength = 0;
            DWORD currentLength = 0;
            result = buffer->Lock(&data, &maxLength, &currentLength);
            if (SUCCEEDED(result) && data && currentLength > 0) {
                const auto oldSize = sample_pcm_.size();
                const auto copyLength = std::min<std::size_t>(currentLength, maxBytes - oldSize);
                sample_pcm_.resize(oldSize + copyLength);
                std::memcpy(sample_pcm_.data() + oldSize, data, copyLength);
            }
            buffer->Unlock();
        }
        releaseCom(buffer);
        releaseCom(sample);
    }
    releaseCom(reader);

    if (sample_pcm_.empty()) {
        emitPlaybackError(QStringLiteral("Decoded sample preview is empty."));
        return false;
    }

    const auto alignedSize = sample_pcm_.size() - (sample_pcm_.size() % blockAlign);
    sample_pcm_.resize(alignedSize);
    if (sample_pcm_.empty()) {
        emitPlaybackError(QStringLiteral("Decoded sample preview is too short."));
        return false;
    }
    active_play_ms_ = std::max<qint64>(1, static_cast<qint64>((static_cast<unsigned long long>(sample_pcm_.size()) * 1000ull) / std::max<UINT32>(1, averageBytesPerSecond)));

    return startSampleOutputBuffer(WAVE_FORMAT_PCM,
                                   static_cast<std::uint16_t>(channels),
                                   sampleRate,
                                   static_cast<std::uint16_t>(bitsPerSample),
                                   static_cast<std::uint16_t>(blockAlign),
                                   averageBytesPerSecond);
}

bool NativePreviewController::sendMidiMessage(unsigned int message) {
    if (!midi_out_) {
        return false;
    }
    return midiOutShortMsg(reinterpret_cast<HMIDIOUT>(midi_out_), static_cast<DWORD>(message)) == MMSYSERR_NOERROR;
}

std::optional<NativePreviewController::MidiClip> NativePreviewController::buildMidiClip(const session_atlas::catalog::MidiPatternRow& row, bool emitErrors) {
    const auto document = QJsonDocument::fromJson(QByteArray::fromStdString(row.pattern.notes_json));
    const auto noteValues = document.array();
    if (noteValues.isEmpty()) {
        if (emitErrors) {
            emitPlaybackError(QStringLiteral("MIDI note data is not available for this pattern preview."));
        }
        return std::nullopt;
    }

    const double tempo = std::clamp(row.pattern.tempo_bpm.value_or(120.0), 20.0, 300.0);
    const double ppq = std::max<int>(24, row.pattern.ppq == 0 ? 96 : row.pattern.ppq);
    const double msPerTick = 60000.0 / tempo / ppq;
    qint64 maxTick = row.pattern.duration_ticks > 0 ? row.pattern.duration_ticks : 0;
    MidiClip clip;
    std::vector<PreviewMidiNote> notes;
    notes.reserve(static_cast<std::size_t>(noteValues.size()));
    std::map<int, PreviewChannelUsage> channelUsages;

    struct PendingPlaybackNote {
        qint64 startTick = 0;
        qint64 endTick = 0;
        int pitch = 60;
        int velocity = 96;
        unsigned int outputChannel = 0;
    };

    for (const auto& value : noteValues) {
        const auto note = value.toObject();
        if (note.isEmpty()) {
            continue;
        }
        const qint64 startTick = noteTickValue(note, "start_tick", "start", ppq, 0);
        const qint64 durationTick = std::max<qint64>(1, noteTickValue(note, "duration_ticks", "duration", ppq, static_cast<qint64>(ppq / 4.0)));
        const qint64 endTick = startTick + durationTick;
        const int pitch = std::clamp(jsonInt(note, "pitch", 60), 0, 127);
        const int velocity = std::clamp(jsonInt(note, "velocity", 96), 1, 127);
        const int sourceChannel = std::clamp(jsonInt(note, "channel", 0), 0, 1024);
        notes.push_back(PreviewMidiNote{startTick, endTick, pitch, velocity, sourceChannel});

        auto& usage = channelUsages[sourceChannel];
        usage.sourceChannel = sourceChannel;
        ++usage.noteCount;
        usage.totalDurationTicks += durationTick;
        usage.totalPitch += pitch;
        if (durationTick <= static_cast<qint64>(std::llround(ppq * 0.75))) {
            ++usage.shortNotes;
        }
        auto& pitchUsage = usage.pitches[pitch];
        pitchUsage.pitch = pitch;
        ++pitchUsage.count;
        pitchUsage.totalDurationTicks += durationTick;
        maxTick = std::max(maxTick, endTick);
    }

    const auto profiles = buildMidiPreviewProfiles(row, channelUsages, ppq);
    for (const auto& profileEntry : profiles) {
        const auto& profile = profileEntry.second;
        if (!profile.drums) {
            clip.setup_messages.push_back(shortMessage(0xC0u | profile.outputChannel, static_cast<unsigned int>(profile.program), 0));
        }
    }

    std::map<std::tuple<unsigned int, qint64, int>, PendingPlaybackNote> playableNotes;
    for (const auto& note : notes) {
        const auto profile = profiles.find(note.sourceChannel);
        if (profile == profiles.end()) {
            continue;
        }
        const unsigned int outputChannel = profile->second.outputChannel;
        const int pitch = std::clamp(playbackPitch(profile->second, note.pitch), 0, 127);
        const auto key = std::make_tuple(outputChannel, note.startTick, pitch);
        auto existing = playableNotes.find(key);
        if (existing == playableNotes.end()) {
            playableNotes.emplace(key, PendingPlaybackNote{note.startTick, note.endTick, pitch, note.velocity, outputChannel});
        } else {
            auto& pending = existing->second;
            pending.endTick = std::max(pending.endTick, note.endTick);
            if (note.velocity > pending.velocity) {
                pending.velocity = note.velocity;
            }
        }
    }

    clip.events.reserve(playableNotes.size() * 2);
    for (const auto& entry : playableNotes) {
        const auto& note = entry.second;
        const auto startMs = static_cast<qint64>(std::llround(static_cast<double>(note.startTick) * msPerTick));
        const auto endMs = static_cast<qint64>(std::llround(static_cast<double>(note.endTick) * msPerTick));
        clip.events.push_back(MidiEvent{startMs, shortMessage(0x90u | note.outputChannel, static_cast<unsigned int>(note.pitch), static_cast<unsigned int>(note.velocity)), true});
        clip.events.push_back(MidiEvent{std::max<qint64>(startMs + 1, endMs), shortMessage(0x80u | note.outputChannel, static_cast<unsigned int>(note.pitch), 0), false});
    }

    if (clip.events.isEmpty()) {
        if (emitErrors) {
            emitPlaybackError(QStringLiteral("This MIDI pattern has no playable notes."));
        }
        return std::nullopt;
    }

    // Note-off first on ties: no stacked retrigger at the same timestamp
    std::sort(clip.events.begin(), clip.events.end(), [](const MidiEvent& left, const MidiEvent& right) {
        if (left.atMs != right.atMs) {
            return left.atMs < right.atMs;
        }
        return !left.noteOn && right.noteOn;
    });

    clip.duration_ms = std::max<qint64>(100, static_cast<qint64>(std::llround(static_cast<double>(maxTick) * msPerTick)));
    if (row.pattern.duration_beats > 0.0) {
        clip.duration_ms = std::max<qint64>(clip.duration_ms, static_cast<qint64>(std::llround(row.pattern.duration_beats * 60000.0 / tempo)));
    }

    qint64 firstNoteMs = std::numeric_limits<qint64>::max();
    for (const auto& event : clip.events) {
        if (event.noteOn) {
            firstNoteMs = std::min(firstNoteMs, event.atMs);
        }
    }
    if (firstNoteMs != std::numeric_limits<qint64>::max() && firstNoteMs > 0) {
        for (auto& event : clip.events) {
            event.atMs = std::max<qint64>(0, event.atMs - firstNoteMs);
        }
        clip.duration_ms = std::max<qint64>(100, clip.duration_ms - firstNoteMs);
    }
    return clip;
}
