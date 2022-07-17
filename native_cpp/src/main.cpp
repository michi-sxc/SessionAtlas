#include "flp_parser.h"
#include "playlist_preview.h"

#include <filesystem>
#include <iostream>
#include <string>

using session_atlas::flp::ParseOptions;
using session_atlas::flp::parse_file;
using session_atlas::flp::parse_playlist_preview_file;
using session_atlas::flp::playlist_preview_to_json;
using session_atlas::flp::to_json;
using session_atlas::flp::to_summary;

namespace {

void print_usage() {
    std::cout << "Usage: session_atlas_flp_probe <file.flp> [--summary] [--json] [--include-notes] [--playlist]\n";
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    if (argc < 2) {
        print_usage();
        return 2;
    }

    std::filesystem::path input;
    bool summary = false;
    bool json = false;
    bool include_notes = false;
    bool playlist = false;

    for (int index = 1; index < argc; ++index) {
#ifdef _WIN32
        const std::wstring arg = argv[index];
#else
        const std::string arg = argv[index];
#endif
#ifdef _WIN32
        if (arg == L"--summary") {
#else
        if (arg == "--summary") {
#endif
            summary = true;
#ifdef _WIN32
        } else if (arg == L"--json") {
#else
        } else if (arg == "--json") {
#endif
            json = true;
#ifdef _WIN32
        } else if (arg == L"--include-notes") {
#else
        } else if (arg == "--include-notes") {
#endif
            include_notes = true;
#ifdef _WIN32
        } else if (arg == L"--playlist") {
#else
        } else if (arg == "--playlist") {
#endif
            playlist = true;
#ifdef _WIN32
        } else if (arg == L"--help" || arg == L"-h") {
#else
        } else if (arg == "--help" || arg == "-h") {
#endif
            print_usage();
            return 0;
        } else if (input.empty()) {
            input = arg;
        } else {
#ifdef _WIN32
            std::wcerr << L"Unexpected argument: " << arg << L"\n";
#else
            std::cerr << "Unexpected argument: " << arg << "\n";
#endif
            print_usage();
            return 2;
        }
    }

    if (input.empty()) {
        print_usage();
        return 2;
    }
    if (!summary && !json) {
        json = true;
    }

    try {
        if (playlist) {
            const auto preview = parse_playlist_preview_file(input);
            std::cout << playlist_preview_to_json(preview, include_notes);
            return 0;
        }
        ParseOptions options;
        options.keep_events = true;
        const auto metadata = parse_file(input, options);
        if (summary) {
            std::cout << to_summary(metadata);
        }
        if (json) {
            std::cout << to_json(metadata, include_notes);
        }
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }

    return 0;
}
