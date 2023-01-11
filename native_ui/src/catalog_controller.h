#pragma once

#include "catalog_folder_watcher.h"
#include "catalog_service.h"

#include <QElapsedTimer>
#include <QObject>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

class QThread;

// async bridge between UI views and CatalogService - every heavy operation runs on a worker thread
class CatalogController : public QObject {
    Q_OBJECT

public:
    explicit CatalogController(QObject* parent = nullptr);
    ~CatalogController() override;

    bool hasCatalog() const noexcept;
    const QString& databasePath() const noexcept;
    const std::vector<session_atlas::catalog::GroupRow>& projects() const noexcept;
    std::size_t projectTotal() const noexcept;
    const session_atlas::catalog::CatalogStats& stats() const noexcept;
    const session_atlas::catalog::CatalogLookups& lookups() const noexcept;
    const session_atlas::catalog::CatalogAnalytics& analytics() const noexcept;
    bool analyticsLoaded() const noexcept;
    const std::vector<session_atlas::catalog::MidiPatternRow>& midiPatterns() const noexcept;
    const session_atlas::catalog::MidiLibraryStats& midiStats() const noexcept;
    std::size_t midiPatternTotal() const noexcept;
    const std::vector<session_atlas::catalog::SampleRow>& samples() const noexcept;
    const session_atlas::catalog::SampleLibraryStats& sampleStats() const noexcept;
    std::size_t sampleTotal() const noexcept;
    const std::vector<session_atlas::catalog::SampleSourceProject>& sampleSources() const noexcept;
    const std::vector<session_atlas::catalog::HealthIssueRow>& healthIssues() const noexcept;
    std::size_t healthIssueTotal() const noexcept;
    const std::vector<session_atlas::catalog::ScanErrorRecord>& scanErrors() const noexcept;
    session_atlas::catalog::CatalogJobSnapshot latestJobSnapshot() const;
    std::optional<session_atlas::flp::PlaylistPreview> cachedPlaylistPreview(const QString& groupKey) const;
    std::optional<session_atlas::catalog::GroupDetail> cachedProjectDetail(const QString& groupKey) const;
    std::optional<session_atlas::catalog::ProjectHistory> cachedProjectHistory(const QString& groupKey) const;
    std::optional<session_atlas::catalog::MidiPatternRow> cachedMidiPatternDetail(std::int64_t patternRowId) const;
    bool exportCatalogCsv(const session_atlas::catalog::CatalogQueryOptions& options, const QString& outputPath);
    bool exportCatalogJson(const session_atlas::catalog::CatalogQueryOptions& options, const QString& outputPath);
    void setSampleSearchFolders(const QStringList& folders);
    void shutdown();

public slots:
    void openCatalog(const QString& databasePath, const QString& sqliteDllPath = QString());
    void refreshProjects(const QString& searchText = QString());
    void refreshProjects(const session_atlas::catalog::CatalogQueryOptions& options);
    void refreshAnalytics(std::size_t limit = 24, double tempoBucketSize = 5.0);
    void refreshMidiPatterns(const session_atlas::catalog::MidiPatternQueryOptions& options);
    void refreshSamples(const session_atlas::catalog::SampleQueryOptions& options);
    void loadSampleSources(const QString& samplePath);
    void refreshHealthIssues(const session_atlas::catalog::HealthIssueQueryOptions& options);
    void refreshScanErrors(std::size_t limit = 500);
    void requestPlaylistPreview(const QString& groupKey);
    void requestProjectDetail(const QString& groupKey);
    void requestProjectHistory(const QString& groupKey);
    void requestProjectComparison(const QString& groupKey, std::int64_t beforeProjectId, std::int64_t afterProjectId);
    void requestMidiPatternDetail(std::int64_t patternRowId);
    void findSimilarMidiPatterns(std::int64_t patternRowId);
    void findSimilarSamples(const QString& sampleKey);
    void startScan(const QString& folderPath, bool recursive);
    void refreshAllHealth();
    void rescanChangedProjects();
    bool autoSyncEnabled() const { return auto_sync_enabled_; }
    void setAutoSyncEnabled(bool enabled);
    void buildMidiSimilarityIndex();
    void buildSampleAcousticIndex();
    void pruneDeletedProjects();
    void optimizeDatabase();
    void vacuumDatabase();
    void cancelJob();
    void setFavorite(const QString& groupKey, bool favorite);
    void setTag(const QStringList& groupKeys, const QString& tag, bool tagged);
    void openSelectedProject(const QString& groupKey);
    void revealSelectedProject(const QString& groupKey);
    void openFilePath(const QString& path);
    void revealFilePath(const QString& path);

signals:
    void catalogOpened(const QString& databasePath);
    void projectsChanged();
    void lookupsChanged();
    void analyticsChanged();
    void midiPatternsChanged();
    void samplesChanged();
    void sampleSourcesChanged();
    void healthIssuesChanged();
    void scanErrorsChanged();
    void playlistPreviewLoaded(const QString& groupKey, const session_atlas::flp::PlaylistPreview& preview);
    void playlistPreviewFailed(const QString& groupKey, const QString& message);
    void projectDetailLoading(const QString& groupKey);
    void projectDetailLoaded(const QString& groupKey, const session_atlas::catalog::GroupDetail& detail);
    void projectDetailFailed(const QString& groupKey, const QString& message);
    void projectHistoryLoading(const QString& groupKey);
    void projectHistoryLoaded(const QString& groupKey, const session_atlas::catalog::ProjectHistory& history);
    void projectHistoryFailed(const QString& groupKey, const QString& message);
    void projectComparisonLoading(const QString& groupKey, std::int64_t beforeProjectId, std::int64_t afterProjectId);
    void projectComparisonLoaded(const QString& groupKey, const session_atlas::catalog::ProjectComparison& comparison);
    void projectComparisonFailed(const QString& groupKey, const QString& message);
    void midiPatternDetailLoading(std::int64_t patternRowId);
    void midiPatternDetailLoaded(std::int64_t patternRowId, const session_atlas::catalog::MidiPatternRow& row);
    void midiPatternDetailFailed(std::int64_t patternRowId, const QString& message);
    void midiSimilarPatternsLoaded(const session_atlas::catalog::MidiSimilarityResult& result);
    void similarSamplesLoaded(const session_atlas::catalog::SampleSimilarityResult& result);
    void favoriteChanged(const QString& groupKey, bool favorite);
    void statusChanged(const QString& message);
    void jobChanged(const session_atlas::catalog::CatalogJobSnapshot& snapshot);
    void errorOccurred(const QString& message);

private slots:
    void pollJob();

private:
    static QString toQString(const std::string& value);
    static QString toQString(const std::filesystem::path& value);
    bool exportCatalog(const session_atlas::catalog::CatalogQueryOptions& options, const QString& outputPath, bool json);
    void emitError(const QString& message);
    void invalidatePendingRequests();
    void startBackgroundThread(QThread* thread);
    void startProjectsRefresh(session_atlas::catalog::CatalogQueryOptions options);
    void finishProjectsRefresh(std::uint64_t requestId,
                               const QString& databasePath,
                               std::vector<session_atlas::catalog::GroupRow> rows,
                               std::size_t totalGroups,
                               const QString& message);
    void startAnalyticsRefresh(std::size_t limit, double tempoBucketSize);
    void finishAnalyticsRefresh(std::uint64_t requestId,
                                const QString& databasePath,
                                session_atlas::catalog::CatalogStats stats,
                                session_atlas::catalog::CatalogAnalytics analytics,
                                const QString& message);
    void startHealthIssuesRefresh(session_atlas::catalog::HealthIssueQueryOptions options);
    void finishHealthIssuesRefresh(std::uint64_t requestId,
                                   const QString& databasePath,
                                   std::vector<session_atlas::catalog::HealthIssueRow> rows,
                                   std::size_t totalIssues,
                                   const QString& message);
    void startMidiPatternsRefresh(session_atlas::catalog::MidiPatternQueryOptions options);
    void finishMidiPatternsRefresh(std::uint64_t requestId,
                                   const QString& databasePath,
                                   std::vector<session_atlas::catalog::MidiPatternRow> rows,
                                   session_atlas::catalog::MidiLibraryStats stats,
                                   std::size_t totalPatterns,
                                   const QString& message);
    void startSamplesRefresh(session_atlas::catalog::SampleQueryOptions options);
    void finishSamplesRefresh(std::uint64_t requestId,
                              const QString& databasePath,
                              std::vector<session_atlas::catalog::SampleRow> rows,
                              session_atlas::catalog::SampleLibraryStats stats,
                              std::size_t totalSamples,
                              const QString& message);
    void startSampleRowsHydration(std::uint64_t samplesRequestId, std::vector<session_atlas::catalog::SampleRow> rows);
    void finishSampleRowsHydration(std::uint64_t samplesRequestId,
                                   std::uint64_t hydrationRequestId,
                                   const QString& databasePath,
                                   std::vector<session_atlas::catalog::SampleRow> rows,
                                   const QString& message);
    void startSampleSourcesLoad(QString samplePath);
    void finishSampleSourcesLoad(std::uint64_t requestId,
                                 const QString& databasePath,
                                 const QString& samplePath,
                                 std::vector<session_atlas::catalog::SampleSourceProject> rows,
                                 const QString& message);
    void startPlaylistPreviewLoad(QString groupKey);
    void finishPlaylistPreviewLoad(std::uint64_t requestId,
                                   const QString& databasePath,
                                   const QString& groupKey,
                                   std::optional<session_atlas::flp::PlaylistPreview> preview,
                                   const QString& message);
    void startProjectDetailLoad(QString groupKey);
    void finishProjectDetailLoad(std::uint64_t requestId,
                                 const QString& databasePath,
                                 const QString& groupKey,
                                 std::optional<session_atlas::catalog::GroupDetail> detail,
                                 const QString& message);
    void startProjectHistoryLoad(QString groupKey);
    void finishProjectHistoryLoad(std::uint64_t requestId,
                                  const QString& databasePath,
                                  const QString& groupKey,
                                  session_atlas::catalog::ProjectHistory history,
                                  const QString& message);
    void startProjectComparisonLoad(QString groupKey, std::int64_t beforeProjectId, std::int64_t afterProjectId);
    void finishProjectComparisonLoad(std::uint64_t requestId,
                                     const QString& databasePath,
                                     const QString& groupKey,
                                     std::optional<session_atlas::catalog::ProjectComparison> comparison,
                                     const QString& message);
    void finishMidiPatternDetailRequest(std::uint64_t requestId,
                                        const QString& databasePath,
                                        std::int64_t patternRowId,
                                        std::optional<session_atlas::catalog::MidiPatternRow> row,
                                        const QString& message);
    void startNextMidiPatternDetailRequest();
    void finishMidiSimilarityRequest(std::uint64_t requestId,
                                     const QString& databasePath,
                                     session_atlas::catalog::MidiSimilarityResult result,
                                     const QString& message);
    void finishSampleSimilarityRequest(std::uint64_t requestId,
                                       const QString& databasePath,
                                       session_atlas::catalog::SampleSimilarityResult result,
                                       const QString& message);
    void startCatalogJob(session_atlas::catalog::CatalogJobKind kind, const QString& statusMessage);
    void refreshAfterCatalogChange(session_atlas::catalog::CatalogJobKind kind);
    void updateFolderWatcher();
    void startAutoSync();
    // A job the user asked for goes first; the update runs again afterwards
    void yieldAutoSync();
    void stopPollingIfFinished(const session_atlas::catalog::CatalogJobSnapshot& snapshot);

