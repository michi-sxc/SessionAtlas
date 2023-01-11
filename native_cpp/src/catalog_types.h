#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace session_atlas::catalog {

struct ProjectRecord {
    std::string path;
    std::string file_name;
    std::string folder;
    std::uintmax_t size = 0;
    std::string modified;
    std::string created_fs;
    std::string sha256;
    std::string group_key;
    std::string group_name;
    std::string duplicate_reason;
    std::string parsed_at;
    std::string parse_error;
    std::string fl_version;
    std::optional<std::uint32_t> fl_build;
    std::string title;
    std::string comments;
    std::string genre;
    std::string artists;
    std::string created_on;
    std::optional<double> time_spent_seconds;
    std::optional<double> tempo_bpm;
    std::string key_signature;
    std::string time_signature_summary;
    std::uint16_t channel_count = 0;
    std::uint16_t ppq = 0;
    std::size_t plugin_count = 0;
    std::size_t sample_count = 0;
    std::size_t plugin_path_count = 0;
    std::size_t text_event_count = 0;
    std::size_t event_count = 0;
    std::size_t unique_event_ids = 0;
    std::string metadata_json;
};

struct PluginRecord {
    std::string plugin_name;
    std::string plugin_path;
    std::string vendor;
};

struct SampleRecord {
    std::string sample_path;
    std::optional<double> tempo_min_bpm;
    std::optional<double> tempo_max_bpm;
};

struct SampleKeyRecord {
    std::string sample_path;
    std::string key_signature;
};

struct TimeSignatureRecord {
    std::string signature;
};

struct HealthRecord {
    std::string checked_at;
    std::size_t checked_sample_count = 0;
    std::size_t missing_sample_count = 0;
    std::size_t unresolved_sample_count = 0;
    std::size_t deferred_sample_count = 0;
    std::size_t checked_plugin_path_count = 0;
    std::size_t missing_plugin_path_count = 0;
    std::size_t unresolved_plugin_path_count = 0;
    std::size_t deferred_plugin_path_count = 0;
};

struct HealthItemRecord {
    std::string kind;
    std::string label;
    std::string path;
    bool exists_on_disk = false;
    std::string resolved_path;
    std::string status;
    std::string reason;
};

struct MidiPatternRecord {
    std::uint32_t pattern_id = 0;
    std::string pattern_name;
    std::optional<double> tempo_bpm;
    std::uint16_t ppq = 0;
    std::string key_signature;
    std::string key_root;
    std::string key_mode;
    double key_confidence = 0.0;
    std::size_t note_count = 0;
    std::size_t channel_count = 0;
    std::uint32_t duration_ticks = 0;
    double duration_beats = 0.0;
    std::optional<std::uint16_t> pitch_min;
    std::optional<std::uint16_t> pitch_max;
    std::string notes_json;
    std::string channels_json;
    std::uint32_t feature_version = 0;
    std::vector<std::uint8_t> feature_blob;
};

struct ProjectCatalogEntry {
    ProjectRecord project;
    std::vector<PluginRecord> plugins;
    std::vector<SampleRecord> samples;
    std::vector<SampleKeyRecord> sample_keys;
    std::vector<TimeSignatureRecord> time_signatures;
    std::vector<MidiPatternRecord> midi_patterns;
};

struct ScanTimingStats {
    std::uint64_t total_us = 0;
    std::uint64_t discover_us = 0;
    std::uint64_t cache_check_us = 0;
    std::uint64_t parse_us = 0;
    std::uint64_t build_entry_us = 0;
    std::uint64_t health_us = 0;
    std::uint64_t db_write_us = 0;
    std::uint64_t error_write_us = 0;
};

struct ScanStats {
    std::size_t files_seen = 0;
    std::size_t projects_upserted = 0;
    std::size_t projects_skipped = 0;
    std::size_t parse_errors = 0;
    ScanTimingStats timing;
    std::filesystem::path log_path;
    bool cancelled = false;
};

