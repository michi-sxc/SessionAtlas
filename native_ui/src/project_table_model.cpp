#include "project_table_model.h"

#include "ui_format.h"

#include "app_theme.h"

#include <QBrush>
#include <QColor>
#include <QString>

#include <algorithm>

namespace catalog = session_atlas::catalog;

namespace {

QString text(const std::string& value) {
    auto result = QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
    for (qsizetype index = 0; index < result.size(); ++index) {
        const auto ch = result.at(index);
        const auto code = ch.unicode();
        const auto category = ch.category();
        if (code == 0xFFFD || code < 0x20 || (code >= 0x7F && code <= 0x9F)
            || category == QChar::Other_Format || category == QChar::Other_Control
            || category == QChar::Other_Surrogate || category == QChar::Other_PrivateUse
            || category == QChar::Other_NotAssigned) {
            result[index] = QLatin1Char('?');
        }
    }
    return result;
}

QString number(std::size_t value) {
    return QString::number(static_cast<qulonglong>(value));
}

QString number(std::uint16_t value) {
    return QString::number(static_cast<unsigned int>(value));
}

using session_atlas::ui::tempoText;

QString durationText(const std::optional<double>& value) {
    if (!value) {
        return QString();
    }
    const auto total_seconds = static_cast<qint64>(*value + 0.5);
    const auto hours = total_seconds / 3600;
    const auto minutes = (total_seconds % 3600) / 60;
    if (hours <= 0) {
        return QStringLiteral("%1m").arg(minutes);
    }
    return QStringLiteral("%1h %2m").arg(hours).arg(minutes, 2, 10, QLatin1Char('0'));
}

std::size_t confirmedHealthIssueCount(const catalog::HealthRecord& health) {
    return health.missing_sample_count + health.missing_plugin_path_count;
}

std::size_t unverifiedHealthCount(const catalog::HealthRecord& health) {
    return health.unresolved_sample_count + health.unresolved_plugin_path_count;
}

std::size_t deferredHealthCount(const catalog::HealthRecord& health) {
    return health.deferred_sample_count + health.deferred_plugin_path_count;
}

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
    if (left) {
        return -1;
    }
    if (right) {
        return 1;
    }
    return 0;
}

}  // namespace

ProjectTableModel::ProjectTableModel(QObject* parent) : QAbstractTableModel(parent) {}

int ProjectTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(rows_.size());
}

int ProjectTableModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return ColumnCount;
}

QVariant ProjectTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }

    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    const auto health_issues = confirmedHealthIssueCount(row.health);
    const auto unverified_refs = unverifiedHealthCount(row.health);
    const auto deferred_refs = deferredHealthCount(row.health);

    // priority order matters - Qt stops at first matching ForegroundRole, error > warning > deferred > ok
    if (role == Qt::ForegroundRole && health_issues > 0 && index.column() == HealthColumn) {
        return QBrush(app_theme::error());
    }
    if (role == Qt::ForegroundRole && health_issues == 0 && unverified_refs > 0 && index.column() == HealthColumn) {
        return QBrush(app_theme::warning());
    }
    if (role == Qt::ForegroundRole && health_issues == 0 && unverified_refs == 0 && deferred_refs > 0 && index.column() == HealthColumn) {
        return QBrush(app_theme::mutedText());
    }
    if (role == Qt::ForegroundRole && health_issues == 0 && unverified_refs == 0 && deferred_refs == 0 && index.column() == HealthColumn) {
        return QBrush(app_theme::success());
    }

    if (role == Qt::TextAlignmentRole) {
        switch (index.column()) {
            case TempoColumn:
            case PpqColumn:
            case VariantsColumn:
            case TimeSpentColumn:
            case SamplesColumn:
            case PluginsColumn:
                return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
            default:
                return static_cast<int>(Qt::AlignVCenter);
        }
    }

    if (role != Qt::DisplayRole && role != Qt::ToolTipRole) {
        return {};
    }

    if (role == Qt::ToolTipRole && index.column() == VariantsColumn) {
        return QStringLiteral("%1 unique variant(s), %2 file(s)")
            .arg(static_cast<qulonglong>(row.distinct_hash_count))
            .arg(static_cast<qulonglong>(row.file_count));
    }
    if (role == Qt::ToolTipRole && index.column() == HealthColumn) {
        if (health_issues == 0 && unverified_refs == 0 && deferred_refs == 0) {
            return QStringLiteral("No confirmed missing references");
        }
        if (health_issues == 0 && unverified_refs == 0) {
            return QStringLiteral("%1 reference(s) cataloged but not checked on disk during scan. Run Refresh Health for verification.")
                .arg(static_cast<qulonglong>(deferred_refs));
        }
        if (health_issues == 0) {
            return QStringLiteral("No confirmed missing references. %1 reference(s) could not be verified on disk; FL Studio search paths may still resolve them.")
                .arg(static_cast<qulonglong>(unverified_refs));
        }
        if (unverified_refs == 0) {
            return QStringLiteral("%1 confirmed missing reference(s)").arg(static_cast<qulonglong>(health_issues));
        }
        return QStringLiteral("%1 confirmed missing, %2 unverified reference(s)")
            .arg(static_cast<qulonglong>(health_issues))
            .arg(static_cast<qulonglong>(unverified_refs));
    }

    switch (index.column()) {
        case NameColumn:
            return text(row.group_name);
        case FileColumn:
            return text(row.file_name);
        case ModifiedColumn:
            return role == Qt::ToolTipRole ? text(row.modified) : session_atlas::ui::compactDateTime(row.modified);
        case VersionColumn:
            return text(row.fl_version);
        case TempoColumn:
            return tempoText(row.tempo_bpm);
        case KeyColumn:
            return text(row.key_signature);
        case TimeSignatureColumn:
            return text(row.time_signature_summary);
        case PpqColumn:
            return row.ppq == 0 ? QString() : number(row.ppq);
        case VariantsColumn:
            return number(row.distinct_hash_count);
        case TimeSpentColumn:
            return durationText(row.time_spent_seconds);
        case SamplesColumn:
            return number(row.sample_count);
        case PluginsColumn:
            return number(row.plugin_count);
        case HealthColumn:
            if (health_issues > 0) {
                return QStringLiteral("%1 missing").arg(static_cast<qulonglong>(health_issues));
            }
            if (unverified_refs > 0) {
                return QStringLiteral("%1 unverified").arg(static_cast<qulonglong>(unverified_refs));
            }
            if (deferred_refs > 0) {
                return QStringLiteral("Check needed");
            }
            return QStringLiteral("OK");
        case TagsColumn:
            return text(row.user_state.tags);
        case FavoriteColumn:
            return row.user_state.favorite ? QStringLiteral("Yes") : QString();
        default:
            return {};
    }
}

