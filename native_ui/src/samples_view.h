#pragma once

#include "catalog_types.h"
#include "native_browser_players.h"
#include "sample_source_table_model.h"
#include "sample_table_model.h"

#include <QString>
#include <QTimer>
#include <QWidget>

#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListView;
class QPushButton;
class QStackedWidget;
class QTableView;
class NativePreviewController;
class SampleCardDelegate;

// list/grid toggle + source project panel + sample player with waveform visualizer
class SamplesView : public QWidget {
    Q_OBJECT

public:
    explicit SamplesView(QWidget* parent = nullptr);

    session_atlas::catalog::SampleQueryOptions queryOptions() const;
    QString selectedSamplePath() const;
    QString selectedSampleRevealPath() const;
    QString selectedSourceGroupKey() const;
    void setPreviewController(NativePreviewController* controller);
    void setRows(std::vector<session_atlas::catalog::SampleRow> rows, const session_atlas::catalog::SampleLibraryStats& stats, std::size_t totalSamples);
    void showSimilarityResults(const session_atlas::catalog::SampleSimilarityResult& result);
    // For requests from other pages: the sample doesn't have to be in this page's list
    void findSimilarTo(const QString& sampleKey, const QString& sampleName);
    void setSources(std::vector<session_atlas::catalog::SampleSourceProject> rows);
    bool hasSourceSelection() const;
    bool toggleSelectedPreview();
    void focusSearch();
    void resetFilters();

signals:
    void refreshRequested();
    void sampleSelected(const QString& samplePath);
    void samplePreviewRequested(const QString& previewId, const QString& path, double startRatio);
    void revealSampleRequested(const QString& path);
    void similarityRequested(const QString& sampleKey);
    void viewProjectRequested(const QString& groupKey);
    void openProjectRequested(const QString& groupKey);
    void revealProjectRequested(const QString& groupKey);
    void selectionChanged();

private:
    void buildUi();
    void scheduleRefresh();
    void refreshNow();
    void refreshSampleSortIndicator();
    void sortSamplesFromHeader(int column);
    void findSelectedSimilar();
    void leaveSimilarityMode();
    void updateSamplePlayer();
    void updateSamplePlayerTransport();
    void updateViewModeChrome();
    void playSampleRow(int row, double startRatio = 0.0);
    void playSelectedSample(double startRatio = 0.0);
    void stepSamplePlayer(int direction);
    int nextSampleRow(int direction);
    std::size_t resultLimit() const;
    int selectedSampleModelRow() const;
    std::string selectedData(const QComboBox* combo) const;
    std::optional<std::size_t> optionalSize(const QComboBox* combo) const;
    std::optional<double> optionalDouble(const QComboBox* combo) const;
    void updateSampleActions();
    void updateSourceActions();
    void repaintPreview();
    void repaintSamplePreviewId(const QString& previewId);
    void repaintSampleContentRow(int row);
    int findVisibleSamplePreviewRow(const QString& previewId) const;
    bool samplePreviewRowMatches(int row, const QString& previewId) const;
    QString samplePreviewIdForRow(int row) const;
    void prefetchVisibleWaveforms();
    void updateFilterSuggestions(const std::vector<session_atlas::catalog::SampleRow>& rows);

    SampleTableModel sample_model_;
    SampleSourceTableModel source_model_;
    QComboBox* search_combo_ = nullptr;
    QComboBox* extension_combo_ = nullptr;
    QComboBox* min_projects_combo_ = nullptr;
    QComboBox* key_combo_ = nullptr;
    QComboBox* tempo_min_combo_ = nullptr;
    QComboBox* tempo_max_combo_ = nullptr;
    QComboBox* status_combo_ = nullptr;
    QComboBox* sort_combo_ = nullptr;
    QComboBox* view_combo_ = nullptr;
    QComboBox* result_limit_combo_ = nullptr;
    QCheckBox* descending_check_ = nullptr;
    QLabel* summary_label_ = nullptr;
    QWidget* similarity_bar_ = nullptr;
    QLabel* similarity_label_ = nullptr;
    QLabel* sources_label_ = nullptr;
    QPushButton* reveal_sample_button_ = nullptr;
    QPushButton* similar_button_ = nullptr;
    QPushButton* open_project_button_ = nullptr;
    QPushButton* reveal_project_button_ = nullptr;
    QTableView* sample_table_ = nullptr;
    QListView* sample_content_view_ = nullptr;
    QStackedWidget* sample_stack_ = nullptr;
    session_atlas::ui::BrowserPlayerPanel* sample_player_panel_ = nullptr;
    SampleCardDelegate* sample_delegate_ = nullptr;
    QWidget* player_waveform_ = nullptr;
    QTableView* source_table_ = nullptr;
    NativePreviewController* preview_controller_ = nullptr;
    // async playback state: active_preview_* tracks the currently playing row for repaint; player_stop_requested_
    // prevents auto-advance (repeat/shuffle) after the user explicitly hits stop
    QTimer waveform_prefetch_timer_;
    QTimer refresh_timer_;
    QString active_preview_id_;
    QString player_last_active_id_;
    QString pending_similarity_source_;
    session_atlas::ui::BrowserPlayerHistory player_history_;
    int active_preview_row_ = -1;
    double player_last_progress_ = 0.0;
    bool player_stop_requested_ = false;
};
