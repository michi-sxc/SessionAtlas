#include "sample_source_table_model.h"

#include "ui_format.h"

#include <QString>

#include <algorithm>
#include <optional>
#include <utility>

namespace catalog = session_atlas::catalog;

namespace {

using session_atlas::ui::text;

using session_atlas::ui::tempoText;

int compareText(const std::string& left, const std::string& right) {
    return QString::compare(text(left), text(right), Qt::CaseInsensitive);
}

template <typename T>
int compareValue(const T& left, const T& right) {
    if (left < right) {
        return -1;
    }
    if (right < left) {
        return 1;
    }
    return 0;
}

template <typename T>
int compareOptional(const std::optional<T>& left, const std::optional<T>& right) {
    if (left && right) {
        return compareValue(*left, *right);
    }
    // values sort before nulls (nulls-last), swap signs if you want nulls-first
    if (left) {
        return -1;
    }
    if (right) {
        return 1;
    }
    return 0;
}

}  // namespace

SampleSourceTableModel::SampleSourceTableModel(QObject* parent) : QAbstractTableModel(parent) {}

int SampleSourceTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(rows_.size());
}

int SampleSourceTableModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return ColumnCount;
}

QVariant SampleSourceTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }

    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    if (role == Qt::TextAlignmentRole) {
        switch (index.column()) {
            case ReferencesColumn:
            case FilesColumn:
            case TempoColumn:
                return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
            default:
                return static_cast<int>(Qt::AlignVCenter);
        }
    }
    if (role != Qt::DisplayRole && role != Qt::ToolTipRole) {
        return {};
    }
    if (role == Qt::ToolTipRole) {
        return text(row.path);
    }

    switch (index.column()) {
        case ProjectColumn:
            return text(row.group_name);
        case FileColumn:
            return text(row.file_name);
        case ReferencesColumn:
            return QString::number(static_cast<qulonglong>(row.reference_count));
        case FilesColumn:
            return QString::number(static_cast<qulonglong>(row.file_count));
        case TempoColumn:
            return tempoText(row.tempo_bpm);
        case VersionColumn:
            return text(row.fl_version);
        case ModifiedColumn:
            return text(row.modified);
        default:
            return {};
    }
}

QVariant SampleSourceTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }

    switch (section) {
        case ProjectColumn:
            return QStringLiteral("Project");
        case FileColumn:
            return QStringLiteral("File");
        case ReferencesColumn:
            return QStringLiteral("Refs");
        case FilesColumn:
            return QStringLiteral("Files");
        case TempoColumn:
            return QStringLiteral("Tempo");
        case VersionColumn:
            return QStringLiteral("FL Version");
        case ModifiedColumn:
            return QStringLiteral("Modified");
        default:
            return {};
    }
}

void SampleSourceTableModel::setRows(std::vector<catalog::SampleSourceProject> rows) {
    beginResetModel();
    rows_ = std::move(rows);
    endResetModel();
}

void SampleSourceTableModel::sort(int column, Qt::SortOrder order) {
    if (rows_.empty()) {
        return;
    }
    beginResetModel();
    const int direction = order == Qt::AscendingOrder ? 1 : -1;
    std::stable_sort(rows_.begin(), rows_.end(), [column, direction](const catalog::SampleSourceProject& left, const catalog::SampleSourceProject& right) {
        int result = 0;
        switch (column) {
            case ProjectColumn: result = compareText(left.group_name, right.group_name); break;
            case FileColumn: result = compareText(left.file_name, right.file_name); break;
            case ReferencesColumn: result = compareValue(left.reference_count, right.reference_count); break;
            case FilesColumn: result = compareValue(left.file_count, right.file_count); break;
            case TempoColumn: result = compareOptional(left.tempo_bpm, right.tempo_bpm); break;
            case VersionColumn: result = compareText(left.fl_version, right.fl_version); break;
            case ModifiedColumn: result = compareText(left.modified, right.modified); break;
            default: break;
        }
        if (result == 0) {
            result = compareText(left.group_name, right.group_name);
        }
        return direction * result < 0;
    });
    endResetModel();
}

const catalog::SampleSourceProject* SampleSourceTableModel::rowAt(int row) const {
    if (row < 0 || row >= static_cast<int>(rows_.size())) {
        return nullptr;
    }
    return &rows_[static_cast<std::size_t>(row)];
}
