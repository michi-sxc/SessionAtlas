#pragma once

#include "catalog_types.h"

#include <QAbstractTableModel>

#include <vector>

class HealthIssueTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    // shows missing / unresolved samples and plugins with status color coding
    enum Column {
        ProjectColumn,
        FileColumn,
        KindColumn,
        StatusColumn,
        LabelColumn,
        PathColumn,
        ResolvedColumn,
        ReasonColumn,
        ColumnCount,
    };

    explicit HealthIssueTableModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

    void setRows(std::vector<session_atlas::catalog::HealthIssueRow> rows);
    const session_atlas::catalog::HealthIssueRow* rowAt(int row) const;

private:
    std::vector<session_atlas::catalog::HealthIssueRow> rows_;
};
