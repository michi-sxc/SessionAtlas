#include "catalog_service.h"

#include "catalog_builder.h"
#include "demo_limits.h"
#include "flp_parser.h"
#include "flp_utils.h"
#include "json_writer.h"
#include "midi_export.h"

#include <atomic>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace session_atlas::catalog {
namespace {

struct MidiNotesCacheEntry {
    std::uintmax_t file_size = 0;
    std::int64_t write_stamp = 0;
    std::unordered_map<std::uint32_t, MidiPatternRecord> patterns_by_id;
};

std::filesystem::path path_from_utf8(const std::string& value) {
    std::u8string text;
    text.reserve(value.size());
    for (const unsigned char ch : value) {
        text.push_back(static_cast<char8_t>(ch));
    }
    return std::filesystem::path(text);
}

template <typename T>
void optional_json(std::ostringstream& output, const std::optional<T>& value) {
    if (value) {
        output << *value;
    } else {
        output << "null";
    }
}

void append_json_number(std::ostringstream& output, double value) {
    const auto old_precision = output.precision();
    output << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
    output.precision(old_precision);
}

void optional_json(std::ostringstream& output, const std::optional<double>& value) {
    if (value) {
        append_json_number(output, *value);
    } else {
        output << "null";
    }
}

void append_health(std::ostringstream& output, const HealthRecord& health) {
    output << "{\"checked_at\":" << quote(health.checked_at)
           << ",\"checked_sample_count\":" << health.checked_sample_count
           << ",\"missing_sample_count\":" << health.missing_sample_count
           << ",\"unresolved_sample_count\":" << health.unresolved_sample_count
           << ",\"deferred_sample_count\":" << health.deferred_sample_count
           << ",\"checked_plugin_path_count\":" << health.checked_plugin_path_count
           << ",\"missing_plugin_path_count\":" << health.missing_plugin_path_count
           << ",\"unresolved_plugin_path_count\":" << health.unresolved_plugin_path_count
           << ",\"deferred_plugin_path_count\":" << health.deferred_plugin_path_count
           << "}";
}

void append_user_state(std::ostringstream& output, const UserStateRecord& state) {
    output << "{\"group_key\":" << quote(state.group_key)
           << ",\"favorite\":" << (state.favorite ? "true" : "false")
           << ",\"ignored\":" << (state.ignored ? "true" : "false")
           << ",\"tags\":" << quote(state.tags)
           << ",\"notes\":" << quote(state.notes)
           << ",\"updated_at\":" << quote(state.updated_at)
           << "}";
}

void append_group_row(std::ostringstream& output, const GroupRow& row) {
    output << "{\"project_id\":" << row.project_id
           << ",\"group_key\":" << quote(row.group_key)
           << ",\"group_name\":" << quote(row.group_name)
           << ",\"path\":" << quote(row.path)
           << ",\"folder\":" << quote(row.folder)
           << ",\"file_name\":" << quote(row.file_name)
           << ",\"modified\":" << quote(row.modified)
           << ",\"created_on\":" << quote(row.created_on)
           << ",\"fl_version\":" << quote(row.fl_version)
           << ",\"tempo_bpm\":";
    optional_json(output, row.tempo_bpm);
    output << ",\"time_spent_seconds\":";
    optional_json(output, row.time_spent_seconds);
    output << ",\"key_signature\":" << quote(row.key_signature)
           << ",\"time_signature_summary\":" << quote(row.time_signature_summary)
           << ",\"channel_count\":" << row.channel_count
           << ",\"ppq\":" << row.ppq
           << ",\"sample_count\":" << row.sample_count
           << ",\"plugin_count\":" << row.plugin_count
           << ",\"file_count\":" << row.file_count
           << ",\"distinct_hash_count\":" << row.distinct_hash_count
           << ",\"size\":" << row.size
           << ",\"health\":";
    append_health(output, row.health);
    output << ",\"user_state\":";
    append_user_state(output, row.user_state);
    output << "}";
}

std::string csv_cell(const std::string& value) {
    if (value.find_first_of("\",\r\n") == std::string::npos) {
        return value;
    }
    std::string output = "\"";
    for (const auto ch : value) {
        if (ch == '"') {
            output += "\"\"";
        } else {
            output.push_back(ch);
        }
    }
    output += "\"";
    return output;
}

void write_text_file(const std::filesystem::path& path, const std::string& content) {
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path());
    }
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        throw std::runtime_error("could not open export file");
    }
    output << content;
}

std::uintmax_t file_size_or_zero(const std::filesystem::path& path) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    return error ? 0 : size;
}

