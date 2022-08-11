#pragma once

#include "catalog_types.h"

#include <QAbstractTableModel>

#include <cstdint>
#include <vector>

// dual mode table model: normal columns or similarity-score columns depending on similarity_mode_
class MidiPatternTableModel : public QAbstractTableModel {
    Q_OBJECT

public:
    enum Column {
        ProjectColumn,
        PatternColumn,
        KeyColumn,
        TempoColumn,
        NotesColumn,
        ChannelsColumn,
        DurationColumn,
        PpqColumn,
        FileColumn,
        ColumnCount,
    };

    explicit MidiPatternTableModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    Qt::DropActions supportedDragActions() const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

    void setSimilarityMode(bool active);
    void setRows(std::vector<session_atlas::catalog::MidiPatternRow> rows);
    bool updateRow(const session_atlas::catalog::MidiPatternRow& row, bool notify = true);
    const session_atlas::catalog::MidiPatternRow* rowAt(int row) const;

private:
    std::vector<session_atlas::catalog::MidiPatternRow> rows_;
    bool similarity_mode_ = false;
};
