#include "midi_patterns_view.h"

#include "piano_roll_widget.h"

#include "ui_format.h"

#include "app_theme.h"
#include "demo_limits.h"
#include "filter_widgets.h"
#include "native_browser_delegates.h"
#include "native_browser_players.h"
#include "native_drag_drop.h"
#include "native_preview_controller.h"
#include "row_highlight_delegate.h"
#include "ui_primitives.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLinearGradient>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QProgressDialog>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace catalog = session_atlas::catalog;
namespace ui = session_atlas::ui;

namespace {
// -=-=- constants and helper functions (note count limits, visible row scanning, tempo presets) -=-=-
constexpr std::size_t kMaxAutoPrefetchMidiNotes = 20000;
constexpr int kMaxVisibleDetailScans = 192;
constexpr int kMaxVisibleDetailRequests = 128;

using session_atlas::ui::text;

void constrainCombo(QComboBox* combo, int minWidth, int maxWidth) {
    if (!combo) {
        return;
    }
    combo->setMinimumWidth(minWidth);
    combo->setMaximumWidth(maxWidth);
}

QString uniqueMidiPath(const QDir& directory, const QString& fileName, QSet<QString>& reserved) {
    const QFileInfo info(fileName);
    const auto base = info.completeBaseName().isEmpty() ? QStringLiteral("pattern") : info.completeBaseName();
    const auto suffix = info.suffix().isEmpty() ? QStringLiteral("mid") : info.suffix();
    for (int copy = 1;; ++copy) {
        const auto candidate = copy == 1
            ? QStringLiteral("%1.%2").arg(base, suffix)
            : QStringLiteral("%1 (%2).%3").arg(base).arg(copy).arg(suffix);
        const auto key = candidate.toLower();
        if (!reserved.contains(key) && !QFileInfo::exists(directory.filePath(candidate))) {
            reserved.insert(key);
            return directory.filePath(candidate);
        }
    }
}

void addTempoPresets(QHash<QString, int>& counts) {
    for (const auto bpm : {40, 60, 70, 80, 90, 95, 100, 110, 120, 128, 130, 140, 145, 150, 160, 170, 172, 174, 180, 200, 220, 240}) {
        session_atlas::ui::addSuggestion(counts, QString::number(bpm), 1);
    }
}

void addMinNotePresets(QHash<QString, int>& counts) {
    for (const auto notes : {1, 8, 16, 32, 64, 128, 256, 512, 1024}) {
        session_atlas::ui::addSuggestion(counts, QString::number(notes), 1);
    }
}

struct VisibleGridRows {
    int first = 0;
    int last = -1;
};

VisibleGridRows visibleGridRows(const QListView* view, int rowCount, int preloadPixels) {
    if (!view || !view->viewport() || rowCount <= 0) {
        return {};
    }

    const auto grid = view->gridSize();
    const int cellWidth = std::max(1, grid.width() > 0 ? grid.width() : view->sizeHintForColumn(0));
    const int cellHeight = std::max(1, grid.height() > 0 ? grid.height() : view->sizeHintForRow(0));
    const int columns = std::max(1, view->viewport()->width() / cellWidth);
    const int scrollY = view->verticalScrollBar() ? view->verticalScrollBar()->value() : 0;
    const int firstBand = std::max(0, (scrollY - preloadPixels) / cellHeight);
    const int lastBand = std::max(firstBand, (scrollY + view->viewport()->height() + preloadPixels) / cellHeight);
    const int first = std::min(rowCount - 1, firstBand * columns);
    const int last = std::min(rowCount - 1, ((lastBand + 1) * columns) - 1);
    return {first, std::max(first, last)};
}

double jsonNumber(const QJsonObject& object, const char* key, double fallback) {
    const auto value = object.value(QLatin1String(key));
    return value.isDouble() ? value.toDouble() : fallback;
}

bool isBlackMidiKey(int pitch) {
    const int note = ((pitch % 12) + 12) % 12;
    return note == 1 || note == 3 || note == 6 || note == 8 || note == 10;
}

QString midiNoteName(int pitch) {
    static constexpr std::array<const char*, 12> names{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const int clamped = std::clamp(pitch, 0, 127);
    return QStringLiteral("%1%2").arg(QString::fromLatin1(names[clamped % 12])).arg(clamped / 12 - 1);
}
}

namespace session_atlas::ui {

QWidget* makeMidiPlayerRoll(QWidget* parent) {
    return new PianoRollWidget(parent);
}

void setMidiPlayerRollController(QWidget* roll, NativePreviewController* controller) {
    static_cast<PianoRollWidget*>(roll)->setPreviewController(controller);
}

void setMidiPlayerRollPattern(QWidget* roll, const QString& previewId, const catalog::MidiPatternRow* row) {
    static_cast<PianoRollWidget*>(roll)->setPattern(previewId, row);
}

void setMidiPlayerRollSeekHandler(QWidget* roll, std::function<void(double)> handler) {
    static_cast<PianoRollWidget*>(roll)->setSeekHandler(std::move(handler));
}

const QString& midiPlayerRollPreviewId(const QWidget* roll) {
    return static_cast<const PianoRollWidget*>(roll)->previewId();
}

}  // namespace session_atlas::ui

// -=-=- MidiPatternsView: list/grid toggle, filter combos, player panel, similarity mode -=-=-

MidiPatternsView::MidiPatternsView(QWidget* parent) : QWidget(parent) {
    buildUi();
}

catalog::MidiPatternQueryOptions MidiPatternsView::queryOptions() const {
    catalog::MidiPatternQueryOptions options;
    options.page = 0;
    options.page_size = resultLimit();
    options.search = session_atlas::ui::comboFilterText(search_combo_).toStdString();
    options.key_signature = session_atlas::ui::comboFilterText(key_combo_).toStdString();
    options.sort = sort_combo_ ? sort_combo_->currentData().toString().toStdString() : std::string("latest_modified");
    options.descending = descending_check_ ? descending_check_->isChecked() : true;
    options.tempo_min = optionalDouble(tempo_min_combo_);
    options.tempo_max = optionalDouble(tempo_max_combo_);
    options.min_notes = optionalSize(min_notes_combo_);
    return options;
}

QString MidiPatternsView::selectedGroupKey() const {
    const auto row = selectedRow();
    if (!row) {
        return {};
    }

    return QString::fromUtf8(row->group_key.data(), static_cast<qsizetype>(row->group_key.size()));
}

std::int64_t MidiPatternsView::selectedPatternRowId() const {
    const auto row = selectedRow();
    return row ? row->id : 0;
}

void MidiPatternsView::setPreviewController(NativePreviewController* controller) {
    preview_controller_ = controller;
    if (content_delegate_) {
        content_delegate_->setPreviewController(controller);
    }
    if (table_preview_delegate_) {
        table_preview_delegate_->setPreviewController(controller);
    }
    if (player_roll_) {
        ui::setMidiPlayerRollController(player_roll_, controller);
    }
    if (controller) {
        connect(controller, &NativePreviewController::playbackChanged, this, &MidiPatternsView::repaintPreview, Qt::UniqueConnection);
        connect(controller, &NativePreviewController::progressChanged, this, &MidiPatternsView::repaintPreview, Qt::UniqueConnection);
    }
    updateMidiPlayerTransport();
}

void MidiPatternsView::setRows(std::vector<catalog::MidiPatternRow> rows, const catalog::MidiLibraryStats& stats, std::size_t totalPatterns) {
    const auto loaded = rows.size();
    leaveSimilarityMode();
    updateFilterSuggestions(rows);
    model_.setRows(std::move(rows));
    if (content_view_) {
        content_view_->scrollToTop();
    }
    player_history_.clear();
    active_preview_row_ = -1;
    summary_label_->setText(QStringLiteral("%1 shown, %2 matched; %3 patterns across %4 projects, %5 notes, %6 keys, %7 indexed")
                                .arg(static_cast<qulonglong>(loaded))
                                .arg(static_cast<qulonglong>(totalPatterns))
                                .arg(static_cast<qulonglong>(stats.patterns))
                                .arg(static_cast<qulonglong>(stats.projects))
                                .arg(static_cast<qulonglong>(stats.notes))
                                .arg(static_cast<qulonglong>(stats.keys))
                                .arg(static_cast<qulonglong>(stats.similarity_features)));
    updateRowActions();
    updateMidiPlayer();
    emit selectionChanged();
    requested_detail_ids_.clear();
    detail_prefetch_timer_.start();
}

void MidiPatternsView::showSimilarityResults(const catalog::MidiSimilarityResult& result) {
    if (!result.source_features_available) {
        if (similarity_bar_) {
            similarity_bar_->setVisible(true);
        }
        if (similarity_label_) {
            similarity_label_->setText(QStringLiteral("This pattern is not indexed yet. Use Settings > Build MIDI Similarity Index, then try again."));
        }
        summary_label_->setText(QStringLiteral("Similarity index required"));
        return;
    }

    std::vector<catalog::MidiPatternRow> rows;
    rows.reserve(result.rows.size());
    for (const auto& resultRow : result.rows) {
        auto row = resultRow.row;
        row.similarity_score = resultRow.score;
        row.similarity_semitone_shift = resultRow.semitone_shift;
        rows.push_back(std::move(row));
    }

    model_.setSimilarityMode(true);
    model_.setRows(std::move(rows));
    player_history_.clear();
    active_preview_row_ = -1;
    requested_detail_ids_.clear();
    if (similarity_bar_) {
        similarity_bar_->setVisible(true);
    }
    if (similarity_label_) {
        similarity_label_->setText(QStringLiteral("Similar to %1 | transposition ignored | clear or change a filter to return to the MIDI catalog")
                                       .arg(pending_similarity_source_.isEmpty() ? QStringLiteral("selected pattern") : pending_similarity_source_));
    }
    summary_label_->setText(QStringLiteral("%1 similar patterns; %2 indexed candidates scored, %3 awaiting index")
                                .arg(static_cast<qulonglong>(result.rows.size()))
                                .arg(static_cast<qulonglong>(result.candidates_scored))
                                .arg(static_cast<qulonglong>(result.unavailable_patterns)));
    updateRowActions();
    updateMidiPlayer();
    emit selectionChanged();
    detail_prefetch_timer_.start();
}

void MidiPatternsView::updatePatternDetail(const catalog::MidiPatternRow& row) {
    const bool contentMode = result_stack_ && result_stack_->currentWidget() == content_view_;
    if (model_.updateRow(row, !contentMode)) {
        if (selectedPatternRowId() == row.id) {
            updateMidiPlayer();
        }
        if (contentMode && !scrolling_) {
            detail_repaint_timer_.start();
        }
    }
}

bool MidiPatternsView::hasSelection() const {
    return !selectedModelRows().empty();
}

void MidiPatternsView::focusSearch() {
    if (!search_combo_ || !search_combo_->lineEdit()) {
        return;
    }
    search_combo_->lineEdit()->setFocus();
    search_combo_->lineEdit()->selectAll();
}

void MidiPatternsView::resetFilters() {
    const QSignalBlocker searchBlocker(search_combo_);
    const QSignalBlocker searchLineBlocker(search_combo_ ? search_combo_->lineEdit() : nullptr);
    const QSignalBlocker keyBlocker(key_combo_);
    const QSignalBlocker keyLineBlocker(key_combo_ ? key_combo_->lineEdit() : nullptr);
    const QSignalBlocker tempoMinBlocker(tempo_min_combo_);
    const QSignalBlocker tempoMinLineBlocker(tempo_min_combo_ ? tempo_min_combo_->lineEdit() : nullptr);
    const QSignalBlocker tempoMaxBlocker(tempo_max_combo_);
    const QSignalBlocker tempoMaxLineBlocker(tempo_max_combo_ ? tempo_max_combo_->lineEdit() : nullptr);
    const QSignalBlocker minNotesBlocker(min_notes_combo_);
    const QSignalBlocker minNotesLineBlocker(min_notes_combo_ ? min_notes_combo_->lineEdit() : nullptr);
    const QSignalBlocker sortBlocker(sort_combo_);
    const QSignalBlocker descendingBlocker(descending_check_);
    const QSignalBlocker viewBlocker(view_combo_);
    const QSignalBlocker limitBlocker(result_limit_combo_);

    if (search_combo_) {
        search_combo_->setEditText({});
    }
    if (key_combo_) {
        key_combo_->setEditText({});
    }
    if (tempo_min_combo_) {
        tempo_min_combo_->setEditText({});
    }
    if (tempo_max_combo_) {
        tempo_max_combo_->setEditText({});
    }
    if (min_notes_combo_) {
        min_notes_combo_->setEditText({});
    }
    if (sort_combo_) {
        sort_combo_->setCurrentIndex(0);
    }
    if (descending_check_) {
        descending_check_->setChecked(true);
    }
    if (view_combo_) {
        view_combo_->setCurrentIndex(0);
    }
    if (result_stack_) {
        result_stack_->setCurrentIndex(0);
    }
    updateViewModeChrome();
    if (result_limit_combo_) {
        result_limit_combo_->setCurrentIndex(std::min(2, result_limit_combo_->count() - 1));
    }

    leaveSimilarityMode();
    emit refreshRequested();
}

// -=-=- buildUi: filter toolbar, result stack, player panel, prefetch timers -=-=-

void MidiPatternsView::buildUi() {
    refresh_timer_.setSingleShot(true);
    refresh_timer_.setInterval(320);
    connect(&refresh_timer_, &QTimer::timeout, this, &MidiPatternsView::refreshNow);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    const auto header = session_atlas::ui::makePageHeader(this, QStringLiteral("MIDI Patterns"), QStringLiteral("Patterns, keys, tempos, and preview-ready clips"));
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
    search_combo_ = session_atlas::ui::makeFilterCombo(searchGroup.frame, QStringLiteral("Project, pattern, key, channel..."), 32);
    searchGroup.controls->addWidget(search_combo_, 1);
    session_atlas::ui::addFilterGroup(top_layout, searchGroup, 1);

    const auto browseGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Browse"));
    sort_combo_ = new QComboBox(browseGroup.frame);
    sort_combo_->addItem(QStringLiteral("Modified"), QStringLiteral("latest_modified"));
    sort_combo_->addItem(QStringLiteral("Project"), QStringLiteral("project"));
    sort_combo_->addItem(QStringLiteral("Pattern"), QStringLiteral("pattern"));
    sort_combo_->addItem(QStringLiteral("Key"), QStringLiteral("key"));
    sort_combo_->addItem(QStringLiteral("Tempo"), QStringLiteral("tempo"));
    sort_combo_->addItem(QStringLiteral("Notes"), QStringLiteral("notes"));
    sort_combo_->addItem(QStringLiteral("Duration"), QStringLiteral("duration"));
    sort_combo_->addItem(QStringLiteral("Updated"), QStringLiteral("updated"));
    browseGroup.controls->addWidget(sort_combo_);

    descending_check_ = new QCheckBox(QStringLiteral("Desc"), browseGroup.frame);
    descending_check_->setChecked(true);
    browseGroup.controls->addWidget(descending_check_);

    view_combo_ = new QComboBox(browseGroup.frame);
    view_combo_->addItem(QStringLiteral("List view"));
    view_combo_->addItem(QStringLiteral("Content view"));
    browseGroup.controls->addWidget(view_combo_);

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
        result_limit_combo_->addItem(QStringLiteral("Show 100"), static_cast<int>(session_atlas::demo::midi_limit));
        result_limit_combo_->setEnabled(false);
    }
    browseGroup.controls->addWidget(result_limit_combo_);
    session_atlas::ui::addFilterGroup(top_layout, browseGroup);

