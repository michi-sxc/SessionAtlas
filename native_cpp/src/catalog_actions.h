#pragma once

#include <filesystem>
#include <string>

namespace session_atlas::catalog {

struct FileActionResult {
    bool ok = false;
    std::string action;
    std::string target;
    std::string message;
};

FileActionResult open_path(const std::filesystem::path& path);
FileActionResult reveal_path(const std::filesystem::path& path);
FileActionResult copy_text_to_clipboard(const std::string& text);

}
