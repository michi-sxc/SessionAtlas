#include "catalog_builder.h"
#include "catalog_service.h"
#include "flp_parser.h"
#include "sqlite_store.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>

namespace catalog = session_atlas::catalog;
namespace fs = std::filesystem;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

// References absolute sample paths that don't exist on this machine
constexpr const char* kFixtureWithMissingSamples = "15Min_Challengeflp.flp";

// A hang can't be caught from inside the hung call: fail the whole process instead
template <typename Work>
auto run_with_deadline(const std::string& what, Work work) {
    auto future = std::async(std::launch::async, std::move(work));
    if (future.wait_for(std::chrono::seconds(60)) != std::future_status::ready) {
        std::cerr << "HUNG: " << what << "\n";
        std::_Exit(1);
    }
    return future.get();
}

// A changed project whose samples are missing must not stall the rescan
void check_rescan_survives_missing_samples(const fs::path& fixture_dir, const fs::path& sqlite_dll, const fs::path& root) {
    const auto folder = root / "Rescan";
    fs::create_directories(folder);
    const auto project = folder / kFixtureWithMissingSamples;
    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, project);

    catalog::CatalogStore store{sqlite_dll};
    store.open(root / "rescan.sqlite3");
    store.ensure_schema();
    store.scan_folder(folder, true);

    fs::last_write_time(project, fs::last_write_time(project) + std::chrono::hours(48));
    const auto result = run_with_deadline("rescan_changed_projects", [&store]() {
        return store.rescan_changed_projects();
    });
    require(result.changed_files == 1, "rescan should see the touched project");
    require(result.projects_rescanned == 1, "rescan should finish the touched project");
    store.close();
}

// Sets a file's write time to a UTC instant and returns the local text the OS date rules give for it
std::string set_write_time_utc(const fs::path& path, std::tm utc) {
    const std::time_t instant = _mkgmtime(&utc);
    const auto ticks = (static_cast<unsigned long long>(instant) + 11644473600ULL) * 10000000ULL;
    FILETIME file_time{};
    file_time.dwLowDateTime = static_cast<DWORD>(ticks & 0xFFFFFFFFULL);
    file_time.dwHighDateTime = static_cast<DWORD>(ticks >> 32);
    HANDLE handle = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(handle != INVALID_HANDLE_VALUE, "could not open file to set its time");
    const bool set = SetFileTime(handle, nullptr, nullptr, &file_time);
    CloseHandle(handle);
    require(set, "could not set file time");
    const std::tm local = *std::localtime(&instant);
    char text[32];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d %02d:%02d:%02d", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
    return text;
}

// One instant must read the same whatever season it is today
void check_file_time_uses_the_date_it_describes(const fs::path& root) {
    const auto file = root / "times.bin";
    { std::FILE* handle = std::fopen(file.string().c_str(), "wb"); require(handle != nullptr, "could not create time file"); std::fclose(handle); }
    std::tm summer{};
    summer.tm_year = 2024 - 1900; summer.tm_mon = 6; summer.tm_mday = 15; summer.tm_hour = 12;
    std::tm winter{};
    winter.tm_year = 2024 - 1900; winter.tm_mon = 0; winter.tm_mday = 15; winter.tm_hour = 12;
    const auto expected_summer = set_write_time_utc(file, summer);
    require(catalog::file_time_iso(file) == expected_summer, "summer time read as " + catalog::file_time_iso(file) + ", expected " + expected_summer);
    const auto expected_winter = set_write_time_utc(file, winter);
    require(catalog::file_time_iso(file) == expected_winter, "winter time read as " + catalog::file_time_iso(file) + ", expected " + expected_winter);
}

void check_same_file_time() {
    require(catalog::same_file_time("2022-10-16 21:08:40", "2022-10-16 21:08:40"), "equal times match");
    require(catalog::same_file_time("2022-10-16 21:08:40", "2022-10-16 22:08:40"), "a whole-hour clock shift matches");
    require(catalog::same_file_time("2022-10-16 22:08:40", "2022-10-16 21:08:40"), "the shift matches both ways");
    require(catalog::same_file_time("2022-10-31 23:30:00", "2022-11-01 00:30:00"), "the shift matches across a month end");
    require(!catalog::same_file_time("2022-10-16 21:08:40", "2022-10-16 21:08:41"), "one second is a real change");
    require(!catalog::same_file_time("2022-10-16 21:08:40", "2022-10-16 23:08:40"), "two hours is a real change");
    require(!catalog::same_file_time("", "2022-10-16 21:08:40"), "an unknown time never matches");
}

