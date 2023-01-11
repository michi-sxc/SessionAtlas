#include "catalog_controller.h"

#include "ui_format.h"

#include "demo_limits.h"

#include "app_settings.h"

#include <QDeadlineTimer>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QThread>

#include <algorithm>
#include <exception>
#include <utility>

namespace catalog = session_atlas::catalog;
namespace flp = session_atlas::flp;

namespace {
constexpr int kMaxMidiDetailWorkers = 1;
constexpr qsizetype kMaxMidiDetailQueueSize = 256;
constexpr unsigned long kShutdownThreadWaitMs = 1500;

QStringList splitTags(const std::string& value) {
    QStringList tags;
    for (const auto& part : QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size())).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const auto tag = part.trimmed();
        if (!tag.isEmpty() && !tags.contains(tag, Qt::CaseInsensitive)) {
            tags.push_back(tag);
        }
    }
    tags.sort(Qt::CaseInsensitive);
    return tags;
}

std::string tagsText(const QStringList& tags) {
    const auto bytes = tags.join(QStringLiteral(", ")).toUtf8();
    return {bytes.constData(), static_cast<std::size_t>(bytes.size())};
}

std::vector<std::filesystem::path> sampleSearchRoots(const QStringList& folders) {
    std::vector<std::filesystem::path> roots;
    roots.reserve(static_cast<std::size_t>(folders.size()));
    for (const auto& folder : folders) {
        if (!folder.trimmed().isEmpty()) {
            roots.emplace_back(folder.toStdWString());
        }
    }
    return roots;
}

catalog::CatalogServiceConfig serviceConfig(const QString& databasePath,
                                            const QString& sqliteDllPath,
                                            const QStringList& sampleFolders,
                                            bool ensureSchema) {
    catalog::CatalogServiceConfig config;
    config.database_path = databasePath.toStdWString();
    config.sqlite_dll_path = sqliteDllPath.toStdWString();
    config.sample_search_roots = sampleSearchRoots(sampleFolders);
    config.ensure_schema_on_open = ensureSchema;
    return config;
}
}

namespace {
const QString kAutoSyncKey = QStringLiteral("catalog/autoSync");
constexpr int kAutoSyncSettleMs = 4000;
constexpr int kAutoSyncAfterOpenMs = 1500;
constexpr int kAutoSyncRetryMs = 5000;
constexpr qint64 kAutoSyncQuietMs = 1500;
constexpr qint64 kAutoSyncYieldWaitMs = 15000;
}

CatalogController::CatalogController(QObject* parent) : QObject(parent) {
    job_poll_timer_.setInterval(100);
    connect(&job_poll_timer_, &QTimer::timeout, this, &CatalogController::pollJob);
    auto_sync_enabled_ = app_settings::open()->value(kAutoSyncKey, true).toBool();
    auto_sync_timer_.setSingleShot(true);
    connect(&auto_sync_timer_, &QTimer::timeout, this, &CatalogController::startAutoSync);
    // FL writes a save in stages; wait for it to settle
    connect(&folder_watcher_, &CatalogFolderWatcher::projectsChanged, this, [this]() {
        auto_sync_timer_.start(kAutoSyncSettleMs);
    });
}

CatalogController::~CatalogController() {
    shutdown();
}

void CatalogController::shutdown() {
    auto_sync_timer_.stop();
    folder_watcher_.setFolders({});
    if (service_ && active_job_id_ != 0) {
        service_->cancel_catalog_job(active_job_id_);
    }
    invalidatePendingRequests();

    const auto pending = background_threads_;
    background_threads_.clear();
    for (QThread* thread : pending) {
        if (!thread) {
            continue;
        }
        thread->disconnect(this);
        thread->requestInterruption();
        thread->quit();
    }
    for (QThread* thread : pending) {
        if (!thread) {
            continue;
        }
        // close should not camp forever on a wedged loader
        if (!thread->wait(kShutdownThreadWaitMs)) {
            thread->terminate();
            thread->wait();
        }
        delete thread;
    }
}

void CatalogController::startBackgroundThread(QThread* thread) {
    background_threads_.append(thread);
    connect(thread, &QThread::finished, this, [this, thread]() {
        background_threads_.removeOne(thread);
        thread->deleteLater();
    });
}

void CatalogController::invalidatePendingRequests() {
    ++projects_request_id_;
    ++analytics_request_id_;
    ++health_issues_request_id_;
    ++midi_patterns_request_id_;
    ++samples_request_id_;
    ++sample_hydration_request_id_;
    ++sample_sources_request_id_;
    ++playlist_preview_request_id_;
    ++project_detail_request_id_;
    ++project_history_request_id_;
    ++project_comparison_request_id_;
    project_comparison_load_running_ = false;
    pending_project_comparison_.reset();
    ++midi_detail_request_id_;
    ++midi_similarity_request_id_;
    ++sample_similarity_request_id_;
    projects_refresh_running_ = false;
    analytics_refresh_running_ = false;
    health_issues_refresh_running_ = false;
    midi_patterns_refresh_running_ = false;
    samples_refresh_running_ = false;
    sample_sources_load_running_ = false;
    pending_project_options_.reset();
    pending_analytics_options_.reset();
    pending_health_issue_options_.reset();
    pending_midi_patterns_options_.reset();
    last_midi_patterns_options_.reset();
    pending_sample_options_.reset();
    pending_sample_sources_path_.reset();
    pending_midi_details_.clear();
    midi_detail_queue_.clear();
    midi_detail_workers_running_ = 0;
    active_job_id_ = 0;
    job_poll_timer_.stop();
}

bool CatalogController::hasCatalog() const noexcept {
    return service_ != nullptr;
}

const QString& CatalogController::databasePath() const noexcept {
    return database_path_;
}

const std::vector<catalog::GroupRow>& CatalogController::projects() const noexcept {
    return projects_;
}

std::size_t CatalogController::projectTotal() const noexcept {
    return project_total_;
}

const catalog::CatalogStats& CatalogController::stats() const noexcept {
    return stats_;
}

const catalog::CatalogLookups& CatalogController::lookups() const noexcept {
    return lookups_;
}

const catalog::CatalogAnalytics& CatalogController::analytics() const noexcept {
    return analytics_;
}

bool CatalogController::analyticsLoaded() const noexcept {
    return analytics_loaded_;
}

const std::vector<catalog::MidiPatternRow>& CatalogController::midiPatterns() const noexcept {
    return midi_patterns_;
}

const catalog::MidiLibraryStats& CatalogController::midiStats() const noexcept {
    return midi_stats_;
}

std::size_t CatalogController::midiPatternTotal() const noexcept {
    return midi_pattern_total_;
}

const std::vector<catalog::SampleRow>& CatalogController::samples() const noexcept {
    return samples_;
}

const catalog::SampleLibraryStats& CatalogController::sampleStats() const noexcept {
    return sample_stats_;
}

std::size_t CatalogController::sampleTotal() const noexcept {
    return sample_total_;
}

const std::vector<catalog::SampleSourceProject>& CatalogController::sampleSources() const noexcept {
    return sample_sources_;
}

const std::vector<catalog::HealthIssueRow>& CatalogController::healthIssues() const noexcept {
    return health_issues_;
}

std::size_t CatalogController::healthIssueTotal() const noexcept {
    return health_issue_total_;
}

const std::vector<catalog::ScanErrorRecord>& CatalogController::scanErrors() const noexcept {
    return scan_errors_;
}

catalog::CatalogJobSnapshot CatalogController::latestJobSnapshot() const {
    if (!service_) {
        return {};
    }
    return service_->latest_catalog_job_snapshot();
}

