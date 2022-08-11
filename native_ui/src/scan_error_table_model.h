#pragma once

#include "catalog_types.h"

#include <QAbstractTableModel>

#include <vector>

// shows FLP parse errors with red text on the message column
class ScanErrorTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column {
        CreatedColumn,
        FileColumn,
        PathColumn,
        MessageColumn,
        ColumnCount,
    };

    explicit ScanErrorTableModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

    void setRows(std::vector<session_atlas::catalog::ScanErrorRecord> rows);
    const session_atlas::catalog::ScanErrorRecord* rowAt(int row) const;

private:
    std::vector<session_atlas::catalog::ScanErrorRecord> rows_;
};
