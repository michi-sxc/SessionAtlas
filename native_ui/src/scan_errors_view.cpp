#include "scan_errors_view.h"

#include "ui_format.h"

#include "filter_widgets.h"
#include "row_highlight_delegate.h"
#include "ui_primitives.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QClipboard>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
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

using session_atlas::ui::fileNameHint;

bool containsText(const std::string& value, const QString& needle) {
    return text(value).contains(needle, Qt::CaseInsensitive);
}

bool isFlpPath(const QString& path) {
    return QFileInfo(path).suffix().compare(QStringLiteral("flp"), Qt::CaseInsensitive) == 0;
}

}  // namespace

ScanErrorsView::ScanErrorsView(QWidget* parent) : QWidget(parent) {
    buildUi();
}


std::size_t ScanErrorsView::limit() const {
    if (!limit_combo_) {
        return 500;
    }
    return static_cast<std::size_t>(std::max(1, limit_combo_->currentData().toInt()));
}

void ScanErrorsView::setRows(std::vector<catalog::ScanErrorRecord> rows) {
    all_rows_ = std::move(rows);
    updateFilterSuggestions();
    applyFilter();
}

void ScanErrorsView::focusSearch() {
    if (!search_combo_ || !search_combo_->lineEdit()) {
        return;
    }
    search_combo_->lineEdit()->setFocus();
    search_combo_->lineEdit()->selectAll();
}

void ScanErrorsView::resetFilters() {
    // every combo needs a blocker - forget one and signals fire mid-reset = partial state
    const QSignalBlocker searchBlocker(search_combo_);
    const QSignalBlocker searchLineBlocker(search_combo_ ? search_combo_->lineEdit() : nullptr);
    const QSignalBlocker blocker(limit_combo_);
    if (search_combo_) {
        search_combo_->setEditText({});
    }
    if (limit_combo_) {
        limit_combo_->setCurrentIndex(1);
    }
    applyFilter();
    emit refreshRequested();
}

