#include "sample_table_model.h"

#include "ui_format.h"

#include "app_theme.h"

#include <QColor>
#include <QString>

#include <algorithm>
#include <cmath>
#include <utility>

namespace catalog = session_atlas::catalog;

namespace {

using session_atlas::ui::compactDateTime;
using session_atlas::ui::durationText;
using session_atlas::ui::fileNameHint;
using session_atlas::ui::text;

QStringList keySignatures(const std::string& value) {
    QStringList keys;
    for (auto key : text(value).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        key = key.trimmed();
        if (!key.isEmpty()) {
            keys.push_back(key);
        }
    }
    return keys;
}

// Many projects share drum samples; "A minor +11" beats an unreadable list
QString keySignatureText(const std::string& value) {
    const auto keys = keySignatures(value);
    if (keys.size() <= 2) {
        return keys.join(QStringLiteral(", "));
    }
    return QStringLiteral("%1 +%2").arg(keys.front()).arg(keys.size() - 1);
}

QString statusText(const catalog::SampleRow& row) {
    if (row.found_count > 0) {
        return QStringLiteral("Found");
    }
    if (row.missing_count > 0) {
        return QStringLiteral("Missing");
    }
    if (row.unresolved_count > 0) {
        return QStringLiteral("Unverified");
    }
    return QStringLiteral("Unchecked");
}

QColor statusColor(const catalog::SampleRow& row) {
    if (row.missing_count > 0 && row.found_count == 0) {
        return app_theme::error();
    }
    if (row.unresolved_count > 0 && row.found_count == 0) {
        return app_theme::warning();
    }
    return {};
}

QString tempoText(const catalog::SampleRow& row) {
    if (!row.tempo_min_bpm && !row.tempo_max_bpm) {
        return {};
    }
    const auto min = row.tempo_min_bpm.value_or(row.tempo_max_bpm.value_or(0.0));
    const auto max = row.tempo_max_bpm.value_or(min);
    if (std::abs(max - min) < 0.05) {
        return QStringLiteral("%1 BPM").arg(min, 0, 'f', 1);
    }
    return QStringLiteral("%1-%2 BPM").arg(min, 0, 'f', 1).arg(max, 0, 'f', 1);
}

QString similarityScoreText(const catalog::SampleRow& row) {
    return row.similarity_score ? QStringLiteral("%1%").arg(*row.similarity_score, 0, 'f', 1) : QString();
}

int compareText(const std::string& left, const std::string& right) {
    return QString::compare(text(left), text(right), Qt::CaseInsensitive);
}

// Sort by the displayed file name, then by full path for stable ties
int compareSampleName(const catalog::SampleRow& left, const catalog::SampleRow& right) {
    const auto result = QString::compare(fileNameHint(text(left.sample_path)), fileNameHint(text(right.sample_path)), Qt::CaseInsensitive);
    return result != 0 ? result : compareText(left.sample_path, right.sample_path);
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

}  // namespace

SampleTableModel::SampleTableModel(QObject* parent) : QAbstractTableModel(parent) {}

int SampleTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(rows_.size());
}

int SampleTableModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return ColumnCount;
}