catalog::ProjectCatalogEntry entry_for(const fs::path& project) {
    session_atlas::flp::ParseOptions options;
    options.keep_events = false;
    options.include_text_events = false;
    options.include_embedded_strings = false;
    options.include_plugin_details = false;
    options.include_note_names = false;
    return catalog::build_entry(session_atlas::flp::parse_file(project, options));
}

// A stored time one clock change away is the same file: nothing to rescan
void check_clock_change_is_not_a_change(const fs::path& fixture_dir, const fs::path& sqlite_dll, const fs::path& root) {
    const auto folder = root / "Clock";
    fs::create_directories(folder);
    const auto project = folder / kFixtureWithMissingSamples;
    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, project);

    catalog::CatalogStore store{sqlite_dll};
    store.open(root / "clock.sqlite3");
    store.ensure_schema();
    store.scan_folder(folder, true);

    auto shifted = entry_for(project);
    auto& modified = shifted.project.modified;
    const int hour = std::stoi(modified.substr(11, 2));
    char text[3];
    std::snprintf(text, sizeof(text), "%02d", hour >= 23 ? hour - 1 : hour + 1);
    modified.replace(11, 2, text);
    store.upsert_project(shifted);

    const auto result = store.rescan_changed_projects();
    require(result.changed_files == 0, "a clock change must not count as a changed project");
    store.close();
}

// Catalogs from 1.4/1.5 hold the same file under two spellings; opening merges them
void check_duplicate_spellings_merge_on_open(const fs::path& fixture_dir, const fs::path& sqlite_dll, const fs::path& root) {
    const auto folder = root / "Spelling";
    fs::create_directories(folder);
    const auto project = folder / kFixtureWithMissingSamples;
    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, project);
    const auto database = root / "spelling.sqlite3";

    catalog::CatalogStore store{sqlite_dll};
    store.open(database);
    store.ensure_schema();
    store.scan_folder(folder, true);

    auto legacy = entry_for(project);
    legacy.project.path = folder.generic_string() + "\\" + project.filename().string();
    store.upsert_project(legacy);

    catalog::CatalogQueryOptions query;
    query.page_size = 10;
    auto groups = store.query_groups(query);
    require(groups.rows.size() == 1 && groups.rows.front().file_count == 2, "test setup should hold two spellings of one file");
    const auto group_key = groups.rows.front().group_key;
    store.close();

    store.open(database);
    store.ensure_schema();
    groups = store.query_groups(query);
    require(groups.rows.size() == 1 && groups.rows.front().file_count == 1, "opening should merge the two spellings");
    const auto detail = store.load_group_detail(group_key);
    require(detail.has_value() && detail->files.size() == 1, "one file should remain");
    require(detail->files.front().path.find('/') == std::string::npos, "the kept row should use the native spelling");
    require(detail->files.front().folder.find('/') == std::string::npos, "the kept folder should use the native spelling");
    store.close();

    // Rescanning the same folder afterwards must not bring the twin back
    store.open(database);
    store.ensure_schema();
    store.scan_folder(folder.generic_string(), true);
    groups = store.query_groups(query);
    require(groups.rows.size() == 1 && groups.rows.front().file_count == 1, "a forward-slash scan must not add a twin");
    store.close();
}

std::size_t count_scan_logs(const fs::path& folder) {
    std::size_t count = 0;
    for (const auto& entry : fs::directory_iterator(folder)) {
        count += entry.path().filename().string().rfind("session_atlas_scan_", 0) == 0 ? 1 : 0;
    }
    return count;
}

// A scanned folder keeps itself up to date: new files come in, nothing else is touched
void check_sync_picks_up_new_files(const fs::path& fixture_dir, const fs::path& sqlite_dll, const fs::path& root) {
    const auto folder = root / "Sync" / "Projects";
    fs::create_directories(folder / "Sub");
    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, folder / "first.flp");
    const auto base = root / "Sync";

    catalog::CatalogStore store{sqlite_dll};
    store.open(base / "sync.sqlite3");
    store.ensure_schema();
    store.scan_folder(folder, true);
    const auto logs_after_scan = count_scan_logs(base);

    const auto roots = store.catalog_roots();
    require(roots.size() == 1 && roots.front().recursive, "a recursive scan should record one recursive root");

    auto stats = store.sync_catalog_roots();
    require(stats.projects_upserted == 0 && stats.projects_skipped == 1, "nothing changed: nothing to update");

    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, folder / "Sub" / "second.flp");
    stats = store.sync_catalog_roots();
    require(stats.projects_upserted == 1, "a new project in a subfolder should be cataloged");

    // Saved in FL: different content, not just a newer time
    fs::path other_fixture;
    for (const auto& candidate : fs::directory_iterator(fixture_dir)) {
        if (candidate.path().extension() == ".flp" && candidate.path().filename() != kFixtureWithMissingSamples && candidate.file_size() != fs::file_size(folder / "first.flp")) {
            other_fixture = candidate.path();
            break;
        }
    }
    require(!other_fixture.empty(), "needs a second fixture");
    fs::remove(folder / "first.flp");
    fs::copy_file(other_fixture, folder / "first.flp");
    stats = store.sync_catalog_roots();
    require(stats.projects_upserted == 1 && stats.projects_skipped == 1, "a saved project should be updated, alone");
    require(count_scan_logs(base) == logs_after_scan, "background updates must not leave scan logs");
    store.close();
}