std::string duration_text(const std::optional<double>& seconds) {
    if (!seconds) {
        return {};
    }
    const auto total_seconds = static_cast<long long>(*seconds + 0.5);
    const auto hours = total_seconds / 3600;
    const auto minutes = (total_seconds % 3600) / 60;
    const auto secs = total_seconds % 60;
    std::ostringstream output;
    output << hours << ":"
           << std::setw(2) << std::setfill('0') << minutes << ":"
           << std::setw(2) << std::setfill('0') << secs;
    return output.str();
}

std::vector<GroupRow> load_export_rows(CatalogService& service, const CatalogExportRequest& request) {
    std::vector<GroupRow> rows;
    std::unordered_set<std::string> selected(request.group_keys.begin(), request.group_keys.end());
    auto options = request.options;
    options.page = 0;
    options.page_size = demo::limit_projects(500);
    while (true) {
        const auto page = service.query_groups(options);
        for (const auto& row : page.rows) {
            if (selected.empty() || selected.contains(row.group_key)) {
                rows.push_back(row);
                if (demo::enabled && rows.size() >= demo::project_limit) {
                    return rows;
                }
            }
        }
        if (options.page + 1 >= page.page_count || page.rows.empty()) {
            break;
        }
        ++options.page;
    }
    return rows;
}

std::string export_rows_json(const std::vector<GroupRow>& rows) {
    std::ostringstream output;
    output << "[";
    for (std::size_t index = 0; index < rows.size(); ++index) {
        if (index) {
            output << ",";
        }
        append_group_row(output, rows[index]);
    }
    output << "]\n";
    return output.str();
}

std::string export_rows_csv(const std::vector<GroupRow>& rows) {
    std::ostringstream output;
    output << "group_key,project,latest_file,path,modified,created_on,time_spent_seconds,time_spent,fl_version,tempo_bpm,key_signature,time_signatures,samples,plugins,files,health_issues,favorite,ignored,tags\n";
    for (const auto& row : rows) {
        const auto health_issues = row.health.missing_sample_count + row.health.missing_plugin_path_count;
        output << csv_cell(row.group_key) << ","
               << csv_cell(row.group_name) << ","
               << csv_cell(row.file_name) << ","
               << csv_cell(row.path) << ","
               << csv_cell(row.modified) << ","
               << csv_cell(row.created_on) << ",";
        if (row.time_spent_seconds) {
            append_json_number(output, *row.time_spent_seconds);
        }
        output << ","
               << csv_cell(duration_text(row.time_spent_seconds)) << ","
               << csv_cell(row.fl_version) << ",";
        if (row.tempo_bpm) {
            append_json_number(output, *row.tempo_bpm);
        }
        output << ","
               << csv_cell(row.key_signature) << ","
               << csv_cell(row.time_signature_summary) << ","
               << row.sample_count << ","
               << row.plugin_count << ","
               << row.file_count << ","
               << health_issues << ","
               << (row.user_state.favorite ? 1 : 0) << ","
               << (row.user_state.ignored ? 1 : 0) << ","
               << csv_cell(row.user_state.tags) << "\n";
    }
    return output.str();
}

bool pattern_has_source_channel(const flp::MidiPattern& pattern, std::uint16_t source_channel) {
    for (const auto& note : pattern.notes) {
        if (note.channel == source_channel) {
            return true;
        }
    }
    return false;
}

std::int64_t file_write_stamp(const std::filesystem::path& path) {
    try {
        return static_cast<std::int64_t>(std::filesystem::last_write_time(path).time_since_epoch().count());
    } catch (...) {
        return 0;
    }
}

std::uintmax_t file_size_stamp(const std::filesystem::path& path) {
    try {
        return std::filesystem::file_size(path);
    } catch (...) {
        return 0;
    }
}

bool enrich_midi_pattern_notes(MidiPatternRow& row) {
    if (row.path.empty() || row.pattern.note_count == 0) {
        return false;
    }
    if (!row.pattern.notes_json.empty() && row.pattern.notes_json != "[]") {
        return true;
    }

    // Detail views reparse lazily; cache by file stamp to avoid repeat work
    static std::mutex cache_mutex;
    static std::unordered_map<std::string, MidiNotesCacheEntry> cache;

    const auto project_path = path_from_utf8(row.path);
    const auto file_size = file_size_stamp(project_path);
    const auto write_stamp = file_write_stamp(project_path);

    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        const auto cached = cache.find(row.path);
        if (cached != cache.end()
            && cached->second.file_size == file_size
            && cached->second.write_stamp == write_stamp) {
            const auto pattern = cached->second.patterns_by_id.find(row.pattern.pattern_id);
            if (pattern != cached->second.patterns_by_id.end()) {
                row.pattern = pattern->second;
                return true;
            }
            return false;
        }
    }

    MidiNotesCacheEntry entry;
    entry.file_size = file_size;
    entry.write_stamp = write_stamp;
    try {
        flp::ParseOptions parse_options;
        parse_options.keep_events = false;
        parse_options.include_text_events = false;
        parse_options.include_embedded_strings = false;
        parse_options.include_plugin_details = false;
        parse_options.include_note_names = false;
        const auto metadata = flp::parse_file(project_path, parse_options);
        BuildEntryOptions options;
        options.include_midi_note_json = true;
        const auto built_entry = build_entry(metadata, options);
        for (const auto& pattern : built_entry.midi_patterns) {
            entry.patterns_by_id.emplace(pattern.pattern_id, pattern);
        }
    } catch (...) {
        return false;
    }

    const auto pattern = entry.patterns_by_id.find(row.pattern.pattern_id);
    {
        std::lock_guard<std::mutex> lock(cache_mutex);
        if (cache.size() > 64) {
            cache.clear();
        }
        cache[row.path] = entry;
    }
    if (pattern == entry.patterns_by_id.end()) {
        return false;
    }
    row.pattern = pattern->second;
    return true;
}

