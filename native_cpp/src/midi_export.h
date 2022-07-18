#pragma once

#include "flp_types.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace session_atlas::midi {

struct MidiExportOptions {
    std::uint16_t ppq = 96;
    double tempo_bpm = 120.0;
    std::string title;
    std::uint8_t time_sig_numerator = 4;
    std::uint8_t time_sig_denominator = 4;
    std::optional<std::uint16_t> source_channel_filter;
};

std::vector<std::uint8_t> build_midi_bytes(const flp::MidiPattern& pattern, const MidiExportOptions& options = {});
void write_midi_file(const std::filesystem::path& path, const flp::MidiPattern& pattern, const MidiExportOptions& options = {});

}  // namespace session_atlas::midi
