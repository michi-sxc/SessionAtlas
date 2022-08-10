#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace session_atlas::flp {

struct RepairResult {
    bool ok = false;
    bool changed = false;
    std::filesystem::path output_path;
    std::uintmax_t bytes_written = 0;
    std::vector<std::string> changes;
    std::string message;
};

RepairResult repair_file(const std::filesystem::path& source, const std::filesystem::path& output);

}  // namespace session_atlas::flp
