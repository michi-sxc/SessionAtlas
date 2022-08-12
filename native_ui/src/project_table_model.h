#pragma once

#include "catalog_types.h"

#include <QAbstractTableModel>
#include <QString>

#include <vector>

class ProjectTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    // columns match the catalog grid: name, file, version, tempo, health, favorite, etc
    enum Column {
        NameColumn,
        FileColumn,
        ModifiedColumn,
        VersionColumn,
        TempoColumn,
        KeyColumn,
        TimeSignatureColumn,
        PpqColumn,
        VariantsColumn,
        TimeSpentColumn,
        SamplesColumn,
        PluginsColumn,
        HealthColumn,
        TagsColumn,
        FavoriteColumn,
        ColumnCount,
    };

    explicit ProjectTableModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

    void setRows(std::vector<session_atlas::catalog::GroupRow> rows);
    bool setFavorite(const QString& groupKey, bool favorite);
    const session_atlas::catalog::GroupRow* rowAt(int row) const;

private:
    std::vector<session_atlas::catalog::GroupRow> rows_;
};
