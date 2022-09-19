#pragma once

#include "catalog_types.h"
#include "project_history.h"

#include <QWidget>

#include <cstdint>
#include <optional>
#include <vector>

class QComboBox;
class QAction;
class QLabel;
class QProgressBar;
class QStackedWidget;
class QTabBar;
class QTableWidget;
class QToolButton;
class QTreeWidget;
class PlaylistPreviewCanvas;
class ChannelRackCanvas;
class MixerPreviewCanvas;

class ProjectHistoryView : public QWidget {
    Q_OBJECT

public:
    explicit ProjectHistoryView(QWidget* parent = nullptr, bool embedded = false);

    void setFamilies(const std::vector<session_atlas::catalog::GroupRow>& families);
    void showFamily(const QString& groupKey);
    void activateDefaultFamily(const QString& preferredGroupKey = {});
    void setHistory(const QString& groupKey, const session_atlas::catalog::ProjectHistory& history);
    void setComparison(const QString& groupKey, const session_atlas::catalog::ProjectComparison& comparison);
    void setHistoryLoading(const QString& groupKey);
    void setComparisonLoading(const QString& groupKey);
    void setError(const QString& groupKey, const QString& message);
    void clear();
    void focusSearch();
    void refreshTheme();
    QString selectedGroupKey() const;
    const session_atlas::catalog::ProjectComparison* comparison() const;
    int displayMode() const;
    QWidget* changesPage() const;

signals:
    void historyRequested(const QString& groupKey);
    void comparisonRequested(const QString& groupKey, std::int64_t beforeProjectId, std::int64_t afterProjectId);
    void openFileRequested(const QString& path);
    void revealFileRequested(const QString& path);
    void visualStateChanged();

private:
    void buildUi();
    void populateTimeline();
    void populateVersionSelectors();
    void populateArrangementSelector();
    void populatePatternSelector();
    void resetComparison();
    void updateVisualPreview();
    void selectComparison(std::int64_t beforeProjectId, std::int64_t afterProjectId);
    void requestComparison();
    void compareSelectedParent();
    void updateVersionActions();
    void populateComparison();
    void populatePlaylist();
    void populatePatterns();
    void populateChannels();
    void populateMixer();
    void populateAssets();
    void populateMetadata();
    void showPatternMenu(const QPoint& position);
    void showChannelMenu(const QPoint& position);
    void showMixerMenu(const QPoint& position);
    void showAssetMenu(const QPoint& position);
    bool verifySnapshot(const session_atlas::catalog::ProjectSnapshot& snapshot);
    const session_atlas::catalog::ProjectVersion* version(std::int64_t projectId) const;
    const session_atlas::catalog::ProjectSnapshot* snapshot(bool before) const;

    QString group_key_;
    std::optional<session_atlas::catalog::ProjectHistory> history_;
    std::optional<session_atlas::catalog::ProjectComparison> comparison_;
    QComboBox* family_combo_ = nullptr;
    QTreeWidget* timeline_ = nullptr;
    QComboBox* before_combo_ = nullptr;
    QComboBox* after_combo_ = nullptr;
    QComboBox* arrangement_combo_ = nullptr;
    QComboBox* pattern_combo_ = nullptr;
    QComboBox* change_type_combo_ = nullptr;
    QToolButton* versions_button_ = nullptr;
    QToolButton* swap_button_ = nullptr;
    QToolButton* actions_button_ = nullptr;
    QAction* compare_parent_action_ = nullptr;
    QAction* open_before_action_ = nullptr;
    QAction* open_after_action_ = nullptr;
    QAction* reveal_before_action_ = nullptr;
    QAction* reveal_after_action_ = nullptr;
    QLabel* status_label_ = nullptr;
    QProgressBar* loading_progress_ = nullptr;
    QLabel* change_summary_label_ = nullptr;
    QLabel* added_chip_ = nullptr;
    QLabel* removed_chip_ = nullptr;
    QLabel* modified_chip_ = nullptr;
    QLabel* moved_chip_ = nullptr;
    QTabBar* workspace_tabs_ = nullptr;
    QStackedWidget* workspace_stack_ = nullptr;
    QStackedWidget* changes_stack_ = nullptr;
    QWidget* changes_page_ = nullptr;
    PlaylistPreviewCanvas* playlist_canvas_ = nullptr;
    ChannelRackCanvas* channel_rack_canvas_ = nullptr;
    MixerPreviewCanvas* mixer_canvas_ = nullptr;
    QTableWidget* playlist_table_ = nullptr;
    QTableWidget* patterns_table_ = nullptr;
    QTableWidget* channels_table_ = nullptr;
    QTableWidget* mixer_table_ = nullptr;
    QTableWidget* assets_table_ = nullptr;
    QTableWidget* metadata_table_ = nullptr;
    std::int64_t requested_before_id_ = 0;
    std::int64_t requested_after_id_ = 0;
    bool embedded_ = false;
};