QVariant SampleTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }

    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    if (role == Qt::TextAlignmentRole) {
        if (similarity_mode_) {
            switch (index.column()) {
                case SampleColumn:
                case StatusColumn:
                case FilesColumn:
                case KeyColumn:
                case LengthColumn:
                case FoundColumn:
                case MissingColumn:
                case UnverifiedColumn:
                case ModifiedColumn:
                    return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
                default:
                    return static_cast<int>(Qt::AlignVCenter);
            }
        }
        switch (index.column()) {
            case ReferencesColumn:
            case ProjectsColumn:
            case FilesColumn:
            case TempoColumn:
            case LengthColumn:
            case FoundColumn:
            case MissingColumn:
            case UnverifiedColumn:
                return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
            default:
                return static_cast<int>(Qt::AlignVCenter);
        }
    }
    if (role == Qt::ForegroundRole && index.column() == (similarity_mode_ ? ProjectsColumn : StatusColumn)) {
        const auto color = statusColor(row);
        if (color.isValid()) {
            return color;
        }
    }
    if (role != Qt::DisplayRole && role != Qt::ToolTipRole) {
        return {};
    }
    if (role == Qt::ToolTipRole) {
        if (index.column() == (similarity_mode_ ? TempoColumn : KeyColumn)) {
            return keySignatures(row.key_signatures).join(QStringLiteral(", "));
        }
        if (row.resolved_path.empty() || row.resolved_path == row.sample_path) {
            return text(row.sample_path);
        }
        return QStringLiteral("%1\nResolved: %2").arg(text(row.sample_path), text(row.resolved_path));
    }

    if (similarity_mode_) {
        switch (index.column()) {
            case SampleColumn:
                return similarityScoreText(row);
            case StatusColumn:
                return QString::number(static_cast<qulonglong>(row.similarity_cooccurrence_projects));
            case ReferencesColumn:
                return fileNameHint(text(row.sample_path));
            case ProjectsColumn:
                return statusText(row);
            case FilesColumn:
                return QString::number(static_cast<qulonglong>(row.reference_count));
            case KeyColumn:
                return QString::number(static_cast<qulonglong>(row.project_families));
            case TempoColumn:
                return keySignatureText(row.key_signatures);
            case LengthColumn:
                return durationText(row.duration_ms);
            case FoundColumn:
                return tempoText(row);
            case MissingColumn:
                return QString::number(static_cast<qulonglong>(row.found_count));
            case UnverifiedColumn:
                return QString::number(static_cast<qulonglong>(row.missing_count));
            case ModifiedColumn:
                return QString::number(static_cast<qulonglong>(row.unresolved_count));
            case ResolvedColumn:
                return text(row.resolved_path);
            default:
                return {};
        }
    }

    switch (index.column()) {
        case SampleColumn:
            return fileNameHint(text(row.sample_path));
        case StatusColumn:
            return statusText(row);
        case ReferencesColumn:
            return QString::number(static_cast<qulonglong>(row.reference_count));
        case ProjectsColumn:
            return QString::number(static_cast<qulonglong>(row.project_families));
        case FilesColumn:
            return QString::number(static_cast<qulonglong>(row.project_files));
        case KeyColumn:
            return keySignatureText(row.key_signatures);
        case TempoColumn:
            return tempoText(row);
        case LengthColumn:
            return durationText(row.duration_ms);
        case FoundColumn:
            return QString::number(static_cast<qulonglong>(row.found_count));
        case MissingColumn:
            return QString::number(static_cast<qulonglong>(row.missing_count));
        case UnverifiedColumn:
            return QString::number(static_cast<qulonglong>(row.unresolved_count));
        case ModifiedColumn:
            return compactDateTime(row.latest_modified);
        case ResolvedColumn:
            return text(row.resolved_path);
        default:
            return {};
    }
}

QVariant SampleTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }

    if (similarity_mode_) {
        switch (section) {
            case SampleColumn:
                return QStringLiteral("Similarity");
            case StatusColumn:
                return QStringLiteral("Together");
            case ReferencesColumn:
                return QStringLiteral("Sample");
            case ProjectsColumn:
                return QStringLiteral("Status");
            case FilesColumn:
                return QStringLiteral("Refs");
            case KeyColumn:
                return QStringLiteral("Projects");
            case TempoColumn:
                return QStringLiteral("Project keys");
            case LengthColumn:
                return QStringLiteral("Length");
            case FoundColumn:
                return QStringLiteral("Project tempo");
            case MissingColumn:
                return QStringLiteral("Found");
            case UnverifiedColumn:
                return QStringLiteral("Missing");
            case ModifiedColumn:
                return QStringLiteral("Unverified");
            case ResolvedColumn:
                return QStringLiteral("Resolved");
            default:
                return {};
        }
    }

    switch (section) {
        case SampleColumn:
            return QStringLiteral("Sample");
        case StatusColumn:
            return QStringLiteral("Status");
        case ReferencesColumn:
            return QStringLiteral("Refs");
        case ProjectsColumn:
            return QStringLiteral("Projects");
        case FilesColumn:
            return QStringLiteral("Files");
        case KeyColumn:
            return QStringLiteral("Project keys");
        case TempoColumn:
            return QStringLiteral("Project tempo");
        case LengthColumn:
            return QStringLiteral("Length");
        case FoundColumn:
            return QStringLiteral("Found");
        case MissingColumn:
            return QStringLiteral("Missing");
        case UnverifiedColumn:
            return QStringLiteral("Unverified");
        case ModifiedColumn:
            return QStringLiteral("Modified");
        case ResolvedColumn:
            return QStringLiteral("Resolved");
        default:
            return {};
    }
}

Qt::ItemFlags SampleTableModel::flags(const QModelIndex& index) const {
    auto flags = QAbstractTableModel::flags(index);
    if (index.isValid()) {
        flags |= Qt::ItemIsDragEnabled;
    }
    return flags;
}

Qt::DropActions SampleTableModel::supportedDragActions() const {
    return Qt::CopyAction;
}

void SampleTableModel::setSimilarityMode(bool active) {
    if (similarity_mode_ == active) {
        return;
    }
    // full reset required: column roles and header labels completely change in similarity mode
    beginResetModel();
    similarity_mode_ = active;
    endResetModel();
}

