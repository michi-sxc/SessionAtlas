#pragma once

#include "catalog_types.h"
#include "project_history.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace session_atlas::catalog {

class CatalogStore {
public:
    explicit CatalogStore(std::filesystem::path sqlite_dll_path = {});
    ~CatalogStore();

    CatalogStore(const CatalogStore&) = delete;
    CatalogStore& operator=(const CatalogStore&) = delete;

    void open(const std::filesystem::path& database_path);
    void close();
    void set_sample_search_roots(std::vector<std::filesystem::path> roots);
    void ensure_schema();
    void upsert_project(const ProjectCatalogEntry& entry);
    ScanStats scan_folder(const std::filesystem::path& folder, bool recursive, ScanProgressCallback progress_callback = {}, ScanFolderOptions options = {});
    std::vector<CatalogRoot> catalog_roots();
    ScanStats sync_catalog_roots(ScanProgressCallback progress_callback = {});
    GroupQueryResult query_groups(const CatalogQueryOptions& options);
    CatalogStats load_stats();
    CatalogLookups load_lookups(std::size_t limit = 200);
    CatalogAnalytics load_analytics(std::size_t limit = 24, double tempo_bucket_size = 5.0);
    SampleLibraryStats load_sample_library_stats();
    SampleQueryResult query_samples(const SampleQueryOptions& options);
    std::vector<SampleRow> hydrate_sample_rows(std::vector<SampleRow> rows, std::function<bool()> cancellation_requested = {});
    SampleSimilarityResult find_similar_samples(const SampleSimilarityOptions& options);
    std::vector<SampleSourceProject> load_sample_source_projects(const std::string& sample_path, std::size_t limit = 240);
    SampleResolution load_sample_resolution(const std::string& sample_path);
    MidiLibraryStats load_midi_library_stats();
    MidiPatternQueryResult query_midi_patterns(const MidiPatternQueryOptions& options);
    MidiSimilarityResult find_similar_midi_patterns(const MidiSimilarityOptions& options);
    std::optional<MidiPatternRow> load_midi_pattern_detail(std::int64_t pattern_row_id);
    HealthIssueQueryResult query_health_issues(const HealthIssueQueryOptions& options);
    HealthRefreshResult refresh_health_for_project(std::int64_t project_id, ScanProgressCallback progress_callback = {});
    HealthRefreshResult refresh_health_for_group(const std::string& group_key, ScanProgressCallback progress_callback = {});
    HealthRefreshResult refresh_health_for_all(ScanProgressCallback progress_callback = {});
    CatalogMaintenanceStatus load_maintenance_status();
    CatalogMaintenanceResult optimize_database();
    CatalogMaintenanceResult vacuum_database();
    CatalogMaintenanceResult prune_deleted_projects();
    CatalogMaintenanceResult rescan_changed_projects(ScanProgressCallback progress_callback = {});
    CatalogMaintenanceResult build_midi_features(ScanProgressCallback progress_callback = {});
    CatalogMaintenanceResult build_sample_features(ScanProgressCallback progress_callback = {});
    std::optional<GroupDetail> load_group_detail(const std::string& group_key);
    std::optional<PlaylistPreviewContext> load_playlist_preview_context(const std::string& group_key);
    ProjectHistory load_project_history(const std::string& group_key);
    std::optional<ProjectSnapshot> load_project_snapshot_source(std::int64_t project_id);
    std::optional<std::string> load_project_snapshot_cache(const std::string& sha256, int parser_schema_version);
    std::optional<std::string> load_project_diff_cache(const std::string& left_sha256, const std::string& right_sha256, int diff_schema_version);
    void save_project_snapshot_cache(const std::string& sha256, int parser_schema_version, const std::string& payload);
    void save_project_diff_cache(const std::string& left_sha256, const std::string& right_sha256, int diff_schema_version, const std::string& payload);
    std::vector<ScanErrorRecord> load_scan_errors(std::size_t limit = 300);
    UserStateRecord load_user_state(const std::string& group_key);
    void save_user_state(const UserStateRecord& state);

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace session_atlas::catalog