std::optional<flp::PlaylistPreview> CatalogController::cachedPlaylistPreview(const QString& groupKey) const {
    const auto cached = playlist_preview_cache_.find(groupKey);
    if (cached == playlist_preview_cache_.end()) {
        return std::nullopt;
    }
    return *cached;
}

std::optional<catalog::GroupDetail> CatalogController::cachedProjectDetail(const QString& groupKey) const {
    const auto cached = project_detail_cache_.find(groupKey);
    if (cached == project_detail_cache_.end()) {
        return std::nullopt;
    }
    return *cached;
}

std::optional<catalog::ProjectHistory> CatalogController::cachedProjectHistory(const QString& groupKey) const {
    const auto cached = project_history_cache_.find(groupKey);
    if (cached == project_history_cache_.end()) {
        return std::nullopt;
    }
    return *cached;
}

std::optional<catalog::MidiPatternRow> CatalogController::cachedMidiPatternDetail(std::int64_t patternRowId) const {
    const auto cached = midi_detail_cache_.find(patternRowId);
    if (cached == midi_detail_cache_.end()) {
        return std::nullopt;
    }
    return *cached;
}

bool CatalogController::exportCatalogCsv(const catalog::CatalogQueryOptions& options, const QString& outputPath) {
    return exportCatalog(options, outputPath, false);
}

bool CatalogController::exportCatalogJson(const catalog::CatalogQueryOptions& options, const QString& outputPath) {
    return exportCatalog(options, outputPath, true);
}

void CatalogController::setSampleSearchFolders(const QStringList& folders) {
    const auto roots = sampleSearchRoots(folders);
    yieldAutoSync();
    if (service_) {
        service_->set_sample_search_roots(roots);
    }
    sample_search_folders_ = folders;
}

void CatalogController::openCatalog(const QString& databasePath, const QString& sqliteDllPath) {
    try {
        auto config = serviceConfig(databasePath, sqliteDllPath, sample_search_folders_, true);
        auto service = std::make_unique<catalog::CatalogService>(config);
        service->open();

        folder_watcher_.setFolders({});
        auto_sync_timer_.stop();
        if (auto_sync_running_) {
            auto_sync_running_ = false;
            auto_sync_shown_ = false;
            active_job_id_ = 0;
            job_poll_timer_.stop();
        }
        service_ = std::move(service);
        database_path_ = databasePath;
        sqlite_dll_path_ = sqliteDllPath;
        projects_.clear();
        project_total_ = 0;
        last_project_options_.reset();
        stats_ = {};
        lookups_ = {};
        analytics_ = {};
        analytics_loaded_ = false;
        analytics_limit_ = 50;
        analytics_tempo_bucket_size_ = 5.0;
        midi_patterns_.clear();
        midi_stats_ = {};
        midi_pattern_total_ = 0;
        samples_.clear();
        sample_stats_ = {};
        sample_total_ = 0;
        sample_sources_.clear();
        health_issues_.clear();
        health_issue_total_ = 0;
        scan_errors_.clear();
        playlist_preview_cache_.clear();
        project_detail_cache_.clear();
        project_history_cache_.clear();
        // stale worker replies from the previous db should drop on arrival
        invalidatePendingRequests();
        midi_detail_cache_.clear();

        lookups_ = service_->load_lookups(300);

        emit catalogOpened(database_path_);
        emit lookupsChanged();
        updateFolderWatcher();
        if (auto_sync_enabled_) {
            auto_sync_timer_.start(kAutoSyncAfterOpenMs);
        }
        emit statusChanged(QStringLiteral("Opened catalog: %1").arg(QFileInfo(database_path_).fileName()));
    } catch (const std::exception& error) {
        emitError(QString::fromUtf8(error.what()));
    }
}

void CatalogController::refreshProjects(const QString& searchText) {
    if (searchText.isEmpty() && last_project_options_) {
        refreshProjects(*last_project_options_);
        return;
    }
    catalog::CatalogQueryOptions options;
    options.page_size = 2500;
    options.search = searchText.toStdString();
    refreshProjects(options);
}

void CatalogController::refreshProjects(const catalog::CatalogQueryOptions& requestOptions) {
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }

    auto options = requestOptions;
    options.page = 0;
    if (options.page_size == 0) {
        options.page_size = 2500;
    }
    options.page_size = session_atlas::demo::limit_projects(options.page_size);
    options.hide_ignored = true;
    last_project_options_ = options;
    if (projects_refresh_running_) {
        // overwrite pending so the NEWEST filter state wins - old pending is abandoned
        pending_project_options_ = std::move(options);
        emit statusChanged(QStringLiteral("Queued project refresh..."));
        return;
    }
    startProjectsRefresh(std::move(options));
}

void CatalogController::refreshAnalytics(std::size_t limit, double tempoBucketSize) {
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }

    analytics_limit_ = std::max<std::size_t>(1, limit);
    analytics_tempo_bucket_size_ = tempoBucketSize;
    if (analytics_refresh_running_) {
        pending_analytics_options_ = std::make_pair(analytics_limit_, analytics_tempo_bucket_size_);
        emit statusChanged(QStringLiteral("Queued analytics refresh..."));
        return;
    }
    startAnalyticsRefresh(analytics_limit_, analytics_tempo_bucket_size_);
}

void CatalogController::refreshMidiPatterns(const catalog::MidiPatternQueryOptions& requestOptions) {
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }

    ++midi_similarity_request_id_;
    auto options = requestOptions;
    options.page = 0;
    if (options.page_size == 0) {
        options.page_size = 2500;
    }
    options.page_size = session_atlas::demo::limit_midi_patterns(options.page_size);
    last_midi_patterns_options_ = options;
    if (midi_patterns_refresh_running_) {
        pending_midi_patterns_options_ = std::move(options);
        emit statusChanged(QStringLiteral("Queued MIDI pattern refresh..."));
        return;
    }
    startMidiPatternsRefresh(std::move(options));
}

void CatalogController::refreshSamples(const catalog::SampleQueryOptions& requestOptions) {
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }

    ++sample_similarity_request_id_;
    auto options = requestOptions;
    options.page = 0;
    if (options.page_size == 0) {
        options.page_size = 2500;
    }
    options.page_size = session_atlas::demo::limit_samples(options.page_size);
    if (samples_refresh_running_) {
        pending_sample_options_ = std::move(options);
        emit statusChanged(QStringLiteral("Queued sample refresh..."));
        return;
    }
    startSamplesRefresh(std::move(options));
}

void CatalogController::loadSampleSources(const QString& samplePath) {
    if (!service_) {
        return;
    }
    if (samplePath.isEmpty()) {
        ++sample_sources_request_id_;
        sample_sources_load_running_ = false;
        pending_sample_sources_path_.reset();
        sample_sources_.clear();
        emit sampleSourcesChanged();
        return;
    }

    if (sample_sources_load_running_) {
        pending_sample_sources_path_ = samplePath;
        return;
    }
    startSampleSourcesLoad(samplePath);
}

void CatalogController::refreshHealthIssues(const catalog::HealthIssueQueryOptions& options) {
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }

    if (health_issues_refresh_running_) {
        pending_health_issue_options_ = options;
        emit statusChanged(QStringLiteral("Queued health reference refresh..."));
        return;
    }
    startHealthIssuesRefresh(options);
}

void CatalogController::refreshScanErrors(std::size_t limit) {
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }

    try {
        scan_errors_ = service_->load_scan_errors(std::max<std::size_t>(1, limit));
        emit scanErrorsChanged();
        emit statusChanged(QStringLiteral("Loaded %1 scan errors").arg(scan_errors_.size()));
    } catch (const std::exception& error) {
        emitError(QString::fromUtf8(error.what()));
    }
}