void check_roots_stay_minimal(const fs::path& sqlite_dll, const fs::path& root) {
    const auto parent = root / "Minimal";
    const auto child = parent / "Child";
    const auto other = root / "MinimalOther";
    fs::create_directories(child);
    fs::create_directories(other);

    catalog::CatalogStore store{sqlite_dll};
    store.open(root / "minimal.sqlite3");
    store.ensure_schema();

    store.scan_folder(child, true);
    require(store.catalog_roots().size() == 1, "first scan adds a root");
    store.scan_folder(parent, true);
    auto roots = store.catalog_roots();
    require(roots.size() == 1 && roots.front().path.filename() == "Minimal", "a parent replaces the folders it covers");
    store.scan_folder(child, true);
    require(store.catalog_roots().size() == 1, "a covered folder adds nothing");
    // "Minimal" is a prefix of "MinimalOther" but not its parent
    store.scan_folder(other, true);
    require(store.catalog_roots().size() == 2, "a sibling with a shared prefix is its own root");
    store.close();
}

void check_non_recursive_root_stays_shallow(const fs::path& fixture_dir, const fs::path& sqlite_dll, const fs::path& root) {
    const auto folder = root / "Shallow";
    fs::create_directories(folder / "Sub");
    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, folder / "Sub" / "deep.flp");

    catalog::CatalogStore store{sqlite_dll};
    store.open(root / "shallow.sqlite3");
    store.ensure_schema();
    store.scan_folder(folder, false);
    const auto stats = store.sync_catalog_roots();
    require(stats.files_seen == 0, "a folder scanned without subfolders stays that way");
    store.close();
}

// A broken file stays broken until it changes; reparsing it on every update would waste the sync
void check_sync_leaves_unchanged_failures_alone(const fs::path& sqlite_dll, const fs::path& root) {
    const auto folder = root / "Broken";
    fs::create_directories(folder);
    const auto project = folder / "broken.flp";
    { std::ofstream file(project, std::ios::binary); file << "not a project"; }

    catalog::CatalogStore store{sqlite_dll};
    store.open(root / "broken.sqlite3");
    store.ensure_schema();
    const auto first = store.scan_folder(folder, true);
    require(first.parse_errors == 1, "test file should fail to parse");
    auto stats = store.sync_catalog_roots();
    require(stats.parse_errors == 0 && stats.projects_skipped == 1, "an unchanged failure should be skipped");

    { std::ofstream file(project, std::ios::binary); file << "still not a project, but longer"; }
    stats = store.sync_catalog_roots();
    require(stats.parse_errors == 1, "a changed file gets another try");
    store.close();
}

void run_sql(const fs::path& sqlite_dll, const fs::path& database, const char* sql) {
    using Open = int (*)(const char*, void**);
    using Exec = int (*)(void*, const char*, void*, void*, char**);
    using Close = int (*)(void*);
    HMODULE library = LoadLibraryW(sqlite_dll.c_str());
    require(library != nullptr, "could not load sqlite");
    const auto open = reinterpret_cast<Open>(GetProcAddress(library, "sqlite3_open"));
    const auto exec = reinterpret_cast<Exec>(GetProcAddress(library, "sqlite3_exec"));
    const auto close = reinterpret_cast<Close>(GetProcAddress(library, "sqlite3_close"));
    void* connection = nullptr;
    require(open(reinterpret_cast<const char*>(database.u8string().c_str()), &connection) == 0, "could not open test database");
    const int result = exec(connection, sql, nullptr, nullptr, nullptr);
    close(connection);
    FreeLibrary(library);
    require(result == 0, "test SQL failed");
}