    QString database_path_;
    QString sqlite_dll_path_;
    QStringList sample_search_folders_;
    std::unique_ptr<session_atlas::catalog::CatalogService> service_;
    std::vector<session_atlas::catalog::GroupRow> projects_;
    std::size_t project_total_ = 0;
    std::optional<session_atlas::catalog::CatalogQueryOptions> last_project_options_;
    session_atlas::catalog::CatalogStats stats_;
    session_atlas::catalog::CatalogLookups lookups_;
    session_atlas::catalog::CatalogAnalytics analytics_;
    bool analytics_loaded_ = false;
    std::size_t analytics_limit_ = 50;
    double analytics_tempo_bucket_size_ = 5.0;
    std::vector<session_atlas::catalog::MidiPatternRow> midi_patterns_;
    session_atlas::catalog::MidiLibraryStats midi_stats_;
    std::size_t midi_pattern_total_ = 0;
    std::vector<session_atlas::catalog::SampleRow> samples_;
    session_atlas::catalog::SampleLibraryStats sample_stats_;
    std::size_t sample_total_ = 0;
    std::vector<session_atlas::catalog::SampleSourceProject> sample_sources_;
    std::vector<session_atlas::catalog::HealthIssueRow> health_issues_;
    std::size_t health_issue_total_ = 0;
    std::vector<session_atlas::catalog::ScanErrorRecord> scan_errors_;
    QHash<QString, session_atlas::flp::PlaylistPreview> playlist_preview_cache_;
    QHash<QString, session_atlas::catalog::GroupDetail> project_detail_cache_;
    QHash<QString, session_atlas::catalog::ProjectHistory> project_history_cache_;
    QHash<QString, std::shared_ptr<const session_atlas::catalog::ProjectComparison>> project_comparison_cache_;
    QStringList project_comparison_cache_order_;
    std::uint64_t projects_request_id_ = 0;
    std::uint64_t analytics_request_id_ = 0;
    std::uint64_t health_issues_request_id_ = 0;
    std::uint64_t midi_patterns_request_id_ = 0;
    std::uint64_t samples_request_id_ = 0;
    std::uint64_t sample_hydration_request_id_ = 0;
    std::uint64_t sample_sources_request_id_ = 0;
    std::uint64_t playlist_preview_request_id_ = 0;
    std::uint64_t project_detail_request_id_ = 0;
    std::uint64_t project_history_request_id_ = 0;
    std::uint64_t project_comparison_request_id_ = 0;
    bool project_comparison_load_running_ = false;
    std::optional<std::tuple<QString, std::int64_t, std::int64_t>> pending_project_comparison_;
    std::uint64_t midi_detail_request_id_ = 0;
    std::uint64_t midi_similarity_request_id_ = 0;
    std::uint64_t sample_similarity_request_id_ = 0;
    bool projects_refresh_running_ = false;
    bool analytics_refresh_running_ = false;
    bool health_issues_refresh_running_ = false;
    bool midi_patterns_refresh_running_ = false;
    bool samples_refresh_running_ = false;
    bool sample_sources_load_running_ = false;
    std::optional<session_atlas::catalog::CatalogQueryOptions> pending_project_options_;
    std::optional<std::pair<std::size_t, double>> pending_analytics_options_;
    std::optional<session_atlas::catalog::HealthIssueQueryOptions> pending_health_issue_options_;
    std::optional<session_atlas::catalog::MidiPatternQueryOptions> pending_midi_patterns_options_;
    std::optional<session_atlas::catalog::MidiPatternQueryOptions> last_midi_patterns_options_;
    std::optional<session_atlas::catalog::SampleQueryOptions> pending_sample_options_;
    std::optional<QString> pending_sample_sources_path_;
    QHash<std::int64_t, session_atlas::catalog::MidiPatternRow> midi_detail_cache_;
    QSet<std::int64_t> pending_midi_details_;
    QVector<std::int64_t> midi_detail_queue_;
    int midi_detail_workers_running_ = 0;
    QTimer job_poll_timer_;
    std::uint64_t active_job_id_ = 0;
    CatalogFolderWatcher folder_watcher_;
    QTimer auto_sync_timer_;
    QElapsedTimer auto_sync_clock_;
    bool auto_sync_enabled_ = true;
    bool auto_sync_running_ = false;
    bool auto_sync_shown_ = false;
    QVector<QThread*> background_threads_;
};
