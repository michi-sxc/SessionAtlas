#pragma once

#include "flp_types.h"

#include <filesystem>
#include <string>

namespace session_atlas::flp {

struct ParseOptions {
    std::size_t text_limit = 1000;
    bool keep_events = true;
    bool include_text_events = true;
    bool include_embedded_strings = true;
    bool include_plugin_details = true;
    bool include_note_names = true;
    bool include_catalog_records = true;
    bool include_event_labels = true;
};

Metadata parse_file(const std::filesystem::path& path, const ParseOptions& options = {});
std::string to_summary(const Metadata& metadata);
std::string to_json(const Metadata& metadata, bool include_notes = false);

}  // namespace session_atlas::flp
