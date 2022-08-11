#include "midi_pattern_table_model.h"

#include "ui_format.h"

#include <QString>

#include <algorithm>
#include <optional>
#include <utility>

namespace catalog = session_atlas::catalog;

namespace {

using session_atlas::ui::text;

using session_atlas::ui::tempoText;

QString durationText(double beats) {
    if (beats <= 0.0) {
        return {};
    }
    return QStringLiteral("%1 beats").arg(beats, 0, 'f', beats >= 10.0 ? 1 : 2);
}

QString keyText(const catalog::MidiPatternRow& row) {
    if (row.pattern.key_signature.empty() || row.pattern.key_signature == "Unknown") {
        return {};
    }
    return text(row.pattern.key_signature);
}

QString similarityScoreText(const catalog::MidiPatternRow& row) {
    return row.similarity_score ? QStringLiteral("%1%").arg(*row.similarity_score, 0, 'f', 1) : QString();
}

QString similarityShiftText(const catalog::MidiPatternRow& row) {
    if (!row.similarity_semitone_shift) {
        return {};
    }
    if (*row.similarity_semitone_shift == 0) {
        return QStringLiteral("same key");
    }
    return QStringLiteral("%1%2 st")
        .arg(*row.similarity_semitone_shift > 0 ? QStringLiteral("+") : QString())
        .arg(*row.similarity_semitone_shift);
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

MidiPatternTableModel::MidiPatternTableModel(QObject* parent) : QAbstractTableModel(parent) {}

int MidiPatternTableModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(rows_.size());
}

int MidiPatternTableModel::columnCount(const QModelIndex& parent) const {
    if (parent.isValid()) {
        return 0;
    }
    return ColumnCount;
}

QVariant MidiPatternTableModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(rows_.size())) {
        return {};
    }

    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    if (role == Qt::TextAlignmentRole) {
        if (similarity_mode_) {
            switch (index.column()) {
                case ProjectColumn:
                case ChannelsColumn:
                case DurationColumn:
                case PpqColumn:
                    return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
                default:
                    return static_cast<int>(Qt::AlignVCenter);
            }
        }
        switch (index.column()) {
            case TempoColumn:
            case NotesColumn:
            case ChannelsColumn:
            case DurationColumn:
            case PpqColumn:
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

    if (similarity_mode_) {
        switch (index.column()) {
            case ProjectColumn:
                return similarityScoreText(row);
            case PatternColumn:
                return similarityShiftText(row);
            case KeyColumn:
                return text(row.group_name);
            case TempoColumn:
                return text(row.pattern.pattern_name);
            case NotesColumn:
                return keyText(row);
            case ChannelsColumn:
                return tempoText(row.pattern.tempo_bpm);
            case DurationColumn:
                return QString::number(static_cast<qulonglong>(row.pattern.note_count));
            case PpqColumn:
                return durationText(row.pattern.duration_beats);
            case FileColumn:
                return text(row.file_name);
            default:
                return {};
        }
    }

    switch (index.column()) {
        case ProjectColumn:
            return text(row.group_name);
        case PatternColumn:
            return text(row.pattern.pattern_name);
        case KeyColumn:
            return keyText(row);
        case TempoColumn:
            return tempoText(row.pattern.tempo_bpm);
        case NotesColumn:
            return QString::number(static_cast<qulonglong>(row.pattern.note_count));
        case ChannelsColumn:
            return QString::number(static_cast<qulonglong>(row.pattern.channel_count));
        case DurationColumn:
            return durationText(row.pattern.duration_beats);
        case PpqColumn:
            return row.pattern.ppq == 0 ? QString() : QString::number(static_cast<unsigned int>(row.pattern.ppq));
        case FileColumn:
            return text(row.file_name);
        default:
            return {};
    }
}

QVariant MidiPatternTableModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }

    if (similarity_mode_) {
        switch (section) {
            case ProjectColumn:
                return QStringLiteral("Similarity");
            case PatternColumn:
                return QStringLiteral("Shift");
            case KeyColumn:
                return QStringLiteral("Project");
            case TempoColumn:
                return QStringLiteral("Pattern");
            case NotesColumn:
                return QStringLiteral("Key");
            case ChannelsColumn:
                return QStringLiteral("Tempo");
            case DurationColumn:
                return QStringLiteral("Notes");
            case PpqColumn:
                return QStringLiteral("Duration");
            case FileColumn:
                return QStringLiteral("File");
            default:
                return {};
        }
    }

    switch (section) {
        case ProjectColumn:
            return QStringLiteral("Project");
        case PatternColumn:
            return QStringLiteral("Pattern");
        case KeyColumn:
            return QStringLiteral("Key");
        case TempoColumn:
            return QStringLiteral("Tempo");
        case NotesColumn:
            return QStringLiteral("Notes");
        case ChannelsColumn:
            return QStringLiteral("Channels");
        case DurationColumn:
            return QStringLiteral("Duration");
        case PpqColumn:
            return QStringLiteral("PPQ");
        case FileColumn:
            return QStringLiteral("File");
        default:
            return {};
    }
}

