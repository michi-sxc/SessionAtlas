#pragma once

#include "catalog_types.h"
#include "project_table_model.h"

#include <QString>
#include <QStringList>
#include <QSet>
#include <QTimer>
#include <QWidget>

#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QResizeEvent;
class QTableView;

// project grid with filter combos - refresh debounced so typing doesn't spam the DB
class CatalogView : public QWidget {
    Q_OBJECT

public:
    explicit CatalogView(QWidget* parent = nullptr);

    QString searchText() const;
    session_atlas::catalog::CatalogQueryOptions queryOptions() const;
    QString selectedGroupKey() const;
    void setRows(std::vector<session_atlas::catalog::GroupRow> rows, std::size_t totalProjects);
    void setFavorite(const QString& groupKey, bool favorite);
    void setFilterLookups(const session_atlas::catalog::CatalogLookups& lookups);
    bool hasSelection() const;
    void focusSearch();
    void resetFilters();

protected:
    void resizeEvent(QResizeEvent* event) override;

signals:
    void refreshRequested();
    void viewProjectRequested(const QString& groupKey);
    void versionControlRequested(const QString& groupKey);
    void openProjectRequested(const QString& groupKey);
    void revealProjectRequested(const QString& groupKey);
    void repairProjectsRequested(const QStringList& paths);
    void favoriteChangeRequested(const QString& groupKey, bool favorite);
    void tagChangeRequested(const QStringList& groupKeys, const QString& tag, bool tagged);
    void selectionChanged();

private:
    void buildUi();
    void resizeProjectColumns();
    QModelIndex primarySelectedIndex() const;
    void scheduleRefresh();
    void refreshNow();
    std::size_t resultLimit() const;
    std::optional<int> optionalInt(const QComboBox* combo) const;
    std::optional<double> optionalDouble(const QComboBox* combo) const;
    QString comboFilterText(const QComboBox* combo) const;
    QStringList selectedProjectPaths() const;
    QStringList selectedGroupKeys() const;
    QSet<QString> commonSelectedTags() const;

    ProjectTableModel project_model_;
    QComboBox* search_combo_ = nullptr;
    QComboBox* plugin_combo_ = nullptr;
    QComboBox* vendor_combo_ = nullptr;
    QComboBox* key_combo_ = nullptr;
    QComboBox* time_signature_combo_ = nullptr;
    QComboBox* tag_combo_ = nullptr;
    QComboBox* fl_major_combo_ = nullptr;
    QComboBox* year_combo_ = nullptr;
    QComboBox* tempo_min_combo_ = nullptr;
    QComboBox* tempo_max_combo_ = nullptr;
    QComboBox* sort_combo_ = nullptr;
    QComboBox* result_limit_combo_ = nullptr;
    QCheckBox* descending_check_ = nullptr;
    QCheckBox* comments_check_ = nullptr;
    QCheckBox* missing_check_ = nullptr;
    QCheckBox* midi_check_ = nullptr;
    QLabel* summary_label_ = nullptr;
    QTableView* project_table_ = nullptr;
    QTimer refresh_timer_;
    QStringList available_tags_;
};