    const auto actionsGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Actions"), QStringLiteral("actions"));
    auto* refresh_button = new QPushButton(QStringLiteral("Refresh"), actionsGroup.frame);
    session_atlas::ui::setControlRole(refresh_button, QStringLiteral("primary"));
    actionsGroup.controls->addWidget(refresh_button);
    auto* clear_button = new QPushButton(QStringLiteral("Clear"), actionsGroup.frame);
    session_atlas::ui::setControlRole(clear_button, QStringLiteral("quiet"));
    actionsGroup.controls->addWidget(clear_button);
    session_atlas::ui::addFilterGroup(top_layout, actionsGroup);

    const auto selectionGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Selection"), QStringLiteral("selection"));
    export_button_ = new QPushButton(QStringLiteral("Export MIDI"), selectionGroup.frame);
    export_button_->setEnabled(false);
    export_button_->setToolTip(session_atlas::demo::enabled
                                   ? QStringLiteral("MIDI export is unavailable in the demo build")
                                   : QStringLiteral("Export every selected MIDI pattern"));
    selectionGroup.controls->addWidget(export_button_);

    details_button_ = new QPushButton(QStringLiteral("Details"), selectionGroup.frame);
    details_button_->setEnabled(false);
    selectionGroup.controls->addWidget(details_button_);