void ScanErrorsView::buildUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    const auto header = session_atlas::ui::makePageHeader(this, QStringLiteral("Scan Errors"), QStringLiteral("Recent parse and file access errors"));
    layout->addWidget(header.frame);

    auto* page_surface = session_atlas::ui::makePageSurface(this);
    auto* page_layout = new QVBoxLayout(page_surface);
    page_layout->setContentsMargins(8, 8, 8, 8);
    page_layout->setSpacing(8);

    auto* controls = session_atlas::ui::makeFilterPanel(page_surface, QStringLiteral("primary"));
    auto* controls_layout = new QHBoxLayout(controls);
    controls_layout->setContentsMargins(6, 6, 6, 6);
    controls_layout->setSpacing(6);

    const auto searchGroup = session_atlas::ui::makeFilterGroup(controls, QStringLiteral("Search"), QStringLiteral("search"));
    search_combo_ = session_atlas::ui::makeFilterCombo(searchGroup.frame, QStringLiteral("Path or error message..."), 32);
    searchGroup.controls->addWidget(search_combo_, 1);
    session_atlas::ui::addFilterGroup(controls_layout, searchGroup, 1);

    const auto browseGroup = session_atlas::ui::makeFilterGroup(controls, QStringLiteral("Browse"));
    limit_combo_ = new QComboBox(browseGroup.frame);
    limit_combo_->addItem(QStringLiteral("Latest 100"), 100);
    limit_combo_->addItem(QStringLiteral("Latest 500"), 500);
    limit_combo_->addItem(QStringLiteral("Latest 1000"), 1000);
    session_atlas::ui::addShowAllOption(limit_combo_);
    limit_combo_->setCurrentIndex(1);
    browseGroup.controls->addWidget(limit_combo_);
    session_atlas::ui::addFilterGroup(controls_layout, browseGroup);

    const auto actionsGroup = session_atlas::ui::makeFilterGroup(controls, QStringLiteral("Actions"), QStringLiteral("actions"));
    refresh_button_ = new QPushButton(QStringLiteral("Refresh"), actionsGroup.frame);
    session_atlas::ui::setControlRole(refresh_button_, QStringLiteral("primary"));
    actionsGroup.controls->addWidget(refresh_button_);
    auto* clear_button = new QPushButton(QStringLiteral("Clear"), actionsGroup.frame);
    session_atlas::ui::setControlRole(clear_button, QStringLiteral("quiet"));
    actionsGroup.controls->addWidget(clear_button);
    session_atlas::ui::addFilterGroup(controls_layout, actionsGroup);

    const auto selectionGroup = session_atlas::ui::makeFilterGroup(controls, QStringLiteral("Selection"), QStringLiteral("selection"));
    reveal_button_ = new QPushButton(QStringLiteral("Reveal"), selectionGroup.frame);
    reveal_button_->setEnabled(false);
    selectionGroup.controls->addWidget(reveal_button_);

    repair_button_ = new QPushButton(QStringLiteral("Repair FLP"), selectionGroup.frame);
    repair_button_->setEnabled(false);
    selectionGroup.controls->addWidget(repair_button_);
    session_atlas::ui::addFilterGroup(controls_layout, selectionGroup);

    const auto resultsGroup = session_atlas::ui::makeFilterGroup(controls, QStringLiteral("Results"), QStringLiteral("summary"));
    summary_label_ = session_atlas::ui::makeSummaryChip(QStringLiteral("0 shown, 0 loaded"), resultsGroup.frame);
    resultsGroup.controls->addWidget(summary_label_);
    session_atlas::ui::addFilterGroup(controls_layout, resultsGroup);
    page_layout->addWidget(controls);

    result_stack_ = new QStackedWidget(page_surface);
    table_ = new QTableView(result_stack_);
    table_->setModel(&model_);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setAlternatingRowColors(true);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    installContinuousRowHighlighting(table_);
    table_->setSortingEnabled(true);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->horizontalHeader()->setSectionResizeMode(ScanErrorTableModel::CreatedColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(ScanErrorTableModel::FileColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(ScanErrorTableModel::PathColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(ScanErrorTableModel::MessageColumn, QHeaderView::Interactive);
    result_stack_->addWidget(table_);
    const auto empty = session_atlas::ui::makeEmptyState(result_stack_, QStringLiteral("No scan errors found"), QStringLiteral("Recent scan results did not report parse or file access errors."));
    empty_state_ = empty.frame;
    result_stack_->addWidget(empty_state_);
    page_layout->addWidget(result_stack_, 1);
    layout->addWidget(page_surface, 1);

    connect(search_combo_->lineEdit(), &QLineEdit::textEdited, this, &ScanErrorsView::applyFilter);
    connect(search_combo_->lineEdit(), &QLineEdit::returnPressed, this, &ScanErrorsView::refreshRequested);
    connect(search_combo_, qOverload<int>(&QComboBox::activated), this, [this](int index) {
        const auto value = search_combo_->itemData(index).toString();
        if (!value.isEmpty()) {
            search_combo_->setEditText(value);
        }
        applyFilter();
    });
    connect(limit_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
        emit refreshRequested();
    });
    connect(refresh_button_, &QPushButton::clicked, this, &ScanErrorsView::refreshRequested);
    connect(clear_button, &QPushButton::clicked, this, &ScanErrorsView::resetFilters);
    connect(reveal_button_, &QPushButton::clicked, this, [this]() {
        const auto path = selectedPath();
        if (!path.isEmpty()) {
            emit revealRequested(path);
        }
    });
    connect(repair_button_, &QPushButton::clicked, this, [this]() {
        emitSelectedRepairRequest();
    });
    connect(table_, &QTableView::doubleClicked, this, [this]() {
        const auto path = selectedPath();
        if (!path.isEmpty()) {
            emit revealRequested(path);
        }
    });
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        updateSelectionActions();
    });
    connect(table_, &QTableView::customContextMenuRequested, this, [this](const QPoint& position) {
        const auto index = table_->indexAt(position);
        if (!index.isValid()) {
            return;
        }
        if (!table_->selectionModel()->isRowSelected(index.row(), {})) {
            table_->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        }
        table_->selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
        const auto* row = selectedRow();
        if (!row) {
            return;
        }
        const auto path = text(row->path);
        const auto message = text(row->message);
        QMenu menu(this);
        const auto rows = selectedRows();
        const auto repairCount = std::count_if(rows.begin(), rows.end(), [](const auto* item) { return item && isFlpPath(text(item->path)); });
        auto* repairAction = menu.addAction(repairCount > 1
                                                ? QStringLiteral("Repair Selected FLPs... (%1)").arg(repairCount)
                                                : QStringLiteral("Repair FLP..."));
        repairAction->setEnabled(repairCount > 0);
        auto* revealAction = menu.addAction(QStringLiteral("Reveal in Explorer"));
        menu.addSeparator();
        auto* copyPathAction = menu.addAction(QStringLiteral("Copy Path"));
        auto* copyErrorAction = menu.addAction(QStringLiteral("Copy Error Message"));
        const auto selected = menu.exec(table_->viewport()->mapToGlobal(position));
        if (selected == repairAction) {
            emitSelectedRepairRequest();
        } else if (selected == revealAction) {
            emit revealRequested(path);
        } else if (selected == copyPathAction) {
            QGuiApplication::clipboard()->setText(path);
        } else if (selected == copyErrorAction) {
            QGuiApplication::clipboard()->setText(message);
        }
    });
}

