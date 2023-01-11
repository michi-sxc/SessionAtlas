#pragma once

#include "catalog_types.h"
#include "flp_types.h"

#include <filesystem>
#include <string>

namespace session_atlas::catalog {

struct BuildEntryOptions {
    bool include_metadata_json = false;
    bool include_midi_note_json = false;
};

ProjectCatalogEntry build_entry(const flp::Metadata& metadata, const BuildEntryOptions& options = {});

// Local "YYYY-MM-DD HH:MM:SS" of a file's times, empty if the file can't be read
std::string file_time_iso(const std::filesystem::path& path);
std::string file_created_iso(const std::filesystem::path& path);

// Same moment, allowing for values stored under a different daylight-saving offset
bool same_file_time(const std::string& left, const std::string& right);
std::string to_json(const ProjectCatalogEntry& entry, bool include_pattern_notes = false);

}  // namespace session_atlas::catalog