    similar_button_ = new QPushButton(QStringLiteral("Find Similar"), selectionGroup.frame);
    similar_button_->setEnabled(false);
    selectionGroup.controls->addWidget(similar_button_);

    open_button_ = new QPushButton(QStringLiteral("Open Project"), selectionGroup.frame);
    open_button_->setEnabled(false);
    selectionGroup.controls->addWidget(open_button_);

    reveal_button_ = new QPushButton(QStringLiteral("Reveal Project"), selectionGroup.frame);
    reveal_button_->setEnabled(false);
    selectionGroup.controls->addWidget(reveal_button_);
    session_atlas::ui::addFilterGroup(top_layout, selectionGroup);

    page_layout->addWidget(top_filters);

    auto* detail_filters = session_atlas::ui::makeFilterPanel(page_surface, QStringLiteral("secondary"));
    auto* detail_layout = new QHBoxLayout(detail_filters);
    detail_layout->setContentsMargins(6, 6, 6, 6);
    detail_layout->setSpacing(6);

    const auto musicalGroup = session_atlas::ui::makeFilterGroup(detail_filters, QStringLiteral("Musical filters"));
    key_combo_ = session_atlas::ui::makeFilterCombo(musicalGroup.frame, QStringLiteral("Key signature"), 12);
    constrainCombo(key_combo_, 132, 168);
    musicalGroup.controls->addWidget(key_combo_);

    tempo_min_combo_ = session_atlas::ui::makeFilterCombo(musicalGroup.frame, QStringLiteral("Min BPM"), 8);
    constrainCombo(tempo_min_combo_, 104, 128);
    musicalGroup.controls->addWidget(tempo_min_combo_);

    tempo_max_combo_ = session_atlas::ui::makeFilterCombo(musicalGroup.frame, QStringLiteral("Max BPM"), 8);
    constrainCombo(tempo_max_combo_, 104, 128);
    musicalGroup.controls->addWidget(tempo_max_combo_);

    min_notes_combo_ = session_atlas::ui::makeFilterCombo(musicalGroup.frame, QStringLiteral("Min notes"), 8);
    constrainCombo(min_notes_combo_, 104, 128);
    musicalGroup.controls->addWidget(min_notes_combo_);
    session_atlas::ui::addFilterGroup(detail_layout, musicalGroup);