void ScanErrorsView::applyFilter() {
    const auto needle = session_atlas::ui::comboFilterText(search_combo_);
    std::vector<catalog::ScanErrorRecord> filtered;
    // client-side filter - all_rows_ stays in memory, we just show a subset in the model
    filtered.reserve(all_rows_.size());
    for (const auto& row : all_rows_) {
        if (needle.isEmpty() || containsText(row.created_at, needle) || containsText(row.path, needle) || containsText(row.message, needle)) {
            filtered.push_back(row);
        }
    }
    const auto shown = filtered.size();
    model_.setRows(std::move(filtered));
    summary_label_->setText(QStringLiteral("%1 shown, %2 loaded").arg(static_cast<qulonglong>(shown)).arg(static_cast<qulonglong>(all_rows_.size())));
    updateSelectionActions();
    if (result_stack_) {
        result_stack_->setCurrentWidget(shown == 0 && empty_state_ ? static_cast<QWidget*>(empty_state_) : static_cast<QWidget*>(table_));
    }
}

void ScanErrorsView::updateFilterSuggestions() {
    QHash<QString, int> searchCounts;
    for (const auto& row : all_rows_) {
        const auto path = text(row.path);
        session_atlas::ui::addSuggestion(searchCounts, fileNameHint(path));
        session_atlas::ui::addSuggestion(searchCounts, path);
        session_atlas::ui::addSuggestion(searchCounts, text(row.message));
    }
    session_atlas::ui::setComboSuggestions(search_combo_, searchCounts, 180);
}

QString ScanErrorsView::selectedPath() const {
    const auto* row = selectedRow();
    return row ? text(row->path) : QString();
}

std::vector<const catalog::ScanErrorRecord*> ScanErrorsView::selectedRows() const {
    std::vector<const catalog::ScanErrorRecord*> rows;
    if (!table_ || !table_->selectionModel()) {
        return rows;
    }
    auto indexes = table_->selectionModel()->selectedRows();
    if (indexes.isEmpty() && table_->currentIndex().isValid()) {
        indexes.push_back(table_->currentIndex());
    }
    rows.reserve(static_cast<std::size_t>(indexes.size()));
    for (const auto& index : indexes) {
        if (const auto* row = model_.rowAt(index.row())) {
            rows.push_back(row);
        }
    }
    return rows;
}

void ScanErrorsView::emitSelectedRepairRequest() {
    QStringList paths;
    QStringList errors;
    for (const auto* row : selectedRows()) {
        if (!row) {
            continue;
        }
        const auto path = text(row->path);
        if (isFlpPath(path) && !paths.contains(path, Qt::CaseInsensitive)) {
            paths.push_back(path);
            errors.push_back(text(row->message));
        }
    }
    if (!paths.isEmpty()) {
        emit repairRequested(paths, errors);
    }
}

void ScanErrorsView::updateSelectionActions() {
    const auto path = selectedPath();
    reveal_button_->setEnabled(!path.isEmpty());
    const auto rows = selectedRows();
    const auto repairCount = std::count_if(rows.begin(), rows.end(), [](const auto* item) { return item && isFlpPath(text(item->path)); });
    repair_button_->setEnabled(repairCount > 0);
    repair_button_->setText(repairCount > 1 ? QStringLiteral("Repair %1 FLPs").arg(repairCount) : QStringLiteral("Repair FLP"));
}

const catalog::ScanErrorRecord* ScanErrorsView::selectedRow() const {
    if (!table_) {
        return nullptr;
    }
    const auto current = table_->currentIndex();
    if (!current.isValid()) {
        return nullptr;
    }
    return model_.rowAt(current.row());
}
