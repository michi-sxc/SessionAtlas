#include "midi_pattern_detail_dialog.h"

#include "ui_format.h"

#include "row_highlight_delegate.h"

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QAbstractItemView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace catalog = session_atlas::catalog;

namespace {

struct ChannelSummary {
    int id = 0;
    QString name;
    std::size_t notes = 0;
    int pitch_min = std::numeric_limits<int>::max();
    int pitch_max = std::numeric_limits<int>::min();
    double first_beat = std::numeric_limits<double>::max();
    double last_beat = 0.0;
    double velocity_sum = 0.0;
};

using session_atlas::ui::text;

QString optionalText(const std::optional<double>& value, int precision = 1) {
    if (!value) {
        return {};
    }
    return QString::number(*value, 'f', precision);
}

QString optionalPitchText(const std::optional<std::uint16_t>& value) {
    if (!value) {
        return {};
    }
    return QString::number(static_cast<unsigned int>(*value));
}

QString beatText(double value) {
    if (value <= 0.0 || value == std::numeric_limits<double>::max()) {
        return {};
    }
    return QString::number(value, 'f', value >= 10.0 ? 1 : 2);
}

QString pitchRangeText(int minPitch, int maxPitch) {
    if (minPitch == std::numeric_limits<int>::max() || maxPitch == std::numeric_limits<int>::min()) {
        return {};
    }
    if (minPitch == maxPitch) {
        return QString::number(minPitch);
    }
    return QStringLiteral("%1-%2").arg(minPitch).arg(maxPitch);
}

QString globalPitchRangeText(const catalog::MidiPatternRecord& pattern) {
    const auto minPitch = optionalPitchText(pattern.pitch_min);
    const auto maxPitch = optionalPitchText(pattern.pitch_max);
    if (minPitch.isEmpty() && maxPitch.isEmpty()) {
        return {};
    }
    if (minPitch == maxPitch) {
        return minPitch;
    }
    return QStringLiteral("%1-%2").arg(minPitch, maxPitch);
}

QTableWidgetItem* item(const QString& value) {
    auto* cell = new QTableWidgetItem(value);
    cell->setFlags(cell->flags() & ~Qt::ItemIsEditable);
    return cell;
}

QTableWidgetItem* numericItem(const QString& value) {
    auto* cell = item(value);
    cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    return cell;
}

QJsonArray jsonArray(const std::string& value) {
    if (value.empty()) {
        return {};
    }
    // pattern data is stored as raw JSON strings in the DB, parse on demand for the dialog
    const auto document = QJsonDocument::fromJson(QByteArray::fromStdString(value));
    return document.isArray() ? document.array() : QJsonArray();
}

std::map<int, ChannelSummary> channelSummaries(const catalog::MidiPatternRecord& pattern) {
    std::map<int, ChannelSummary> summaries;

    for (const auto channelValue : jsonArray(pattern.channels_json)) {
        const auto channel = channelValue.toObject();
        const auto id = channel.value(QStringLiteral("id")).toInt();
        auto& summary = summaries[id];
        summary.id = id;
        summary.name = channel.value(QStringLiteral("name")).toString();
    }

    for (const auto noteValue : jsonArray(pattern.notes_json)) {
        const auto note = noteValue.toObject();
        const auto channelId = note.value(QStringLiteral("channel")).toInt();
        auto& summary = summaries[channelId];
        summary.id = channelId;

        const auto startTick = note.value(QStringLiteral("start_tick")).toDouble();
        const auto durationTicks = note.value(QStringLiteral("duration_ticks")).toDouble();
        // ppq == 0 would divide by zero, default to 96.0 which is FL's standard PPQ
        const auto ppq = pattern.ppq == 0 ? 96.0 : static_cast<double>(pattern.ppq);
        const auto startBeat = startTick / ppq;
        const auto endBeat = (startTick + durationTicks) / ppq;
        const auto pitch = note.value(QStringLiteral("pitch")).toInt(-1);
        const auto velocity = note.value(QStringLiteral("velocity")).toDouble();

        ++summary.notes;
        summary.first_beat = std::min(summary.first_beat, startBeat);
        summary.last_beat = std::max(summary.last_beat, endBeat);
        summary.velocity_sum += velocity;
        if (pitch >= 0) {
            summary.pitch_min = std::min(summary.pitch_min, pitch);
            summary.pitch_max = std::max(summary.pitch_max, pitch);
        }
    }

    // no notes but channels exist = show empty rows so the dialog isn't blank
    if (summaries.empty() && pattern.channel_count > 0) {
        for (std::size_t index = 0; index < pattern.channel_count; ++index) {
            auto& summary = summaries[static_cast<int>(index)];
            summary.id = static_cast<int>(index);
        }
    }
    return summaries;
}

}  // namespace

MidiPatternDetailDialog::MidiPatternDetailDialog(const catalog::MidiPatternRow& row, QWidget* parent) : app_theme::LiquidGlassDialog(parent) {
    buildUi(row);
}