void CatalogController::requestPlaylistPreview(const QString& groupKey) {
    if (groupKey.isEmpty()) {
        return;
    }
    if (const auto cached = playlist_preview_cache_.find(groupKey); cached != playlist_preview_cache_.end()) {
        emit playlistPreviewLoaded(groupKey, *cached);
        return;
    }
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }
    startPlaylistPreviewLoad(groupKey);
}

void CatalogController::requestProjectDetail(const QString& groupKey) {
    if (groupKey.isEmpty()) {
        return;
    }
    if (const auto cached = project_detail_cache_.find(groupKey); cached != project_detail_cache_.end()) {
        emit projectDetailLoaded(groupKey, *cached);
        return;
    }
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }
    startProjectDetailLoad(groupKey);
}

void CatalogController::requestProjectHistory(const QString& groupKey) {
    if (groupKey.isEmpty()) {
        return;
    }
    if (const auto cached = project_history_cache_.find(groupKey); cached != project_history_cache_.end()) {
        emit projectHistoryLoaded(groupKey, *cached);
        return;
    }
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }
    startProjectHistoryLoad(groupKey);
}

void CatalogController::requestProjectComparison(const QString& groupKey,
                                                 std::int64_t beforeProjectId,
                                                 std::int64_t afterProjectId) {
    if (groupKey.isEmpty() || beforeProjectId <= 0 || afterProjectId <= 0) {
        return;
    }
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }
    if (project_comparison_load_running_) {
        ++project_comparison_request_id_;
        pending_project_comparison_ = std::tuple{groupKey, beforeProjectId, afterProjectId};
        emit projectComparisonLoading(groupKey, beforeProjectId, afterProjectId);
        return;
    }
    startProjectComparisonLoad(groupKey, beforeProjectId, afterProjectId);
}

void CatalogController::requestMidiPatternDetail(std::int64_t patternRowId) {
    if (patternRowId <= 0) {
        return;
    }
    if (const auto cached = midi_detail_cache_.find(patternRowId); cached != midi_detail_cache_.end()) {
        emit midiPatternDetailLoaded(patternRowId, *cached);
        return;
    }
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }
    if (pending_midi_details_.contains(patternRowId)) {
        // LRU: bump to front so recently-requested cards don't get evicted by the queue cap
        const auto index = midi_detail_queue_.indexOf(patternRowId);
        if (index >= 0) {
            midi_detail_queue_.removeAt(index);
            midi_detail_queue_.push_front(patternRowId);
        }
        return;
    }

    while (midi_detail_queue_.size() >= kMaxMidiDetailQueueSize && !midi_detail_queue_.isEmpty()) {
        const auto dropped = midi_detail_queue_.back();
        midi_detail_queue_.pop_back();
        pending_midi_details_.remove(dropped);
    }
    pending_midi_details_.insert(patternRowId);
    midi_detail_queue_.push_front(patternRowId);
    emit midiPatternDetailLoading(patternRowId);
    startNextMidiPatternDetailRequest();
}

