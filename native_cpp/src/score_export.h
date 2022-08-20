#pragma once

#include "flp_types.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace session_atlas::score {

struct ScorePrefixEvent {
    std::uint8_t id = 0;
    std::vector<std::uint8_t> raw;
};

struct ScoreExportOptions {
    std::uint16_t ppq = 96;
    std::string fl_version = "21.0.0";
    std::optional<std::uint32_t> fl_build;
    std::optional<std::uint16_t> header_channel_count;
    std::optional<std::uint16_t> source_channel_filter;
    std::vector<ScorePrefixEvent> prefix_events;
};

std::vector<std::uint8_t> build_score_bytes(const flp::MidiPattern& pattern, const ScoreExportOptions& options = {});
void write_score_file(const std::filesystem::path& path, const flp::MidiPattern& pattern, const ScoreExportOptions& options = {});

}  // namespace session_atlas::score
