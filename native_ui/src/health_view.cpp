#include "health_view.h"

#include "ui_format.h"

#include "filter_widgets.h"
#include "row_highlight_delegate.h"
#include "ui_primitives.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTableView>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace catalog = session_atlas::catalog;

namespace {

using session_atlas::ui::text;

}  // namespace

HealthView::HealthView(QWidget* parent) : QWidget(parent) {
    buildUi();
}

catalog::HealthIssueQueryOptions HealthView::queryOptions() const {
    catalog::HealthIssueQueryOptions options;
    options.page = 0;
    options.page_size = result_limit_combo_
                            ? static_cast<std::size_t>(std::max(1, result_limit_combo_->currentData().toInt()))
                            : 500;
    options.search = session_atlas::ui::comboFilterText(search_combo_).toStdString();
    options.kind = selectedData(kind_combo_);
    options.status = selectedData(status_combo_);
    return options;
}

void HealthView::setRows(std::vector<catalog::HealthIssueRow> rows, std::size_t totalIssues) {
    const auto loaded = rows.size();
    updateFilterSuggestions(rows);
    model_.setRows(std::move(rows));
    summary_label_->setText(QStringLiteral("%1 shown, %2 total").arg(static_cast<qulonglong>(loaded)).arg(static_cast<qulonglong>(totalIssues)));
    if (loaded == 0 && empty_title_ && empty_detail_) {
        // Scans defer disk checks, so "no issues" only means none were confirmed yet
        const auto status = selectedData(status_combo_);
        const bool issueView = status == "issues" || status == "missing" || status == "unresolved";
        const bool searching = search_combo_ && !search_combo_->currentText().trimmed().isEmpty();
        if (issueView && !searching) {
            empty_title_->setText(QStringLiteral("No confirmed missing or unverified references"));
            empty_detail_->setText(QStringLiteral("Scans defer disk checks to stay fast. Run Catalog > Refresh Health to verify references, "
                                                  "or set the status filter to Deferred to see what is still unchecked."));
        } else {
            empty_title_->setText(QStringLiteral("No references match these filters"));
            empty_detail_->setText(QStringLiteral("Clear the search or choose a different kind or status."));
        }
        empty_detail_->setVisible(true);
    }
    if (result_stack_) {
        result_stack_->setCurrentWidget(loaded == 0 && empty_state_ ? static_cast<QWidget*>(empty_state_) : static_cast<QWidget*>(table_));
    }
}

void HealthView::focusSearch() {
    if (!search_combo_ || !search_combo_->lineEdit()) {
        return;
    }
    search_combo_->lineEdit()->setFocus();
    search_combo_->lineEdit()->selectAll();
}

void HealthView::resetFilters() {
    const QSignalBlocker searchBlocker(search_combo_);
    const QSignalBlocker searchLineBlocker(search_combo_ ? search_combo_->lineEdit() : nullptr);
    const QSignalBlocker kindBlocker(kind_combo_);
    const QSignalBlocker statusBlocker(status_combo_);
    const QSignalBlocker limitBlocker(result_limit_combo_);

    if (search_combo_) {
        search_combo_->setEditText({});
    }
    if (kind_combo_) {
        kind_combo_->setCurrentIndex(0);
    }
    if (status_combo_) {
        status_combo_->setCurrentIndex(0);
    }
    if (result_limit_combo_) {
        result_limit_combo_->setCurrentIndex(0);
    }

    refreshNow();
}

