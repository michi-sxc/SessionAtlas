#include "catalog_view.h"

#include "ui_format.h"

#include "demo_limits.h"
#include "filter_widgets.h"
#include "row_highlight_delegate.h"
#include "ui_primitives.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>

namespace catalog = session_atlas::catalog;

namespace {

using session_atlas::ui::text;

using session_atlas::ui::fileNameHint;

int countToInt(std::size_t count) {
    return static_cast<int>(std::min<std::size_t>(count, 2147483647));
}

QVector<session_atlas::ui::CountedSuggestion> usageSuggestions(const std::vector<catalog::UsageRecord>& records) {
    QVector<session_atlas::ui::CountedSuggestion> suggestions;
    suggestions.reserve(static_cast<int>(records.size()));
    for (const auto& record : records) {
        const auto value = text(record.name).trimmed();
        if (!value.isEmpty()) {
            suggestions.push_back({value, countToInt(record.count)});
        }
    }
    return suggestions;
}

QVector<session_atlas::ui::CountedSuggestion> intSuggestions(const std::vector<catalog::IntegerUsageRecord>& records) {
    QVector<session_atlas::ui::CountedSuggestion> suggestions;
    suggestions.reserve(static_cast<int>(records.size()));
    for (const auto& record : records) {
        suggestions.push_back({QString::number(record.value), countToInt(record.count)});
    }
    return suggestions;
}

void addUsageToSearch(QHash<QString, int>& counts, const std::vector<catalog::UsageRecord>& records, bool preferFileName = false) {
    for (const auto& record : records) {
        const auto value = text(record.name).trimmed();
        session_atlas::ui::addSuggestion(counts, preferFileName ? fileNameHint(value) : value, countToInt(record.count));
    }
}

void constrainCombo(QComboBox* combo, int minWidth, int maxWidth) {
    if (!combo) {
        return;
    }
    combo->setMinimumWidth(minWidth);
    combo->setMaximumWidth(maxWidth);
}

void populateTempoPresets(QComboBox* combo) {
    if (!combo) {
        return;
    }
    for (const auto bpm : {40, 60, 70, 80, 90, 95, 100, 110, 120, 128, 130, 140, 145, 150, 160, 170, 172, 174, 180, 200, 220, 240}) {
        combo->addItem(QStringLiteral("%1 BPM").arg(bpm), QString::number(bpm));
    }
    combo->setEditText({});
}

}  // namespace

CatalogView::CatalogView(QWidget* parent) : QWidget(parent) {
    buildUi();
}

QString CatalogView::searchText() const {
    return comboFilterText(search_combo_);
}

catalog::CatalogQueryOptions CatalogView::queryOptions() const {
    catalog::CatalogQueryOptions options;
    options.page = 0;
    options.page_size = resultLimit();
    options.search = searchText().trimmed().toStdString();
    options.plugin = comboFilterText(plugin_combo_).toStdString();
    options.vendor = comboFilterText(vendor_combo_).toStdString();
    options.key_signature = comboFilterText(key_combo_).toStdString();
    options.time_signature = comboFilterText(time_signature_combo_).toStdString();
    options.tag = comboFilterText(tag_combo_).toStdString();
    options.sort = sort_combo_ ? sort_combo_->currentData().toString().toStdString() : std::string("latest_modified");
    options.descending = descending_check_ ? descending_check_->isChecked() : true;
    options.fl_major = optionalInt(fl_major_combo_);
    options.year = optionalInt(year_combo_);
    options.tempo_min = optionalDouble(tempo_min_combo_);
    options.tempo_max = optionalDouble(tempo_max_combo_);
    options.has_comments = comments_check_ && comments_check_->isChecked();
    options.has_missing_samples = missing_check_ && missing_check_->isChecked();
    options.has_midi = midi_check_ && midi_check_->isChecked();
    return options;
}

QString CatalogView::selectedGroupKey() const {
    const auto current = primarySelectedIndex();
    if (!current.isValid()) {
        return {};
    }

    const auto source = project_model_.rowAt(current.row());
    if (!source) {
        return {};
    }

    return QString::fromUtf8(source->group_key.data(), static_cast<qsizetype>(source->group_key.size()));
}