CatalogExportResult export_text_file(const CatalogExportRequest& request, const std::vector<GroupRow>& rows, const std::string& content, const std::string& format, const std::string& action) {
    CatalogExportResult result;
    result.action = action;
    result.format = format;
    result.target = request.output_path.string();
    result.rows_exported = rows.size();
    if (request.output_path.empty()) {
        result.message = "Output path is empty";
        return result;
    }
    write_text_file(request.output_path, content);
    result.ok = true;
    result.bytes_written = file_size_or_zero(request.output_path);
    result.message = "Exported " + std::to_string(result.rows_exported) + " rows";
    return result;
}

}

std::string catalog_job_kind_name(CatalogJobKind kind) {
    switch (kind) {
        case CatalogJobKind::Scan:
            return "scan";
        case CatalogJobKind::RefreshHealthProject:
            return "refresh_health_project";
        case CatalogJobKind::RefreshHealthGroup:
            return "refresh_health_group";
        case CatalogJobKind::RefreshHealthAll:
            return "refresh_health_all";
        case CatalogJobKind::RescanChanged:
            return "rescan_changed";
        case CatalogJobKind::SyncRoots:
            return "sync_roots";
        case CatalogJobKind::BuildMidiFeatures:
            return "build_midi_features";
        case CatalogJobKind::BuildSampleFeatures:
            return "build_sample_features";
        case CatalogJobKind::PruneDeleted:
            return "prune_deleted";
        case CatalogJobKind::OptimizeDatabase:
            return "optimize_database";
        case CatalogJobKind::VacuumDatabase:
            return "vacuum_database";
    }
    return "unknown";
}

ScanJobSnapshot scan_snapshot_from_catalog_job(const CatalogJobSnapshot& snapshot) {
    ScanJobSnapshot result;
    result.job_id = snapshot.job_id;
    result.exists = snapshot.exists;
    result.active = snapshot.active;
    result.finished = snapshot.finished;
    result.cancel_requested = snapshot.cancel_requested;
    result.stats = snapshot.scan_stats;
    result.progress = snapshot.progress;
    result.status = snapshot.status;
    result.error = snapshot.error;
    return result;
}

class CatalogService::JobManager {
public:
    explicit JobManager(CatalogServiceConfig config) : config_(std::move(config)) {}

    ~JobManager() {
        cancel_latest();
        // Finished thread still needs joining before reuse
        join_worker();
    }

    std::uint64_t start(CatalogJobRequest request) {
        validate_request(request);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (snapshot_.exists && snapshot_.active && !snapshot_.finished) {
                throw std::runtime_error("catalog job is already active");
            }
        }
        join_worker();
        const auto job_id = next_job_id_.fetch_add(1);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_ = {};
            snapshot_.job_id = job_id;
            snapshot_.kind = request.kind;
            snapshot_.kind_name = catalog_job_kind_name(request.kind);
            snapshot_.exists = true;
            snapshot_.active = true;
            snapshot_.status = "starting";
            cancel_requested_ = false;
        }
        worker_ = std::thread([this, request = std::move(request), job_id]() mutable {
            run_job(std::move(request), job_id);
        });
        return job_id;
    }

    CatalogJobSnapshot snapshot(std::uint64_t job_id) const {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!snapshot_.exists || snapshot_.job_id != job_id) {
            CatalogJobSnapshot missing;
            missing.job_id = job_id;
            return missing;
        }
        return snapshot_;
    }

    CatalogJobSnapshot latest_snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return snapshot_;
    }

    bool cancel(std::uint64_t job_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!snapshot_.exists || snapshot_.job_id != job_id || snapshot_.finished) {
            return false;
        }
        cancel_requested_ = true;
        snapshot_.cancel_requested = true;
        snapshot_.status = "cancel_requested";
        return true;
    }

    void set_sample_search_roots(std::vector<std::filesystem::path> roots) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (snapshot_.exists && snapshot_.active && !snapshot_.finished) {
            throw std::runtime_error("sample search folders cannot change while a catalog job is active");
        }
        config_.sample_search_roots = std::move(roots);
    }