// A folder the catalog follows: scanned once, kept up to date afterwards
struct CatalogRoot {
    std::filesystem::path path;
    bool recursive = true;
};

struct ScanFolderOptions {
    bool write_log = true;
    bool retry_failed = true;
    bool record_root = true;
};

struct ScanProgress {
    std::size_t total_files = 0;
    std::size_t files_seen = 0;
    std::size_t projects_upserted = 0;
    std::size_t projects_skipped = 0;
    std::size_t parse_errors = 0;
    std::filesystem::path current_path;
    std::string phase;
    std::string message;
};

using ScanProgressCallback = std::function<bool(const ScanProgress&)>;

struct ScanErrorRecord {
    std::int64_t id = 0;
    std::string created_at;
    std::string path;
    std::string message;
};

struct UserStateRecord {
    std::string group_key;
    bool favorite = false;
    bool ignored = false;
    std::string tags;
    std::string notes;
    std::string updated_at;
};

struct ScanJobSnapshot {
    std::uint64_t job_id = 0;
    bool exists = false;
    bool active = false;
    bool finished = false;
    bool cancel_requested = false;
    ScanStats stats;
    ScanProgress progress;
    std::string status;
    std::string error;
};

struct UsageRecord {
    std::string name;
    std::size_t count = 0;
};

struct IntegerUsageRecord {
    int value = 0;
    std::size_t count = 0;
};

struct DoubleBucketRecord {
    double start = 0.0;
    double end = 0.0;
    std::size_t count = 0;
};

struct HealthSummary {
    std::size_t projects = 0;
    std::size_t checked = 0;
    std::size_t checked_samples = 0;
    std::size_t missing_samples = 0;
    std::size_t unresolved_samples = 0;
    std::size_t deferred_samples = 0;
    std::size_t checked_plugin_paths = 0;
    std::size_t missing_plugin_paths = 0;
    std::size_t unresolved_plugin_paths = 0;
    std::size_t deferred_plugin_paths = 0;
    std::string checked_at;
};

struct HealthIssueQueryOptions {
    std::size_t page = 0;
    std::size_t page_size = 50;
    std::string search;
    std::string kind;
    std::string status = "issues";
};

struct HealthIssueRow {
    std::int64_t project_id = 0;
    std::string group_key;
    std::string group_name;
    std::string file_name;
    std::string kind;
    std::string label;
    std::string path;
    bool exists_on_disk = false;
    std::string resolved_path;
    std::string status;
    std::string reason;
};

struct HealthIssueQueryResult {
    std::vector<HealthIssueRow> rows;
    std::size_t total_issues = 0;
    std::size_t page_count = 0;
};

struct HealthRefreshResult {
    std::size_t projects_checked = 0;
    std::size_t checked_samples = 0;
    std::size_t missing_samples = 0;
    std::size_t unresolved_samples = 0;
    std::size_t deferred_samples = 0;
    std::size_t checked_plugin_paths = 0;
    std::size_t missing_plugin_paths = 0;
    std::size_t unresolved_plugin_paths = 0;
    std::size_t deferred_plugin_paths = 0;
    bool cancelled = false;
};

struct SchemaMigrationRecord {
    int version = 0;
    std::string name;
    std::string applied_at;
};

struct CatalogMaintenanceStatus {
    int schema_version = 0;
    int latest_schema_version = 0;
    std::size_t projects = 0;
    std::size_t missing_files = 0;
    std::size_t changed_files = 0;
    std::vector<SchemaMigrationRecord> migrations;
};

struct CatalogMaintenanceResult {
    bool ok = true;
    bool cancelled = false;
    std::string action;
    std::size_t projects_checked = 0;
    std::size_t projects_pruned = 0;
    std::size_t projects_rescanned = 0;
    std::size_t changed_files = 0;
    std::size_t parse_errors = 0;
    std::size_t patterns_updated = 0;
    std::size_t samples_checked = 0;
    std::size_t samples_updated = 0;
    std::string message;
};