void CatalogView::setRows(std::vector<session_atlas::catalog::GroupRow> rows, std::size_t totalProjects) {
    const auto shown = rows.size();
    // Rows also reload on their own when a project is saved: stay where the user was
    const auto selectedKeys = selectedGroupKeys();
    const auto currentKey = selectedGroupKey();
    const auto scrollPosition = project_table_->verticalScrollBar()->value();
    project_model_.setRows(std::move(rows));
    if (!selectedKeys.isEmpty()) {
        QItemSelection selection;
        QModelIndex current;
        for (int row = 0; row < project_model_.rowCount(); ++row) {
            const auto key = QString::fromStdString(project_model_.rowAt(row)->group_key);
            if (!selectedKeys.contains(key)) {
                continue;
            }
            const auto index = project_model_.index(row, 0);
            selection.select(index, index);
            if (key == currentKey) {
                current = index;
            }
        }
        project_table_->selectionModel()->select(selection, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        if (current.isValid()) {
            project_table_->selectionModel()->setCurrentIndex(current, QItemSelectionModel::NoUpdate);
        }
    }
    project_table_->verticalScrollBar()->setValue(scrollPosition);
    // defer to event loop: column widths need the model fully settled or resize gets wrong hints
    QTimer::singleShot(0, this, &CatalogView::resizeProjectColumns);
    if (summary_label_) {
        summary_label_->setText(QStringLiteral("%1 shown, %2 matched")
                                    .arg(static_cast<qulonglong>(shown))
                                    .arg(static_cast<qulonglong>(totalProjects)));
    }
    emit selectionChanged();
}

void CatalogView::setFavorite(const QString& groupKey, bool favorite) {
    if (project_model_.setFavorite(groupKey, favorite)) {
        emit selectionChanged();
    }
}

void CatalogView::setFilterLookups(const catalog::CatalogLookups& lookups) {
    session_atlas::ui::setComboSuggestions(plugin_combo_, usageSuggestions(lookups.plugins), 180);
    session_atlas::ui::setComboSuggestions(vendor_combo_, usageSuggestions(lookups.vendors), 180);
    session_atlas::ui::setComboSuggestions(key_combo_, usageSuggestions(lookups.keys), 120);
    session_atlas::ui::setComboSuggestions(time_signature_combo_, usageSuggestions(lookups.time_signatures), 120);
    session_atlas::ui::setComboSuggestions(tag_combo_, usageSuggestions(lookups.tags), 120);
    session_atlas::ui::setComboSuggestions(fl_major_combo_, intSuggestions(lookups.fl_majors), 80);
    session_atlas::ui::setComboSuggestions(year_combo_, intSuggestions(lookups.years), 120);

    QHash<QString, int> searchCounts;
    addUsageToSearch(searchCounts, lookups.plugins);
    addUsageToSearch(searchCounts, lookups.vendors);
    addUsageToSearch(searchCounts, lookups.samples, true);
    addUsageToSearch(searchCounts, lookups.versions);
    addUsageToSearch(searchCounts, lookups.keys);
    addUsageToSearch(searchCounts, lookups.time_signatures);
    addUsageToSearch(searchCounts, lookups.tags);
    session_atlas::ui::setComboSuggestions(search_combo_, searchCounts, 220);

    available_tags_.clear();
    for (const auto& record : lookups.tags) {
        const auto tag = text(record.name).trimmed();
        if (!tag.isEmpty() && !available_tags_.contains(tag, Qt::CaseInsensitive)) {
            available_tags_.push_back(tag);
        }
    }
}

bool CatalogView::hasSelection() const {
    return primarySelectedIndex().isValid();
}

// Current row only counts while selected; otherwise fall back to the first selected row
QModelIndex CatalogView::primarySelectedIndex() const {
    if (!project_table_ || !project_table_->selectionModel()) {
        return {};
    }
    const auto* selection = project_table_->selectionModel();
    const auto current = project_table_->currentIndex();
    if (current.isValid() && selection->isRowSelected(current.row(), current.parent())) {
        return current;
    }
    const auto rows = selection->selectedRows();
    return rows.isEmpty() ? QModelIndex() : rows.front();
}

void CatalogView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    QTimer::singleShot(0, this, &CatalogView::resizeProjectColumns);
}

void CatalogView::focusSearch() {
    if (!search_combo_ || !search_combo_->lineEdit()) {
        return;
    }
    search_combo_->lineEdit()->setFocus();
    search_combo_->lineEdit()->selectAll();
}