private:
    void validate_request(const CatalogJobRequest& request) const {
        if (request.kind == CatalogJobKind::Scan && request.scan.folder.empty()) {
            throw std::runtime_error("scan folder path is empty");
        }
        if (request.kind == CatalogJobKind::RefreshHealthProject && request.project_id <= 0) {
            throw std::runtime_error("health refresh project id is invalid");
        }
        if (request.kind == CatalogJobKind::RefreshHealthGroup && request.group_key.empty()) {
            throw std::runtime_error("health refresh group key is empty");
        }
    }

    void join_worker() {
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    void cancel_latest() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (snapshot_.exists && !snapshot_.finished) {
            cancel_requested_ = true;
            snapshot_.cancel_requested = true;
        }
    }

    bool cancellation_requested() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return cancel_requested_;
    }

    void update_status(std::uint64_t job_id, const std::string& status) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!snapshot_.exists || snapshot_.job_id != job_id) {
            return;
        }
        snapshot_.status = status;
        snapshot_.cancel_requested = cancel_requested_;
    }

    void update_progress(std::uint64_t job_id, const ScanProgress& progress) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!snapshot_.exists || snapshot_.job_id != job_id) {
            return;
        }
        snapshot_.progress = progress;
        snapshot_.scan_stats.files_seen = progress.files_seen;
        snapshot_.scan_stats.projects_upserted = progress.projects_upserted;
        snapshot_.scan_stats.projects_skipped = progress.projects_skipped;
        snapshot_.scan_stats.parse_errors = progress.parse_errors;
        snapshot_.status = progress.phase;
        snapshot_.cancel_requested = cancel_requested_;
    }

    void finish_scan(std::uint64_t job_id, const ScanStats& stats) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!snapshot_.exists || snapshot_.job_id != job_id) {
            return;
        }
        snapshot_.scan_stats = stats;
        snapshot_.active = false;
        snapshot_.finished = true;
        snapshot_.cancel_requested = cancel_requested_;
        snapshot_.status = stats.cancelled ? "cancelled" : "complete";
    }

    void finish_health(std::uint64_t job_id, const HealthRefreshResult& result) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!snapshot_.exists || snapshot_.job_id != job_id) {
            return;
        }
        snapshot_.health_result = result;
        snapshot_.active = false;
        snapshot_.finished = true;
        snapshot_.cancel_requested = cancel_requested_;
        snapshot_.status = result.cancelled ? "cancelled" : "complete";
    }

    void finish_maintenance(std::uint64_t job_id, const CatalogMaintenanceResult& result) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!snapshot_.exists || snapshot_.job_id != job_id) {
            return;
        }
        snapshot_.maintenance_result = result;
        snapshot_.active = false;
        snapshot_.finished = true;
        snapshot_.cancel_requested = cancel_requested_;
        snapshot_.status = result.cancelled ? "cancelled" : (result.ok ? "complete" : "error");
        if (!result.ok && !result.cancelled) {
            snapshot_.error = result.message.empty() ? "Catalog maintenance job failed" : result.message;
        }
    }

    void finish_cancelled(std::uint64_t job_id) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!snapshot_.exists || snapshot_.job_id != job_id) {
            return;
        }
        snapshot_.active = false;
        snapshot_.finished = true;
        snapshot_.cancel_requested = true;
        snapshot_.status = "cancelled";
        if (snapshot_.kind == CatalogJobKind::Scan || snapshot_.kind == CatalogJobKind::SyncRoots) {
            snapshot_.scan_stats.cancelled = true;
        } else {
            snapshot_.maintenance_result.ok = false;
            snapshot_.maintenance_result.cancelled = true;
            snapshot_.maintenance_result.action = snapshot_.kind_name;
            snapshot_.maintenance_result.message = "Catalog job cancelled";
        }
    }

    void finish_error(std::uint64_t job_id, const std::string& message) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!snapshot_.exists || snapshot_.job_id != job_id) {
            return;
        }
        snapshot_.active = false;
        snapshot_.finished = true;
        snapshot_.error = message.empty() ? "Unknown scan job error" : message;
        snapshot_.status = "error";
    }

    void run_job(CatalogJobRequest request, std::uint64_t job_id) {
        try {
            // Worker owns its SQLite connection; never share the UI store across threads
            CatalogStore store(config_.sqlite_dll_path);
            store.set_sample_search_roots(config_.sample_search_roots);
            store.open(config_.database_path);
            if (config_.ensure_schema_on_open) {
                store.ensure_schema();
            }
            if (cancellation_requested()) {
                finish_cancelled(job_id);
                return;
            }
            switch (request.kind) {
                case CatalogJobKind::Scan: {
                    update_status(job_id, "scanning");
                    const auto external_progress = std::move(request.scan.progress_callback);
                    request.scan.progress_callback = [this, job_id, external_progress](const ScanProgress& progress) {
                        update_progress(job_id, progress);
                        if (external_progress && !external_progress(progress)) {
                            return false;
                        }
                        return !cancellation_requested();
                    };
                    const auto stats = store.scan_folder(request.scan.folder, request.scan.recursive, request.scan.progress_callback);
                    finish_scan(job_id, stats);
                    break;
                }
                case CatalogJobKind::RefreshHealthProject:
                    update_status(job_id, "refreshing_health");
                    finish_health(job_id, store.refresh_health_for_project(request.project_id, [this, job_id](const ScanProgress& progress) {
                        update_progress(job_id, progress);
                        return !cancellation_requested();
                    }));
                    break;
                case CatalogJobKind::RefreshHealthGroup:
                    update_status(job_id, "refreshing_health");
                    finish_health(job_id, store.refresh_health_for_group(request.group_key, [this, job_id](const ScanProgress& progress) {
                        update_progress(job_id, progress);
                        return !cancellation_requested();
                    }));
                    break;
                case CatalogJobKind::RefreshHealthAll:
                    update_status(job_id, "refreshing_health");
                    finish_health(job_id, store.refresh_health_for_all([this, job_id](const ScanProgress& progress) {
                        update_progress(job_id, progress);
                        return !cancellation_requested();
                    }));
                    break;
                case CatalogJobKind::RescanChanged: {
                    update_status(job_id, "rescanning_changed");
                    auto progress_callback = [this, job_id](const ScanProgress& progress) {
                        update_progress(job_id, progress);
                        return !cancellation_requested();
                    };
                    finish_maintenance(job_id, store.rescan_changed_projects(progress_callback));
                    break;
                }
                case CatalogJobKind::SyncRoots: {
                    update_status(job_id, "updating");
                    finish_scan(job_id, store.sync_catalog_roots([this, job_id](const ScanProgress& progress) {
                        update_progress(job_id, progress);
                        return !cancellation_requested();
                    }));
                    break;
                }
                case CatalogJobKind::BuildMidiFeatures: {
                    update_status(job_id, "building_midi_features");
                    auto progress_callback = [this, job_id](const ScanProgress& progress) {
                        update_progress(job_id, progress);
                        return !cancellation_requested();
                    };
                    finish_maintenance(job_id, store.build_midi_features(progress_callback));
                    break;
                }
                case CatalogJobKind::BuildSampleFeatures: {
                    update_status(job_id, "building_sample_features");
                    auto progress_callback = [this, job_id](const ScanProgress& progress) {
                        update_progress(job_id, progress);
                        return !cancellation_requested();
                    };
                    finish_maintenance(job_id, store.build_sample_features(progress_callback));
                    break;
                }
                case CatalogJobKind::PruneDeleted:
                    update_status(job_id, "pruning_deleted");
                    finish_maintenance(job_id, store.prune_deleted_projects());
                    break;
                case CatalogJobKind::OptimizeDatabase:
                    update_status(job_id, "optimizing_database");
                    finish_maintenance(job_id, store.optimize_database());
                    break;
                case CatalogJobKind::VacuumDatabase:
                    update_status(job_id, "vacuuming_database");
                    finish_maintenance(job_id, store.vacuum_database());
                    break;
            }
        } catch (const std::exception& error) {
            finish_error(job_id, error.what());
        } catch (...) {
            finish_error(job_id, "Unknown scan job error");
        }
    }

    CatalogServiceConfig config_;
    mutable std::mutex mutex_;
    std::atomic<std::uint64_t> next_job_id_{1};
    std::thread worker_;
    CatalogJobSnapshot snapshot_;
    bool cancel_requested_ = false;
};

