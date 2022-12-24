#include "catalog_builder.h"
#include "catalog_service.h"
#include "flp_parser.h"
#include "sqlite_store.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace catalog = session_atlas::catalog;
namespace flp = session_atlas::flp;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

flp::Metadata parse(const std::filesystem::path& path) {
    flp::ParseOptions options;
    options.keep_events = false;
    options.include_text_events = false;
    options.include_embedded_strings = false;
    options.include_plugin_details = false;
    options.include_note_names = false;
    return flp::parse_file(path, options);
}

catalog::ProjectCatalogEntry legacy_entry(const std::filesystem::path& path, const std::string& group_key) {
    catalog::ProjectCatalogEntry entry;
    entry.project.path = path.string();
    entry.project.file_name = path.filename().string();
    entry.project.folder = path.parent_path().string();
    entry.project.size = 1;
    entry.project.modified = "old";
    entry.project.sha256 = "old";
    entry.project.group_key = group_key;
    entry.project.group_name = group_key;
    entry.project.parsed_at = "old";
    entry.project.metadata_json = "{}";
    return entry;
}

void check_plugin_labels_ignore_aliases() {
    flp::Metadata metadata;
    metadata.path = "alias_fixture.flp";
    metadata.sha256 = "alias-fixture-sha";

    flp::PluginInfo native_plugin;
    native_plugin.internal_name = "FLEX";
    native_plugin.display_name = "drum main";
    metadata.plugins.push_back(std::move(native_plugin));

    flp::PluginInfo wrapped_path_plugin;
    wrapped_path_plugin.internal_name = "Fruity Wrapper";
    wrapped_path_plugin.display_name = "GTR-L";
    wrapped_path_plugin.plugin_path = "C:\\Program Files\\VstPlugins\\EZdrummer.dll";
    metadata.plugins.push_back(std::move(wrapped_path_plugin));

    flp::PluginInfo wrapped_named_plugin;
    wrapped_named_plugin.internal_name = "Fruity Wrapper";
    wrapped_named_plugin.display_name = "bass alias";
    wrapped_named_plugin.name = "Serum 2";
    wrapped_named_plugin.plugin_path = "C:\\Program Files\\Common Files\\VST3\\Serum2.vst3";
    metadata.plugins.push_back(std::move(wrapped_named_plugin));

    const auto entry = catalog::build_entry(metadata);
    require(entry.plugins.size() == 3, "synthetic plugin fixture should create three plugin rows");
    require(entry.plugins[0].plugin_name == "FLEX", "native plugin label should ignore channel alias");
    require(entry.plugins[1].plugin_name == "EZdrummer", "path fallback should ignore channel alias");
    require(entry.plugins[2].plugin_name == "Serum 2", "parsed VST name should beat channel alias");
}

void check_timestamp_metadata_does_not_group_unrelated_names() {
    flp::Metadata first;
    first.path = "DropLa - 04 - compo.flp";
    first.sha256 = "timestamp-fixture-a";
    first.project.created_on = "2024-05-01 12:00:00";
    first.project.created_on_delphi_days = 45413.5;

    flp::Metadata second = first;
    second.path = "KPIII - Warmpu_ReKP15.flp";
    second.sha256 = "timestamp-fixture-b";

    const auto left = catalog::build_entry(first);
    const auto right = catalog::build_entry(second);
    require(!left.project.group_key.starts_with("fl-origin-"), "timestamp should not become a family key");
    require(left.project.group_key != right.project.group_key, "same FL timestamp should not group unrelated projects");
}

}  // namespace

// A truncated project stays cataloged but must be listed as a scan error
void check_partial_parse_is_reported(const std::filesystem::path& fixture, const std::filesystem::path& sqlite_dll,
                                     const std::filesystem::path& root) {
    const auto folder = root / "Partial";
    const auto project = folder / "partial.flp";
    std::filesystem::create_directories(folder);
    std::filesystem::copy_file(fixture, project);
    const auto full_size = std::filesystem::file_size(project);
    std::filesystem::resize_file(project, full_size - 7);

    catalog::CatalogStore store{sqlite_dll};
    store.open(root / "partial.sqlite3");
    store.ensure_schema();
    const auto first = store.scan_folder(folder, true);
    require(first.projects_upserted == 1 && first.parse_errors == 0, "partial project should still be cataloged");
    const auto errors = store.load_scan_errors();
    require(errors.size() == 1 && errors.front().message.starts_with("Partially parsed: "),
            "partial project should be listed as partially parsed");

    std::filesystem::remove(project);
    std::filesystem::copy_file(fixture, project);
    const auto second = store.scan_folder(folder, true);
    require(second.projects_upserted == 1, "restored project should be rescanned");
    require(store.load_scan_errors().empty(), "clean rescan should clear the partial-parse entry");
    store.close();
}