void CatalogView::resetFilters() {
    // every combo needs a blocker - forget one and reset triggers refreshNow() mid-reset = partial state
    const QSignalBlocker searchBlocker(search_combo_);
    const QSignalBlocker searchLineBlocker(search_combo_ ? search_combo_->lineEdit() : nullptr);
    const QSignalBlocker pluginBlocker(plugin_combo_);
    const QSignalBlocker pluginLineBlocker(plugin_combo_ ? plugin_combo_->lineEdit() : nullptr);
    const QSignalBlocker vendorBlocker(vendor_combo_);
    const QSignalBlocker vendorLineBlocker(vendor_combo_ ? vendor_combo_->lineEdit() : nullptr);
    const QSignalBlocker keyBlocker(key_combo_);
    const QSignalBlocker keyLineBlocker(key_combo_ ? key_combo_->lineEdit() : nullptr);
    const QSignalBlocker timeSignatureBlocker(time_signature_combo_);
    const QSignalBlocker timeSignatureLineBlocker(time_signature_combo_ ? time_signature_combo_->lineEdit() : nullptr);
    const QSignalBlocker tagBlocker(tag_combo_);
    const QSignalBlocker tagLineBlocker(tag_combo_ ? tag_combo_->lineEdit() : nullptr);
    const QSignalBlocker flMajorBlocker(fl_major_combo_);
    const QSignalBlocker flMajorLineBlocker(fl_major_combo_ ? fl_major_combo_->lineEdit() : nullptr);
    const QSignalBlocker yearBlocker(year_combo_);
    const QSignalBlocker yearLineBlocker(year_combo_ ? year_combo_->lineEdit() : nullptr);
    const QSignalBlocker tempoMinBlocker(tempo_min_combo_);
    const QSignalBlocker tempoMinLineBlocker(tempo_min_combo_ ? tempo_min_combo_->lineEdit() : nullptr);
    const QSignalBlocker tempoMaxBlocker(tempo_max_combo_);
    const QSignalBlocker tempoMaxLineBlocker(tempo_max_combo_ ? tempo_max_combo_->lineEdit() : nullptr);
    const QSignalBlocker sortBlocker(sort_combo_);
    const QSignalBlocker limitBlocker(result_limit_combo_);
    const QSignalBlocker descendingBlocker(descending_check_);
    const QSignalBlocker commentsBlocker(comments_check_);
    const QSignalBlocker missingBlocker(missing_check_);
    const QSignalBlocker midiBlocker(midi_check_);

    if (search_combo_) {
        search_combo_->setEditText({});
    }
    if (plugin_combo_) {
        plugin_combo_->setEditText({});
    }
    if (vendor_combo_) {
        vendor_combo_->setEditText({});
    }
    if (key_combo_) {
        key_combo_->setEditText({});
    }
    if (time_signature_combo_) {
        time_signature_combo_->setEditText({});
    }
    if (tag_combo_) {
        tag_combo_->setEditText({});
    }
    if (fl_major_combo_) {
        fl_major_combo_->setEditText({});
    }
    if (year_combo_) {
        year_combo_->setEditText({});
    }
    if (tempo_min_combo_) {
        tempo_min_combo_->setEditText({});
    }
    if (tempo_max_combo_) {
        tempo_max_combo_->setEditText({});
    }
    if (sort_combo_) {
        sort_combo_->setCurrentIndex(0);
    }
    if (result_limit_combo_) {
        result_limit_combo_->setCurrentIndex(std::min(2, result_limit_combo_->count() - 1));
    }
    if (descending_check_) {
        descending_check_->setChecked(true);
    }
    if (comments_check_) {
        comments_check_->setChecked(false);
    }
    if (missing_check_) {
        missing_check_->setChecked(false);
    }
    if (midi_check_) {
        midi_check_->setChecked(false);
    }

    refreshNow();
}