void HealthView::buildUi() {
    refresh_timer_.setSingleShot(true);
    refresh_timer_.setInterval(320);  // debounce: shorter = DB spam, longer = sluggish
    connect(&refresh_timer_, &QTimer::timeout, this, &HealthView::refreshNow);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    const auto header = session_atlas::ui::makePageHeader(this, QStringLiteral("Health"), QStringLiteral("Missing and unresolved samples or plugin paths"));
    layout->addWidget(header.frame);

    auto* page_surface = session_atlas::ui::makePageSurface(this);
    auto* page_layout = new QVBoxLayout(page_surface);
    page_layout->setContentsMargins(8, 8, 8, 8);
    page_layout->setSpacing(8);

    auto* filters = session_atlas::ui::makeFilterPanel(page_surface, QStringLiteral("primary"));
    auto* filter_layout = new QHBoxLayout(filters);
    filter_layout->setContentsMargins(6, 6, 6, 6);
    filter_layout->setSpacing(6);

    const auto searchGroup = session_atlas::ui::makeFilterGroup(filters, QStringLiteral("Search"), QStringLiteral("search"));
    search_combo_ = session_atlas::ui::makeFilterCombo(searchGroup.frame, QStringLiteral("Project, reference, path, reason..."), 32);
    searchGroup.controls->addWidget(search_combo_, 1);
    session_atlas::ui::addFilterGroup(filter_layout, searchGroup, 1);

    const auto issueGroup = session_atlas::ui::makeFilterGroup(filters, QStringLiteral("Issue filters"));
    kind_combo_ = new QComboBox(issueGroup.frame);
    kind_combo_->addItem(QStringLiteral("All kinds"), QStringLiteral("all"));
    kind_combo_->addItem(QStringLiteral("Samples"), QStringLiteral("sample"));
    kind_combo_->addItem(QStringLiteral("Plugins"), QStringLiteral("plugin"));
    issueGroup.controls->addWidget(kind_combo_);

    status_combo_ = new QComboBox(issueGroup.frame);
    status_combo_->addItem(QStringLiteral("Issues"), QStringLiteral("issues"));
    status_combo_->addItem(QStringLiteral("Missing"), QStringLiteral("missing"));
    status_combo_->addItem(QStringLiteral("Unverified"), QStringLiteral("unresolved"));
    status_combo_->addItem(QStringLiteral("Deferred"), QStringLiteral("deferred"));
    status_combo_->addItem(QStringLiteral("Found"), QStringLiteral("found"));
    status_combo_->addItem(QStringLiteral("All"), QStringLiteral("all"));
    issueGroup.controls->addWidget(status_combo_);
    session_atlas::ui::addFilterGroup(filter_layout, issueGroup);

    const auto actionsGroup = session_atlas::ui::makeFilterGroup(filters, QStringLiteral("Actions"), QStringLiteral("actions"));
    refresh_button_ = new QPushButton(QStringLiteral("Refresh"), actionsGroup.frame);
    session_atlas::ui::setControlRole(refresh_button_, QStringLiteral("primary"));
    actionsGroup.controls->addWidget(refresh_button_);
    auto* clear_button = new QPushButton(QStringLiteral("Clear"), actionsGroup.frame);
    session_atlas::ui::setControlRole(clear_button, QStringLiteral("quiet"));
    actionsGroup.controls->addWidget(clear_button);
    session_atlas::ui::addFilterGroup(filter_layout, actionsGroup);

    const auto resultsGroup = session_atlas::ui::makeFilterGroup(filters, QStringLiteral("Results"), QStringLiteral("summary"));
    result_limit_combo_ = new QComboBox(resultsGroup.frame);
    result_limit_combo_->addItem(QStringLiteral("Show 500"), 500);
    result_limit_combo_->addItem(QStringLiteral("Show 1,000"), 1000);
    result_limit_combo_->addItem(QStringLiteral("Show 2,500"), 2500);
    result_limit_combo_->addItem(QStringLiteral("Show 5,000"), 5000);
    result_limit_combo_->addItem(QStringLiteral("Show 10,000"), 10000);
    session_atlas::ui::addShowAllOption(result_limit_combo_);
    resultsGroup.controls->addWidget(result_limit_combo_);
    summary_label_ = session_atlas::ui::makeSummaryChip(QStringLiteral("0 shown, 0 total"), resultsGroup.frame);
    resultsGroup.controls->addWidget(summary_label_);
    session_atlas::ui::addFilterGroup(filter_layout, resultsGroup);
    page_layout->addWidget(filters);

    result_stack_ = new QStackedWidget(page_surface);
    table_ = new QTableView(result_stack_);
    table_->setModel(&model_);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setAlternatingRowColors(true);
    installContinuousRowHighlighting(table_);
    table_->setSortingEnabled(true);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->horizontalHeader()->setSectionResizeMode(HealthIssueTableModel::ProjectColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(HealthIssueTableModel::FileColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(HealthIssueTableModel::KindColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(HealthIssueTableModel::StatusColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(HealthIssueTableModel::PathColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(HealthIssueTableModel::ReasonColumn, QHeaderView::Interactive);
    result_stack_->addWidget(table_);
    const auto empty = session_atlas::ui::makeEmptyState(result_stack_, QStringLiteral("No health issues found"), QStringLiteral("Filters did not return missing or unresolved references."));
    empty_state_ = empty.frame;
    empty_title_ = empty.title;
    empty_detail_ = empty.detail;
    result_stack_->addWidget(empty_state_);
    page_layout->addWidget(result_stack_, 1);
    layout->addWidget(page_surface, 1);

    connect(search_combo_->lineEdit(), &QLineEdit::textEdited, this, &HealthView::scheduleRefresh);
    connect(search_combo_->lineEdit(), &QLineEdit::returnPressed, this, &HealthView::refreshNow);
    connect(search_combo_, qOverload<int>(&QComboBox::activated), this, [this](int index) {
        const auto value = search_combo_->itemData(index).toString();
        if (!value.isEmpty()) {
            search_combo_->setEditText(value);
        }
        refreshNow();
    });
    connect(kind_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &HealthView::refreshNow);
    connect(status_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &HealthView::refreshNow);
    connect(result_limit_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &HealthView::refreshNow);
    connect(refresh_button_, &QPushButton::clicked, this, &HealthView::refreshNow);
    connect(clear_button, &QPushButton::clicked, this, &HealthView::resetFilters);
}

void HealthView::scheduleRefresh() {
    refresh_timer_.start();
}

void HealthView::refreshNow() {
    refresh_timer_.stop();
    emit refreshRequested();
}

std::string HealthView::selectedData(const QComboBox* combo) const {
    if (!combo) {
        return {};
    }
    return combo->currentData().toString().toStdString();
}

void HealthView::updateFilterSuggestions(const std::vector<catalog::HealthIssueRow>& rows) {
    QHash<QString, int> searchCounts;
    for (const auto& row : rows) {
        session_atlas::ui::addSuggestion(searchCounts, text(row.group_name));
        session_atlas::ui::addSuggestion(searchCounts, text(row.file_name));
        session_atlas::ui::addSuggestion(searchCounts, text(row.label));
        session_atlas::ui::addSuggestion(searchCounts, text(row.path));
        session_atlas::ui::addSuggestion(searchCounts, text(row.reason));
    }
    session_atlas::ui::setComboSuggestions(search_combo_, searchCounts, 180);
}