CatalogService::CatalogService(CatalogServiceConfig config)
    : config_(std::move(config)),
      store_(std::make_unique<CatalogStore>(config_.sqlite_dll_path)),
      jobs_(std::make_unique<JobManager>(config_)) {
    store_->set_sample_search_roots(config_.sample_search_roots);
}

CatalogService::~CatalogService() = default;

CatalogService::CatalogService(CatalogService&&) noexcept = default;
CatalogService& CatalogService::operator=(CatalogService&&) noexcept = default;

const CatalogServiceConfig& CatalogService::config() const noexcept {
    return config_;
}

void CatalogService::set_sample_search_roots(std::vector<std::filesystem::path> roots) {
    jobs_->set_sample_search_roots(roots);
    config_.sample_search_roots = std::move(roots);
    store_->set_sample_search_roots(config_.sample_search_roots);
}

void CatalogService::open() {
    if (config_.database_path.empty()) {
        throw std::runtime_error("catalog database path is empty");
    }
    store_->open(config_.database_path);
    if (config_.ensure_schema_on_open) {
        store_->ensure_schema();
    }
}

void CatalogService::close() {
    store_->close();
}

void CatalogService::ensure_schema() {
    store_->ensure_schema();
}

ScanStats CatalogService::scan(const ScanRequest& request) {
    if (request.folder.empty()) {
        throw std::runtime_error("scan folder path is empty");
    }
    return store_->scan_folder(request.folder, request.recursive, request.progress_callback);
}