void CatalogView::buildUi() {
    refresh_timer_.setSingleShot(true);
    refresh_timer_.setInterval(320);  // debounce: shorter = DB spam, longer = sluggish
    connect(&refresh_timer_, &QTimer::timeout, this, &CatalogView::refreshNow);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    const auto header = session_atlas::ui::makePageHeader(this, QStringLiteral("Catalog"), QStringLiteral("Project families, variants, and library health"));
    layout->addWidget(header.frame);

    auto* page_surface = session_atlas::ui::makePageSurface(this);
    auto* page_layout = new QVBoxLayout(page_surface);
    page_layout->setContentsMargins(8, 8, 8, 8);
    page_layout->setSpacing(8);

    auto* top_filters = session_atlas::ui::makeFilterPanel(page_surface, QStringLiteral("primary"));
    auto* top_layout = new QHBoxLayout(top_filters);
    top_layout->setContentsMargins(6, 6, 6, 6);
    top_layout->setSpacing(6);

    const auto searchGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Search"), QStringLiteral("search"));
    search_combo_ = session_atlas::ui::makeFilterCombo(searchGroup.frame, QStringLiteral("Projects, files, comments, tags..."), 32);
    searchGroup.controls->addWidget(search_combo_, 1);
    session_atlas::ui::addFilterGroup(top_layout, searchGroup, 1);

    const auto browseGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Browse"));
    sort_combo_ = new QComboBox(browseGroup.frame);
    sort_combo_->addItem(QStringLiteral("Modified"), QStringLiteral("latest_modified"));
    sort_combo_->addItem(QStringLiteral("Project"), QStringLiteral("project"));
    sort_combo_->addItem(QStringLiteral("File"), QStringLiteral("latest_file"));
    sort_combo_->addItem(QStringLiteral("Variants"), QStringLiteral("variants"));
    sort_combo_->addItem(QStringLiteral("FL Version"), QStringLiteral("fl_version"));
    sort_combo_->addItem(QStringLiteral("Tempo"), QStringLiteral("tempo"));
    sort_combo_->addItem(QStringLiteral("PPQ"), QStringLiteral("ppq"));
    sort_combo_->addItem(QStringLiteral("Samples"), QStringLiteral("samples"));
    sort_combo_->addItem(QStringLiteral("Plugins"), QStringLiteral("plugins"));
    sort_combo_->addItem(QStringLiteral("Health"), QStringLiteral("health"));
    sort_combo_->addItem(QStringLiteral("Tags"), QStringLiteral("tags"));
    sort_combo_->addItem(QStringLiteral("Favorite"), QStringLiteral("favorite"));
    browseGroup.controls->addWidget(sort_combo_);

    descending_check_ = new QCheckBox(QStringLiteral("Desc"), browseGroup.frame);
    descending_check_->setChecked(true);
    browseGroup.controls->addWidget(descending_check_);

    result_limit_combo_ = new QComboBox(browseGroup.frame);
    result_limit_combo_->addItem(QStringLiteral("Show 500"), 500);
    result_limit_combo_->addItem(QStringLiteral("Show 1,000"), 1000);
    result_limit_combo_->addItem(QStringLiteral("Show 2,500"), 2500);
    result_limit_combo_->addItem(QStringLiteral("Show 5,000"), 5000);
    result_limit_combo_->addItem(QStringLiteral("Show 10,000"), 10000);
    session_atlas::ui::addShowAllOption(result_limit_combo_);
    result_limit_combo_->setCurrentIndex(2);
    if (session_atlas::demo::enabled) {
        result_limit_combo_->clear();
        result_limit_combo_->addItem(QStringLiteral("Show 50"), static_cast<int>(session_atlas::demo::project_limit));
        result_limit_combo_->setEnabled(false);
    }
    browseGroup.controls->addWidget(result_limit_combo_);
    session_atlas::ui::addFilterGroup(top_layout, browseGroup);

    const auto actionsGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Actions"), QStringLiteral("actions"));
    auto* apply_button = new QPushButton(QStringLiteral("Refresh"), actionsGroup.frame);
    session_atlas::ui::setControlRole(apply_button, QStringLiteral("primary"));
    actionsGroup.controls->addWidget(apply_button);
    auto* clear_button = new QPushButton(QStringLiteral("Clear"), actionsGroup.frame);
    session_atlas::ui::setControlRole(clear_button, QStringLiteral("quiet"));
    actionsGroup.controls->addWidget(clear_button);
    session_atlas::ui::addFilterGroup(top_layout, actionsGroup);

    // Results sit on the search row, where the stretching search box leaves room
    const auto resultsGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Results"), QStringLiteral("summary"));
    summary_label_ = session_atlas::ui::makeSummaryChip(QStringLiteral("0 shown, 0 matched"), resultsGroup.frame);
    resultsGroup.controls->addWidget(summary_label_);
    session_atlas::ui::addFilterGroup(top_layout, resultsGroup);
    page_layout->addWidget(top_filters);

    auto* detail_filters = session_atlas::ui::makeFilterPanel(page_surface, QStringLiteral("secondary"));
    auto* detail_layout = new QHBoxLayout(detail_filters);
    detail_layout->setContentsMargins(6, 6, 6, 6);
    detail_layout->setSpacing(6);

    const auto metadataGroup = session_atlas::ui::makeFilterGroup(detail_filters, QStringLiteral("Metadata"));
    plugin_combo_ = session_atlas::ui::makeFilterCombo(metadataGroup.frame, QStringLiteral("Plugin"), 18);
    constrainCombo(plugin_combo_, 160, 220);
    metadataGroup.controls->addWidget(plugin_combo_);

    vendor_combo_ = session_atlas::ui::makeFilterCombo(metadataGroup.frame, QStringLiteral("Vendor"), 16);
    constrainCombo(vendor_combo_, 150, 210);
    metadataGroup.controls->addWidget(vendor_combo_);

    key_combo_ = session_atlas::ui::makeFilterCombo(metadataGroup.frame, QStringLiteral("Key"), 12);
    constrainCombo(key_combo_, 118, 156);
    metadataGroup.controls->addWidget(key_combo_);

    time_signature_combo_ = session_atlas::ui::makeFilterCombo(metadataGroup.frame, QStringLiteral("Time sig"), 10);
    constrainCombo(time_signature_combo_, 110, 142);
    metadataGroup.controls->addWidget(time_signature_combo_);

    tag_combo_ = session_atlas::ui::makeFilterCombo(metadataGroup.frame, QStringLiteral("Tag"), 12);
    constrainCombo(tag_combo_, 140, 190);
    metadataGroup.controls->addWidget(tag_combo_);
    session_atlas::ui::addFilterGroup(detail_layout, metadataGroup);

    const auto rangeGroup = session_atlas::ui::makeFilterGroup(detail_filters, QStringLiteral("Range"));
    fl_major_combo_ = session_atlas::ui::makeFilterCombo(rangeGroup.frame, QStringLiteral("FL major"), 8);
    constrainCombo(fl_major_combo_, 110, 128);
    rangeGroup.controls->addWidget(fl_major_combo_);

    year_combo_ = session_atlas::ui::makeFilterCombo(rangeGroup.frame, QStringLiteral("Year"), 8);
    constrainCombo(year_combo_, 96, 116);
    rangeGroup.controls->addWidget(year_combo_);

    tempo_min_combo_ = session_atlas::ui::makeFilterCombo(rangeGroup.frame, QStringLiteral("Min BPM"), 8);
    constrainCombo(tempo_min_combo_, 104, 128);
    populateTempoPresets(tempo_min_combo_);
    rangeGroup.controls->addWidget(tempo_min_combo_);

    tempo_max_combo_ = session_atlas::ui::makeFilterCombo(rangeGroup.frame, QStringLiteral("Max BPM"), 8);
    constrainCombo(tempo_max_combo_, 104, 128);
    populateTempoPresets(tempo_max_combo_);
    rangeGroup.controls->addWidget(tempo_max_combo_);
    session_atlas::ui::addFilterGroup(detail_layout, rangeGroup);

    const auto flagsGroup = session_atlas::ui::makeFilterGroup(detail_filters, QStringLiteral("Flags"));
    comments_check_ = new QCheckBox(QStringLiteral("Comments"), flagsGroup.frame);
    flagsGroup.controls->addWidget(comments_check_);

    missing_check_ = new QCheckBox(QStringLiteral("Reference issues"), flagsGroup.frame);
    missing_check_->setToolTip(QStringLiteral("Show projects with missing, unverified, or deferred sample/plugin references."));
    flagsGroup.controls->addWidget(missing_check_);

    midi_check_ = new QCheckBox(QStringLiteral("MIDI"), flagsGroup.frame);
    flagsGroup.controls->addWidget(midi_check_);
    session_atlas::ui::addFilterGroup(detail_layout, flagsGroup);

    detail_layout->addStretch(1);

    page_layout->addWidget(detail_filters);

    project_table_ = new QTableView(page_surface);
    project_table_->setModel(&project_model_);
    project_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    project_table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    project_table_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    project_table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    project_table_->setWordWrap(false);
    project_table_->setTextElideMode(Qt::ElideMiddle);
    project_table_->setAlternatingRowColors(true);
    project_table_->setProperty("_sessionAtlasManualColumnSizing", true);
    installContinuousRowHighlighting(project_table_);
    project_table_->setSortingEnabled(true);
    project_table_->verticalHeader()->setVisible(false);
    project_table_->verticalHeader()->setDefaultSectionSize(30);
    project_table_->verticalHeader()->setMinimumSectionSize(24);
    project_table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    project_table_->horizontalHeader()->setStretchLastSection(true);
    project_table_->horizontalHeader()->setSectionsMovable(false);
    project_table_->horizontalHeader()->setResizeContentsPrecision(100);
    project_table_->horizontalHeader()->setSectionResizeMode(ProjectTableModel::NameColumn, QHeaderView::Interactive);
    project_table_->horizontalHeader()->setSectionResizeMode(ProjectTableModel::FileColumn, QHeaderView::Interactive);
    project_table_->horizontalHeader()->setSectionResizeMode(ProjectTableModel::KeyColumn, QHeaderView::Interactive);
    project_table_->horizontalHeader()->setSectionResizeMode(ProjectTableModel::TimeSignatureColumn, QHeaderView::Interactive);
    project_table_->horizontalHeader()->setSectionResizeMode(ProjectTableModel::PpqColumn, QHeaderView::Interactive);
    project_table_->horizontalHeader()->setSectionResizeMode(ProjectTableModel::VariantsColumn, QHeaderView::Interactive);
    resizeProjectColumns();
    project_table_->setContextMenuPolicy(Qt::CustomContextMenu);
    page_layout->addWidget(project_table_, 1);
    layout->addWidget(page_surface, 1);

    const auto connectComboFilter = [this](QComboBox* combo) {
        connect(combo->lineEdit(), &QLineEdit::textEdited, this, &CatalogView::scheduleRefresh);
        connect(combo->lineEdit(), &QLineEdit::returnPressed, this, &CatalogView::refreshNow);
        connect(combo, qOverload<int>(&QComboBox::activated), this, [this, combo](int index) {
            const auto value = combo->itemData(index).toString();
            if (!value.isEmpty()) {
                combo->setEditText(value);
            }
            refreshNow();
        });
    };
    connectComboFilter(search_combo_);
    connectComboFilter(plugin_combo_);
    connectComboFilter(vendor_combo_);
    connectComboFilter(key_combo_);
    connectComboFilter(time_signature_combo_);
    connectComboFilter(tag_combo_);
    connectComboFilter(fl_major_combo_);
    connectComboFilter(year_combo_);
    connectComboFilter(tempo_min_combo_);
    connectComboFilter(tempo_max_combo_);
    connect(sort_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &CatalogView::refreshNow);
    connect(descending_check_, &QCheckBox::toggled, this, &CatalogView::refreshNow);
    connect(result_limit_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &CatalogView::refreshNow);
    connect(comments_check_, &QCheckBox::toggled, this, &CatalogView::refreshNow);
    connect(missing_check_, &QCheckBox::toggled, this, &CatalogView::refreshNow);
    connect(midi_check_, &QCheckBox::toggled, this, &CatalogView::refreshNow);
    connect(apply_button, &QPushButton::clicked, this, &CatalogView::refreshNow);
    connect(clear_button, &QPushButton::clicked, this, &CatalogView::resetFilters);
    connect(project_table_, &QTableView::doubleClicked, this, [this]() {
        const auto groupKey = selectedGroupKey();
        if (!groupKey.isEmpty()) {
            emit openProjectRequested(groupKey);
        }
    });
    connect(project_table_, &QTableView::customContextMenuRequested, this, [this](const QPoint& position) {
        const auto index = project_table_->indexAt(position);
        if (!index.isValid()) {
            return;
        }
        if (!project_table_->selectionModel()->isRowSelected(index.row(), {})) {
            project_table_->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        }
        project_table_->selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
        const auto* row = project_model_.rowAt(index.row());
        if (!row) {
            return;
        }
        const auto groupKey = selectedGroupKey();
        if (groupKey.isEmpty()) {
            return;
        }
        const auto isFavorite = row->user_state.favorite;
        const auto projectPath = QString::fromUtf8(row->path.data(), static_cast<qsizetype>(row->path.size()));
        const auto projectName = QString::fromUtf8(row->group_name.data(), static_cast<qsizetype>(row->group_name.size()));
        const auto repairPaths = selectedProjectPaths();
        const auto groupKeys = selectedGroupKeys();
        const auto commonTags = commonSelectedTags();
        QMenu menu(this);
        auto* viewAction = menu.addAction(QStringLiteral("View Project"));
        viewAction->setEnabled(!session_atlas::demo::enabled);
        auto* versionControlAction = menu.addAction(QStringLiteral("Version Control"));
        versionControlAction->setEnabled(false); // TEMPORARILY DISABLED - WIP
        auto* favoriteAction = menu.addAction(isFavorite
                                                  ? QStringLiteral("Remove Favorite")
                                                  : QStringLiteral("Mark Favorite"));
        auto* tagsMenu = menu.addMenu(QStringLiteral("Tags"));
        tagsMenu->setEnabled(!groupKeys.isEmpty());
        for (const auto& tag : available_tags_) {
            auto* tagAction = tagsMenu->addAction(tag);
            tagAction->setCheckable(true);
            const auto tagged = commonTags.contains(tag.toCaseFolded());
            tagAction->setChecked(tagged);
            tagAction->setProperty("catalogTag", tag);
            tagAction->setProperty("catalogTagged", tagged);
        }
        if (!available_tags_.isEmpty()) {
            tagsMenu->addSeparator();
        }
        auto* createTagAction = tagsMenu->addAction(QStringLiteral("Create Tag..."));
        menu.addSeparator();
        auto* openAction = menu.addAction(QStringLiteral("Open in FL Studio"));
        auto* revealAction = menu.addAction(QStringLiteral("Reveal in Explorer"));
        auto* repairAction = menu.addAction(repairPaths.size() > 1
                                                ? QStringLiteral("Repair Selected FLPs... (%1)").arg(repairPaths.size())
                                                : QStringLiteral("Repair FLP..."));
        repairAction->setEnabled(!repairPaths.isEmpty());
        menu.addSeparator();
        auto* copyPathAction = menu.addAction(QStringLiteral("Copy Project Path"));
        auto* copyNameAction = menu.addAction(QStringLiteral("Copy Project Name"));
        auto* copyKeyAction = menu.addAction(QStringLiteral("Copy Group Key"));
        const auto selected = menu.exec(project_table_->viewport()->mapToGlobal(position));
        if (selected == viewAction) {
            emit viewProjectRequested(groupKey);
        } else if (selected == versionControlAction) {
            emit versionControlRequested(groupKey);
        } else if (selected == favoriteAction) {
            QTimer::singleShot(0, this, [this, groupKey, isFavorite]() {
                emit favoriteChangeRequested(groupKey, !isFavorite);
            });
        } else if (selected == createTagAction) {
            bool ok = false;
            const auto tag = QInputDialog::getText(this, QStringLiteral("Create Tag"), QStringLiteral("Tag name:"), QLineEdit::Normal, {}, &ok).trimmed();
            if (!ok || tag.isEmpty()) {
                return;
            }
            if (tag.size() > 64 || tag.contains(QLatin1Char(','))) {
                QMessageBox::warning(this, QStringLiteral("Invalid Tag"), QStringLiteral("Tags must be 1-64 characters and cannot contain commas."));
                return;
            }
            emit tagChangeRequested(groupKeys, tag, true);
        } else if (selected && selected->property("catalogTag").isValid()) {
            emit tagChangeRequested(groupKeys,
                                    selected->property("catalogTag").toString(),
                                    !selected->property("catalogTagged").toBool());
        } else if (selected == openAction) {
            emit openProjectRequested(groupKey);
        } else if (selected == revealAction) {
            emit revealProjectRequested(groupKey);
        } else if (selected == repairAction) {
            emit repairProjectsRequested(repairPaths);
        } else if (selected == copyPathAction) {
            QGuiApplication::clipboard()->setText(projectPath);
        } else if (selected == copyNameAction) {
            QGuiApplication::clipboard()->setText(projectName);
        } else if (selected == copyKeyAction) {
            QGuiApplication::clipboard()->setText(groupKey);
        }
    });
    connect(project_table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        emit selectionChanged();
    });
}