void CatalogController::findSimilarMidiPatterns(std::int64_t patternRowId) {
    if (!service_ || patternRowId <= 0) {
        emitError(QStringLiteral("Open a catalog and select a MIDI pattern first."));
        return;
    }

    const auto requestId = ++midi_similarity_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);
    emit statusChanged(QStringLiteral("Finding similar MIDI patterns..."));

    auto* thread = QThread::create([controller, requestId, patternRowId, databasePath, sqliteDllPath, sampleSearchFolders]() mutable {
        catalog::MidiSimilarityResult result;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            catalog::MidiSimilarityOptions options;
            options.pattern_row_id = patternRowId;
            result = service.find_similar_midi_patterns(options);
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller, requestId, databasePath, result = std::move(result), message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishMidiSimilarityRequest(requestId, databasePath, std::move(result), message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::findSimilarSamples(const QString& sampleKey) {
    if (!service_ || sampleKey.isEmpty()) {
        emitError(QStringLiteral("Open a catalog and select a sample first."));
        return;
    }

    const auto requestId = ++sample_similarity_request_id_;
    // A page load still running must not replace these results when it lands
    ++samples_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);
    emit statusChanged(QStringLiteral("Finding related samples..."));

    auto* thread = QThread::create([controller, requestId, sampleKey, databasePath, sqliteDllPath, sampleSearchFolders]() mutable {
        catalog::SampleSimilarityResult result;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            catalog::SampleSimilarityOptions options;
            options.sample_key = sampleKey.toStdString();
            result = service.find_similar_samples(options);
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller, requestId, databasePath, result = std::move(result), message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishSampleSimilarityRequest(requestId, databasePath, std::move(result), message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::startScan(const QString& folderPath, bool recursive) {
    if (!service_) {
        emitError(QStringLiteral("Open or create a catalog first."));
        return;
    }

    try {
        yieldAutoSync();
        catalog::CatalogJobRequest request;
        request.kind = catalog::CatalogJobKind::Scan;
        request.scan.folder = folderPath.toStdWString();
        request.scan.recursive = recursive;
        active_job_id_ = service_->start_catalog_job(std::move(request));
        job_poll_timer_.start();
        emit statusChanged(QStringLiteral("Scanning %1").arg(folderPath));
        pollJob();
    } catch (const std::exception& error) {
        emitError(QString::fromUtf8(error.what()));
    }
}

void CatalogController::refreshAllHealth() {
    startCatalogJob(catalog::CatalogJobKind::RefreshHealthAll, QStringLiteral("Refreshing health for all projects"));
}

void CatalogController::rescanChangedProjects() {
    startCatalogJob(catalog::CatalogJobKind::RescanChanged, QStringLiteral("Rescanning changed projects"));
}

void CatalogController::buildMidiSimilarityIndex() {
    startCatalogJob(catalog::CatalogJobKind::BuildMidiFeatures, QStringLiteral("Building MIDI similarity index"));
}

void CatalogController::buildSampleAcousticIndex() {
    startCatalogJob(catalog::CatalogJobKind::BuildSampleFeatures, QStringLiteral("Building sample acoustic index"));
}

void CatalogController::pruneDeletedProjects() {
    startCatalogJob(catalog::CatalogJobKind::PruneDeleted, QStringLiteral("Pruning deleted project rows"));
}

void CatalogController::optimizeDatabase() {
    startCatalogJob(catalog::CatalogJobKind::OptimizeDatabase, QStringLiteral("Optimizing database"));
}

void CatalogController::vacuumDatabase() {
    startCatalogJob(catalog::CatalogJobKind::VacuumDatabase, QStringLiteral("Vacuuming database"));
}

void CatalogController::cancelJob() {
    if (!service_ || active_job_id_ == 0) {
        return;
    }
    if (service_->cancel_catalog_job(active_job_id_)) {
        emit statusChanged(QStringLiteral("Cancellation requested."));
    }
}

void CatalogController::setFavorite(const QString& groupKey, bool favorite) {
    if (!service_ || groupKey.isEmpty()) {
        return;
    }

    try {
        const auto key = groupKey.toStdString();
        auto state = service_->load_user_state(key);
        state.group_key = key;
        state.favorite = favorite;
        service_->save_user_state(state);
        for (auto& row : projects_) {
            if (row.group_key == key) {
                row.user_state = state;
            }
        }
        if (auto cached = project_detail_cache_.find(groupKey); cached != project_detail_cache_.end()) {
            cached->user_state = state;
        }
        emit favoriteChanged(groupKey, favorite);
        emit statusChanged(favorite
                               ? QStringLiteral("Marked project as favorite.")
                               : QStringLiteral("Removed project from favorites."));
    } catch (const std::exception& error) {
        emitError(QString::fromUtf8(error.what()));
    }
}

void CatalogController::setTag(const QStringList& groupKeys, const QString& value, bool tagged) {
    const auto tag = value.trimmed();
    if (!service_ || groupKeys.isEmpty() || tag.isEmpty()) {
        return;
    }
    if (tag.contains(QLatin1Char(','))) {
        emitError(QStringLiteral("Tags cannot contain commas."));
        return;
    }

    try {
        QSet<QString> changedKeys;
        // skip no-op saves, bulk tagging can touch a lot of rows
        for (const auto& groupKey : groupKeys) {
            if (groupKey.isEmpty() || changedKeys.contains(groupKey)) {
                continue;
            }
            const auto key = groupKey.toStdString();
            auto state = service_->load_user_state(key);
            auto tags = splitTags(state.tags);
            const auto index = tags.indexOf(tag, 0, Qt::CaseInsensitive);
            if ((tagged && index >= 0) || (!tagged && index < 0)) {
                continue;
            }
            if (tagged) {
                tags.push_back(tag);
                tags.sort(Qt::CaseInsensitive);
            } else {
                tags.removeAt(index);
            }
            state.group_key = key;
            state.tags = tagsText(tags);
            service_->save_user_state(state);
            for (auto& row : projects_) {
                if (row.group_key == key) {
                    row.user_state = state;
                }
            }
            if (auto cached = project_detail_cache_.find(groupKey); cached != project_detail_cache_.end()) {
                cached->user_state = state;
            }
            changedKeys.insert(groupKey);
        }
        if (changedKeys.isEmpty()) {
            return;
        }
        // tag menu and active filter both need fresh lookup state
        lookups_ = service_->load_lookups(300);
        emit lookupsChanged();
        refreshProjects();
        emit statusChanged(tagged
                               ? QStringLiteral("Added tag \"%1\" to %2.").arg(tag, session_atlas::ui::countText(changedKeys.size(), QStringLiteral("project"), QStringLiteral("projects")))
                               : QStringLiteral("Removed tag \"%1\" from %2.").arg(tag, session_atlas::ui::countText(changedKeys.size(), QStringLiteral("project"), QStringLiteral("projects"))));
    } catch (const std::exception& error) {
        emitError(QString::fromUtf8(error.what()));
    }
}

void CatalogController::openSelectedProject(const QString& groupKey) {
    if (!service_ || groupKey.isEmpty()) {
        return;
    }
    const auto result = service_->open_project(groupKey.toStdString());
    if (!result.ok) {
        emitError(toQString(result.message));
    }
}

void CatalogController::revealSelectedProject(const QString& groupKey) {
    if (!service_ || groupKey.isEmpty()) {
        return;
    }
    const auto result = service_->reveal_project(groupKey.toStdString());
    if (!result.ok) {
        emitError(toQString(result.message));
    }
}

void CatalogController::openFilePath(const QString& path) {
    if (!service_ || path.isEmpty()) {
        return;
    }
    const auto result = service_->open_file_path(std::filesystem::path(path.toStdWString()));
    if (!result.ok) {
        emitError(toQString(result.message));
    }
}

void CatalogController::revealFilePath(const QString& path) {
    if (!service_ || path.isEmpty()) {
        return;
    }
    const auto result = service_->reveal_file_path(std::filesystem::path(path.toStdWString()));
    if (!result.ok) {
        emitError(toQString(result.message));
    }
}

void CatalogController::pollJob() {
    if (!service_ || active_job_id_ == 0) {
        job_poll_timer_.stop();
        return;
    }

    const auto snapshot = service_->catalog_job_snapshot(active_job_id_);
    // Checking is instant and stays out of sight; real work shows like any other job
    if (auto_sync_running_ && !auto_sync_shown_) {
        const auto& phase = snapshot.progress.phase;
        const bool working = snapshot.progress.projects_upserted > 0 || phase == "parsing" || phase.find("features") != std::string::npos;
        auto_sync_shown_ = !snapshot.finished && working && auto_sync_clock_.elapsed() >= kAutoSyncQuietMs;
    }
    if (!auto_sync_running_ || auto_sync_shown_) {
        emit jobChanged(snapshot);
    }
    stopPollingIfFinished(snapshot);
}

void CatalogController::setAutoSyncEnabled(bool enabled) {
    auto_sync_enabled_ = enabled;
    app_settings::open()->setValue(kAutoSyncKey, enabled);
    updateFolderWatcher();
    if (enabled) {
        auto_sync_timer_.start(0);
    } else {
        auto_sync_timer_.stop();
    }
}

void CatalogController::updateFolderWatcher() {
    std::vector<CatalogFolderWatcher::Folder> folders;
    if (auto_sync_enabled_ && service_) {
        try {
            for (const auto& root : service_->catalog_roots()) {
                folders.push_back({toQString(root.path), root.recursive});
            }
        } catch (const std::exception& error) {
            emit statusChanged(QString::fromUtf8(error.what()));
        }
    }
    folder_watcher_.setFolders(folders);
}

void CatalogController::startAutoSync() {
    if (!service_ || !auto_sync_enabled_) {
        return;
    }
    if (active_job_id_ != 0) {
        auto_sync_timer_.start(kAutoSyncRetryMs);
        return;
    }
    try {
        catalog::CatalogJobRequest request;
        request.kind = catalog::CatalogJobKind::SyncRoots;
        active_job_id_ = service_->start_catalog_job(std::move(request));
        auto_sync_running_ = true;
        auto_sync_shown_ = false;
        auto_sync_clock_.start();
        job_poll_timer_.start();
    } catch (const std::exception&) {
        auto_sync_timer_.start(kAutoSyncRetryMs);
    }
}

void CatalogController::yieldAutoSync() {
    if (!auto_sync_running_ || !service_) {
        return;
    }
    service_->cancel_catalog_job(active_job_id_);
    // Cancelling takes effect between files, so one parse at most
    QDeadlineTimer deadline(kAutoSyncYieldWaitMs);
    auto snapshot = service_->catalog_job_snapshot(active_job_id_);
    while (snapshot.exists && !snapshot.finished && !deadline.hasExpired()) {
        QThread::msleep(10);
        snapshot = service_->catalog_job_snapshot(active_job_id_);
    }
    job_poll_timer_.stop();
    active_job_id_ = 0;
    auto_sync_running_ = false;
    if (auto_sync_shown_) {
        auto_sync_shown_ = false;
        emit jobChanged(snapshot);
    }
    if (snapshot.scan_stats.projects_upserted > 0) {
        refreshAfterCatalogChange(catalog::CatalogJobKind::SyncRoots);
    }
    auto_sync_timer_.start(kAutoSyncRetryMs);
}

QString CatalogController::toQString(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

QString CatalogController::toQString(const std::filesystem::path& value) {
    return QString::fromStdWString(value.wstring());
}

bool CatalogController::exportCatalog(const catalog::CatalogQueryOptions& requestOptions, const QString& outputPath, bool json) {
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return false;
    }
    if (outputPath.isEmpty()) {
        return false;
    }

    try {
        catalog::CatalogExportRequest request;
        request.options = requestOptions;
        request.options.page = 0;
        request.options.page_size = 500;
        request.options.hide_ignored = true;
        request.output_path = outputPath.toStdWString();

        const auto result = json ? service_->export_groups_json(request) : service_->export_groups_csv(request);
        if (!result.ok) {
            emitError(toQString(result.message));
            return false;
        }

        emit statusChanged(QStringLiteral("Exported %1 to %2")
                               .arg(session_atlas::ui::countText(result.rows_exported, QStringLiteral("project"), QStringLiteral("projects")),
                                    QFileInfo(outputPath).fileName()));
        return true;
    } catch (const std::exception& error) {
        emitError(QString::fromUtf8(error.what()));
        return false;
    }
}

void CatalogController::emitError(const QString& message) {
    const auto readable = session_atlas::ui::readableError(message);
    emit errorOccurred(readable);
    emit statusChanged(readable);
}

void CatalogController::startProjectsRefresh(catalog::CatalogQueryOptions options) {
    projects_refresh_running_ = true;
    const auto requestId = ++projects_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);  // guards against controller destroyed while thread is still running
    emit statusChanged(QStringLiteral("Loading projects..."));

    auto* thread = QThread::create([controller, requestId, databasePath, sqliteDllPath, sampleSearchFolders, options = std::move(options)]() mutable {
        std::vector<catalog::GroupRow> rows;
        std::size_t totalGroups = 0;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            const auto result = service.query_groups(options);
            rows = result.rows;
            totalGroups = result.total_groups;
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller, requestId, databasePath, rows = std::move(rows), totalGroups, message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishProjectsRefresh(requestId, databasePath, std::move(rows), totalGroups, message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishProjectsRefresh(std::uint64_t requestId,
                                              const QString& databasePath,
                                              std::vector<catalog::GroupRow> rows,
                                              std::size_t totalGroups,
                                              const QString& message) {
    // drop stale results: filter changed (requestId mismatch) OR user switched catalogs (path mismatch)
    if (requestId != projects_request_id_ || databasePath != database_path_) {
        return;
    }

    projects_refresh_running_ = false;
    if (message.isEmpty()) {
        projects_ = std::move(rows);
        project_total_ = totalGroups;
        emit projectsChanged();
        emit statusChanged(QStringLiteral("Loaded %1 of %2 projects").arg(projects_.size()).arg(project_total_));
    } else {
        emitError(message);
    }

    if (pending_project_options_) {
        auto options = std::move(*pending_project_options_);
        pending_project_options_.reset();
        startProjectsRefresh(std::move(options));
    }
}

void CatalogController::startAnalyticsRefresh(std::size_t limit, double tempoBucketSize) {
    analytics_refresh_running_ = true;
    const auto requestId = ++analytics_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);
    emit statusChanged(QStringLiteral("Loading analytics..."));

    auto* thread = QThread::create([controller, requestId, databasePath, sqliteDllPath, sampleSearchFolders, limit, tempoBucketSize]() mutable {
        catalog::CatalogStats stats;
        catalog::CatalogAnalytics analytics;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            stats = service.load_stats();
            analytics = service.load_analytics(limit, tempoBucketSize);
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller, requestId, databasePath, stats, analytics = std::move(analytics), message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishAnalyticsRefresh(requestId, databasePath, stats, std::move(analytics), message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishAnalyticsRefresh(std::uint64_t requestId,
                                               const QString& databasePath,
                                               catalog::CatalogStats stats,
                                               catalog::CatalogAnalytics analytics,
                                               const QString& message) {
    if (requestId != analytics_request_id_ || databasePath != database_path_) {
        return;
    }

    analytics_refresh_running_ = false;
    if (message.isEmpty()) {
        stats_ = stats;
        analytics_ = std::move(analytics);
        analytics_loaded_ = true;
        emit analyticsChanged();
        emit statusChanged(QStringLiteral("Loaded analytics for %1 projects").arg(stats_.groups));
    } else {
        emitError(message);
    }

    if (pending_analytics_options_) {
        const auto options = *pending_analytics_options_;
        pending_analytics_options_.reset();
        startAnalyticsRefresh(options.first, options.second);
    }
}

void CatalogController::startHealthIssuesRefresh(catalog::HealthIssueQueryOptions options) {
    health_issues_refresh_running_ = true;
    const auto requestId = ++health_issues_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);
    emit statusChanged(QStringLiteral("Loading health references..."));

    auto* thread = QThread::create([controller, requestId, databasePath, sqliteDllPath, sampleSearchFolders, options = std::move(options)]() mutable {
        std::vector<catalog::HealthIssueRow> rows;
        std::size_t totalIssues = 0;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            const auto result = service.query_health_issues(options);
            rows = result.rows;
            totalIssues = result.total_issues;
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller, requestId, databasePath, rows = std::move(rows), totalIssues, message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishHealthIssuesRefresh(requestId, databasePath, std::move(rows), totalIssues, message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishHealthIssuesRefresh(std::uint64_t requestId,
                                                  const QString& databasePath,
                                                  std::vector<catalog::HealthIssueRow> rows,
                                                  std::size_t totalIssues,
                                                  const QString& message) {
    if (requestId != health_issues_request_id_ || databasePath != database_path_) {
        return;
    }

    health_issues_refresh_running_ = false;
    if (message.isEmpty()) {
        health_issues_ = std::move(rows);
        health_issue_total_ = totalIssues;
        emit healthIssuesChanged();
        emit statusChanged(QStringLiteral("Loaded %1 of %2 health references").arg(health_issues_.size()).arg(health_issue_total_));
    } else {
        emitError(message);
    }

    if (pending_health_issue_options_) {
        auto options = std::move(*pending_health_issue_options_);
        pending_health_issue_options_.reset();
        startHealthIssuesRefresh(std::move(options));
    }
}

void CatalogController::startMidiPatternsRefresh(catalog::MidiPatternQueryOptions options) {
    midi_patterns_refresh_running_ = true;
    const auto requestId = ++midi_patterns_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);
    emit statusChanged(QStringLiteral("Loading MIDI patterns..."));

    auto* thread = QThread::create([controller, requestId, databasePath, sqliteDllPath, sampleSearchFolders, options = std::move(options)]() mutable {
        std::vector<catalog::MidiPatternRow> rows;
        catalog::MidiLibraryStats stats;
        std::size_t totalPatterns = 0;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            const auto result = service.query_midi_patterns(options);
            stats = service.load_midi_library_stats();
            rows = result.rows;
            totalPatterns = result.total_patterns;
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller,
                                                      requestId,
                                                      databasePath,
                                                      rows = std::move(rows),
                                                      stats,
                                                      totalPatterns,
                                                      message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishMidiPatternsRefresh(requestId, databasePath, std::move(rows), stats, totalPatterns, message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishMidiPatternsRefresh(std::uint64_t requestId,
                                                  const QString& databasePath,
                                                  std::vector<catalog::MidiPatternRow> rows,
                                                  catalog::MidiLibraryStats stats,
                                                  std::size_t totalPatterns,
                                                  const QString& message) {
    if (requestId != midi_patterns_request_id_ || databasePath != database_path_) {
        return;
    }

    midi_patterns_refresh_running_ = false;
    if (message.isEmpty()) {
        midi_stats_ = stats;
        midi_patterns_ = std::move(rows);
        midi_pattern_total_ = totalPatterns;
        emit midiPatternsChanged();
        emit statusChanged(QStringLiteral("Loaded %1 of %2 MIDI patterns").arg(midi_patterns_.size()).arg(midi_pattern_total_));
    } else {
        emitError(message);
    }

    if (pending_midi_patterns_options_) {
        auto options = std::move(*pending_midi_patterns_options_);
        pending_midi_patterns_options_.reset();
        startMidiPatternsRefresh(std::move(options));
    }
}

void CatalogController::startSamplesRefresh(catalog::SampleQueryOptions options) {
    samples_refresh_running_ = true;
    const auto requestId = ++samples_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);
    emit statusChanged(QStringLiteral("Loading samples..."));

    auto* thread = QThread::create([controller, requestId, databasePath, sqliteDllPath, sampleSearchFolders, options = std::move(options)]() mutable {
        std::vector<catalog::SampleRow> rows;
        catalog::SampleLibraryStats stats;
        std::size_t totalSamples = 0;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            const auto result = service.query_samples(options);
            stats = service.load_sample_library_stats();
            rows = result.rows;
            totalSamples = result.total_samples;
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller,
                                                      requestId,
                                                      databasePath,
                                                      rows = std::move(rows),
                                                      stats,
                                                      totalSamples,
                                                      message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishSamplesRefresh(requestId, databasePath, std::move(rows), stats, totalSamples, message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishSamplesRefresh(std::uint64_t requestId,
                                             const QString& databasePath,
                                             std::vector<catalog::SampleRow> rows,
                                             catalog::SampleLibraryStats stats,
                                             std::size_t totalSamples,
                                             const QString& message) {
    if (requestId != samples_request_id_ || databasePath != database_path_) {
        return;
    }

    samples_refresh_running_ = false;
    if (message.isEmpty()) {
        sample_stats_ = stats;
        samples_ = std::move(rows);
        sample_total_ = totalSamples;
        sample_sources_.clear();
        emit samplesChanged();
        emit sampleSourcesChanged();
        emit statusChanged(QStringLiteral("Loaded %1 of %2 samples").arg(samples_.size()).arg(sample_total_));
        startSampleRowsHydration(requestId, samples_);
    } else {
        emitError(message);
    }

    if (pending_sample_options_) {
        auto options = std::move(*pending_sample_options_);
        pending_sample_options_.reset();
        startSamplesRefresh(std::move(options));
    }
}

void CatalogController::startSampleRowsHydration(std::uint64_t samplesRequestId, std::vector<catalog::SampleRow> rows) {
    if (rows.empty()) {
        return;
    }

    const auto hydrationRequestId = ++sample_hydration_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);

    auto* thread = QThread::create([controller,
                                    samplesRequestId,
                                    hydrationRequestId,
                                    databasePath,
                                    sqliteDllPath,
                                    sampleSearchFolders,
                                    rows = std::move(rows)]() mutable {
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            const auto cancelled = []() {
                const auto* thread = QThread::currentThread();
                return thread && thread->isInterruptionRequested();
            };
            rows = service.hydrate_sample_rows(std::move(rows), cancelled);
            if (cancelled()) {
                return;
            }
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller,
                                                      samplesRequestId,
                                                      hydrationRequestId,
                                                      databasePath,
                                                      rows = std::move(rows),
                                                      message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishSampleRowsHydration(samplesRequestId,
                                                  hydrationRequestId,
                                                  databasePath,
                                                  std::move(rows),
                                                  message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishSampleRowsHydration(std::uint64_t samplesRequestId,
                                                  std::uint64_t hydrationRequestId,
                                                  const QString& databasePath,
                                                  std::vector<catalog::SampleRow> rows,
                                                  const QString& message) {
    if (samplesRequestId != samples_request_id_
        || hydrationRequestId != sample_hydration_request_id_
        || databasePath != database_path_) {
        return;
    }
    if (!message.isEmpty()) {
        emitError(message);
        return;
    }

    samples_ = std::move(rows);
    emit samplesChanged();
    emit statusChanged(QStringLiteral("Resolved displayed sample paths"));
}

void CatalogController::startSampleSourcesLoad(QString samplePath) {
    sample_sources_load_running_ = true;
    const auto requestId = ++sample_sources_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);

    auto* thread = QThread::create([controller, requestId, databasePath, sqliteDllPath, sampleSearchFolders, samplePath = std::move(samplePath)]() mutable {
        std::vector<catalog::SampleSourceProject> rows;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            rows = service.load_sample_source_projects(samplePath.toStdString(), 120);
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller,
                                                      requestId,
                                                      databasePath,
                                                      samplePath,
                                                      rows = std::move(rows),
                                                      message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishSampleSourcesLoad(requestId, databasePath, samplePath, std::move(rows), message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishSampleSourcesLoad(std::uint64_t requestId,
                                                const QString& databasePath,
                                                const QString& samplePath,
                                                std::vector<catalog::SampleSourceProject> rows,
                                                const QString& message) {
    if (requestId != sample_sources_request_id_ || databasePath != database_path_) {
        return;
    }

    sample_sources_load_running_ = false;
    if (message.isEmpty()) {
        sample_sources_ = std::move(rows);
        emit sampleSourcesChanged();
        emit statusChanged(QStringLiteral("Loaded %1 sample source projects").arg(sample_sources_.size()));
    } else {
        emitError(message);
    }

    if (pending_sample_sources_path_ && *pending_sample_sources_path_ != samplePath) {
        auto path = std::move(*pending_sample_sources_path_);
        pending_sample_sources_path_.reset();
        startSampleSourcesLoad(std::move(path));
    } else {
        pending_sample_sources_path_.reset();
    }
}

void CatalogController::startPlaylistPreviewLoad(QString groupKey) {
    const auto requestId = ++playlist_preview_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);
    emit statusChanged(QStringLiteral("Loading playlist preview..."));

    auto* thread = QThread::create([controller, requestId, databasePath, sqliteDllPath, sampleSearchFolders, groupKey = std::move(groupKey)]() mutable {
        std::optional<flp::PlaylistPreview> preview;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            preview = service.load_playlist_preview(groupKey.toStdString());
            if (!preview) {
                message = QStringLiteral("Playlist preview was not found.");
            }
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller,
                                                      requestId,
                                                      databasePath,
                                                      groupKey,
                                                      preview = std::move(preview),
                                                      message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishPlaylistPreviewLoad(requestId, databasePath, groupKey, std::move(preview), message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishPlaylistPreviewLoad(std::uint64_t requestId,
                                                  const QString& databasePath,
                                                  const QString& groupKey,
                                                  std::optional<flp::PlaylistPreview> preview,
                                                  const QString& message) {
    if (requestId != playlist_preview_request_id_ || databasePath != database_path_) {
        return;
    }

    if (preview) {
        const auto arrangementCount = preview->arrangements.size();
        std::size_t clipCount = 0;
        std::size_t mixerEffectCount = 0;
        for (const auto& arrangement : preview->arrangements) {
            clipCount += arrangement.clips.size();
        }
        for (const auto& track : preview->mixer.tracks) {
            mixerEffectCount += track.effects.size();
        }
        playlist_preview_cache_.insert(groupKey, *preview);
        emit playlistPreviewLoaded(groupKey, *preview);
        using session_atlas::ui::countText;
        emit statusChanged(QStringLiteral("Loaded %1 with %2, %3 and %4")
                               .arg(countText(arrangementCount, QStringLiteral("playlist arrangement"), QStringLiteral("playlist arrangements")),
                                    countText(clipCount, QStringLiteral("clip"), QStringLiteral("clips")),
                                    countText(preview->mixer.tracks.size(), QStringLiteral("mixer track"), QStringLiteral("mixer tracks")),
                                    countText(mixerEffectCount, QStringLiteral("effect"), QStringLiteral("effects"))));
    } else {
        emit playlistPreviewFailed(groupKey, message);
        emit statusChanged(message);
    }
}

void CatalogController::startProjectDetailLoad(QString groupKey) {
    const auto requestId = ++project_detail_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);
    emit projectDetailLoading(groupKey);
    emit statusChanged(QStringLiteral("Loading project details..."));

    auto* thread = QThread::create([controller, requestId, databasePath, sqliteDllPath, sampleSearchFolders, groupKey = std::move(groupKey)]() mutable {
        std::optional<catalog::GroupDetail> detail;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            detail = service.load_group_detail(groupKey.toStdString());
            if (!detail) {
                message = QStringLiteral("Project was not found.");
            }
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller,
                                                      requestId,
                                                      databasePath,
                                                      groupKey,
                                                      detail = std::move(detail),
                                                      message]() mutable {
            if (!controller) {
                return;
            }
            controller->finishProjectDetailLoad(requestId, databasePath, groupKey, std::move(detail), message);
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishProjectDetailLoad(std::uint64_t requestId,
                                                const QString& databasePath,
                                                const QString& groupKey,
                                                std::optional<catalog::GroupDetail> detail,
                                                const QString& message) {
    if (requestId != project_detail_request_id_ || databasePath != database_path_) {
        return;
    }

    if (detail) {
        const auto fileCount = detail->files.size();
        const auto sampleCount = detail->samples.size();
        const auto pluginCount = detail->plugins.size();
        const auto midiCount = detail->midi_patterns.size();
        project_detail_cache_.insert(groupKey, *detail);
        emit projectDetailLoaded(groupKey, *detail);
        using session_atlas::ui::countText;
        emit statusChanged(QStringLiteral("Loaded project details: %1, %2, %3, %4")
                               .arg(countText(fileCount, QStringLiteral("file"), QStringLiteral("files")),
                                    countText(sampleCount, QStringLiteral("sample"), QStringLiteral("samples")),
                                    countText(pluginCount, QStringLiteral("plugin"), QStringLiteral("plugins")),
                                    countText(midiCount, QStringLiteral("pattern"), QStringLiteral("patterns"))));
    } else {
        emit projectDetailFailed(groupKey, message);
        emit statusChanged(message);
    }
}

void CatalogController::startProjectHistoryLoad(QString groupKey) {
    const auto requestId = ++project_history_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);
    emit projectHistoryLoading(groupKey);
    emit statusChanged(QStringLiteral("Loading saved versions..."));

    auto* thread = QThread::create([controller, requestId, databasePath, sqliteDllPath, sampleSearchFolders, groupKey = std::move(groupKey)]() mutable {
        catalog::ProjectHistory history;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            history = service.load_project_versions(groupKey.toStdString());
            if (history.versions.empty()) {
                message = QStringLiteral("No project versions were found.");
            }
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller,
                                                      requestId,
                                                      databasePath,
                                                      groupKey,
                                                      history = std::move(history),
                                                      message]() mutable {
            if (controller) {
                controller->finishProjectHistoryLoad(requestId, databasePath, groupKey, std::move(history), message);
            }
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishProjectHistoryLoad(std::uint64_t requestId,
                                                 const QString& databasePath,
                                                 const QString& groupKey,
                                                 catalog::ProjectHistory history,
                                                 const QString& message) {
    if (requestId != project_history_request_id_ || databasePath != database_path_) {
        return;
    }
    if (message.isEmpty()) {
        project_history_cache_.insert(groupKey, history);
        emit projectHistoryLoaded(groupKey, history);
        emit statusChanged(QStringLiteral("Loaded %1").arg(session_atlas::ui::countText(history.versions.size(), QStringLiteral("project version"), QStringLiteral("project versions"))));
    } else {
        emit projectHistoryFailed(groupKey, message);
        emit statusChanged(message);
    }
}

void CatalogController::startProjectComparisonLoad(QString groupKey,
                                                    std::int64_t beforeProjectId,
                                                    std::int64_t afterProjectId) {
    project_comparison_load_running_ = true;
    const auto requestId = ++project_comparison_request_id_;
    const auto databasePath = database_path_;
    const auto sqliteDllPath = sqlite_dll_path_;
    const auto sampleSearchFolders = sample_search_folders_;
    QPointer<CatalogController> controller(this);
    emit projectComparisonLoading(groupKey, beforeProjectId, afterProjectId);
    emit statusChanged(QStringLiteral("Comparing project versions..."));

    auto* thread = QThread::create([controller,
                                    requestId,
                                    databasePath,
                                    sqliteDllPath,
                                    sampleSearchFolders,
                                    groupKey = std::move(groupKey),
                                    beforeProjectId,
                                    afterProjectId]() mutable {
        std::optional<catalog::ProjectComparison> comparison;
        QString message;
        try {
            auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
            catalog::CatalogService service(config);
            service.open();
            comparison = service.compare_project_versions(beforeProjectId, afterProjectId);
            if (!comparison) {
                message = QStringLiteral("One or both project versions were not found.");
            }
        } catch (const std::exception& error) {
            message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
        }

        if (!controller) {
            return;
        }
        QMetaObject::invokeMethod(controller.data(), [controller,
                                                      requestId,
                                                      databasePath,
                                                      groupKey,
                                                      comparison = std::move(comparison),
                                                      message]() mutable {
            if (controller) {
                controller->finishProjectComparisonLoad(requestId, databasePath, groupKey, std::move(comparison), message);
            }
        }, Qt::QueuedConnection);
    });
    startBackgroundThread(thread);
    thread->start();
}

void CatalogController::finishProjectComparisonLoad(std::uint64_t requestId,
                                                    const QString& databasePath,
                                                    const QString& groupKey,
                                                    std::optional<catalog::ProjectComparison> comparison,
                                                    const QString& message) {
    project_comparison_load_running_ = false;
    const bool current = requestId == project_comparison_request_id_ && databasePath == database_path_;
    if (current) {
        if (comparison) {
            emit projectComparisonLoaded(groupKey, *comparison);
            emit statusChanged(QStringLiteral("Project comparison loaded"));
        } else {
            emit projectComparisonFailed(groupKey, message);
            emit statusChanged(message);
        }
    }
    if (pending_project_comparison_ && databasePath == database_path_) {
        auto [pendingGroup, beforeProjectId, afterProjectId] = std::move(*pending_project_comparison_);
        pending_project_comparison_.reset();
        startProjectComparisonLoad(std::move(pendingGroup), beforeProjectId, afterProjectId);
    }
}

void CatalogController::finishMidiPatternDetailRequest(std::uint64_t requestId,
                                                       const QString& databasePath,
                                                       std::int64_t patternRowId,
                                                       std::optional<catalog::MidiPatternRow> row,
                                                       const QString& message) {
    if (requestId != midi_detail_request_id_ || databasePath != database_path_) {
        return;
    }
    pending_midi_details_.remove(patternRowId);
    midi_detail_workers_running_ = std::max(0, midi_detail_workers_running_ - 1);
    if (row) {
        midi_detail_cache_.insert(patternRowId, *row);
        emit midiPatternDetailLoaded(patternRowId, *row);
        emit statusChanged(QStringLiteral("Loaded actual MIDI notes"));
    } else {
        emit midiPatternDetailFailed(patternRowId, message);
        emit statusChanged(message);
    }
    startNextMidiPatternDetailRequest();
}

void CatalogController::finishMidiSimilarityRequest(std::uint64_t requestId,
                                                    const QString& databasePath,
                                                    catalog::MidiSimilarityResult result,
                                                    const QString& message) {
    if (requestId != midi_similarity_request_id_ || databasePath != database_path_) {
        return;
    }
    if (!message.isEmpty()) {
        emitError(message);
        return;
    }
    emit midiSimilarPatternsLoaded(result);
    emit statusChanged(QStringLiteral("Scored %1").arg(session_atlas::ui::countText(result.candidates_scored, QStringLiteral("indexed MIDI pattern"), QStringLiteral("indexed MIDI patterns"))));
}

void CatalogController::finishSampleSimilarityRequest(std::uint64_t requestId,
                                                      const QString& databasePath,
                                                      catalog::SampleSimilarityResult result,
                                                      const QString& message) {
    if (requestId != sample_similarity_request_id_ || databasePath != database_path_) {
        return;
    }
    if (!message.isEmpty()) {
        emitError(message);
        return;
    }
    emit similarSamplesLoaded(result);
    emit statusChanged(QStringLiteral("Scored %1 with %2")
                           .arg(session_atlas::ui::countText(result.candidates_scored, QStringLiteral("related-sample candidate"), QStringLiteral("related-sample candidates")),
                                session_atlas::ui::countText(result.acoustic_candidates_scored, QStringLiteral("acoustic match"), QStringLiteral("acoustic matches"))));
}

void CatalogController::startNextMidiPatternDetailRequest() {
    // visible cards can queue hundreds of payloads - kMaxMidiDetailWorkers caps concurrent DB load
    while (midi_detail_workers_running_ < kMaxMidiDetailWorkers && !midi_detail_queue_.isEmpty()) {
        const auto patternRowId = midi_detail_queue_.front();
        midi_detail_queue_.pop_front();
        ++midi_detail_workers_running_;
        const auto requestId = midi_detail_request_id_;
        const auto databasePath = database_path_;
        const auto sqliteDllPath = sqlite_dll_path_;
        const auto sampleSearchFolders = sample_search_folders_;
        QPointer<CatalogController> controller(this);

        auto* thread = QThread::create([controller, requestId, patternRowId, databasePath, sqliteDllPath, sampleSearchFolders]() mutable {
            std::optional<catalog::MidiPatternRow> row;
            QString message;
            try {
                auto config = serviceConfig(databasePath, sqliteDllPath, sampleSearchFolders, false);
                catalog::CatalogService service(config);
                service.open();
                row = service.load_midi_pattern_detail(patternRowId);
                if (!row) {
                    message = QStringLiteral("MIDI pattern was not found.");
                }
            } catch (const std::exception& error) {
                message = session_atlas::ui::readableError(QString::fromUtf8(error.what()));
            }

            if (!controller) {
                return;
            }
            QMetaObject::invokeMethod(controller.data(), [controller, requestId, databasePath, patternRowId, row = std::move(row), message]() mutable {
                if (!controller) {
                    return;
                }
                controller->finishMidiPatternDetailRequest(requestId, databasePath, patternRowId, std::move(row), message);
            }, Qt::QueuedConnection);
        });
        startBackgroundThread(thread);
        thread->start();
    }
}

void CatalogController::startCatalogJob(catalog::CatalogJobKind kind, const QString& statusMessage) {
    if (!service_) {
        emitError(QStringLiteral("Open a catalog first."));
        return;
    }

    try {
        yieldAutoSync();
        catalog::CatalogJobRequest request;
        request.kind = kind;
        active_job_id_ = service_->start_catalog_job(std::move(request));
        job_poll_timer_.start();
        emit statusChanged(statusMessage);
        pollJob();
    } catch (const std::exception& error) {
        emitError(QString::fromUtf8(error.what()));
    }
}

void CatalogController::refreshAfterCatalogChange(catalog::CatalogJobKind kind) {
    // underlying data changed -> cached previews/details are now stale
    project_detail_cache_.clear();
    project_history_cache_.clear();
    if (kind == catalog::CatalogJobKind::Scan || kind == catalog::CatalogJobKind::RescanChanged || kind == catalog::CatalogJobKind::SyncRoots) {
        playlist_preview_cache_.clear();
    }
    if (service_) {
        try {
            lookups_ = service_->load_lookups(300);
            emit lookupsChanged();
        } catch (const std::exception& error) {
            emitError(QString::fromUtf8(error.what()));
        }
    }
    refreshProjects();
    if (analytics_loaded_) {
        refreshAnalytics(analytics_limit_, analytics_tempo_bucket_size_);
    }
}

void CatalogController::stopPollingIfFinished(const catalog::CatalogJobSnapshot& snapshot) {
    if (snapshot.active && !snapshot.finished) {
        return;
    }

    job_poll_timer_.stop();
    active_job_id_ = 0;

    if (auto_sync_running_) {
        auto_sync_running_ = false;
        auto_sync_shown_ = false;
        // Nobody asked for this job, so a failure is a status line and the next change tries again
        if (!snapshot.error.empty()) {
            emit statusChanged(session_atlas::ui::readableError(toQString(snapshot.error)));
        } else if (snapshot.scan_stats.projects_upserted > 0) {
            refreshAfterCatalogChange(snapshot.kind);
            emit statusChanged(QStringLiteral("Catalog updated: %1").arg(session_atlas::ui::countText(snapshot.scan_stats.projects_upserted, QStringLiteral("project"), QStringLiteral("projects"))));
        }
        return;
    }

    if (!snapshot.error.empty()) {
        emitError(toQString(snapshot.error));
        return;
    }

    if (snapshot.kind == catalog::CatalogJobKind::Scan) {
        updateFolderWatcher();
    }
    if (snapshot.kind == catalog::CatalogJobKind::Scan
        || snapshot.kind == catalog::CatalogJobKind::RefreshHealthAll
        || snapshot.kind == catalog::CatalogJobKind::RescanChanged
        || snapshot.kind == catalog::CatalogJobKind::PruneDeleted) {
        refreshAfterCatalogChange(snapshot.kind);
    }
    if (snapshot.kind == catalog::CatalogJobKind::BuildMidiFeatures && last_midi_patterns_options_) {
        refreshMidiPatterns(*last_midi_patterns_options_);
    }

    const auto log_suffix = snapshot.scan_stats.log_path.empty()
                                ? QString()
                                : QStringLiteral(" Log: %1").arg(toQString(snapshot.scan_stats.log_path));
    if (snapshot.status == "cancelled") {
        emit statusChanged(QStringLiteral("Job cancelled.%1").arg(log_suffix));
    } else if (snapshot.kind == catalog::CatalogJobKind::RefreshHealthAll) {
        using session_atlas::ui::countText;
        emit statusChanged(QStringLiteral("Health refresh complete: %1; samples: %2 missing, %3 unverified, %4 deferred")
                               .arg(countText(snapshot.health_result.projects_checked, QStringLiteral("project"), QStringLiteral("projects")))
                               .arg(static_cast<qulonglong>(snapshot.health_result.missing_samples))
                               .arg(static_cast<qulonglong>(snapshot.health_result.unresolved_samples))
                               .arg(static_cast<qulonglong>(snapshot.health_result.deferred_samples)));
    } else if (snapshot.kind == catalog::CatalogJobKind::BuildMidiFeatures) {
        using session_atlas::ui::countText;
        emit statusChanged(QStringLiteral("MIDI similarity index complete: %1, %2, %3")
                               .arg(countText(snapshot.maintenance_result.projects_rescanned, QStringLiteral("project"), QStringLiteral("projects")),
                                    countText(snapshot.maintenance_result.patterns_updated, QStringLiteral("pattern"), QStringLiteral("patterns")),
                                    countText(snapshot.maintenance_result.parse_errors, QStringLiteral("error"), QStringLiteral("errors"))));
    } else if (snapshot.kind == catalog::CatalogJobKind::BuildSampleFeatures) {
        emit statusChanged(snapshot.maintenance_result.samples_checked == 0
                               ? QStringLiteral("Sample acoustic index is already up to date.")
                               : QStringLiteral("Sample acoustic index complete: %1 checked, %2, %3")
                                     .arg(session_atlas::ui::countText(snapshot.maintenance_result.samples_checked, QStringLiteral("sample"), QStringLiteral("samples")),
                                          session_atlas::ui::countText(snapshot.maintenance_result.samples_updated, QStringLiteral("fingerprint"), QStringLiteral("fingerprints")),
                                          session_atlas::ui::countText(snapshot.maintenance_result.parse_errors, QStringLiteral("error"), QStringLiteral("errors"))));
    } else if (!snapshot.maintenance_result.message.empty()) {
        emit statusChanged(QStringLiteral("%1: %2 checked, %3 rescanned, %4 pruned, %5 errors")
                               .arg(toQString(snapshot.maintenance_result.message))
                               .arg(static_cast<qulonglong>(snapshot.maintenance_result.projects_checked))
                               .arg(static_cast<qulonglong>(snapshot.maintenance_result.projects_rescanned))
                               .arg(static_cast<qulonglong>(snapshot.maintenance_result.projects_pruned))
                               .arg(static_cast<qulonglong>(snapshot.maintenance_result.parse_errors)));
    } else {
        emit statusChanged(QStringLiteral("Job complete.%1").arg(log_suffix));
    }
}