GroupQueryResult CatalogService::query_groups(const CatalogQueryOptions& options) {
    return store_->query_groups(options);
}

CatalogStats CatalogService::load_stats() {
    return store_->load_stats();
}

CatalogLookups CatalogService::load_lookups(std::size_t limit) {
    return store_->load_lookups(limit);
}

CatalogAnalytics CatalogService::load_analytics(std::size_t limit, double tempo_bucket_size) {
    return store_->load_analytics(limit, tempo_bucket_size);
}

SampleLibraryStats CatalogService::load_sample_library_stats() {
    return store_->load_sample_library_stats();
}

SampleQueryResult CatalogService::query_samples(const SampleQueryOptions& options) {
    return store_->query_samples(options);
}

std::vector<SampleRow> CatalogService::hydrate_sample_rows(std::vector<SampleRow> rows, std::function<bool()> cancellation_requested) {
    return store_->hydrate_sample_rows(std::move(rows), std::move(cancellation_requested));
}

SampleSimilarityResult CatalogService::find_similar_samples(const SampleSimilarityOptions& options) {
    return store_->find_similar_samples(options);
}

std::vector<SampleSourceProject> CatalogService::load_sample_source_projects(const std::string& sample_path, std::size_t limit) {
    if (sample_path.empty()) {
        return {};
    }
    return store_->load_sample_source_projects(sample_path, limit);
}

SampleResolution CatalogService::load_sample_resolution(const std::string& sample_path) {
    return store_->load_sample_resolution(sample_path);
}

MidiLibraryStats CatalogService::load_midi_library_stats() {
    return store_->load_midi_library_stats();
}

MidiPatternQueryResult CatalogService::query_midi_patterns(const MidiPatternQueryOptions& options) {
    return store_->query_midi_patterns(options);
}

MidiSimilarityResult CatalogService::find_similar_midi_patterns(const MidiSimilarityOptions& options) {
    return store_->find_similar_midi_patterns(options);
}

std::optional<MidiPatternRow> CatalogService::load_midi_pattern_detail(std::int64_t pattern_row_id) {
    if (pattern_row_id <= 0) {
        return std::nullopt;
    }
    auto row = store_->load_midi_pattern_detail(pattern_row_id);
    if (row) {
        enrich_midi_pattern_notes(*row);
    }
    return row;
}

std::optional<session_atlas::flp::PlaylistPreview> CatalogService::load_playlist_preview(const std::string& group_key) {
    if (group_key.empty()) {
        return std::nullopt;
    }
    const auto ctx = store_->load_playlist_preview_context(group_key);
    if (!ctx) {
        return std::nullopt;
    }
    auto preview = session_atlas::flp::parse_playlist_preview_file(path_from_utf8(ctx->representative_path));
    std::unordered_map<std::string, std::string> resolved_samples;
    for (const auto& item : ctx->health_items) {
        if (item.kind == "sample" && item.exists_on_disk && !item.path.empty() && !item.resolved_path.empty()) {
            resolved_samples.emplace(item.path, item.resolved_path);
        }
    }
    const auto apply_resolved_sample = [&resolved_samples](session_atlas::flp::PlaylistClip& clip) {
        if (clip.sample_path.empty()) {
            return;
        }
        if (const auto resolved = resolved_samples.find(clip.sample_path); resolved != resolved_samples.end()) {
            clip.resolved_sample_path = resolved->second;
        }
    };
    for (auto& arrangement : preview.arrangements) {
        for (auto& clip : arrangement.clips) {
            apply_resolved_sample(clip);
        }
        for (auto& track : arrangement.tracks) {
            for (auto& clip : track.clips) {
                apply_resolved_sample(clip);
            }
        }
    }
    return preview;
}

ProjectHistory CatalogService::load_project_versions(const std::string& group_key) {
    if (group_key.empty()) {
        return {};
    }
    return store_->load_project_history(group_key);
}