QStringList CatalogView::selectedProjectPaths() const {
    QStringList paths;
    if (!project_table_ || !project_table_->selectionModel()) {
        return paths;
    }
    auto rows = project_table_->selectionModel()->selectedRows();
    if (rows.isEmpty() && project_table_->currentIndex().isValid()) {
        rows.push_back(project_table_->currentIndex());
    }
    for (const auto& index : rows) {
        const auto* row = project_model_.rowAt(index.row());
        if (!row) {
            continue;
        }
        const auto path = QString::fromUtf8(row->path.data(), static_cast<qsizetype>(row->path.size()));
        if (QFileInfo(path).suffix().compare(QStringLiteral("flp"), Qt::CaseInsensitive) == 0 && !paths.contains(path, Qt::CaseInsensitive)) {
            paths.push_back(path);
        }
    }
    return paths;
}

QStringList CatalogView::selectedGroupKeys() const {
    QStringList groupKeys;
    if (!project_table_ || !project_table_->selectionModel()) {
        return groupKeys;
    }
    auto rows = project_table_->selectionModel()->selectedRows();
    if (rows.isEmpty() && project_table_->currentIndex().isValid()) {
        rows.push_back(project_table_->currentIndex());
    }
    for (const auto& index : rows) {
        const auto* row = project_model_.rowAt(index.row());
        if (!row) {
            continue;
        }
        const auto groupKey = QString::fromUtf8(row->group_key.data(), static_cast<qsizetype>(row->group_key.size()));
        if (!groupKey.isEmpty() && !groupKeys.contains(groupKey)) {
            groupKeys.push_back(groupKey);
        }
    }
    return groupKeys;
}

