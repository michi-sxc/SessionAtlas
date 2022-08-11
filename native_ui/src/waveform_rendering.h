#pragma once

#include "native_preview_controller.h"

#include <QColor>

#include <vector>

namespace session_atlas::ui {

// mip-aware waveform resampling + frequency-based color mapping for the sample player
struct WaveformColumn {
    double peak = 0.0;
    double rms = 0.0;
    double brightness = 0.0;
};

std::vector<WaveformColumn> resampleWaveformColumns(const SampleWaveform& waveform,
                                                    int columns,
                                                    double sourceBegin,
                                                    double sourceEnd);
double displayWaveformAmplitude(double value, double normalizer);
QColor waveformFrequencyColor(double brightness, bool muted, int alpha);

}  // namespace session_atlas::ui