struct CatalogStats {
    std::size_t groups = 0;
    std::size_t files = 0;
    std::size_t variant_files = 0;
    std::size_t duplicates = 0;
    std::size_t exact_duplicate_files = 0;
    std::size_t samples = 0;
    std::size_t sample_refs = 0;
    std::size_t plugin_paths = 0;
    std::size_t plugin_names = 0;
    std::size_t plugin_instances = 0;
    std::size_t midi_patterns = 0;
    std::size_t midi_projects = 0;
    std::size_t midi_notes = 0;
    std::size_t versions = 0;
    std::size_t timed_projects = 0;
    std::uintmax_t canonical_size = 0;
    std::uintmax_t physical_size = 0;
    double canonical_time_seconds = 0.0;
    double avg_time_seconds = 0.0;
    double max_time_seconds = 0.0;
    double avg_plugins = 0.0;
    double avg_samples = 0.0;
    std::size_t errors = 0;
};

struct CatalogLookups {
    std::vector<UsageRecord> plugins;
    std::vector<UsageRecord> vendors;
    std::vector<UsageRecord> samples;
    std::vector<UsageRecord> versions;
    std::vector<UsageRecord> keys;
    std::vector<UsageRecord> time_signatures;
    std::vector<UsageRecord> tags;
    std::vector<IntegerUsageRecord> fl_majors;
    std::vector<IntegerUsageRecord> years;
};

struct CatalogAnalytics {
    std::vector<UsageRecord> plugins;
    std::vector<UsageRecord> vendors;
    std::vector<UsageRecord> samples;
    std::vector<UsageRecord> versions;
    std::vector<IntegerUsageRecord> yearly_activity;
    std::vector<DoubleBucketRecord> tempo_histogram;
    std::vector<UsageRecord> time_projects;
    std::vector<UsageRecord> time_years;
    HealthSummary health;
};

struct CatalogQueryOptions {
    std::size_t page = 0;
    std::size_t page_size = 50;
    std::string search;
    std::string plugin;
    std::string vendor;
    std::string key_signature;
    std::string time_signature;
    std::string tag;
    std::string sort = "latest_modified";
    bool descending = true;
    std::optional<int> fl_major;
    std::optional<int> year;
    std::optional<double> tempo_min;
    std::optional<double> tempo_max;
    bool has_comments = false;
    bool has_missing_samples = false;
    bool hide_ignored = false;
    bool favorite_only = false;
    bool ignored_only = false;
    bool has_midi = false;
};

struct SampleQueryOptions {
    std::size_t page = 0;
    std::size_t page_size = 50;
    std::string search;
    std::string extension;
    std::string status;
    std::string key_signature;
    std::string sort = "latest_modified";
    bool descending = true;
    std::optional<std::size_t> min_projects;
    std::optional<double> tempo_min;
    std::optional<double> tempo_max;
};

struct SampleRow {
    std::string sample_key;
    std::string sample_path;
    std::size_t reference_count = 0;
    std::size_t project_files = 0;
    std::size_t project_families = 0;
    std::string latest_modified;
    std::string key_signatures;
    std::optional<double> tempo_min_bpm;
    std::optional<double> tempo_max_bpm;
    std::optional<double> duration_ms;
    std::size_t found_count = 0;
    std::size_t missing_count = 0;
    std::size_t unresolved_count = 0;
    std::string resolved_path;
    std::optional<double> similarity_score;
    std::size_t similarity_cooccurrence_projects = 0;
};

struct SampleQueryResult {
    std::vector<SampleRow> rows;
    std::size_t total_samples = 0;
    std::size_t page_count = 0;
};

struct SampleLibraryStats {
    std::size_t references = 0;
    std::size_t samples = 0;
    std::size_t project_files = 0;
    std::size_t project_families = 0;
    std::size_t found = 0;
};

struct SampleSimilarityOptions {
    std::string sample_key;
    std::size_t limit = 100;
    double minimum_score = 8.0;
};