std::optional<ProjectSnapshot> CatalogService::load_project_snapshot(std::int64_t project_id) {
    auto snapshot = store_->load_project_snapshot_source(project_id);
    if (!snapshot) {
        return std::nullopt;
    }
    const auto path = path_from_utf8(snapshot->project.path);
    const auto before_hash = session_atlas::flp::read_file_sha256(path);
    if (!snapshot->project.sha256.empty() && before_hash != snapshot->project.sha256) {
        throw std::runtime_error("Project changed since it was cataloged. Rescan before comparing or exporting it.");
    }
    snapshot->preview = session_atlas::flp::parse_playlist_preview_file(
        path,
        session_atlas::flp::PlaylistPreviewParseOptions{.include_plugin_details = true});
    const auto after_hash = session_atlas::flp::read_file_sha256(path);
    if (before_hash != after_hash) {
        throw std::runtime_error("Project changed while it was being parsed. Try again after saving finishes.");
    }
    store_->save_project_snapshot_cache(
        snapshot->project.sha256,
        kProjectSnapshotSchemaVersion,
        session_atlas::flp::playlist_preview_to_json(snapshot->preview, true));
    return snapshot;
}

std::optional<ProjectComparison> CatalogService::compare_project_versions(std::int64_t before_project_id,
                                                                           std::int64_t after_project_id) {
    auto before = load_project_snapshot(before_project_id);
    auto after = load_project_snapshot(after_project_id);
    if (!before || !after) {
        return std::nullopt;
    }
    ProjectComparison comparison{std::move(*before), std::move(*after), {}};
    comparison.diff = compare_project_snapshots(comparison.before, comparison.after);
    store_->save_project_diff_cache(
        comparison.diff.before_sha256,
        comparison.diff.after_sha256,
        kProjectDiffSchemaVersion,
        project_diff_to_json(comparison.diff));
    return comparison;
}

HealthIssueQueryResult CatalogService::query_health_issues(const HealthIssueQueryOptions& options) {
    return store_->query_health_issues(options);
}

HealthRefreshResult CatalogService::refresh_health_for_project(std::int64_t project_id) {
    if (project_id <= 0) {
        return {};
    }
    return store_->refresh_health_for_project(project_id);
}

HealthRefreshResult CatalogService::refresh_health_for_group(const std::string& group_key) {
    if (group_key.empty()) {
        return {};
    }
    return store_->refresh_health_for_group(group_key);
}

HealthRefreshResult CatalogService::refresh_health_for_all(ScanProgressCallback progress_callback) {
    return store_->refresh_health_for_all(std::move(progress_callback));
}

CatalogMaintenanceStatus CatalogService::load_maintenance_status() {
    return store_->load_maintenance_status();
}

CatalogMaintenanceResult CatalogService::optimize_database() {
    return store_->optimize_database();
}

CatalogMaintenanceResult CatalogService::vacuum_database() {
    return store_->vacuum_database();
}

CatalogMaintenanceResult CatalogService::prune_deleted_projects() {
    return store_->prune_deleted_projects();
}

std::vector<CatalogRoot> CatalogService::catalog_roots() {
    return store_->catalog_roots();
}

CatalogMaintenanceResult CatalogService::rescan_changed_projects(ScanProgressCallback progress_callback) {
    return store_->rescan_changed_projects(std::move(progress_callback));
}

CatalogMaintenanceResult CatalogService::build_midi_features(ScanProgressCallback progress_callback) {
    return store_->build_midi_features(std::move(progress_callback));
}

CatalogMaintenanceResult CatalogService::build_sample_features(ScanProgressCallback progress_callback) {
    return store_->build_sample_features(std::move(progress_callback));
}

std::optional<GroupDetail> CatalogService::load_group_detail(const std::string& group_key) {
    if (group_key.empty()) {
        return std::nullopt;
    }
    return store_->load_group_detail(group_key);
}

std::optional<PlaylistPreviewContext> CatalogService::load_playlist_preview_context(const std::string& group_key) {
    if (group_key.empty()) {
        return std::nullopt;
    }
    return store_->load_playlist_preview_context(group_key);
}

std::vector<ScanErrorRecord> CatalogService::load_scan_errors(std::size_t limit) {
    return store_->load_scan_errors(limit);
}

UserStateRecord CatalogService::load_user_state(const std::string& group_key) {
    return store_->load_user_state(group_key);
}

void CatalogService::save_user_state(const UserStateRecord& state) {
    store_->save_user_state(state);
}

FileActionResult CatalogService::open_project(const std::string& group_key) {
    auto detail = load_group_detail(group_key);
    if (!detail) {
        FileActionResult result;
        result.action = "open_path";
        result.target = group_key;
        result.message = "Group was not found";
        return result;
    }
    return open_file_path(path_from_utf8(detail->representative.path));
}

FileActionResult CatalogService::reveal_project(const std::string& group_key) {
    auto detail = load_group_detail(group_key);
    if (!detail) {
        FileActionResult result;
        result.action = "reveal_path";
        result.target = group_key;
        result.message = "Group was not found";
        return result;
    }
    return reveal_file_path(path_from_utf8(detail->representative.path));
}

