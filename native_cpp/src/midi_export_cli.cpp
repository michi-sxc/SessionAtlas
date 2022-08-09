#include "cli_args.h"
#include "flp_parser.h"
#include "flp_utils.h"
#include "midi_export.h"

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

namespace {

void print_usage() {
    std::cout << "Usage: session_atlas_midi_export <file.flp> <output.mid> [--pattern-id <id>] [--source-channel <id>]\n";
}

using namespace session_atlas::cli;

std::uint32_t parse_u32(const std::string& value, const char* label) {
    try {
        const auto parsed = std::stoull(value);
        if (parsed > 0xFFFFFFFFULL) {
            throw std::out_of_range(label);
        }
        return static_cast<std::uint32_t>(parsed);
    } catch (...) {
        throw std::runtime_error(std::string("invalid ") + label + ": " + value);
    }
}

std::uint16_t parse_u16(const std::string& value, const char* label) {
    const auto parsed = parse_u32(value, label);
    if (parsed > 0xFFFFU) {
        throw std::runtime_error(std::string("invalid ") + label + ": " + value);
    }
    return static_cast<std::uint16_t>(parsed);
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    std::filesystem::path input;
    std::filesystem::path output;
    std::optional<std::uint32_t> pattern_id;
    std::optional<std::uint16_t> source_channel;

    try {
        for (int index = 1; index < argc; ++index) {
#ifdef _WIN32
            const std::wstring arg = argv[index];
#else
            const std::string arg = argv[index];
#endif
            if (equals_arg(arg, "--pattern-id")) {
                if (++index >= argc) {
                    print_usage();
                    return 2;
                }
                pattern_id = parse_u32(narrow_arg(argv[index]), "pattern id");
            } else if (equals_arg(arg, "--source-channel")) {
                if (++index >= argc) {
                    print_usage();
                    return 2;
                }
                source_channel = parse_u16(narrow_arg(argv[index]), "source channel");
            } else if (equals_arg(arg, "--help") || equals_arg(arg, "-h")) {
                print_usage();
                return 0;
            } else if (input.empty()) {
                input = arg;
            } else if (output.empty()) {
                output = arg;
            } else {
                print_usage();
                return 2;
            }
        }

        if (input.empty() || output.empty()) {
            print_usage();
            return 2;
        }

        session_atlas::flp::ParseOptions parse_options;
        parse_options.keep_events = false;
        const auto metadata = session_atlas::flp::parse_file(input, parse_options);
        const session_atlas::flp::MidiPattern* selected = nullptr;
        if (pattern_id) {
            for (const auto& pattern : metadata.midi_patterns) {
                if (pattern.pattern_id == *pattern_id) {
                    selected = &pattern;
                    break;
                }
            }
        } else if (!metadata.midi_patterns.empty()) {
            selected = &metadata.midi_patterns.front();
        }
        if (!selected) {
            throw std::runtime_error(pattern_id ? "pattern id not found" : "no MIDI patterns found");
        }

        session_atlas::midi::MidiExportOptions export_options;
        export_options.ppq = metadata.header.ppq;
        export_options.tempo_bpm = metadata.project.tempo_bpm.value_or(120.0);
        export_options.title = session_atlas::flp::narrow_path(metadata.path.stem()) + " - " + selected->pattern_name;
        export_options.source_channel_filter = source_channel;
        session_atlas::midi::write_midi_file(output, *selected, export_options);
        std::cout << "wrote " << session_atlas::flp::narrow_path(output) << "\n";
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }

    return 0;
}
