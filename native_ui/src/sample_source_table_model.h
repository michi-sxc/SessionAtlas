#pragma once

#include "catalog_types.h"

#include <QAbstractTableModel>

#include <vector>

// shows which projects reference a sample and their tempo/version info
class SampleSourceTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column {
        ProjectColumn,
        FileColumn,
        ReferencesColumn,
        FilesColumn,
        TempoColumn,
        VersionColumn,
        ModifiedColumn,
        ColumnCount,
    };

    explicit SampleSourceTableModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

    void setRows(std::vector<session_atlas::catalog::SampleSourceProject> rows);
    const session_atlas::catalog::SampleSourceProject* rowAt(int row) const;

private:
    std::vector<session_atlas::catalog::SampleSourceProject> rows_;
};