    const auto resultsGroup = session_atlas::ui::makeFilterGroup(detail_filters, QStringLiteral("Results"), QStringLiteral("summary"));
    summary_label_ = session_atlas::ui::makeSummaryChip(QStringLiteral("0 shown, 0 matched"), resultsGroup.frame);
    resultsGroup.controls->addWidget(summary_label_);
    session_atlas::ui::addFilterGroup(detail_layout, resultsGroup, 1);
    page_layout->addWidget(detail_filters);

    similarity_bar_ = session_atlas::ui::makeFilterPanel(page_surface, QStringLiteral("context"));
    auto* similarity_layout = new QHBoxLayout(similarity_bar_);
    similarity_layout->setContentsMargins(10, 6, 8, 6);
    similarity_layout->setSpacing(8);
    similarity_label_ = new QLabel(similarity_bar_);
    similarity_label_->setWordWrap(true);
    similarity_layout->addWidget(similarity_label_, 1);
    auto* leave_similarity_button = new QPushButton(QStringLiteral("Back to MIDI Catalog"), similarity_bar_);
    similarity_layout->addWidget(leave_similarity_button);
    similarity_bar_->setVisible(false);
    page_layout->addWidget(similarity_bar_);

    result_stack_ = new QStackedWidget(page_surface);

    table_ = new DragMidiPatternTableView(result_stack_);
    static_cast<DragMidiPatternTableView*>(table_)->setMidiPatternModel(&model_);
    table_->setModel(&model_);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    const bool dragEnabled = !session_atlas::demo::enabled;
    table_->setDragEnabled(dragEnabled);
    table_->setDragDropMode(dragEnabled ? QAbstractItemView::DragOnly : QAbstractItemView::NoDragDrop);
    table_->setAlternatingRowColors(true);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    installContinuousRowHighlighting(table_);
    table_->setSortingEnabled(true);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::ProjectColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::PatternColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::KeyColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::TempoColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::NotesColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::ChannelsColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::DurationColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::PpqColumn, QHeaderView::Interactive);
    table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::FileColumn, QHeaderView::Interactive);
    result_stack_->addWidget(table_);

    content_view_ = new DragMidiPatternListView(result_stack_);
    static_cast<DragMidiPatternListView*>(content_view_)->setMidiPatternModel(&model_);
    content_view_->setModel(&model_);
    content_view_->setViewMode(QListView::IconMode);
    content_view_->setFlow(QListView::LeftToRight);
    content_view_->setWrapping(true);
    content_view_->setResizeMode(QListView::Adjust);
    content_view_->setLayoutMode(QListView::SinglePass);
    content_view_->setMovement(QListView::Static);
    content_view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    content_view_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    content_view_->setDragEnabled(dragEnabled);
    content_view_->setDragDropMode(dragEnabled ? QAbstractItemView::DragOnly : QAbstractItemView::NoDragDrop);
    content_view_->setUniformItemSizes(true);
    content_view_->setContextMenuPolicy(Qt::CustomContextMenu);
    static_cast<DragMidiPatternListView*>(content_view_)->setResponsiveGridSize(QSize(330, 220));
    content_view_->setSpacing(8);
    content_delegate_ = new MidiPatternCardDelegate(&model_, content_view_);
    content_view_->setItemDelegate(content_delegate_);
    result_stack_->addWidget(content_view_);

    auto* result_splitter = new QSplitter(Qt::Horizontal, page_surface);
    result_splitter->setChildrenCollapsible(false);
    result_splitter->setOpaqueResize(false);
    result_splitter->addWidget(result_stack_);

    player_panel_ = new ui::BrowserPlayerPanel(QStringLiteral("MIDI pattern"),
                                               QStringLiteral("No MIDI pattern selected"),
                                               QStringLiteral("Choose a pattern to preview notes"),
                                               result_splitter);
    auto* player_panel = player_panel_;
    player_panel->setMinimumWidth(390);
    player_roll_ = ui::makeMidiPlayerRoll(player_panel);
    ui::setMidiPlayerRollSeekHandler(player_roll_, [this](double ratio) {
        playSelectedMidi(ratio);
    });
    player_panel->setVisualizer(player_roll_);
    result_splitter->addWidget(player_panel);
    result_splitter->setStretchFactor(0, 4);
    result_splitter->setStretchFactor(1, 2);
    result_splitter->setSizes({980, 520});
    page_layout->addWidget(result_splitter, 1);
    layout->addWidget(page_surface, 1);

    detail_prefetch_timer_.setSingleShot(true);
    detail_prefetch_timer_.setInterval(90);  // scroll debounce: without this, fast scroll floods the detail worker queue
    connect(&detail_prefetch_timer_, &QTimer::timeout, this, &MidiPatternsView::prefetchVisibleDetails);
    detail_repaint_timer_.setSingleShot(true);
    detail_repaint_timer_.setInterval(120);
    connect(&detail_repaint_timer_, &QTimer::timeout, this, [this]() {
        if (content_view_ && content_view_->viewport() && result_stack_ && result_stack_->currentWidget() == content_view_) {
            content_view_->viewport()->update();
        }
    });
    scroll_idle_timer_.setSingleShot(true);
    scroll_idle_timer_.setInterval(220);  // stop prefetch while actively scrolling, resume once user pauses
    connect(&scroll_idle_timer_, &QTimer::timeout, this, [this]() {
        scrolling_ = false;
        detail_prefetch_timer_.start();
        detail_repaint_timer_.start();
    });

    const auto connectComboFilter = [this](QComboBox* combo) {
        connect(combo->lineEdit(), &QLineEdit::textEdited, this, &MidiPatternsView::scheduleRefresh);
        connect(combo->lineEdit(), &QLineEdit::returnPressed, this, &MidiPatternsView::refreshNow);
        connect(combo, qOverload<int>(&QComboBox::activated), this, [this, combo](int index) {
            const auto value = combo->itemData(index).toString();
            if (!value.isEmpty()) {
                combo->setEditText(value);
            }
            refreshNow();
        });
    };
    connectComboFilter(search_combo_);
    connectComboFilter(key_combo_);
    connectComboFilter(tempo_min_combo_);
    connectComboFilter(tempo_max_combo_);
    connectComboFilter(min_notes_combo_);
    connect(sort_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &MidiPatternsView::refreshNow);
    connect(descending_check_, &QCheckBox::toggled, this, &MidiPatternsView::refreshNow);
    connect(result_limit_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &MidiPatternsView::refreshNow);
    connect(view_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
        const auto selectedRows = selectedModelRows();
        result_stack_->setCurrentIndex(index);
        auto* target = index == 0 ? static_cast<QAbstractItemView*>(table_)
                                  : static_cast<QAbstractItemView*>(content_view_);
        if (target && target->selectionModel()) {
            const QSignalBlocker blocker(target->selectionModel());
            target->selectionModel()->clearSelection();
            for (const auto row : selectedRows) {
                const auto modelIndex = model_.index(row, 0);
                target->selectionModel()->select(modelIndex, QItemSelectionModel::Select | QItemSelectionModel::Rows);
            }
            if (!selectedRows.empty()) {
                target->selectionModel()->setCurrentIndex(model_.index(selectedRows.front(), 0), QItemSelectionModel::NoUpdate);
            }
        }
        updateViewModeChrome();
        active_preview_row_ = -1;
        updateRowActions();
        updateMidiPlayer();
        repaintPreview();
        detail_prefetch_timer_.start();
        emit selectionChanged();
    });
    connect(refresh_button, &QPushButton::clicked, this, &MidiPatternsView::refreshNow);
    connect(clear_button, &QPushButton::clicked, this, &MidiPatternsView::resetFilters);
    connect(leave_similarity_button, &QPushButton::clicked, this, &MidiPatternsView::resetFilters);
    connect(export_button_, &QPushButton::clicked, this, &MidiPatternsView::exportSelectedMidi);
    connect(details_button_, &QPushButton::clicked, this, &MidiPatternsView::showSelectedDetails);
    connect(similar_button_, &QPushButton::clicked, this, &MidiPatternsView::findSelectedSimilar);
    connect(open_button_, &QPushButton::clicked, this, [this]() {
        const auto groupKey = selectedGroupKey();
        if (!groupKey.isEmpty()) {
            emit openProjectRequested(groupKey);
        }
    });
    connect(reveal_button_, &QPushButton::clicked, this, [this]() {
        const auto groupKey = selectedGroupKey();
        if (!groupKey.isEmpty()) {
            emit revealProjectRequested(groupKey);
        }
    });
    connect(player_panel_->previousButton(), &QToolButton::clicked, this, [this]() {
        stepMidiPlayer(-1);
    });
    connect(player_panel_->playButton(), &QToolButton::clicked, this, [this]() { toggleSelectedPreview(); });
    connect(player_panel_->stopButton(), &QToolButton::clicked, this, [this]() {
        player_stop_requested_ = true;
        if (preview_controller_) {
            preview_controller_->stop();
        }
    });
    connect(player_panel_->nextButton(), &QToolButton::clicked, this, [this]() {
        stepMidiPlayer(1);
    });
    connect(table_, &QTableView::doubleClicked, this, &MidiPatternsView::showSelectedDetails);
    connect(table_, &QTableView::customContextMenuRequested, this, [this](const QPoint& position) {
        showContextMenu(table_, position);
    });
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        updateRowActions();
        updateMidiPlayer();
        emit selectionChanged();
    });
    connect(content_view_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        updateRowActions();
        updateMidiPlayer();
        emit selectionChanged();
    });
    connect(content_view_, &QListView::customContextMenuRequested, this, [this](const QPoint& position) {
        showContextMenu(content_view_, position);
    });
    connect(content_view_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        scrolling_ = true;
        detail_prefetch_timer_.stop();
        detail_repaint_timer_.stop();
        scroll_idle_timer_.start();
    });
    connect(content_view_->verticalScrollBar(), &QScrollBar::sliderPressed, this, [this]() {
        scrolling_ = true;
        detail_prefetch_timer_.stop();
        detail_repaint_timer_.stop();
        scroll_idle_timer_.stop();
    });
    connect(content_view_->verticalScrollBar(), &QScrollBar::sliderReleased, this, [this]() {
        scroll_idle_timer_.start();
    });
    connect(content_delegate_, &MidiPatternCardDelegate::previewClicked, this, [this](int row, double startRatio) {
        const auto modelIndex = model_.index(row, 0);
        if (modelIndex.isValid() && content_view_) {
            content_view_->setCurrentIndex(modelIndex);
        }
        const auto* item = model_.rowAt(row);
        if (item) {
            emit previewRequested(item->id, startRatio);
        }
    });
    connect(content_delegate_, &MidiPatternCardDelegate::detailsClicked, this, [this](int row) {
        const auto modelIndex = model_.index(row, 0);
        if (modelIndex.isValid() && content_view_) {
            content_view_->setCurrentIndex(modelIndex);
        }
        const auto* item = model_.rowAt(row);
        if (item) {
            emit detailsRequested(item->id);
        }
    });
    updateViewModeChrome();
    updateMidiPlayer();
}

