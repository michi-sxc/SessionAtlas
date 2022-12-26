#pragma once

#include "catalog_controller.h"
#include "native_preview_controller.h"

#include <QElapsedTimer>
#include <QHash>
#include <QMainWindow>
#include <QSet>
#include <QStringList>
#include <QUrl>

#include <cstdint>

class QAction;
class AnalyticsView;
class CatalogView;
class QCloseEvent;
class QEvent;
class HealthView;
class QLabel;
class QListWidget;
class MidiPatternsView;
class UpdateManager;
class PlaylistPreviewView;
class QProgressBar;
class QPushButton;
class ScanErrorsView;
class SamplesView;
class QShowEvent;
class QStackedWidget;
class QWidget;

namespace app_theme {
enum class Theme;
}

// central coordinator: owns all views, routes signals between them and CatalogController
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget* parent = nullptr);

private slots:
    void createCatalog();
    void chooseCatalog();
    void chooseScanFolder();
    void refreshCurrentPage();
    void manageSampleSearchFolders();
    void refreshAnalytics();
    void refreshMidiPatterns();
    void refreshPlaylistPreview();
    void showProjectView(const QString& groupKey);
    void showVersionControl(const QString& groupKey);
    void refreshSamples();
    void loadSampleSources(const QString& samplePath);
    void showMidiPatternDetails(std::int64_t patternRowId);
    void exportCatalogCsv();
    void exportCatalogJson();
    void refreshAllHealth();
    void rescanChangedProjects();
    void pruneDeletedProjects();
    void optimizeDatabase();
    void vacuumDatabase();
    void refreshProjects();
    void refreshHealthIssues();
    void refreshScanErrors();
    void openSelectedProject();
    void revealSelectedProject();
    void repairFlp();
    void repairFlps();
    void focusCurrentSearch();
    void resetCurrentFilters();
    void updateJobStatus(const session_atlas::catalog::CatalogJobSnapshot& snapshot);
    void showError(const QString& message);
    void exportDiagnostics();
    void showLicenseDialog();
    void showAboutDialog();
    void checkForUpdatesOnce();
    void openUpdateDownloadPage();
    void onUpdateButtonClicked();

protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    QString selectedGroupKey() const;
    session_atlas::catalog::CatalogQueryOptions catalogExportOptions() const;
    void exportCatalog(bool json);
    bool createCatalogFromDialog();
    bool openCatalogFromDialog();
    bool ensureCatalogForScan();
    bool resolveSqliteDll(QString& sqliteDllPath, bool allowPrompt = true);
    void buildUi();
    void connectSignals();
    bool toggleCurrentPreview();
    void restoreSettings();
    void saveSettings();
    void applyTheme(app_theme::Theme theme, bool persist);
    void updateThemeActions();
    void updateActions();
    void decoratePageActions(QWidget* root);
    void requestProjectPreviewLoad(const QString& groupKey);
    bool isCurrentProjectPreviewResponse(const QString& groupKey) const;
    QString displayNameForGroup(const QString& groupKey) const;
    void beginProjectPreviewProgress(const QString& groupKey);
    void finishProjectPreviewProgress(const QString& groupKey);
    void updateProjectPreviewProgress();
    void repairFlpPath(const QString& source, const QString& scanError = {});
    void repairFlpPaths(const QStringList& sources, const QStringList& scanErrors = {});
    void showPreviousCrashReportNotice();
    void showUpdateAvailable(const QString& latestVersion, const QUrl& downloadUrl);
    void setUpdateButton(const QString& text, const QString& toolTip);
    QString diagnosticsText() const;

    CatalogController controller_;
    NativePreviewController preview_controller_;
    QString active_project_group_key_;
    QString preview_loading_group_key_;
    QString preview_loading_display_name_;
    AnalyticsView* analytics_view_ = nullptr;
    CatalogView* catalog_view_ = nullptr;
    HealthView* health_view_ = nullptr;
    MidiPatternsView* midi_patterns_view_ = nullptr;
    PlaylistPreviewView* playlist_preview_view_ = nullptr;
    ScanErrorsView* scan_errors_view_ = nullptr;
    SamplesView* samples_view_ = nullptr;
    QListWidget* nav_list_ = nullptr;
    QStackedWidget* page_stack_ = nullptr;
    QWidget* job_panel_ = nullptr;
    QLabel* status_label_ = nullptr;
    QLabel* catalog_label_ = nullptr;
    QPushButton* update_button_ = nullptr;
    UpdateManager* updates_ = nullptr;
    QProgressBar* progress_bar_ = nullptr;
    QPushButton* cancel_button_ = nullptr;
    QAction* new_catalog_action_ = nullptr;
    QAction* open_catalog_action_ = nullptr;
    QAction* scan_action_ = nullptr;
    QAction* refresh_action_ = nullptr;
    QAction* focus_search_action_ = nullptr;
    QAction* clear_filters_action_ = nullptr;
    QAction* open_project_action_ = nullptr;
    QAction* reveal_project_action_ = nullptr;
    QAction* version_control_action_ = nullptr;
    QAction* repair_flp_action_ = nullptr;
    QAction* batch_repair_flps_action_ = nullptr;
    QAction* export_csv_action_ = nullptr;
    QAction* export_json_action_ = nullptr;
    QAction* sample_search_folders_action_ = nullptr;
    QAction* refresh_health_action_ = nullptr;
    QAction* rescan_changed_action_ = nullptr;
    QAction* build_midi_similarity_action_ = nullptr;
    QAction* build_sample_acoustic_action_ = nullptr;
    QAction* prune_deleted_action_ = nullptr;
    QAction* optimize_database_action_ = nullptr;
    QAction* vacuum_database_action_ = nullptr;
    QHash<QString, QAction*> theme_actions_;
    QStringList sample_search_folders_;
    QAction* export_diagnostics_action_ = nullptr;
    QAction* license_action_ = nullptr;
    QAction* about_action_ = nullptr;
    QElapsedTimer job_timer_;
    QSet<std::int64_t> pending_midi_detail_dialogs_;
    QHash<std::int64_t, double> pending_midi_previews_;
    QUrl update_download_url_;
    QString ready_installer_path_;
    bool update_downloading_ = false;
    int preview_loading_remaining_ = 0;
    QTimer preview_busy_timer_;
    int preview_progress_target_ = 0;
    bool update_check_started_ = false;
    bool job_timer_active_ = false;
    bool catalog_job_active_ = false;
    bool preview_loading_active_ = false;
};
