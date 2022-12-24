#pragma once

#include "health_issue_table_model.h"

#include <QTimer>
#include <QWidget>

#include <string>

class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTableView;

// health check filter page - same pattern as CatalogView but for missing/unresolved refs
class HealthView : public QWidget {
    Q_OBJECT

public:
    explicit HealthView(QWidget* parent = nullptr);

    session_atlas::catalog::HealthIssueQueryOptions queryOptions() const;
    void setRows(std::vector<session_atlas::catalog::HealthIssueRow> rows, std::size_t totalIssues);
    void focusSearch();
    void resetFilters();

signals:
    void refreshRequested();

private:
    void buildUi();
    void scheduleRefresh();
    void refreshNow();
    std::string selectedData(const QComboBox* combo) const;
    void updateFilterSuggestions(const std::vector<session_atlas::catalog::HealthIssueRow>& rows);

    HealthIssueTableModel model_;
    QComboBox* search_combo_ = nullptr;
    QComboBox* kind_combo_ = nullptr;
    QComboBox* status_combo_ = nullptr;
    QComboBox* result_limit_combo_ = nullptr;
    QLabel* summary_label_ = nullptr;
    QPushButton* refresh_button_ = nullptr;
    QStackedWidget* result_stack_ = nullptr;
    QFrame* empty_state_ = nullptr;
    QLabel* empty_title_ = nullptr;
    QLabel* empty_detail_ = nullptr;
    QTableView* table_ = nullptr;
    QTimer refresh_timer_;
};
