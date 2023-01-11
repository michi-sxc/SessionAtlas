#pragma once

#include "catalog_actions.h"
#include "playlist_preview.h"
#include "sqlite_store.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace session_atlas::catalog {

struct CatalogServiceConfig {
    std::filesystem::path database_path;
    std::filesystem::path sqlite_dll_path;
    std::vector<std::filesystem::path> sample_search_roots;
    bool ensure_schema_on_open = true;
};

struct ScanRequest {
    std::filesystem::path folder;
    bool recursive = false;
    ScanProgressCallback progress_callback;
};

struct CatalogExportRequest {
    CatalogQueryOptions options;
    std::vector<std::string> group_keys;
    std::filesystem::path output_path;
};

struct MidiCatalogExportRequest {
    std::int64_t pattern_row_id = 0;
    std::filesystem::path output_path;
    std::optional<std::uint16_t> source_channel;
};

struct CatalogExportResult {
    bool ok = false;
    std::string action;
    std::string format;
    std::string target;
    std::size_t rows_exported = 0;
    std::uintmax_t bytes_written = 0;
    std::string message;
};

enum class CatalogJobKind {
    Scan,
    RefreshHealthProject,
    RefreshHealthGroup,
    RefreshHealthAll,
    RescanChanged,
    SyncRoots,
    BuildMidiFeatures,
    BuildSampleFeatures,
    PruneDeleted,
    OptimizeDatabase,
    VacuumDatabase,
};

struct CatalogJobRequest {
    CatalogJobKind kind = CatalogJobKind::Scan;
    ScanRequest scan;
    std::int64_t project_id = 0;
    std::string group_key;
};

struct CatalogJobSnapshot {
    std::uint64_t job_id = 0;
    CatalogJobKind kind = CatalogJobKind::Scan;
    std::string kind_name;
    bool exists = false;
    bool active = false;
    bool finished = false;
    bool cancel_requested = false;
    ScanProgress progress;
    ScanStats scan_stats;
    HealthRefreshResult health_result;
    CatalogMaintenanceResult maintenance_result;
    std::string status;
    std::string error;
};

class CatalogService {
public:
    explicit CatalogService(CatalogServiceConfig config);
    ~CatalogService();

    CatalogService(const CatalogService&) = delete;
    CatalogService& operator=(const CatalogService&) = delete;

    CatalogService(CatalogService&&) noexcept;
    CatalogService& operator=(CatalogService&&) noexcept;

    const CatalogServiceConfig& config() const noexcept;
    void set_sample_search_roots(std::vector<std::filesystem::path> roots);

    void open();
    void close();
    void ensure_schema();

    ScanStats scan(const ScanRequest& request);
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
    std::optional<session_atlas::flp::PlaylistPreview> load_playlist_preview(const std::string& group_key);
    std::optional<PlaylistPreviewContext> load_playlist_preview_context(const std::string& group_key);
    ProjectHistory load_project_versions(const std::string& group_key);
    std::optional<ProjectSnapshot> load_project_snapshot(std::int64_t project_id);
    std::optional<ProjectComparison> compare_project_versions(std::int64_t before_project_id, std::int64_t after_project_id);
    HealthIssueQueryResult query_health_issues(const HealthIssueQueryOptions& options);
    HealthRefreshResult refresh_health_for_project(std::int64_t project_id);
    HealthRefreshResult refresh_health_for_group(const std::string& group_key);
    HealthRefreshResult refresh_health_for_all(ScanProgressCallback progress_callback = {});
    CatalogMaintenanceStatus load_maintenance_status();
    CatalogMaintenanceResult optimize_database();
    CatalogMaintenanceResult vacuum_database();
    CatalogMaintenanceResult prune_deleted_projects();
    CatalogMaintenanceResult rescan_changed_projects(ScanProgressCallback progress_callback = {});
    std::vector<CatalogRoot> catalog_roots();
    CatalogMaintenanceResult build_midi_features(ScanProgressCallback progress_callback = {});
    CatalogMaintenanceResult build_sample_features(ScanProgressCallback progress_callback = {});
    std::optional<GroupDetail> load_group_detail(const std::string& group_key);
    std::vector<ScanErrorRecord> load_scan_errors(std::size_t limit = 300);
    UserStateRecord load_user_state(const std::string& group_key);
    void save_user_state(const UserStateRecord& state);

    FileActionResult open_project(const std::string& group_key);
    FileActionResult reveal_project(const std::string& group_key);
    FileActionResult open_file_path(const std::filesystem::path& path);
    FileActionResult reveal_file_path(const std::filesystem::path& path);
    FileActionResult copy_path_text(const std::string& text);
    CatalogExportResult export_groups_json(const CatalogExportRequest& request);
    CatalogExportResult export_groups_csv(const CatalogExportRequest& request);
    CatalogExportResult export_midi_pattern(const MidiCatalogExportRequest& request);
    FileActionResult reveal_midi_pattern_export(const MidiCatalogExportRequest& request);

    std::uint64_t start_catalog_job(CatalogJobRequest request);
    CatalogJobSnapshot catalog_job_snapshot(std::uint64_t job_id) const;
    CatalogJobSnapshot latest_catalog_job_snapshot() const;
    bool cancel_catalog_job(std::uint64_t job_id);

    std::uint64_t start_scan_job(ScanRequest request);
    ScanJobSnapshot scan_job_snapshot(std::uint64_t job_id) const;
    ScanJobSnapshot latest_scan_job_snapshot() const;
    bool cancel_scan_job(std::uint64_t job_id);

private:
    class JobManager;
    CatalogServiceConfig config_;
    std::unique_ptr<CatalogStore> store_;
    std::unique_ptr<JobManager> jobs_;
};

}  // namespace session_atlas::catalog
