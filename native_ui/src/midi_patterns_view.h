#pragma once

#include "catalog_types.h"
#include "midi_pattern_table_model.h"
#include "native_browser_players.h"

#include <QSet>
#include <QString>
#include <QTimer>
#include <QWidget>

#include <cstdint>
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
class MidiPatternCardDelegate;
class MidiPatternTablePreviewDelegate;
class NativePreviewController;

// list/grid toggle + player panel + similarity mode overlay bar
class MidiPatternsView : public QWidget {
    Q_OBJECT

public:
    explicit MidiPatternsView(QWidget* parent = nullptr);

    session_atlas::catalog::MidiPatternQueryOptions queryOptions() const;
    QString selectedGroupKey() const;
    std::int64_t selectedPatternRowId() const;
    void setPreviewController(NativePreviewController* controller);
    void setRows(std::vector<session_atlas::catalog::MidiPatternRow> rows, const session_atlas::catalog::MidiLibraryStats& stats, std::size_t totalPatterns);
    void updatePatternDetail(const session_atlas::catalog::MidiPatternRow& row);
    void showSimilarityResults(const session_atlas::catalog::MidiSimilarityResult& result);
    bool hasSelection() const;
    bool toggleSelectedPreview();
    void focusSearch();
    void resetFilters();

signals:
    void refreshRequested();
    void openProjectRequested(const QString& groupKey);
    void revealProjectRequested(const QString& groupKey);
    void detailsRequested(std::int64_t patternRowId);
    void previewRequested(std::int64_t patternRowId, double startRatio);
    void detailPrefetchRequested(std::int64_t patternRowId);
    void similarityRequested(std::int64_t patternRowId);
    void buildSimilarityIndexRequested();
    void selectionChanged();
    void statusMessage(const QString& message);

private:
    void buildUi();
    void scheduleRefresh();
    void refreshNow();
    std::size_t resultLimit() const;
    int selectedModelRow() const;
    std::vector<int> selectedModelRows() const;
    const session_atlas::catalog::MidiPatternRow* selectedRow() const;
    void exportSelectedMidi();
    void showSelectedDetails();
    void findSelectedSimilar();
    void leaveSimilarityMode();
    void showContextMenu(QWidget* source, const QPoint& position);
    void updateRowActions();
    void updateMidiPlayer();
    void updateMidiPlayerTransport();
    void updateViewModeChrome();
    void playMidiRow(int row, double startRatio = 0.0);
    void playSelectedMidi(double startRatio = 0.0);
    void stepMidiPlayer(int direction);
    int nextMidiRow(int direction);
    void repaintPreview();
    void repaintPreviewId(const QString& previewId);
    void repaintContentRow(int row);
    int findVisiblePreviewRow(const QString& previewId) const;
    bool previewRowMatches(int row, const QString& previewId) const;
    QString previewIdForRow(int row) const;
    bool contentRectVisible(int row) const;
    void prefetchVisibleDetails();
    void updateFilterSuggestions(const std::vector<session_atlas::catalog::MidiPatternRow>& rows);
    std::optional<double> optionalDouble(const QComboBox* combo) const;
    std::optional<std::size_t> optionalSize(const QComboBox* combo) const;

    MidiPatternTableModel model_;
    QComboBox* search_combo_ = nullptr;
    QComboBox* key_combo_ = nullptr;
    QComboBox* tempo_min_combo_ = nullptr;
    QComboBox* tempo_max_combo_ = nullptr;
    QComboBox* min_notes_combo_ = nullptr;
    QComboBox* sort_combo_ = nullptr;
    QCheckBox* descending_check_ = nullptr;
    QLabel* summary_label_ = nullptr;
    QWidget* similarity_bar_ = nullptr;
    QLabel* similarity_label_ = nullptr;
    QComboBox* view_combo_ = nullptr;
    QComboBox* result_limit_combo_ = nullptr;
    QPushButton* export_button_ = nullptr;
    QPushButton* details_button_ = nullptr;
    QPushButton* similar_button_ = nullptr;
    QPushButton* open_button_ = nullptr;
    QPushButton* reveal_button_ = nullptr;
    QTableView* table_ = nullptr;
    QListView* content_view_ = nullptr;
    QStackedWidget* result_stack_ = nullptr;
    session_atlas::ui::BrowserPlayerPanel* player_panel_ = nullptr;
    MidiPatternCardDelegate* content_delegate_ = nullptr;
    MidiPatternTablePreviewDelegate* table_preview_delegate_ = nullptr;
    QWidget* player_roll_ = nullptr;
    NativePreviewController* preview_controller_ = nullptr;
    QSet<std::int64_t> requested_detail_ids_;
    QTimer detail_prefetch_timer_;
    QTimer detail_repaint_timer_;
    QTimer scroll_idle_timer_;
    QTimer refresh_timer_;
    QString active_preview_id_;
    QString player_last_active_id_;
    QString pending_similarity_source_;
    session_atlas::ui::BrowserPlayerHistory player_history_;
    int active_preview_row_ = -1;
    double player_last_progress_ = 0.0;
    bool scrolling_ = false;
    bool player_stop_requested_ = false;
};