bool SampleTableModel::similarityMode() const noexcept {
    return similarity_mode_;
}

void SampleTableModel::setRows(std::vector<catalog::SampleRow> rows) {
    beginResetModel();
    rows_ = std::move(rows);
    endResetModel();
}

bool SampleTableModel::setDurationMs(const QString& samplePath, double durationMs) {
    if (samplePath.isEmpty() || !std::isfinite(durationMs) || durationMs <= 0.0) {
        return false;
    }
    bool updated = false;
    for (int rowIndex = 0; rowIndex < static_cast<int>(rows_.size()); ++rowIndex) {
        auto& row = rows_[static_cast<std::size_t>(rowIndex)];
        if (text(row.sample_path) != samplePath && text(row.resolved_path) != samplePath) {
            continue;
        }
        if (row.duration_ms && std::abs(*row.duration_ms - durationMs) < 0.5) {
            continue;
        }
        row.duration_ms = durationMs;
        emit dataChanged(index(rowIndex, LengthColumn), index(rowIndex, LengthColumn), {Qt::DisplayRole});
        updated = true;
    }
    return updated;
}

void SampleTableModel::sort(int column, Qt::SortOrder order) {
    if (rows_.empty()) {
        return;
    }
    beginResetModel();
    const int direction = order == Qt::AscendingOrder ? 1 : -1;
    std::stable_sort(rows_.begin(), rows_.end(), [column, direction, similarityMode = similarity_mode_](const catalog::SampleRow& left, const catalog::SampleRow& right) {
        int result = 0;
        if (similarityMode) {
            switch (column) {
                case SampleColumn: result = compareValue(left.similarity_score.value_or(-1.0), right.similarity_score.value_or(-1.0)); break;
                case StatusColumn: result = compareValue(left.similarity_cooccurrence_projects, right.similarity_cooccurrence_projects); break;
                case ReferencesColumn: result = compareSampleName(left, right); break;
                case ProjectsColumn: result = QString::compare(statusText(left), statusText(right), Qt::CaseInsensitive); break;
                case FilesColumn: result = compareValue(left.reference_count, right.reference_count); break;
                case KeyColumn: result = compareValue(left.project_families, right.project_families); break;
                case TempoColumn: result = compareText(left.key_signatures, right.key_signatures); break;
                case LengthColumn: result = compareValue(left.duration_ms.value_or(-1.0), right.duration_ms.value_or(-1.0)); break;
                case FoundColumn: result = compareValue(left.tempo_min_bpm.value_or(-1.0), right.tempo_min_bpm.value_or(-1.0)); break;
                case MissingColumn: result = compareValue(left.found_count, right.found_count); break;
                case UnverifiedColumn: result = compareValue(left.missing_count, right.missing_count); break;
                case ModifiedColumn: result = compareValue(left.unresolved_count, right.unresolved_count); break;
                case ResolvedColumn: result = compareText(left.resolved_path, right.resolved_path); break;
                default: break;
            }
        } else {
        switch (column) {
            case SampleColumn: result = compareSampleName(left, right); break;
            case StatusColumn: result = QString::compare(statusText(left), statusText(right), Qt::CaseInsensitive); break;
            case ReferencesColumn: result = compareValue(left.reference_count, right.reference_count); break;
            case ProjectsColumn: result = compareValue(left.project_families, right.project_families); break;
            case FilesColumn: result = compareValue(left.project_files, right.project_files); break;
            case KeyColumn: result = compareText(left.key_signatures, right.key_signatures); break;
            case TempoColumn: result = compareValue(left.tempo_min_bpm.value_or(-1.0), right.tempo_min_bpm.value_or(-1.0)); break;
            case LengthColumn: result = compareValue(left.duration_ms.value_or(-1.0), right.duration_ms.value_or(-1.0)); break;
            case FoundColumn: result = compareValue(left.found_count, right.found_count); break;
            case MissingColumn: result = compareValue(left.missing_count, right.missing_count); break;
            case UnverifiedColumn: result = compareValue(left.unresolved_count, right.unresolved_count); break;
            case ModifiedColumn: result = compareText(left.latest_modified, right.latest_modified); break;
            case ResolvedColumn: result = compareText(left.resolved_path, right.resolved_path); break;
            default: break;
        }
        }
        if (result == 0) {
            result = compareText(left.sample_path, right.sample_path);
        }
        return direction * result < 0;
    });
    endResetModel();
}

const catalog::SampleRow* SampleTableModel::rowAt(int row) const {
    if (row < 0 || row >= static_cast<int>(rows_.size())) {
        return nullptr;
    }
    return &rows_[static_cast<std::size_t>(row)];
}