QSet<QString> CatalogView::commonSelectedTags() const {
    // checked menu item means every selected row has the tag
    QSet<QString> common;
    if (!project_table_ || !project_table_->selectionModel()) {
        return common;
    }
    auto rows = project_table_->selectionModel()->selectedRows();
    if (rows.isEmpty() && project_table_->currentIndex().isValid()) {
        rows.push_back(project_table_->currentIndex());
    }
    bool first = true;
    for (const auto& index : rows) {
        const auto* row = project_model_.rowAt(index.row());
        if (!row) {
            continue;
        }
        QSet<QString> tags;
        const auto value = QString::fromUtf8(row->user_state.tags.data(), static_cast<qsizetype>(row->user_state.tags.size()));
        for (const auto& part : value.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            const auto tag = part.trimmed();
            if (!tag.isEmpty()) {
                tags.insert(tag.toCaseFolded());
            }
        }
        if (first) {
            common = std::move(tags);
            first = false;
        } else {
            common.intersect(tags);
        }
    }
    return common;
}

void CatalogView::resizeProjectColumns() {
    if (!project_table_ || !project_table_->horizontalHeader()) {
        return;
    }

    auto* header = project_table_->horizontalHeader();
    const int viewportWidth = project_table_->viewport()
                                  ? project_table_->viewport()->width()
                                  : project_table_->width();
    if (viewportWidth <= 0) {
        return;
    }

    // Measure fixed columns from the font so dates and labels never elide
    const QFontMetrics metrics(project_table_->font());
    const QFontMetrics headerMetrics(header->font());
    const auto fit = [&](int column, std::initializer_list<const char*> samples) {
        int width = headerMetrics.horizontalAdvance(project_model_.headerData(column, Qt::Horizontal, Qt::DisplayRole).toString()) + 28;
        for (const auto* sample : samples) {
            width = std::max(width, metrics.horizontalAdvance(QString::fromLatin1(sample)) + 18);
        }
        return width;
    };
    std::array<int, ProjectTableModel::ColumnCount> widths{};
    widths[ProjectTableModel::ModifiedColumn] = fit(ProjectTableModel::ModifiedColumn, {"2026-10-14 00:00"});
    widths[ProjectTableModel::VersionColumn] = fit(ProjectTableModel::VersionColumn, {"26.1.1.5547"});
    widths[ProjectTableModel::TempoColumn] = fit(ProjectTableModel::TempoColumn, {"174.0"});
    widths[ProjectTableModel::KeyColumn] = fit(ProjectTableModel::KeyColumn, {"C# minor"});
    widths[ProjectTableModel::TimeSignatureColumn] = fit(ProjectTableModel::TimeSignatureColumn, {"7/8, 4/4"});
    widths[ProjectTableModel::PpqColumn] = fit(ProjectTableModel::PpqColumn, {"960"});
    widths[ProjectTableModel::VariantsColumn] = fit(ProjectTableModel::VariantsColumn, {"12"});
    widths[ProjectTableModel::TimeSpentColumn] = fit(ProjectTableModel::TimeSpentColumn, {"467h 24m"});
    widths[ProjectTableModel::SamplesColumn] = fit(ProjectTableModel::SamplesColumn, {"1050"});
    widths[ProjectTableModel::PluginsColumn] = fit(ProjectTableModel::PluginsColumn, {"1050"});
    widths[ProjectTableModel::HealthColumn] = fit(ProjectTableModel::HealthColumn, {"Check needed", "12 unverified"});
    widths[ProjectTableModel::TagsColumn] = fit(ProjectTableModel::TagsColumn, {"ambient, wip"});
    widths[ProjectTableModel::FavoriteColumn] = fit(ProjectTableModel::FavoriteColumn, {"Yes"});

    int fixedWidth = 0;
    for (int column = 0; column < ProjectTableModel::ColumnCount; ++column) {
        if (column == ProjectTableModel::NameColumn || column == ProjectTableModel::FileColumn) {
            continue;
        }
        fixedWidth += widths[static_cast<std::size_t>(column)];
    }

    const int nameMinimum = 200;
    const int fileMinimum = 160;
    const int nameFileSpace = viewportWidth - fixedWidth - 2;
    if (nameFileSpace > nameMinimum + fileMinimum) {
        const int nameWidth = std::max(nameMinimum, (nameFileSpace * 55) / 100);
        widths[ProjectTableModel::NameColumn] = nameWidth;
        widths[ProjectTableModel::FileColumn] = std::max(fileMinimum, nameFileSpace - nameWidth);
    } else {
        widths[ProjectTableModel::NameColumn] = nameMinimum;
        widths[ProjectTableModel::FileColumn] = fileMinimum;
    }

    const QSignalBlocker blocker(header);
    header->setStretchLastSection(false);
    header->setMinimumSectionSize(56);
    header->setSectionResizeMode(QHeaderView::Interactive);
    for (int column = 0; column < ProjectTableModel::ColumnCount; ++column) {
        if (!header->isSectionHidden(column)) {
            header->resizeSection(column, widths[static_cast<std::size_t>(column)]);
        }
    }
}