FileActionResult CatalogService::open_file_path(const std::filesystem::path& path) {
    return open_path(path);
}

FileActionResult CatalogService::reveal_file_path(const std::filesystem::path& path) {
    return reveal_path(path);
}

FileActionResult CatalogService::copy_path_text(const std::string& text) {
    return copy_text_to_clipboard(text);
}

CatalogExportResult CatalogService::export_groups_json(const CatalogExportRequest& request) {
    const auto rows = load_export_rows(*this, request);
    return export_text_file(request, rows, export_rows_json(rows), "json", "export_json");
}

CatalogExportResult CatalogService::export_groups_csv(const CatalogExportRequest& request) {
    const auto rows = load_export_rows(*this, request);
    return export_text_file(request, rows, export_rows_csv(rows), "csv", "export_csv");
}

CatalogExportResult CatalogService::export_midi_pattern(const MidiCatalogExportRequest& request) {
    CatalogExportResult result;
    result.action = request.source_channel ? "export_midi_track" : "export_midi";
    result.format = "midi";
    result.target = request.output_path.string();
    if (request.output_path.empty()) {
        result.message = "Output path is empty";
        return result;
    }
    if (request.pattern_row_id <= 0) {
        result.message = "MIDI pattern row id is invalid";
        return result;
    }
    auto row = store_->load_midi_pattern_detail(request.pattern_row_id);
    if (!row) {
        result.message = "MIDI pattern row was not found";
        return result;
    }
    const auto metadata = flp::parse_file(path_from_utf8(row->path));
    const flp::MidiPattern* selected = nullptr;
    for (const auto& pattern : metadata.midi_patterns) {
        if (pattern.pattern_id == row->pattern.pattern_id) {
            selected = &pattern;
            break;
        }
    }
    if (!selected) {
        result.message = "MIDI pattern was not found in source FLP";
        return result;
    }
    if (request.source_channel && !pattern_has_source_channel(*selected, *request.source_channel)) {
        result.message = "MIDI source channel was not found in pattern";
        return result;
    }
    if (!request.output_path.parent_path().empty()) {
        std::filesystem::create_directories(request.output_path.parent_path());
    }
    midi::MidiExportOptions options;
    options.ppq = metadata.header.ppq ? metadata.header.ppq : row->pattern.ppq;
    options.tempo_bpm = row->pattern.tempo_bpm.value_or(metadata.project.tempo_bpm.value_or(120.0));
    options.title = row->group_name + " - " + row->pattern.pattern_name;
    options.source_channel_filter = request.source_channel;
    midi::write_midi_file(request.output_path, *selected, options);
    result.ok = true;
    result.rows_exported = 1;
    result.bytes_written = file_size_or_zero(request.output_path);
    result.message = request.source_channel ? "Exported MIDI source channel" : "Exported MIDI pattern";
    return result;
}

FileActionResult CatalogService::reveal_midi_pattern_export(const MidiCatalogExportRequest& request) {
    const auto exported = export_midi_pattern(request);
    if (!exported.ok) {
        FileActionResult result;
        result.action = request.source_channel ? "reveal_midi_track" : "reveal_midi";
        result.target = exported.target;
        result.message = exported.message;
        return result;
    }
    auto revealed = reveal_file_path(request.output_path);
    revealed.action = request.source_channel ? "reveal_midi_track" : "reveal_midi";
    return revealed;
}

std::uint64_t CatalogService::start_scan_job(ScanRequest request) {
    CatalogJobRequest job;
    job.kind = CatalogJobKind::Scan;
    job.scan = std::move(request);
    return start_catalog_job(std::move(job));
}

ScanJobSnapshot CatalogService::scan_job_snapshot(std::uint64_t job_id) const {
    return scan_snapshot_from_catalog_job(catalog_job_snapshot(job_id));
}

ScanJobSnapshot CatalogService::latest_scan_job_snapshot() const {
    return scan_snapshot_from_catalog_job(latest_catalog_job_snapshot());
}

bool CatalogService::cancel_scan_job(std::uint64_t job_id) {
    return cancel_catalog_job(job_id);
}

std::uint64_t CatalogService::start_catalog_job(CatalogJobRequest request) {
    if (config_.database_path.empty()) {
        throw std::runtime_error("catalog database path is empty");
    }
    return jobs_->start(std::move(request));
}

CatalogJobSnapshot CatalogService::catalog_job_snapshot(std::uint64_t job_id) const {
    return jobs_->snapshot(job_id);
}

CatalogJobSnapshot CatalogService::latest_catalog_job_snapshot() const {
    return jobs_->latest_snapshot();
}

bool CatalogService::cancel_catalog_job(std::uint64_t job_id) {
    return jobs_->cancel(job_id);
}

}  // namespace session_atlas::catalog
