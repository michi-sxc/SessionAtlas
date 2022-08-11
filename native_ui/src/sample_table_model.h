#pragma once

#include "catalog_types.h"

#include <QAbstractTableModel>

#include <vector>

// dual mode: normal columns or similarity-score columns when in similarity mode
class SampleTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column {
        SampleColumn,
        StatusColumn,
        ReferencesColumn,
        ProjectsColumn,
        FilesColumn,
        KeyColumn,
        TempoColumn,
        LengthColumn,
        FoundColumn,
        MissingColumn,
        UnverifiedColumn,
        ModifiedColumn,
        ResolvedColumn,
        ColumnCount,
    };

    explicit SampleTableModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    Qt::DropActions supportedDragActions() const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

    void setSimilarityMode(bool active);
    bool similarityMode() const noexcept;
    void setRows(std::vector<session_atlas::catalog::SampleRow> rows);
    bool setDurationMs(const QString& samplePath, double durationMs);
    const session_atlas::catalog::SampleRow* rowAt(int row) const;

private:
    std::vector<session_atlas::catalog::SampleRow> rows_;
    bool similarity_mode_ = false;
};