void CatalogView::scheduleRefresh() {
    refresh_timer_.start();
}

void CatalogView::refreshNow() {
    refresh_timer_.stop();
    emit refreshRequested();
}

std::size_t CatalogView::resultLimit() const {
    if (session_atlas::demo::enabled) {
        return session_atlas::demo::project_limit;
    }
    if (!result_limit_combo_) {
        return 2500;
    }
    return static_cast<std::size_t>(std::max(1, result_limit_combo_->currentData().toInt()));
}

std::optional<int> CatalogView::optionalInt(const QComboBox* combo) const {
    const auto valueText = comboFilterText(combo);
    if (valueText.isEmpty()) {
        return std::nullopt;
    }
    bool ok = false;
    const auto value = valueText.toInt(&ok);
    return ok ? std::optional<int>(value) : std::nullopt;
}

std::optional<double> CatalogView::optionalDouble(const QComboBox* combo) const {
    const auto valueText = comboFilterText(combo);
    if (valueText.isEmpty()) {
        return std::nullopt;
    }
    bool ok = false;
    const auto value = valueText.toDouble(&ok);
    return ok ? std::optional<double>(value) : std::nullopt;
}

QString CatalogView::comboFilterText(const QComboBox* combo) const {
    return session_atlas::ui::comboFilterText(combo);
}
