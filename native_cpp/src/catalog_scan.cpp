#include "catalog_service.h"
#include "cli_args.h"

#include <filesystem>
#include <iostream>
#include <string>

namespace {

void print_usage() {
    std::cout << "Usage: session_atlas_scan <flp-folder> <catalog.sqlite3> [--recursive] [--progress] [--timing] [--sqlite-dll <path>]\n";
}

double seconds(std::uint64_t microseconds) {
    return static_cast<double>(microseconds) / 1000000.0;
}

using namespace session_atlas::cli;

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    std::filesystem::path folder;
    std::filesystem::path database;
    std::filesystem::path sqlite_dll;
    bool recursive = false;
    bool show_progress = false;
    bool show_timing = false;

    for (int index = 1; index < argc; ++index) {
#ifdef _WIN32
        const std::wstring arg = argv[index];
#else
        const std::string arg = argv[index];
#endif
        if (equals_arg(arg, "--recursive")) {
            recursive = true;
        } else if (equals_arg(arg, "--progress")) {
            show_progress = true;
        } else if (equals_arg(arg, "--timing")) {
            show_timing = true;
        } else if (equals_arg(arg, "--sqlite-dll")) {
            ++index;
            if (index >= argc) {
                print_usage();
                return 2;
            }
            sqlite_dll = argv[index];
        } else if (equals_arg(arg, "--help") || equals_arg(arg, "-h")) {
            print_usage();
            return 0;
        } else if (folder.empty()) {
            folder = arg;
        } else if (database.empty()) {
            database = arg;
        } else {
            print_usage();
            return 2;
        }
    }

    if (folder.empty() || database.empty()) {
        print_usage();
        return 2;
    }

    try {
        session_atlas::catalog::CatalogService service({
            .database_path = database,
            .sqlite_dll_path = sqlite_dll,
            .sample_search_roots = {},
            .ensure_schema_on_open = true,
        });
        service.open();
        session_atlas::catalog::ScanRequest request;
        request.folder = folder;
        request.recursive = recursive;
        if (show_progress) {
            request.progress_callback = [](const session_atlas::catalog::ScanProgress& progress) {
                std::cout << "progress phase=" << progress.phase
                          << " total_files=" << progress.total_files
                          << " files_seen=" << progress.files_seen
                          << " projects_upserted=" << progress.projects_upserted
                          << " projects_skipped=" << progress.projects_skipped
                          << " parse_errors=" << progress.parse_errors;
                if (!progress.current_path.empty()) {
                    std::cout << " path=" << progress.current_path.string();
                }
                if (!progress.message.empty()) {
                    std::cout << " message=" << progress.message;
                }
                std::cout << "\n";
                return true;
            };
        }
        const auto stats = service.scan(request);
        std::cout << "files_seen=" << stats.files_seen
                  << " projects_upserted=" << stats.projects_upserted
                  << " projects_skipped=" << stats.projects_skipped
                  << " parse_errors=" << stats.parse_errors
                  << " cancelled=" << (stats.cancelled ? 1 : 0) << "\n";
        if (!stats.log_path.empty()) {
            std::cout << "scan_log=" << stats.log_path.string() << "\n";
        }
        if (show_timing) {
            const auto& timing = stats.timing;
            std::cout << "timing_seconds"
                      << " total=" << seconds(timing.total_us)
                      << " discover=" << seconds(timing.discover_us)
                      << " cache_check=" << seconds(timing.cache_check_us)
                      << " parse=" << seconds(timing.parse_us)
                      << " build_entry=" << seconds(timing.build_entry_us)
                      << " health=" << seconds(timing.health_us)
                      << " db_write=" << seconds(timing.db_write_us)
                      << " error_write=" << seconds(timing.error_write_us)
                      << "\n";
        }
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }

    return 0;
}