// A relative scan root must still store absolute project paths
void check_scan_stores_absolute_paths(const std::filesystem::path& fixture, const std::filesystem::path& sqlite_dll,
                                      const std::filesystem::path& root) {
    const auto folder = root / "Relative";
    std::filesystem::create_directories(folder);
    std::filesystem::copy_file(fixture, folder / "relative.flp");
    const auto relative = std::filesystem::relative(folder, std::filesystem::current_path());
    require(!relative.empty() && relative.is_relative(), "test needs a relative scan root");

    catalog::CatalogStore store{sqlite_dll};
    store.open(root / "relative.sqlite3");
    store.ensure_schema();
    store.scan_folder(relative, true);
    catalog::CatalogQueryOptions query;
    query.page_size = 10;
    const auto groups = store.query_groups(query);
    require(groups.rows.size() == 1, "relative scan should catalog one project");
    require(std::filesystem::path(groups.rows.front().path).is_absolute(), "relative scan root stored a relative project path");
    store.close();
}

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: project_family_test <fixture-dir> <sqlite3.dll>\n";
        return 2;
    }

    const std::filesystem::path fixture_dir = argv[1];
    const std::vector<std::string> fixture_names{
        "og_project.flp",
        "og_projectdirectcopy.flp",
        "og_projectedited.flp",
        "og_project_2.flp",
    };
    const auto unique = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto root = std::filesystem::temp_directory_path() / ("session_atlas_family_test_" + unique);
    const auto project_dir = root / "Projects";
    const auto database = root / "catalog.sqlite3";

    try {
        check_plugin_labels_ignore_aliases();
        check_timestamp_metadata_does_not_group_unrelated_names();
        check_partial_parse_is_reported(fixture_dir / "og_project.flp", argv[2], root);
        check_scan_stores_absolute_paths(fixture_dir / "og_project.flp", argv[2], root);

        std::vector<catalog::ProjectCatalogEntry> entries;
        for (const auto& name : fixture_names) {
            const auto source = fixture_dir / name;
            const auto destination = project_dir / name;
            std::filesystem::create_directories(destination.parent_path());
            std::filesystem::copy_file(source, destination);
            entries.push_back(catalog::build_entry(parse(destination)));
        }

        const auto family_key = entries.front().project.group_key;
        require(!family_key.starts_with("fl-origin-"), "family key should not use FL timestamp origin");
        require(entries[1].project.group_key == family_key, "direct copy suffix should share the source family key");

        catalog::CatalogStore store{argv[2]};
        store.open(database);
        store.ensure_schema();
        const std::string legacy_key = "legacy og project";
        store.upsert_project(legacy_entry(project_dir / fixture_names.front(), legacy_key));
        store.save_user_state(catalog::UserStateRecord{
            .group_key = legacy_key,
            .favorite = true,
            .tags = "ancestry-test",
            .notes = "keep this state",
            .updated_at = "2026-06-10 14:00:00",
        });

        for (auto& entry : entries) {
            entry.project.group_key = family_key;
            entry.project.group_name = "og project";
            store.upsert_project(entry);
        }

        catalog::CatalogQueryOptions query;
        query.page_size = 50;
        const auto groups = store.query_groups(query);
        const auto family = std::find_if(groups.rows.begin(), groups.rows.end(), [&](const auto& row) {
            return row.group_key == family_key;
        });
        require(family != groups.rows.end(), "missing project family");
        require(family->file_count == fixture_names.size(), "project family should contain all four files");
        require(family->distinct_hash_count == 3, "direct copy should remain a duplicate inside the family");
        require(family->group_name == "og project", "family should keep the clean canonical name");

        const auto state = store.load_user_state(family_key);
        require(state.favorite && state.tags == "ancestry-test" && state.notes == "keep this state",
                "legacy family state should migrate to the current family key");

        store.close();

        catalog::CatalogService service(catalog::CatalogServiceConfig{
            .database_path = database,
            .sqlite_dll_path = argv[2],
            .sample_search_roots = {},
            .ensure_schema_on_open = false,
        });
        service.open();
        const auto history = service.load_project_versions(family_key);
        require(history.versions.size() == 3, "history should collapse the direct copy into one node");
        require(std::count_if(history.versions.begin(), history.versions.end(), [](const auto& version) {
                    return !version.duplicates.empty();
                }) == 1,
                "history should expose one duplicate node");
        require(std::all_of(history.versions.begin() + 1, history.versions.end(), [](const auto& version) {
                    return version.parent_project_id.has_value();
                }),
                "every non-root version should have an inferred parent");
        const auto comparison = service.compare_project_versions(history.versions.front().project_id,
                                                                  history.versions.back().project_id);
        require(comparison.has_value(), "fixture versions should produce a semantic comparison");
        require(!comparison->diff.identical, "edited fixture should differ from the original");
        require(comparison->diff.summary.added + comparison->diff.summary.removed
                    + comparison->diff.summary.modified + comparison->diff.summary.moved
                    > 0,
                "edited fixture should report semantic changes");
        service.close();

        std::filesystem::remove_all(root);
        std::cout << "project family ancestry tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::error_code cleanup_error;
        std::filesystem::remove_all(root, cleanup_error);
        std::cerr << error.what() << '\n';
        return 1;
    }
}