// -=-=- refresh and query helpers -=-=-

void MidiPatternsView::scheduleRefresh() {
    refresh_timer_.start();
}

void MidiPatternsView::refreshNow() {
    refresh_timer_.stop();
    leaveSimilarityMode();
    emit refreshRequested();
}

std::size_t MidiPatternsView::resultLimit() const {
    if (session_atlas::demo::enabled) {
        return session_atlas::demo::midi_limit;
    }
    if (!result_limit_combo_) {
        return 2500;
    }
    return static_cast<std::size_t>(std::max(1, result_limit_combo_->currentData().toInt()));
}

int MidiPatternsView::selectedModelRow() const {
    if (result_stack_ && result_stack_->currentIndex() == 1 && content_view_) {
        const auto current = content_view_->currentIndex();
        if (current.isValid()) {
            return current.row();
        }
    }
    if (table_) {
        const auto current = table_->currentIndex();
        if (current.isValid()) {
            return current.row();
        }
        // selection without a current index (UI Automation, screen readers)
        const auto selected = table_->selectionModel() ? table_->selectionModel()->selectedRows() : QModelIndexList{};
        if (!selected.isEmpty()) {
            return selected.front().row();
        }
    }
    return -1;
}

std::vector<int> MidiPatternsView::selectedModelRows() const {
    const auto* view = result_stack_ && result_stack_->currentIndex() == 1
        ? static_cast<const QAbstractItemView*>(content_view_)
        : static_cast<const QAbstractItemView*>(table_);
    std::vector<int> rows;
    if (!view || !view->selectionModel()) {
        return rows;
    }
    const auto indexes = view == table_ ? view->selectionModel()->selectedRows()
                                        : view->selectionModel()->selectedIndexes();
    rows.reserve(static_cast<std::size_t>(indexes.size()));
    for (const auto& index : indexes) {
        if (index.isValid()) {
            rows.push_back(index.row());
        }
    }
    if (rows.empty() && view->currentIndex().isValid()) {
        rows.push_back(view->currentIndex().row());
    }
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    return rows;
}