Qt::ItemFlags MidiPatternTableModel::flags(const QModelIndex& index) const {
    auto flags = QAbstractTableModel::flags(index);
    if (index.isValid()) {
        flags |= Qt::ItemIsDragEnabled;
    }
    return flags;
}

Qt::DropActions MidiPatternTableModel::supportedDragActions() const {
    return Qt::CopyAction;
}

void MidiPatternTableModel::setSimilarityMode(bool active) {
    if (similarity_mode_ == active) {
        return;
    }
    // full reset required: column roles and header labels completely change in similarity mode
    beginResetModel();
    similarity_mode_ = active;
    endResetModel();
}

void MidiPatternTableModel::setRows(std::vector<catalog::MidiPatternRow> rows) {
    beginResetModel();
    rows_ = std::move(rows);
    endResetModel();
}

bool MidiPatternTableModel::updateRow(const catalog::MidiPatternRow& row, bool emitDataChanged) {
    for (int index = 0; index < static_cast<int>(rows_.size()); ++index) {
        if (rows_[index].id != row.id) {
            continue;
        }
        auto updated = row;
        updated.similarity_score = rows_[index].similarity_score;
        updated.similarity_semitone_shift = rows_[index].similarity_semitone_shift;
        rows_[index] = std::move(updated);
        if (emitDataChanged) {
            const auto modelRow = static_cast<int>(index);
            emit dataChanged(this->index(modelRow, 0), this->index(modelRow, ColumnCount - 1));
        }
        return true;
    }
    return false;
}

void MidiPatternTableModel::sort(int column, Qt::SortOrder order) {
    if (rows_.empty()) {
        return;
    }
    beginResetModel();
    const int direction = order == Qt::AscendingOrder ? 1 : -1;
    std::stable_sort(rows_.begin(), rows_.end(), [column, direction, similarityMode = similarity_mode_](const catalog::MidiPatternRow& left, const catalog::MidiPatternRow& right) {
        int result = 0;
        if (similarityMode) {
            switch (column) {
                case ProjectColumn: result = compareOptional(left.similarity_score, right.similarity_score); break;
                case PatternColumn: result = compareOptional(left.similarity_semitone_shift, right.similarity_semitone_shift); break;
                case KeyColumn: result = compareText(left.group_name, right.group_name); break;
                case TempoColumn: result = compareText(left.pattern.pattern_name, right.pattern.pattern_name); break;
                case NotesColumn: result = QString::compare(keyText(left), keyText(right), Qt::CaseInsensitive); break;
                case ChannelsColumn: result = compareOptional(left.pattern.tempo_bpm, right.pattern.tempo_bpm); break;
                case DurationColumn: result = compareValue(left.pattern.note_count, right.pattern.note_count); break;
                case PpqColumn: result = compareValue(left.pattern.duration_beats, right.pattern.duration_beats); break;
                case FileColumn: result = compareText(left.file_name, right.file_name); break;
                default: break;
            }
        } else {
        switch (column) {
            case ProjectColumn: result = compareText(left.group_name, right.group_name); break;
            case PatternColumn: result = compareText(left.pattern.pattern_name, right.pattern.pattern_name); break;
            case KeyColumn: result = QString::compare(keyText(left), keyText(right), Qt::CaseInsensitive); break;
            case TempoColumn: result = compareOptional(left.pattern.tempo_bpm, right.pattern.tempo_bpm); break;
            case NotesColumn: result = compareValue(left.pattern.note_count, right.pattern.note_count); break;
            case ChannelsColumn: result = compareValue(left.pattern.channel_count, right.pattern.channel_count); break;
            case DurationColumn: result = compareValue(left.pattern.duration_beats, right.pattern.duration_beats); break;
            case PpqColumn: result = compareValue(left.pattern.ppq, right.pattern.ppq); break;
            case FileColumn: result = compareText(left.file_name, right.file_name); break;
            default: break;
        }
        }
        if (result == 0) {
            result = compareText(left.group_name, right.group_name);
        }
        return direction * result < 0;
    });
    endResetModel();
}

const catalog::MidiPatternRow* MidiPatternTableModel::rowAt(int row) const {
    if (row < 0 || row >= static_cast<int>(rows_.size())) {
        return nullptr;
    }
    return &rows_[static_cast<std::size_t>(row)];
}