QVariant ProjectTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }

    switch (section) {
        case NameColumn:
            return QStringLiteral("Project");
        case FileColumn:
            return QStringLiteral("File");
        case ModifiedColumn:
            return QStringLiteral("Modified");
        case VersionColumn:
            return QStringLiteral("FL");
        case TempoColumn:
            return QStringLiteral("Tempo");
        case KeyColumn:
            return QStringLiteral("Key");
        case TimeSignatureColumn:
            return QStringLiteral("Time Sig");
        case PpqColumn:
            return QStringLiteral("PPQ");
        case VariantsColumn:
            return QStringLiteral("Variants");
        case TimeSpentColumn:
            return QStringLiteral("Time Spent");
        case SamplesColumn:
            return QStringLiteral("Samples");
        case PluginsColumn:
            return QStringLiteral("Plugins");
        case HealthColumn:
            return QStringLiteral("Health");
        case TagsColumn:
            return QStringLiteral("Tags");
        case FavoriteColumn:
            return QStringLiteral("Favorite");
        default:
            return {};
    }
}

void ProjectTableModel::setRows(std::vector<catalog::GroupRow> rows) {
    beginResetModel();
    rows_ = std::move(rows);
    endResetModel();
}

bool ProjectTableModel::setFavorite(const QString& groupKey, bool favorite) {
    const auto keyBytes = groupKey.toUtf8();
    const std::string key(keyBytes.constData(), static_cast<std::size_t>(keyBytes.size()));
    for (std::size_t rowIndex = 0; rowIndex < rows_.size(); ++rowIndex) {
        auto& row = rows_[rowIndex];
        if (row.group_key != key) {
            continue;
        }
        if (row.user_state.favorite == favorite) {
            return true;
        }
        row.user_state.favorite = favorite;
        const auto modelIndex = index(static_cast<int>(rowIndex), FavoriteColumn);
        emit dataChanged(modelIndex, modelIndex, {Qt::DisplayRole, Qt::ToolTipRole});
        return true;
    }
    return false;
}

void ProjectTableModel::sort(int column, Qt::SortOrder order) {
    if (rows_.empty()) {
        return;
    }
    beginResetModel();
    const int direction = order == Qt::AscendingOrder ? 1 : -1;
    std::stable_sort(rows_.begin(), rows_.end(), [column, direction](const catalog::GroupRow& left, const catalog::GroupRow& right) {
        int result = 0;
        switch (column) {
            case NameColumn: result = compareText(left.group_name, right.group_name); break;
            case FileColumn: result = compareText(left.file_name, right.file_name); break;
            case ModifiedColumn: result = compareText(left.modified, right.modified); break;
            case VersionColumn: result = compareText(left.fl_version, right.fl_version); break;
            case TempoColumn: result = compareOptional(left.tempo_bpm, right.tempo_bpm); break;
            case KeyColumn: result = compareText(left.key_signature, right.key_signature); break;
            case TimeSignatureColumn: result = compareText(left.time_signature_summary, right.time_signature_summary); break;
            case PpqColumn: result = compareValue(left.ppq, right.ppq); break;
            case VariantsColumn: result = compareValue(left.distinct_hash_count, right.distinct_hash_count); break;
            case TimeSpentColumn: result = compareOptional(left.time_spent_seconds, right.time_spent_seconds); break;
            case SamplesColumn: result = compareValue(left.sample_count, right.sample_count); break;
            case PluginsColumn: result = compareValue(left.plugin_count, right.plugin_count); break;
            case HealthColumn:
                result = compareValue(confirmedHealthIssueCount(left.health), confirmedHealthIssueCount(right.health));
                if (result == 0) {
                    result = compareValue(unverifiedHealthCount(left.health), unverifiedHealthCount(right.health));
                }
                if (result == 0) {
                    result = compareValue(deferredHealthCount(left.health), deferredHealthCount(right.health));
                }
                break;
            case TagsColumn: result = compareText(left.user_state.tags, right.user_state.tags); break;
            case FavoriteColumn: result = compareValue(left.user_state.favorite ? 1 : 0, right.user_state.favorite ? 1 : 0); break;
            default: break;
        }
        if (result == 0) {
            result = compareText(left.group_name, right.group_name);
        }
        return direction * result < 0;
    });
    endResetModel();
}

const catalog::GroupRow* ProjectTableModel::rowAt(int row) const {
    if (row < 0 || row >= static_cast<int>(rows_.size())) {
        return nullptr;
    }
    return &rows_[static_cast<std::size_t>(row)];
}
