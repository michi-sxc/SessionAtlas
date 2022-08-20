#include "catalog_service.h"
#include "cli_args.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {

void print_usage() {
    std::cout << "Usage: session_atlas_job_probe [<flp-folder>] <catalog.sqlite3> [--job <scan|refresh-health-project|refresh-health-group|refresh-health-all|rescan-changed|build-midi-features|build-sample-features|prune-deleted|optimize-db|vacuum-db>] [--recursive] [--group <group-key>] [--project-id <id>] [--cancel-after-progress <n>] [--sqlite-dll <path>]\n";
}

using namespace session_atlas::cli;

std::size_t parse_size(const std::filesystem::path& value, std::size_t fallback) {
    try {
        return static_cast<std::size_t>(std::stoull(value.string()));
    } catch (...) {
        return fallback;
    }
}

std::int64_t parse_int64(const std::filesystem::path& value, std::int64_t fallback) {
    try {
        return static_cast<std::int64_t>(std::stoll(value.string()));
    } catch (...) {
        return fallback;
    }
}

session_atlas::catalog::CatalogJobKind parse_job_kind(const std::string& value) {
    using session_atlas::catalog::CatalogJobKind;
    if (value == "scan") {
        return CatalogJobKind::Scan;
    }
    if (value == "refresh-health-project") {
        return CatalogJobKind::RefreshHealthProject;
    }
    if (value == "refresh-health-group") {
        return CatalogJobKind::RefreshHealthGroup;
    }
    if (value == "refresh-health-all") {
        return CatalogJobKind::RefreshHealthAll;
    }
    if (value == "rescan-changed") {
        return CatalogJobKind::RescanChanged;
    }
    if (value == "build-midi-features") {
        return CatalogJobKind::BuildMidiFeatures;
    }
    if (value == "build-sample-features") {
        return CatalogJobKind::BuildSampleFeatures;
    }
    if (value == "prune-deleted") {
        return CatalogJobKind::PruneDeleted;
    }
    if (value == "optimize-db") {
        return CatalogJobKind::OptimizeDatabase;
    }
    if (value == "vacuum-db") {
        return CatalogJobKind::VacuumDatabase;
    }
    throw std::runtime_error("unknown catalog job kind");
}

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
    std::size_t cancel_after_progress = 0;
    std::string group_key;
    std::int64_t project_id = 0;
    auto job_kind = session_atlas::catalog::CatalogJobKind::Scan;

    for (int index = 1; index < argc; ++index) {
#ifdef _WIN32
        const std::wstring arg = argv[index];
#else
        const std::string arg = argv[index];
#endif
        if (equals_arg(arg, "--recursive")) {
            recursive = true;
        } else if (equals_arg(arg, "--job")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            job_kind = parse_job_kind(narrow_arg(argv[index]));
        } else if (equals_arg(arg, "--group")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            group_key = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--project-id")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            project_id = parse_int64(argv[index], project_id);
        } else if (equals_arg(arg, "--cancel-after-progress")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            cancel_after_progress = parse_size(argv[index], cancel_after_progress);
        } else if (equals_arg(arg, "--sqlite-dll")) {
            if (++index >= argc) {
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

    if (database.empty() && job_kind != session_atlas::catalog::CatalogJobKind::Scan && !folder.empty()) {
        database = folder;
        folder.clear();
    }

    if ((job_kind == session_atlas::catalog::CatalogJobKind::Scan && (folder.empty() || database.empty())) ||
        (job_kind != session_atlas::catalog::CatalogJobKind::Scan && database.empty())) {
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
        session_atlas::catalog::CatalogJobRequest request;
        request.kind = job_kind;
        request.scan.folder = folder;
        request.scan.recursive = recursive;
        request.group_key = group_key;
        request.project_id = project_id;
        const auto job_id = service.start_catalog_job(request);
        std::cout << "job_id=" << job_id << "\n";
        std::size_t progress_seen = 0;
        while (true) {
            const auto snapshot = service.catalog_job_snapshot(job_id);
            std::cout << "snapshot exists=" << (snapshot.exists ? 1 : 0)
                      << " kind=" << snapshot.kind_name
                      << " active=" << (snapshot.active ? 1 : 0)
                      << " finished=" << (snapshot.finished ? 1 : 0)
                      << " cancel_requested=" << (snapshot.cancel_requested ? 1 : 0)
                      << " status=" << snapshot.status
                      << " files_seen=" << snapshot.scan_stats.files_seen
                      << " projects_upserted=" << snapshot.scan_stats.projects_upserted
                      << " projects_skipped=" << snapshot.scan_stats.projects_skipped
                      << " parse_errors=" << snapshot.scan_stats.parse_errors
                      << " scan_cancelled=" << (snapshot.scan_stats.cancelled ? 1 : 0)
                      << " health_projects=" << snapshot.health_result.projects_checked
                      << " maintenance_action=" << snapshot.maintenance_result.action
                      << " maintenance_checked=" << snapshot.maintenance_result.projects_checked
                      << " maintenance_rescanned=" << snapshot.maintenance_result.projects_rescanned
                      << " patterns_updated=" << snapshot.maintenance_result.patterns_updated
                      << " samples_checked=" << snapshot.maintenance_result.samples_checked
                      << " samples_updated=" << snapshot.maintenance_result.samples_updated
                      << " maintenance_cancelled=" << (snapshot.maintenance_result.cancelled ? 1 : 0)
                      << "\n";
            if (snapshot.active) {
                ++progress_seen;
                if (cancel_after_progress && progress_seen >= cancel_after_progress) {
                    service.cancel_catalog_job(job_id);
                }
            }
            if (!snapshot.active || snapshot.finished) {
                return snapshot.error.empty() ? 0 : 1;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }
}