// Catalogs from before roots existed get theirs from where their projects are
void check_roots_seed_from_existing_projects(const fs::path& fixture_dir, const fs::path& sqlite_dll, const fs::path& root) {
    const auto database = root / "seed.sqlite3";
    const auto top = root / "Seed";
    const auto lone = root / "SeedLone";
    fs::create_directories(top / "Sub");
    fs::create_directories(lone);
    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, top / "a.flp");
    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, top / "Sub" / "b.flp");
    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, lone / "c.flp");

    catalog::CatalogStore store{sqlite_dll};
    store.open(database);
    store.ensure_schema();
    store.upsert_project(entry_for(top / "a.flp"));
    store.upsert_project(entry_for(top / "Sub" / "b.flp"));
    store.upsert_project(entry_for(lone / "c.flp"));
    store.close();

    run_sql(sqlite_dll, database, "DROP TABLE catalog_roots; DELETE FROM catalog_schema_migrations WHERE version = 15;");

    store.open(database);
    store.ensure_schema();
    const auto roots = store.catalog_roots();
    require(roots.size() == 2, "two separate trees: " + std::to_string(roots.size()));
    for (const auto& seeded : roots) {
        require(seeded.recursive == (seeded.path.filename() == "Seed"), "only a folder with cataloged subfolders is recursive");
    }
    store.close();
}

// The same project saved twice must not answer "what's similar" with itself
void check_midi_results_skip_copies(const fs::path& fixture_dir, const fs::path& sqlite_dll, const fs::path& root) {
    const auto folder = root / "MidiCopies";
    fs::create_directories(folder);
    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, folder / "take one.flp");
    fs::copy_file(fixture_dir / kFixtureWithMissingSamples, folder / "take two.flp");

    catalog::CatalogStore store{sqlite_dll};
    store.open(root / "midi_copies.sqlite3");
    store.ensure_schema();
    store.scan_folder(folder, true);

    catalog::MidiPatternQueryOptions query;
    query.page_size = 200;
    const auto patterns = store.query_midi_patterns(query);
    const auto source = std::find_if(patterns.rows.begin(), patterns.rows.end(), [](const auto& row) { return row.pattern.note_count >= 8; });
    require(source != patterns.rows.end(), "fixture should hold a pattern to search from");

    catalog::MidiSimilarityOptions options;
    options.pattern_row_id = source->id;
    options.limit = 250;
    const auto similar = store.find_similar_midi_patterns(options);
    require(similar.source_features_available, "patterns should be comparable right after a scan");
    for (const auto& row : similar.rows) {
        require(row.score < 99.999, "a copy of the source came back: " + row.row.pattern.pattern_name);
    }
    std::size_t per_project = 0;
    for (const auto& row : similar.rows) {
        per_project += row.row.group_key == similar.rows.front().row.group_key ? 1 : 0;
    }
    require(per_project <= 3, "one project shouldn't fill the list");
    store.close();
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: catalog_sync_test <fixture-dir> <sqlite3.dll>\n";
        return 2;
    }
    const fs::path fixture_dir = argv[1];
    const fs::path sqlite_dll = argv[2];
    const auto unique = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto root = fs::temp_directory_path() / ("session_atlas_sync_test_" + unique);
    fs::create_directories(root);
    int exit_code = 0;
    const auto run = [&](const char* name, const auto& check) {
        try {
            check();
        } catch (const std::exception& error) {
            std::cerr << "FAILED " << name << ": " << error.what() << "\n";
            exit_code = 1;
        }
    };
    run("rescan_survives_missing_samples", [&]() { check_rescan_survives_missing_samples(fixture_dir, sqlite_dll, root); });
    run("same_file_time", [&]() { check_same_file_time(); });
    run("file_time_uses_the_date_it_describes", [&]() { check_file_time_uses_the_date_it_describes(root); });
    run("clock_change_is_not_a_change", [&]() { check_clock_change_is_not_a_change(fixture_dir, sqlite_dll, root); });
    run("duplicate_spellings_merge_on_open", [&]() { check_duplicate_spellings_merge_on_open(fixture_dir, sqlite_dll, root); });
    run("sync_picks_up_new_files", [&]() { check_sync_picks_up_new_files(fixture_dir, sqlite_dll, root); });
    run("roots_stay_minimal", [&]() { check_roots_stay_minimal(sqlite_dll, root); });
    run("non_recursive_root_stays_shallow", [&]() { check_non_recursive_root_stays_shallow(fixture_dir, sqlite_dll, root); });
    run("sync_leaves_unchanged_failures_alone", [&]() { check_sync_leaves_unchanged_failures_alone(sqlite_dll, root); });
    run("roots_seed_from_existing_projects", [&]() { check_roots_seed_from_existing_projects(fixture_dir, sqlite_dll, root); });
    run("midi_results_skip_copies", [&]() { check_midi_results_skip_copies(fixture_dir, sqlite_dll, root); });
    if (exit_code == 0) {
        std::cout << "catalog sync tests passed\n";
    }
    std::error_code ignored;
    fs::remove_all(root, ignored);
    return exit_code;
}
