#include "scan_error_table_model.h"

#include "app_theme.h"
#include "ui_format.h"

#include <QBrush>
#include <QFileInfo>
#include <QString>

#include <algorithm>
#include <utility>

namespace catalog = session_atlas::catalog;

namespace {

using session_atlas::ui::text;

QString fileName(const std::string& path) {
    const auto value = text(path);
    const auto info = QFileInfo(value);
    // fall back to full path if QFileInfo somehow strips it to empty
    return info.fileName().isEmpty() ? value : info.fileName();
}

int compareText(const std::string& left, const std::string& right) {
    return QString::compare(text(left), text(right), Qt::CaseInsensitive);
}

}  // namespace

ScanErrorTableModel::ScanErrorTableModel(QObject* parent) : QAbstractTableModel(parent) {}

int ScanErrorTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(rows_.size());
}

int ScanErrorTableModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return ColumnCount;
}

QVariant ScanErrorTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }

    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    if (role == Qt::ForegroundRole && index.column() == MessageColumn) {
        return QBrush(app_theme::error());
    }
    if (role != Qt::DisplayRole && role != Qt::ToolTipRole) {
        return {};
    }
    if (role == Qt::ToolTipRole) {
        return text(row.path + "\n" + row.message);
    }

    switch (index.column()) {
        case CreatedColumn:
            return text(row.created_at);
        case FileColumn:
            return fileName(row.path);
        case PathColumn:
            return text(row.path);
        case MessageColumn:
            return text(row.message);
        default:
            return {};
    }
}

QVariant ScanErrorTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }

    switch (section) {
        case CreatedColumn:
            return QStringLiteral("Time");
        case FileColumn:
            return QStringLiteral("File");
        case PathColumn:
            return QStringLiteral("Path");
        case MessageColumn:
            return QStringLiteral("Error");
        default:
            return {};
    }
}

void ScanErrorTableModel::setRows(std::vector<catalog::ScanErrorRecord> rows) {
    beginResetModel();
    rows_ = std::move(rows);
    endResetModel();
}

void ScanErrorTableModel::sort(int column, Qt::SortOrder order) {
    if (rows_.empty()) {
        return;
    }
    beginResetModel();
    const int direction = order == Qt::AscendingOrder ? 1 : -1;
    std::stable_sort(rows_.begin(), rows_.end(), [column, direction](const catalog::ScanErrorRecord& left, const catalog::ScanErrorRecord& right) {
        int result = 0;
        switch (column) {
            case CreatedColumn: result = compareText(left.created_at, right.created_at); break;
            case FileColumn: result = QString::compare(fileName(left.path), fileName(right.path), Qt::CaseInsensitive); break;
            case PathColumn: result = compareText(left.path, right.path); break;
            case MessageColumn: result = compareText(left.message, right.message); break;
            default: break;
        }
        if (result == 0) {
            result = compareText(left.path, right.path);
        }
        return direction * result < 0;
    });
    endResetModel();
}

const catalog::ScanErrorRecord* ScanErrorTableModel::rowAt(int row) const {
    if (row < 0 || row >= static_cast<int>(rows_.size())) {
        return nullptr;
    }
    return &rows_[static_cast<std::size_t>(row)];
}
