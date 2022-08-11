#include "waveform_rendering.h"

#include "app_theme.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace session_atlas::ui {
namespace {

struct WaveformRenderLevel {
    const QVector<float>* peaks = nullptr;
    const QVector<float>* rms = nullptr;
    const QVector<float>* brightness = nullptr;
    int source_bins_per_point = 1;
};

WaveformRenderLevel waveformRenderLevelFor(const SampleWaveform& waveform, double sourceBinsPerColumn) {
    WaveformRenderLevel selected{&waveform.peaks, &waveform.rms, &waveform.brightness, 1};
    const double desiredBinsPerPoint = std::max(1.0, sourceBinsPerColumn);
    // pick the largest mip that still covers enough bins per pixel - saves CPU on zoomed-out views
    for (const auto& level : waveform.mip_levels) {
        if (level.peaks.isEmpty() || level.source_bins_per_point <= selected.source_bins_per_point) {
            continue;
        }
        if (static_cast<double>(level.source_bins_per_point) > desiredBinsPerPoint) {
            break;
        }
        selected = {&level.peaks, &level.rms, &level.brightness, level.source_bins_per_point};
    }
    return selected;
}

double waveformValueAt(const QVector<float>& values, double position) {
    if (values.isEmpty()) {
        return 0.0;
    }
    if (values.size() == 1) {
        return std::clamp(static_cast<double>(values.front()), 0.0, 1.0);
    }
    position = std::clamp(position, 0.0, static_cast<double>(values.size() - 1));
    const int valueCount = static_cast<int>(values.size());
    const int left = std::clamp(static_cast<int>(std::floor(position)), 0, valueCount - 1);
    const int right = std::min(valueCount - 1, left + 1);
    const double blend = position - static_cast<double>(left);
    return std::clamp(static_cast<double>(values[left]) * (1.0 - blend) + static_cast<double>(values[right]) * blend, 0.0, 1.0);
}

}  // namespace

std::vector<WaveformColumn> resampleWaveformColumns(const SampleWaveform& waveform, int columns, double sourceBegin, double sourceEnd) {
    columns = std::max(1, columns);
    std::vector<WaveformColumn> result(static_cast<std::size_t>(columns));
    if (waveform.peaks.isEmpty()) {
        return result;
    }
    const int basePeakCount = static_cast<int>(waveform.peaks.size());
    sourceBegin = std::clamp(sourceBegin, 0.0, static_cast<double>(basePeakCount));
    sourceEnd = std::clamp(sourceEnd, sourceBegin, static_cast<double>(basePeakCount));
    const double sourceCount = std::max(0.0001, sourceEnd - sourceBegin);
    const auto level = waveformRenderLevelFor(waveform, sourceCount / static_cast<double>(columns));
    const auto& peaks = *level.peaks;
    const auto& rmsValues = *level.rms;
    const auto& brightnessValues = *level.brightness;
    if (peaks.isEmpty()) {
        return result;
    }
    const double sourceScale = static_cast<double>(std::max(1, level.source_bins_per_point));
    const int peakCount = static_cast<int>(peaks.size());
    const double levelSourceBegin = std::clamp(sourceBegin / sourceScale, 0.0, static_cast<double>(peakCount));
    const double levelSourceEnd = std::clamp(sourceEnd / sourceScale, levelSourceBegin, static_cast<double>(peakCount));
    const double levelSourceCount = std::max(0.0001, levelSourceEnd - levelSourceBegin);
    for (int column = 0; column < columns; ++column) {
        const double begin = levelSourceBegin + static_cast<double>(column) * levelSourceCount / static_cast<double>(columns);
        const double end = levelSourceBegin + static_cast<double>(column + 1) * levelSourceCount / static_cast<double>(columns);
        if (end - begin <= 1.0) {
            const double position = (begin + end) * 0.5 - 0.5;
            const double peak = waveformValueAt(peaks, position);
            const double rms = rmsValues.size() == peaks.size() ? waveformValueAt(rmsValues, position) : peak;
            const double brightness = brightnessValues.size() == peaks.size() ? waveformValueAt(brightnessValues, position) : 0.0;
            result[static_cast<std::size_t>(column)] = {peak, rms, brightness};
            continue;
        }
        const int first = std::clamp(static_cast<int>(std::floor(begin)), 0, peakCount - 1);
        const int last = std::clamp(static_cast<int>(std::ceil(end)), first + 1, peakCount);
        double peak = 0.0;
        double sumSquares = 0.0;
        double brightnessSum = 0.0;
        double brightnessWeight = 0.0;
        int count = 0;
        for (int index = first; index < last; ++index) {
            const double value = std::clamp(static_cast<double>(peaks[index]), 0.0, 1.0);
            const double rms = rmsValues.size() == peaks.size() ? std::clamp(static_cast<double>(rmsValues[index]), 0.0, 1.0) : value;
            const double brightness = brightnessValues.size() == peaks.size() ? std::clamp(static_cast<double>(brightnessValues[index]), 0.0, 1.0) : 0.0;
            const double weight = std::max(0.001, std::max(rms, value * 0.35));
            peak = std::max(peak, value);
            sumSquares += rms * rms;
            brightnessSum += brightness * weight;
            brightnessWeight += weight;
            ++count;
        }
        result[static_cast<std::size_t>(column)] = {peak,
                                                    count > 0 ? std::sqrt(sumSquares / static_cast<double>(count)) : peak,
                                                    brightnessWeight > 0.0 ? brightnessSum / brightnessWeight : 0.0};
    }
    return result;
}

double displayWaveformAmplitude(double value, double normalizer) {
    return std::pow(std::clamp(value / std::max(0.0001, normalizer), 0.0, 1.0), 0.72);
}

QColor waveformFrequencyColor(double brightness, bool muted, int alpha) {
    struct Stop {
        double position;
        QColor color;
    };
    static const std::array<Stop, 6> stops{{
        {0.000, QColor(121,  44,  73)},  // dark rose
        {0.110, QColor(216, 131, 128)},  // light pink
        {0.200, QColor(242, 239, 198)},  // warm cream
        {0.500, QColor(151, 193, 167)},  // mint green
        {0.800, QColor(130, 175, 165)},  // mint-blue blend
        {0.980, QColor(108, 140, 158)},  // soft blue
    }};
    brightness = std::clamp(brightness, 0.0, 1.0);
    QColor color = stops.back().color;
    for (std::size_t index = 1; index < stops.size(); ++index) {
        if (brightness <= stops[index].position) {
            const auto& left = stops[index - 1];
            const auto& right = stops[index];
            const double local = (brightness - left.position) / std::max(0.0001, right.position - left.position);
            color = app_theme::mix(left.color, right.color, local * local * (3.0 - 2.0 * local));
            break;
        }
    }
    if (muted) {
        color = app_theme::mix(color, app_theme::color(app_theme::ColorRole::TextMuted), 0.34);
    }
    color.setAlpha(alpha);
    return color;
}

}  // namespace session_atlas::ui