void MidiPatternDetailDialog::buildUi(const catalog::MidiPatternRow& row) {
    setTitle(QStringLiteral("MIDI Pattern Details"));
    resize(860, 620);

    auto* layout = contentLayout();

    title_label_ = new QLabel(QStringLiteral("%1 - %2").arg(text(row.group_name), text(row.pattern.pattern_name)), this);
    auto title_font = title_label_->font();
    title_font.setPointSize(title_font.pointSize() + 4);
    title_font.setBold(true);
    title_label_->setFont(title_font);
    layout->addWidget(title_label_);

    summary_table_ = new QTableWidget(this);
    summary_table_->setColumnCount(2);
    summary_table_->setHorizontalHeaderLabels({QStringLiteral("Field"), QStringLiteral("Value")});
    summary_table_->verticalHeader()->setVisible(false);
    summary_table_->horizontalHeader()->setStretchLastSection(true);
    summary_table_->setSelectionMode(QAbstractItemView::NoSelection);
    summary_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    installContinuousRowHighlighting(summary_table_);
    layout->addWidget(summary_table_);

    channels_table_ = new QTableWidget(this);
    channels_table_->setColumnCount(7);
    channels_table_->setHorizontalHeaderLabels({
        QStringLiteral("Channel"),
        QStringLiteral("Name"),
        QStringLiteral("Notes"),
        QStringLiteral("Pitch"),
        QStringLiteral("First Beat"),
        QStringLiteral("Last Beat"),
        QStringLiteral("Avg Velocity"),
    });
    channels_table_->verticalHeader()->setVisible(false);
    channels_table_->horizontalHeader()->setStretchLastSection(true);
    channels_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    channels_table_->setSelectionMode(QAbstractItemView::SingleSelection);
    channels_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    installContinuousRowHighlighting(channels_table_);
    layout->addWidget(channels_table_, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    fillSummary(row);
    fillChannels(row);
}

void MidiPatternDetailDialog::fillSummary(const catalog::MidiPatternRow& row) {
    struct SummaryRow {
        QString field;
        QString value;
    };

    const auto& pattern = row.pattern;
    const std::vector<SummaryRow> rows{
        {QStringLiteral("Project"), text(row.group_name)},
        {QStringLiteral("File"), text(row.file_name)},
        {QStringLiteral("FL Version"), text(row.fl_version)},
        {QStringLiteral("Modified"), text(row.modified)},
        {QStringLiteral("Pattern"), text(pattern.pattern_name)},
        {QStringLiteral("Pattern ID"), QString::number(pattern.pattern_id)},
        {QStringLiteral("Key"), text(pattern.key_signature)},
        {QStringLiteral("Key confidence"), QString::number(pattern.key_confidence, 'f', 2)},
        {QStringLiteral("Tempo"), optionalText(pattern.tempo_bpm)},
        {QStringLiteral("PPQ"), pattern.ppq == 0 ? QString() : QString::number(static_cast<unsigned int>(pattern.ppq))},
        {QStringLiteral("Notes"), QString::number(static_cast<qulonglong>(pattern.note_count))},
        {QStringLiteral("Channels"), QString::number(static_cast<qulonglong>(pattern.channel_count))},
        {QStringLiteral("Duration"), QStringLiteral("%1 beats").arg(pattern.duration_beats, 0, 'f', pattern.duration_beats >= 10.0 ? 1 : 2)},
        {QStringLiteral("Pitch range"), globalPitchRangeText(pattern)},
        {QStringLiteral("Path"), text(row.path)},
    };

    summary_table_->setRowCount(static_cast<int>(rows.size()));
    for (int index = 0; index < static_cast<int>(rows.size()); ++index) {
        const auto& summary = rows[static_cast<std::size_t>(index)];
        summary_table_->setItem(index, 0, item(summary.field));
        summary_table_->setItem(index, 1, item(summary.value));
    }
    summary_table_->resizeRowsToContents();
}

void MidiPatternDetailDialog::fillChannels(const catalog::MidiPatternRow& row) {
    const auto summaries = channelSummaries(row.pattern);
    channels_table_->setRowCount(static_cast<int>(summaries.size()));

    int tableRow = 0;
    for (const auto& [id, summary] : summaries) {
        const auto noteText = summary.notes == 0 ? QString() : QString::number(static_cast<qulonglong>(summary.notes));
        const auto avgVelocity = summary.notes == 0 ? QString() : QString::number(summary.velocity_sum / static_cast<double>(summary.notes), 'f', 1);

        channels_table_->setItem(tableRow, 0, numericItem(QString::number(id)));
        channels_table_->setItem(tableRow, 1, item(summary.name));
        channels_table_->setItem(tableRow, 2, numericItem(noteText));
        channels_table_->setItem(tableRow, 3, numericItem(pitchRangeText(summary.pitch_min, summary.pitch_max)));
        channels_table_->setItem(tableRow, 4, numericItem(beatText(summary.first_beat)));
        channels_table_->setItem(tableRow, 5, numericItem(beatText(summary.last_beat)));
        channels_table_->setItem(tableRow, 6, numericItem(avgVelocity));
        ++tableRow;
    }
    channels_table_->resizeRowsToContents();
    channels_table_->resizeColumnsToContents();
    channels_table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Interactive);
}
