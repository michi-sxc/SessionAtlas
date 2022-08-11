#pragma once

#include "scan_error_table_model.h"

#include <QWidget>
#include <QStringList>

#include <vector>

class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTableView;

// client-side filtered error list with repair actions for corrupted FLPs
class ScanErrorsView : public QWidget {
    Q_OBJECT

public:
    explicit ScanErrorsView(QWidget* parent = nullptr);

    std::size_t limit() const;
    void setRows(std::vector<session_atlas::catalog::ScanErrorRecord> rows);
    void focusSearch();
    void resetFilters();

signals:
    void refreshRequested();
    void revealRequested(const QString& path);
    void repairRequested(const QStringList& paths, const QStringList& scanErrors);

private:
    void buildUi();
    void applyFilter();
    void updateFilterSuggestions();
    void emitSelectedRepairRequest();
    void updateSelectionActions();
    const session_atlas::catalog::ScanErrorRecord* selectedRow() const;
    std::vector<const session_atlas::catalog::ScanErrorRecord*> selectedRows() const;
    QString selectedPath() const;

    ScanErrorTableModel model_;
    std::vector<session_atlas::catalog::ScanErrorRecord> all_rows_;
    QComboBox* search_combo_ = nullptr;
    QComboBox* limit_combo_ = nullptr;
    QLabel* summary_label_ = nullptr;
    QPushButton* refresh_button_ = nullptr;
    QPushButton* reveal_button_ = nullptr;
    QPushButton* repair_button_ = nullptr;
    QStackedWidget* result_stack_ = nullptr;
    QFrame* empty_state_ = nullptr;
    QTableView* table_ = nullptr;
};
