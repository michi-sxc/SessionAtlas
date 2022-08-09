#include "catalog_builder.h"
#include "catalog_schema.h"
#include "cli_args.h"
#include "flp_parser.h"

#include <filesystem>
#include <iostream>
#include <string>

namespace {

void print_usage() {
    std::cout << "Usage: session_atlas_catalog_probe [--schema] [--include-notes] <file.flp>\n";
}

using namespace session_atlas::cli;

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    std::filesystem::path input;
    bool schema = false;
    bool include_notes = false;

    for (int index = 1; index < argc; ++index) {
#ifdef _WIN32
        const std::wstring arg = argv[index];
#else
        const std::string arg = argv[index];
#endif
        if (equals_arg(arg, "--schema")) {
            schema = true;
        } else if (equals_arg(arg, "--include-notes")) {
            include_notes = true;
        } else if (equals_arg(arg, "--help") || equals_arg(arg, "-h")) {
            print_usage();
            return 0;
        } else if (input.empty()) {
            input = arg;
        } else {
            print_usage();
            return 2;
        }
    }

    if (schema) {
        std::cout << session_atlas::catalog::schema_sql();
        return 0;
    }

    if (input.empty()) {
        print_usage();
        return 2;
    }

    try {
        session_atlas::flp::ParseOptions options;
        options.keep_events = true;
        const auto metadata = session_atlas::flp::parse_file(input, options);
        session_atlas::catalog::BuildEntryOptions build_options;
        build_options.include_metadata_json = true;
        build_options.include_midi_note_json = include_notes;
        const auto entry = session_atlas::catalog::build_entry(metadata, build_options);
        std::cout << session_atlas::catalog::to_json(entry, include_notes);
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }

    return 0;
}
