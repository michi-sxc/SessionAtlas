#include "sqlite_store.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace catalog = session_atlas::catalog;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void writeFile(const std::filesystem::path& path) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << "test";
}

catalog::ProjectCatalogEntry projectEntry(const std::filesystem::path& projectPath,
                                          const std::string& group,
                                          const std::string& samplePath) {
    catalog::ProjectCatalogEntry entry;
    entry.project.path = projectPath.string();
    entry.project.file_name = projectPath.filename().string();
    entry.project.folder = projectPath.parent_path().string();
    entry.project.size = 1;
    entry.project.modified = "2026-06-09 12:00:00";
    entry.project.sha256 = group;
    entry.project.group_key = group;
    entry.project.group_name = group;
    entry.project.parsed_at = "2026-06-09 12:00:00";
    entry.project.metadata_json = "{}";
    entry.project.sample_count = 1;
    entry.samples.push_back({samplePath, std::nullopt, std::nullopt});
    return entry;
}

std::unordered_map<std::string, std::string> healthStatuses(catalog::CatalogStore& store) {
    catalog::HealthIssueQueryOptions options;
    options.status = "all";
    options.page_size = 100;
    const auto result = store.query_health_issues(options);
    std::unordered_map<std::string, std::string> statuses;
    for (const auto& row : result.rows) {
        statuses[row.path] = row.status;
    }
    return statuses;
}

const catalog::SampleRow* findSampleRow(const std::vector<catalog::SampleRow>& rows, const std::string& samplePath) {
    const auto found = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
        return row.sample_path == samplePath;
    });
    return found == rows.end() ? nullptr : &*found;
}

}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: sample_search_health_test <sqlite3.dll>\n";
        return 2;
    }

    const auto unique = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto root = std::filesystem::temp_directory_path() / ("session_atlas_sample_search_test_" + unique);
    const auto libraryA = root / "LibraryA";
    const auto libraryB = root / "LibraryB";
    const auto database = root / "catalog.sqlite3";

    try {
        writeFile(libraryA / "Pack" / "kick.wav");
        writeFile(libraryA / "Pack" / "snare.wav");
        writeFile(libraryB / "Pack" / "snare.wav");
        const std::string savedPrefix = R"(Old\Pack\)";
        const auto savedKick = savedPrefix + "kick.wav";
        const auto savedGhost = savedPrefix + "ghost.wav";
        const auto savedSnare = savedPrefix + "snare.wav";

        catalog::CatalogStore store{std::filesystem::path(argv[1])};
        store.set_sample_search_roots({libraryA / "Pack", libraryA, libraryB});
        store.open(database);
        store.ensure_schema();
        store.upsert_project(projectEntry(root / "Projects" / "found.flp", "found", savedKick));
        store.upsert_project(projectEntry(root / "Projects" / "missing.flp", "missing", savedGhost));
        store.upsert_project(projectEntry(root / "Projects" / "ambiguous.flp", "ambiguous", savedSnare));

        auto samplesBeforeRefresh = store.query_samples({}).rows;
        samplesBeforeRefresh = store.hydrate_sample_rows(std::move(samplesBeforeRefresh));
        const auto* hydratedKick = findSampleRow(samplesBeforeRefresh, savedKick);
        require(hydratedKick != nullptr, "expected lazy hydrated sample row");
        require(hydratedKick->found_count == 1, "sample query should resolve relocated samples before health refresh");
        require(!hydratedKick->resolved_path.empty(), "lazy hydrated sample row should expose resolved path");

        const auto result = store.refresh_health_for_all();
        require(result.projects_checked == 3, "expected three checked projects");
        require(result.checked_samples == 3, "expected three checked samples");
        require(result.missing_samples == 1, "expected one confirmed missing sample");
        require(result.unresolved_samples == 1, "expected one ambiguous sample");

        const auto statuses = healthStatuses(store);
        require(statuses.at(savedKick) == "found", "relocated sample should be found");
        require(statuses.at(savedGhost) == "missing", "exhaustive miss should be missing");
        require(statuses.at(savedSnare) == "unresolved", "duplicate filename should stay unresolved");

        store.set_sample_search_roots({libraryA, libraryB, root / "Offline"});
        const auto incomplete = store.refresh_health_for_all();
        require(incomplete.missing_samples == 0, "unavailable roots must prevent confirmed missing status");
        require(incomplete.unresolved_samples == 2, "missing and ambiguous samples should be unresolved");

        store.close();
        std::filesystem::remove_all(root);
        std::cout << "sample search health tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::error_code cleanup_error;
        std::filesystem::remove_all(root, cleanup_error);
        std::cerr << error.what() << '\n';
        return 1;
    }
}
