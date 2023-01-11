#include "flp_parser.h"
#include "flp_repair.h"
#include "playlist_preview.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using session_atlas::flp::Metadata;

void check(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

bool is_fl_container(const fs::path& path) {
    const auto extension = lower(path.extension().string());
    return extension == ".flp" || extension == ".fst" || extension == ".fsc";
}

session_atlas::flp::ParseOptions lean_options() {
    session_atlas::flp::ParseOptions options;
    options.keep_events = false;
    options.include_text_events = false;
    options.include_embedded_strings = false;
    options.include_plugin_details = false;
    options.include_note_names = false;
    return options;
}

// Every fixture must be consumed exactly to the end of its FLdt chunk
std::size_t check_clean_corpus(const fs::path& folder) {
    std::size_t checked = 0;
    for (const auto& entry : fs::directory_iterator(folder)) {
        if (!entry.is_regular_file() || !is_fl_container(entry.path())) {
            continue;
        }
        const auto name = entry.path().filename().string();
        if (lower(name).find("corrupted") != std::string::npos) {
            continue;
        }
        const auto metadata = session_atlas::flp::parse_file(entry.path(), lean_options());
        const auto& chunk = metadata.data_chunk;
        check(chunk.warnings.empty(), name + ": " + (chunk.warnings.empty() ? std::string() : chunk.warnings.front()));
        check(chunk.parsed_size == chunk.declared_size,
            name + ": parsed " + std::to_string(chunk.parsed_size) + " of " + std::to_string(chunk.declared_size) + " bytes");
        ++checked;
    }
    return checked;
}

std::uint16_t u16_at(const std::vector<std::uint8_t>& raw, std::size_t offset) {
    return static_cast<std::uint16_t>(raw[offset] | (raw[offset + 1] << 8));
}

std::uint32_t u32_at(const std::vector<std::uint8_t>& raw, std::size_t offset) {
    return static_cast<std::uint32_t>(u16_at(raw, offset)) | (static_cast<std::uint32_t>(u16_at(raw, offset + 2)) << 16);
}

// Counted without the parser's help: records repeat at a fixed width, each carrying the pattern base at +4
std::size_t count_clip_records(const std::vector<std::uint8_t>& raw) {
    constexpr std::uint16_t kPatternBase = 20480;
    for (std::size_t width = 32; width <= 512 && width <= raw.size(); width += 4) {
        if (raw.size() % width != 0) {
            continue;
        }
        bool aligned = true;
        std::size_t clips = 0;
        for (std::size_t offset = 0; offset < raw.size() && aligned; offset += width) {
            aligned = u16_at(raw, offset + 4) == kPatternBase;
            clips += u32_at(raw, offset + 8) != 0 ? 1 : 0;
        }
        if (aligned) {
            return clips;
        }
    }
    return 0;
}

// Whatever a new FL version does to the record layout, no clip may silently vanish from the playlist
std::size_t check_every_clip_is_read(const fs::path& folder) {
    auto options = lean_options();
    options.keep_events = true;
    std::size_t clips = 0;
    for (const auto& entry : fs::directory_iterator(folder)) {
        if (!entry.is_regular_file() || lower(entry.path().extension().string()) != ".flp"
            || lower(entry.path().filename().string()).find("corrupted") != std::string::npos) {
            continue;
        }
        const auto name = entry.path().filename().string();
        const auto metadata = session_atlas::flp::parse_file(entry.path(), options);
        std::size_t expected = 0;
        for (const auto& event : metadata.events) {
            if (event.id == 233) {
                const auto found = count_clip_records(event.raw);
                check(found > 0 || event.raw.empty(), name + ": a playlist event has no recognizable records");
                expected += found;
            }
        }
        const auto preview = session_atlas::flp::extract_playlist_preview(metadata);
        std::size_t read = 0;
        for (const auto& arrangement : preview.arrangements) {
            read += arrangement.clips.size();
        }
        check(read == expected, name + " (FL " + metadata.project.fl_version + "): read " + std::to_string(read) + " of " + std::to_string(expected) + " playlist clips");
        clips += read;
    }
    return clips;
}

Metadata parse(const fs::path& root, const std::string& name) {
    return session_atlas::flp::parse_file(root / name, lean_options());
}

void check_fl26_project(const fs::path& root, const std::string& name, std::size_t expected_events) {
    const auto metadata = parse(root, name);
    check(metadata.data_chunk.event_count == expected_events,
        name + ": expected " + std::to_string(expected_events) + " events, got " + std::to_string(metadata.data_chunk.event_count));
    check(metadata.project.fl_version.rfind("26.1", 0) == 0, name + ": wrong FL version " + metadata.project.fl_version);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "Usage: session_atlas_flp_corpus_test <test-flp> <test-fst>\n";
        return 2;
    }
    const fs::path flp_root = argv[1];
    const fs::path fst_root = argv[2];
    try {
        std::cout << check_every_clip_is_read(flp_root) << " playlist clips read\n";
        // FL 26.1 writes a second event 172 whose UTF-16 tail is empty
        check_fl26_project(flp_root, "bassperiphery.flp", 4045);
        check_fl26_project(flp_root, "atmospheric_metal.flp", 2451);
        check_fl26_project(flp_root, "arpperiphery.flp", 3120);
        check_fl26_project(flp_root, "choirharmony.flp", 1757);

        const auto bass = parse(flp_root, "bassperiphery.flp");
        check(!bass.plugins.empty(), "bassperiphery.flp: no plugins parsed");
        check(!bass.paths.sample_paths.empty(), "bassperiphery.flp: no samples parsed");
        check(!bass.midi_patterns.empty(), "bassperiphery.flp: no MIDI patterns parsed");

        // Misaligned streams used to invent huge single-note patterns
        const auto choir = parse(flp_root, "choirharmony.flp");
        for (const auto& pattern : choir.midi_patterns) {
            check(pattern.duration_beats < 100000.0,
                "choirharmony.flp: pattern " + pattern.pattern_name + " spans " + std::to_string(pattern.duration_beats) + " beats");
        }

        const auto repaired = fs::temp_directory_path() / "session_atlas_corpus_test_repair.flp";
        std::error_code ignored;
        fs::remove(repaired, ignored);
        const auto repair = session_atlas::flp::repair_file(flp_root / "bassperiphery.flp", repaired);
        fs::remove(repaired, ignored);
        check(repair.ok && !repair.changed, "bassperiphery.flp: repair reported " + repair.message);

        const auto flp_count = check_clean_corpus(flp_root);
        const auto fst_count = check_clean_corpus(fst_root);
        std::cout << "flp corpus ok: " << flp_count << " project files, " << fst_count << " preset files\n";
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