const catalog::MidiPatternRow* MidiPatternsView::selectedRow() const {
    return model_.rowAt(selectedModelRow());
}

// -=-=- selection, actions, context menu, and similarity mode -=-=-

void MidiPatternsView::exportSelectedMidi() {
    std::vector<const catalog::MidiPatternRow*> rows;
    for (const auto modelRow : selectedModelRows()) {
        const auto* row = model_.rowAt(modelRow);
        if (row && row->pattern.note_count > 0) {
            rows.push_back(row);
        }
    }
    if (rows.empty() || session_atlas::demo::enabled) {
        return;
    }
    const auto downloadDirectory = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    const auto startDirectory = downloadDirectory.isEmpty() ? QDir::homePath() : downloadDirectory;

    if (rows.size() == 1) {
        auto path = QFileDialog::getSaveFileName(this,
                                                 QStringLiteral("Export MIDI pattern"),
                                                 QDir(startDirectory).filePath(suggestedCatalogMidiFileName(*rows.front())),
                                                 QStringLiteral("MIDI files (*.mid)"));
        if (path.isEmpty()) {
            return;
        }
        if (QFileInfo(path).suffix().isEmpty()) {
            path += QStringLiteral(".mid");
        }
        if (!saveCatalogMidiPatternAs(*rows.front(), path)) {
            QMessageBox::warning(this, QStringLiteral("MIDI export"), QStringLiteral("The selected MIDI pattern could not be exported."));
            return;
        }
        emit statusMessage(QStringLiteral("Exported MIDI pattern to %1").arg(path));
        return;
    }

    const auto outputDirectory = QFileDialog::getExistingDirectory(this,
                                                                    QStringLiteral("Export selected MIDI patterns"),
                                                                    startDirectory);
    if (outputDirectory.isEmpty()) {
        return;
    }

    QProgressDialog progress(QStringLiteral("Exporting selected MIDI patterns..."),
                             QStringLiteral("Cancel"),
                             0,
                             static_cast<int>(rows.size()),
                             this);
    progress.setWindowTitle(QStringLiteral("MIDI export"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    QSet<QString> reservedNames;
    const QDir directory(outputDirectory);
    int exported = 0;
    int failed = 0;
    for (std::size_t index = 0; index < rows.size(); ++index) {
        const auto* row = rows[index];
        const auto label = text(row->pattern.pattern_name.empty() ? row->file_name : row->pattern.pattern_name);
        progress.setLabelText(QStringLiteral("Exporting %1").arg(label));
        QCoreApplication::processEvents();
        if (progress.wasCanceled()) {
            break;
        }
        const auto path = uniqueMidiPath(directory, suggestedCatalogMidiFileName(*row), reservedNames);
        if (saveCatalogMidiPatternAs(*row, path)) {
            ++exported;
        } else {
            ++failed;
        }
        progress.setValue(static_cast<int>(index + 1));
    }

    const auto message = progress.wasCanceled()
        ? QStringLiteral("MIDI export canceled after %1 files").arg(exported)
        : QStringLiteral("Exported %1 MIDI files to %2").arg(exported).arg(outputDirectory);
    emit statusMessage(message);
    if (failed > 0) {
        QMessageBox::warning(this,
                             QStringLiteral("MIDI export"),
                             QStringLiteral("%1 selected patterns could not be exported. %2 files were written successfully.")
                                 .arg(failed)
                                 .arg(exported));
    }
}

void MidiPatternsView::showSelectedDetails() {
    const auto patternRowId = selectedPatternRowId();
    if (patternRowId <= 0) {
        return;
    }
    emit detailsRequested(patternRowId);
}

void MidiPatternsView::findSelectedSimilar() {
    const auto* row = selectedRow();
    if (!row || row->id <= 0) {
        return;
    }
    pending_similarity_source_ = text(row->pattern.pattern_name.empty() ? row->group_name : row->pattern.pattern_name);
    if (similarity_bar_) {
        similarity_bar_->setVisible(true);
    }
    if (similarity_label_) {
        similarity_label_->setText(QStringLiteral("Finding MIDI patterns similar to %1...")
                                       .arg(pending_similarity_source_));
    }
    emit similarityRequested(row->id);
}

void MidiPatternsView::leaveSimilarityMode() {
    pending_similarity_source_.clear();
    model_.setSimilarityMode(false);
    if (similarity_bar_) {
        similarity_bar_->setVisible(false);
    }
}

void MidiPatternsView::showContextMenu(QWidget* source, const QPoint& position) {
    QModelIndex index;
    QPoint globalPosition;
    const auto activateIndex = [](QAbstractItemView* view, const QModelIndex& target) {
        if (!view || !target.isValid() || !view->selectionModel()) {
            return;
        }
        if (!view->selectionModel()->isSelected(target)) {
            view->selectionModel()->select(target, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        }
        view->selectionModel()->setCurrentIndex(target, QItemSelectionModel::NoUpdate);
    };
    if (source == table_ && table_) {
        index = table_->indexAt(position);
        globalPosition = table_->viewport()->mapToGlobal(position);
        if (index.isValid()) {
            activateIndex(table_, index);
        }
    } else if (source == content_view_ && content_view_) {
        index = content_view_->indexAt(position);
        globalPosition = content_view_->viewport()->mapToGlobal(position);
        if (index.isValid()) {
            activateIndex(content_view_, index);
        }
    }
    if (!index.isValid()) {
        return;
    }

    QMenu menu(this);
    const auto selectionCount = selectedModelRows().size();
    auto* exportAction = menu.addAction(selectionCount > 1
                                            ? QStringLiteral("Export %1 MIDI patterns...").arg(selectionCount)
                                            : QStringLiteral("Export MIDI pattern..."),
                                        this,
                                        &MidiPatternsView::exportSelectedMidi);
    exportAction->setEnabled(!session_atlas::demo::enabled);
    menu.addSeparator();
    auto* similarAction = menu.addAction(QStringLiteral("Find Similar MIDI"), this, &MidiPatternsView::findSelectedSimilar);
    auto* detailsAction = menu.addAction(QStringLiteral("Details"), this, &MidiPatternsView::showSelectedDetails);
    similarAction->setEnabled(selectionCount == 1);
    detailsAction->setEnabled(selectionCount == 1);
    menu.addAction(QStringLiteral("Build MIDI Similarity Index"), this, [this]() {
        emit buildSimilarityIndexRequested();
    });
    menu.addSeparator();
    auto* openAction = menu.addAction(QStringLiteral("Open Project"), this, [this]() {
        emit openProjectRequested(selectedGroupKey());
    });
    auto* revealAction = menu.addAction(QStringLiteral("Reveal Project"), this, [this]() {
        emit revealProjectRequested(selectedGroupKey());
    });
    openAction->setEnabled(selectionCount == 1);
    revealAction->setEnabled(selectionCount == 1);
    menu.exec(globalPosition);
}

void MidiPatternsView::updateRowActions() {
    const auto rows = selectedModelRows();
    const bool single = rows.size() == 1;
    const bool exportable = std::any_of(rows.begin(), rows.end(), [this](int row) {
        const auto* item = model_.rowAt(row);
        return item && item->pattern.note_count > 0;
    });
    export_button_->setText(rows.size() > 1
                                ? QStringLiteral("Export %1 MIDI").arg(rows.size())
                                : QStringLiteral("Export MIDI"));
    export_button_->setEnabled(exportable && !session_atlas::demo::enabled);
    details_button_->setEnabled(single);
    similar_button_->setEnabled(single);
    open_button_->setEnabled(single);
    reveal_button_->setEnabled(single);
}

// -=-=- MIDI player transport and playback control -=-=-

void MidiPatternsView::updateMidiPlayer() {
    const auto rowIndex = selectedModelRow();
    const auto* row = selectedRow();
    const auto previewId = row ? previewIdForRow(rowIndex) : QString();

    if (player_panel_) {
        if (!row) {
            player_panel_->setTitle(QStringLiteral("No MIDI pattern selected"));
        } else if (!row->pattern.pattern_name.empty()) {
            player_panel_->setTitle(text(row->pattern.pattern_name));
        } else {
            player_panel_->setTitle(text(row->group_name));
        }
    }
    if (player_roll_) {
        ui::setMidiPlayerRollPattern(player_roll_, previewId, row);
    }
    if (row && row->id > 0 && row->pattern.note_count > 0
        && (row->pattern.notes_json.empty() || row->pattern.notes_json == "[]")
        && !requested_detail_ids_.contains(row->id)) {
        requested_detail_ids_.insert(row->id);
        emit detailPrefetchRequested(row->id);
    }
    updateMidiPlayerTransport();
}

void MidiPatternsView::updateMidiPlayerTransport() {
    const auto* row = selectedRow();
    const bool valid = row && player_roll_ && !ui::midiPlayerRollPreviewId(player_roll_).isEmpty();
    const double durationMs = valid ? ui::midiPlayerDurationMs(*row) : 0.0;
    const bool active = valid && preview_controller_ && preview_controller_->isPlaying(ui::midiPlayerRollPreviewId(player_roll_));
    const double elapsedMs = active && durationMs > 0.0 ? durationMs * std::clamp(preview_controller_->progress(), 0.0, 1.0) : 0.0;

    if (player_panel_) {
        if (!valid) {
            player_panel_->setMeta(QStringLiteral("Choose a pattern to preview notes"));
        } else {
            QStringList details;
            if (!row->group_name.empty()) {
                details.push_back(QStringLiteral("Project %1").arg(text(row->group_name)));
            }
            if (!row->pattern.key_signature.empty() && row->pattern.key_signature != "Unknown") {
                details.push_back(QStringLiteral("Key %1").arg(text(row->pattern.key_signature)));
            }
            if (row->pattern.tempo_bpm) {
                details.push_back(QStringLiteral("Tempo %1 BPM").arg(*row->pattern.tempo_bpm, 0, 'f', 1));
            }
            details.push_back(session_atlas::ui::countText(row->pattern.note_count, QStringLiteral("note"), QStringLiteral("notes")));
            details.push_back(session_atlas::ui::countText(row->pattern.channel_count, QStringLiteral("channel"), QStringLiteral("channels")));
            player_panel_->setMeta(details.join(QStringLiteral(" | ")));
        }
    }
    if (player_panel_) {
        player_panel_->setTime(QStringLiteral("%1 / %2").arg(ui::browserPlayerClockText(elapsedMs), ui::browserPlayerClockText(durationMs)));
        player_panel_->setTransportState(valid,
                                         active,
                                         preview_controller_ && !preview_controller_->activeId().isEmpty(),
                                         model_.rowCount() > 1);
    }
    if (player_roll_) {
        player_roll_->update();
    }
}

void MidiPatternsView::updateViewModeChrome() {
    const bool contentMode = result_stack_ && content_view_ && result_stack_->currentWidget() == content_view_;
    if (player_panel_) {
        player_panel_->setVisible(!contentMode);
    }
}

void MidiPatternsView::playMidiRow(int row, double startRatio) {
    const auto* item = model_.rowAt(row);
    if (!item) {
        return;
    }
    const auto modelIndex = model_.index(row, 0);
    if (table_) {
        table_->setCurrentIndex(modelIndex);
    }
    if (content_view_) {
        content_view_->setCurrentIndex(modelIndex);
    }
    player_stop_requested_ = false;
    player_history_.remember(row);
    emit previewRequested(item->id, startRatio);
    updateMidiPlayer();
}

void MidiPatternsView::playSelectedMidi(double startRatio) {
    playMidiRow(selectedModelRow(), startRatio);
}

bool MidiPatternsView::toggleSelectedPreview() {
    if (selectedModelRow() < 0) {
        return false;
    }
    if (preview_controller_ && player_roll_ && preview_controller_->isPlaying(ui::midiPlayerRollPreviewId(player_roll_))) {
        player_stop_requested_ = true;
        preview_controller_->stop();
    } else {
        playSelectedMidi();
    }
    return true;
}

void MidiPatternsView::stepMidiPlayer(int direction) {
    const auto row = nextMidiRow(direction);
    if (row >= 0) {
        playMidiRow(row);
    }
}

int MidiPatternsView::nextMidiRow(int direction) {
    const int rows = model_.rowCount();
    if (rows <= 0) {
        return -1;
    }
    const int current = std::max(0, selectedModelRow());
    return player_history_.stepRow(current, rows, direction, player_panel_ && player_panel_->shuffleEnabled());
}

// -=-=- preview repaint, row matching, and detail prefetch -=-=-

void MidiPatternsView::repaintPreview() {
    if (!preview_controller_) {
        return;
    }
    const auto activeId = preview_controller_->activeId();
    const auto previousPlayerId = player_last_active_id_;
    const auto previousPlayerProgress = player_last_progress_;
    if (!activeId.isEmpty()) {
        player_last_active_id_ = activeId;
        player_last_progress_ = preview_controller_->progress();
    }
    if (active_preview_id_ != activeId) {
        repaintContentRow(active_preview_row_);
        if (table_ && table_->viewport()) {
            table_->viewport()->update();
        }
        active_preview_id_ = activeId;
        active_preview_row_ = findVisiblePreviewRow(active_preview_id_);
    }
    repaintContentRow(active_preview_row_);
    updateMidiPlayerTransport();

    const bool selectedMidiEnded = activeId.isEmpty()
                                   && player_roll_
                                   && !ui::midiPlayerRollPreviewId(player_roll_).isEmpty()
                                   && previousPlayerId == ui::midiPlayerRollPreviewId(player_roll_)
                                   && previousPlayerProgress >= 0.995
                                   && !player_stop_requested_;
    if (selectedMidiEnded && player_panel_ && player_panel_->repeatEnabled()) {
        QTimer::singleShot(0, this, [this]() {
            playSelectedMidi();
        });
    } else if (selectedMidiEnded && player_panel_ && player_panel_->shuffleEnabled()) {
        QTimer::singleShot(0, this, [this]() {
            stepMidiPlayer(1);
        });
    }
    if (activeId.isEmpty()) {
        player_stop_requested_ = false;
        player_last_progress_ = 0.0;
    }
}

void MidiPatternsView::repaintPreviewId(const QString& previewId) {
    if (!content_view_ || !content_view_->viewport()) {
        return;
    }
    if (previewId.isEmpty()) {
        content_view_->viewport()->update();
        return;
    }
    repaintContentRow(findVisiblePreviewRow(previewId));
}

void MidiPatternsView::repaintContentRow(int row) {
    if (!content_view_ || !content_view_->viewport() || row < 0) {
        return;
    }
    const auto rect = content_view_->visualRect(model_.index(row, 0));
    if (rect.isValid()) {
        content_view_->viewport()->update(rect.adjusted(-4, -4, 4, 4));
    } else {
        // batched icon layout can lag one tick
        content_view_->viewport()->update();
    }
}

int MidiPatternsView::findVisiblePreviewRow(const QString& previewId) const {
    if (previewId.isEmpty()) {
        return -1;
    }

    const int rowCount = model_.rowCount();
    for (int row = 0; row < rowCount; ++row) {
        if (previewRowMatches(row, previewId)) {
            return row;
        }
    }
    return -1;
}

bool MidiPatternsView::previewRowMatches(int row, const QString& previewId) const {
    return row >= 0 && previewIdForRow(row) == previewId;
}

QString MidiPatternsView::previewIdForRow(int row) const {
    const auto* item = model_.rowAt(row);
    return item ? QStringLiteral("midi:%1").arg(item->id) : QString();
}

bool MidiPatternsView::contentRectVisible(int row) const {
    if (!content_view_ || !content_view_->viewport() || row < 0) {
        return false;
    }
    const auto range = visibleGridRows(content_view_, model_.rowCount(), 240);
    return row >= range.first && row <= range.last;
}

void MidiPatternsView::prefetchVisibleDetails() {
    if (!result_stack_ || !content_view_ || result_stack_->currentWidget() != content_view_ || !content_view_->viewport()) {
        return;
    }
    if (scrolling_) {
        return;
    }

    const auto range = visibleGridRows(content_view_, model_.rowCount(), 240);
    if (range.last < range.first) {
        return;
    }

    int requested = 0;
    int scanned = 0;
    // scan cap limits loop work, request cap limits concurrent DB workers
    for (int row = range.first; row <= range.last; ++row) {
        if (++scanned > kMaxVisibleDetailScans) {
            break;
        }

        const auto* item = model_.rowAt(row);
        if (!item || item->id <= 0 || item->pattern.note_count == 0 || item->pattern.note_count > kMaxAutoPrefetchMidiNotes) {
            continue;
        }
        if (!item->pattern.notes_json.empty() && item->pattern.notes_json != "[]") {
            continue;
        }
        if (requested_detail_ids_.contains(item->id)) {
            continue;
        }

        requested_detail_ids_.insert(item->id);
        emit detailPrefetchRequested(item->id);
        if (++requested >= kMaxVisibleDetailRequests) {
            break;
        }
    }
}

void MidiPatternsView::updateFilterSuggestions(const std::vector<catalog::MidiPatternRow>& rows) {
    QHash<QString, int> searchCounts;
    QHash<QString, int> keyCounts;
    QHash<QString, int> tempoCounts;
    QHash<QString, int> noteCounts;
    addTempoPresets(tempoCounts);
    addMinNotePresets(noteCounts);

    for (const auto& row : rows) {
        session_atlas::ui::addSuggestion(searchCounts, text(row.pattern.pattern_name));
        session_atlas::ui::addSuggestion(searchCounts, text(row.group_name));
        session_atlas::ui::addSuggestion(searchCounts, text(row.file_name));
        session_atlas::ui::addSuggestion(searchCounts, text(row.pattern.key_signature));
        session_atlas::ui::addSuggestion(keyCounts, text(row.pattern.key_signature));
        if (row.pattern.tempo_bpm) {
            session_atlas::ui::addSuggestion(tempoCounts, QString::number(static_cast<int>(std::lround(*row.pattern.tempo_bpm))));
        }
        if (row.pattern.note_count > 0) {
            session_atlas::ui::addSuggestion(noteCounts, QString::number(static_cast<qulonglong>(row.pattern.note_count)));
        }
    }

    session_atlas::ui::setComboSuggestions(search_combo_, searchCounts, 180);
    session_atlas::ui::setComboSuggestions(key_combo_, keyCounts, 80);
    session_atlas::ui::setComboSuggestions(tempo_min_combo_, tempoCounts, 80);
    session_atlas::ui::setComboSuggestions(tempo_max_combo_, tempoCounts, 80);
    session_atlas::ui::setComboSuggestions(min_notes_combo_, noteCounts, 80);
}

std::optional<double> MidiPatternsView::optionalDouble(const QComboBox* combo) const {
    const auto valueText = session_atlas::ui::comboFilterText(combo);
    if (valueText.isEmpty()) {
        return std::nullopt;
    }
    bool ok = false;
    const auto value = valueText.toDouble(&ok);
    return ok ? std::optional<double>(value) : std::nullopt;
}

std::optional<std::size_t> MidiPatternsView::optionalSize(const QComboBox* combo) const {
    const auto valueText = session_atlas::ui::comboFilterText(combo);
    if (valueText.isEmpty()) {
        return std::nullopt;
    }
    bool ok = false;
    const auto value = valueText.toULongLong(&ok);
    if (!ok) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(value);
}
