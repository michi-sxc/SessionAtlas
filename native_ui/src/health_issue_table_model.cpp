#include "health_issue_table_model.h"

#include "ui_format.h"

#include "app_theme.h"

#include <QBrush>
#include <QColor>
#include <QString>

#include <algorithm>
#include <utility>

namespace catalog = session_atlas::catalog;

namespace {

using session_atlas::ui::text;

QString statusText(const std::string& status) {
    if (status == "missing") {
        return QStringLiteral("Missing");
    }
    if (status == "unresolved") {
        return QStringLiteral("Unverified");
    }
    if (status == "deferred") {
        return QStringLiteral("Deferred");
    }
    if (status == "found") {
        return QStringLiteral("Found");
    }
    return text(status);
}

int compareText(const std::string& left, const std::string& right) {
    return QString::compare(text(left), text(right), Qt::CaseInsensitive);
}

}  // namespace

HealthIssueTableModel::HealthIssueTableModel(QObject* parent) : QAbstractTableModel(parent) {}

int HealthIssueTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(rows_.size());
}

int HealthIssueTableModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return ColumnCount;
}

QVariant HealthIssueTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }

    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    // priority order matters - Qt stops at first matching ForegroundRole, missing > unverified > deferred > found
    if (role == Qt::ForegroundRole && index.column() == StatusColumn) {
        if (row.status == "missing") {
            return QBrush(app_theme::error());
        }
        if (row.status == "unresolved") {
            return QBrush(app_theme::warning());
        }
        if (row.status == "deferred") {
            return QBrush(app_theme::mutedText());
        }
        if (row.status == "found") {
            return QBrush(app_theme::success());
        }
    }

    if (role == Qt::TextAlignmentRole && (index.column() == KindColumn || index.column() == StatusColumn)) {
        return static_cast<int>(Qt::AlignCenter);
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
        case KindColumn:
            return text(row.kind);
        case StatusColumn:
            return statusText(row.status);
        case LabelColumn:
            return text(row.label);
        case PathColumn:
            return text(row.path);
        case ResolvedColumn:
            return text(row.resolved_path);
        case ReasonColumn:
            return text(row.reason);
        default:
            return {};
    }
}

QVariant HealthIssueTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }

    switch (section) {
        case ProjectColumn:
            return QStringLiteral("Project");
        case FileColumn:
            return QStringLiteral("File");
        case KindColumn:
            return QStringLiteral("Kind");
        case StatusColumn:
            return QStringLiteral("Status");
        case LabelColumn:
            return QStringLiteral("Reference");
        case PathColumn:
            return QStringLiteral("Saved Path");
        case ResolvedColumn:
            return QStringLiteral("Resolved Path");
        case ReasonColumn:
            return QStringLiteral("Reason");
        default:
            return {};
    }
}

void HealthIssueTableModel::setRows(std::vector<catalog::HealthIssueRow> rows) {
    beginResetModel();
    rows_ = std::move(rows);
    endResetModel();
}

void HealthIssueTableModel::sort(int column, Qt::SortOrder order) {
    if (rows_.empty()) {
        return;
    }
    beginResetModel();
    const int direction = order == Qt::AscendingOrder ? 1 : -1;
    std::stable_sort(rows_.begin(), rows_.end(), [column, direction](const catalog::HealthIssueRow& left, const catalog::HealthIssueRow& right) {
        int result = 0;
        switch (column) {
            case ProjectColumn: result = compareText(left.group_name, right.group_name); break;
            case FileColumn: result = compareText(left.file_name, right.file_name); break;
            case KindColumn: result = compareText(left.kind, right.kind); break;
            case StatusColumn: result = compareText(left.status, right.status); break;
            case LabelColumn: result = compareText(left.label, right.label); break;
            case PathColumn: result = compareText(left.path, right.path); break;
            case ResolvedColumn: result = compareText(left.resolved_path, right.resolved_path); break;
            case ReasonColumn: result = compareText(left.reason, right.reason); break;
            default: break;
        }
        if (result == 0) {
            result = compareText(left.group_name, right.group_name);
        }
        return direction * result < 0;
    });
    endResetModel();
}

const catalog::HealthIssueRow* HealthIssueTableModel::rowAt(int row) const {
    if (row < 0 || row >= static_cast<int>(rows_.size())) {
        return nullptr;
    }
    return &rows_[static_cast<std::size_t>(row)];
}
