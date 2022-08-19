#include "sample_detail_dialog.h"

#include "row_highlight_delegate.h"
#include "ui_format.h"

#include <QAbstractItemView>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <optional>
#include <vector>

namespace catalog = session_atlas::catalog;

namespace {

using session_atlas::ui::fileNameHint;
using session_atlas::ui::tempoText;
using session_atlas::ui::text;

QString samplePath(const catalog::SampleRow& row) {
    return text(row.resolved_path.empty() ? row.sample_path : row.resolved_path);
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

QString durationText(const std::optional<double>& durationMs) {
    if (!durationMs || *durationMs <= 0.0) {
        return {};
    }
    const auto seconds = *durationMs / 1000.0;
    return seconds >= 60.0
        ? QStringLiteral("%1:%2").arg(static_cast<int>(seconds / 60.0)).arg(static_cast<int>(seconds) % 60, 2, 10, QLatin1Char('0'))
        : QStringLiteral("%1 s").arg(seconds, 0, 'f', seconds >= 10.0 ? 1 : 2);
}

QString tempoRangeText(const catalog::SampleRow& row) {
    const auto minTempo = tempoText(row.tempo_min_bpm);
    const auto maxTempo = tempoText(row.tempo_max_bpm);
    if (minTempo.isEmpty()) {
        return {};
    }
    if (maxTempo.isEmpty() || minTempo == maxTempo) {
        return QStringLiteral("%1 BPM").arg(minTempo);
    }
    return QStringLiteral("%1-%2 BPM").arg(minTempo, maxTempo);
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

}  // namespace

SampleDetailDialog::SampleDetailDialog(const catalog::SampleRow& row, QWidget* parent) : app_theme::LiquidGlassDialog(parent) {
    buildUi(row);
}

void SampleDetailDialog::buildUi(const catalog::SampleRow& row) {
    setTitle(QStringLiteral("Sample Details"));
    resize(760, 420);

    auto* layout = contentLayout();

    const auto path = samplePath(row);
    title_label_ = new QLabel(fileNameHint(path.isEmpty() ? text(row.sample_path) : path), this);
    auto titleFont = title_label_->font();
    titleFont.setPointSize(titleFont.pointSize() + 4);
    titleFont.setBold(true);
    title_label_->setFont(titleFont);
    title_label_->setWordWrap(true);
    layout->addWidget(title_label_);

    summary_table_ = new QTableWidget(this);
    summary_table_->setColumnCount(2);
    summary_table_->setHorizontalHeaderLabels({QStringLiteral("Field"), QStringLiteral("Value")});
    summary_table_->verticalHeader()->setVisible(false);
    summary_table_->horizontalHeader()->setStretchLastSection(true);
    summary_table_->setSelectionMode(QAbstractItemView::NoSelection);
    summary_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    installContinuousRowHighlighting(summary_table_);
    layout->addWidget(summary_table_, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    fillSummary(row);
}

void SampleDetailDialog::fillSummary(const catalog::SampleRow& row) {
    struct SummaryRow {
        QString field;
        QString value;
        bool numeric = false;
    };

    const std::vector<SummaryRow> rows{
        {QStringLiteral("Status"), statusText(row)},
        {QStringLiteral("References"), QString::number(static_cast<qulonglong>(row.reference_count)), true},
        {QStringLiteral("Projects"), QString::number(static_cast<qulonglong>(row.project_families)), true},
        {QStringLiteral("Files"), QString::number(static_cast<qulonglong>(row.project_files)), true},
        {QStringLiteral("Found"), QString::number(static_cast<qulonglong>(row.found_count)), true},
        {QStringLiteral("Missing"), QString::number(static_cast<qulonglong>(row.missing_count)), true},
        {QStringLiteral("Unverified"), QString::number(static_cast<qulonglong>(row.unresolved_count)), true},
        {QStringLiteral("Key"), text(row.key_signatures)},
        {QStringLiteral("Tempo"), tempoRangeText(row)},
        {QStringLiteral("Length"), durationText(row.duration_ms)},
        {QStringLiteral("Modified"), text(row.latest_modified)},
        {QStringLiteral("Catalog path"), text(row.sample_path)},
        {QStringLiteral("Resolved path"), text(row.resolved_path)},
    };

    summary_table_->setRowCount(static_cast<int>(rows.size()));
    for (int index = 0; index < static_cast<int>(rows.size()); ++index) {
        const auto& rowData = rows[static_cast<std::size_t>(index)];
        summary_table_->setItem(index, 0, item(rowData.field));
        summary_table_->setItem(index, 1, rowData.numeric ? numericItem(rowData.value) : item(rowData.value));
    }
    summary_table_->resizeRowsToContents();
    summary_table_->resizeColumnsToContents();
}