struct SampleSimilarityRow {
    SampleRow row;
    double score = 0.0;
    std::size_t cooccurrence_projects = 0;
    std::optional<double> acoustic_score;
};

struct SampleSimilarityResult {
    std::vector<SampleSimilarityRow> rows;
    std::size_t candidates_scored = 0;
    std::size_t acoustic_candidates_scored = 0;
    std::size_t acoustic_features_analyzed = 0;
    bool source_available = false;
};

struct SampleSourceProject {
    std::string group_key;
    std::string group_name;
    std::string file_name;
    std::string path;
    std::string folder;
    std::string modified;
    std::string fl_version;
    std::optional<double> tempo_bpm;
    std::size_t file_count = 0;
    std::size_t reference_count = 0;
};

struct SampleResolution {
    std::string sample_path;
    std::string status = "unchecked";
    bool exists_on_disk = false;
    std::string resolved_path;
    std::string reason;
};

struct MidiPatternQueryOptions {
    std::size_t page = 0;
    std::size_t page_size = 50;
    std::string search;
    std::string key_signature;
    std::string sort = "latest_modified";
    bool descending = true;
    std::optional<double> tempo_min;
    std::optional<double> tempo_max;
    std::optional<std::size_t> min_notes;
};

struct MidiPatternRow {
    std::int64_t id = 0;
    std::int64_t project_id = 0;
    MidiPatternRecord pattern;
    std::string group_key;
    std::string group_name;
    std::string file_name;
    std::string path;
    std::string modified;
    std::string fl_version;
    std::string updated_at;
    std::optional<double> similarity_score;
    std::optional<int> similarity_semitone_shift;
};

struct MidiPatternQueryResult {
    std::vector<MidiPatternRow> rows;
    std::size_t total_patterns = 0;
    std::size_t page_count = 0;
};

struct MidiLibraryStats {
    std::size_t patterns = 0;
    std::size_t projects = 0;
    std::size_t notes = 0;
    std::size_t keys = 0;
    std::size_t similarity_features = 0;
};

struct MidiSimilarityOptions {
    std::int64_t pattern_row_id = 0;
    std::size_t limit = 50;
    bool ignore_key = true;
};

struct MidiSimilarityRow {
    MidiPatternRow row;
    double score = 0.0;
    int semitone_shift = 0;
};

struct MidiSimilarityResult {
    std::vector<MidiSimilarityRow> rows;
    std::size_t candidates_scored = 0;
    std::size_t unavailable_patterns = 0;
    bool source_features_available = false;
};

struct GroupRow {
    std::int64_t project_id = 0;
    std::string group_key;
    std::string group_name;
    std::string path;
    std::string folder;
    std::string file_name;
    std::string modified;
    std::string created_on;
    std::string fl_version;
    std::optional<double> tempo_bpm;
    std::string key_signature;
    std::string time_signature_summary;
    std::optional<double> time_spent_seconds;
    std::uint16_t channel_count = 0;
    std::uint16_t ppq = 0;
    std::size_t sample_count = 0;
    std::size_t plugin_count = 0;
    std::size_t file_count = 0;
    std::size_t distinct_hash_count = 0;
    std::uintmax_t size = 0;
    HealthRecord health;
    UserStateRecord user_state;
};

struct GroupQueryResult {
    std::vector<GroupRow> rows;
    std::size_t total_groups = 0;
    std::size_t page_count = 0;
};

struct GroupDetail {
    std::string group_key;
    std::int64_t representative_project_id = 0;
    ProjectRecord representative;
    std::vector<ProjectRecord> files;
    std::vector<PluginRecord> plugins;
    std::vector<SampleRecord> samples;
    HealthRecord health;
    std::vector<HealthItemRecord> health_items;
    UserStateRecord user_state;
    std::vector<MidiPatternRecord> midi_patterns;
};

struct PlaylistPreviewContext {
    std::string representative_path;
    std::vector<HealthItemRecord> health_items;
};

}  // namespace session_atlas::catalog
