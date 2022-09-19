#include "project_history_view.h"

#include "app_theme.h"
#include "flp_utils.h"
#include "native_drag_drop.h"
#include "playlist_preview_view.h"
#include "ui_format.h"
#include "ui_primitives.h"

#include <QAction>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QStackedWidget>
#include <QSplitter>
#include <QTabBar>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <numeric>

namespace catalog = session_atlas::catalog;
namespace flp = session_atlas::flp;
namespace ui = session_atlas::ui;

namespace {

using ui::text;

QString kindText(catalog::ProjectChangeKind kind) {
    const auto value = QString::fromLatin1(catalog::project_change_kind_name(kind));
    return value.isEmpty() ? value : value.left(1).toUpper() + value.mid(1);
}

QColor kindColor(catalog::ProjectChangeKind kind) {
    switch (kind) {
        case catalog::ProjectChangeKind::Added: return app_theme::diffAdded();
        case catalog::ProjectChangeKind::Removed: return app_theme::diffRemoved();
        case catalog::ProjectChangeKind::Modified: return app_theme::diffModified();
        case catalog::ProjectChangeKind::Moved: return app_theme::diffMoved();
        case catalog::ProjectChangeKind::Unchanged: return app_theme::mutedText();
    }
    return app_theme::mutedText();
}

QString workTime(const std::optional<double>& seconds) {
    if (!seconds) {
        return QStringLiteral("-");
    }
    auto total = static_cast<qint64>(std::llround(*seconds));
    const auto hours = total / 3600;
    total %= 3600;
    const auto minutes = total / 60;
    return hours > 0 ? QStringLiteral("%1h %2m").arg(hours).arg(minutes)
                     : QStringLiteral("%1m").arg(minutes);
}

std::vector<const catalog::ProjectVersion*> newestVersions(const catalog::ProjectHistory& history) {
    std::vector<const catalog::ProjectVersion*> versions;
    versions.reserve(history.versions.size());
    for (const auto& version : history.versions) {
        versions.push_back(&version);
    }
    // display order stays independent from inferred parent lineage
    std::stable_sort(versions.begin(), versions.end(), [](const auto* left, const auto* right) {
        if (left->project.modified != right->project.modified) {
            return left->project.modified > right->project.modified;
        }
        return left->project_id > right->project_id;
    });
    return versions;
}

QString fieldsText(const std::vector<catalog::FieldChange>& fields) {
    QStringList parts;
    for (const auto& field : fields) {
        parts.push_back(QStringLiteral("%1: %2 -> %3").arg(text(field.field), text(field.before), text(field.after)));
    }
    return parts.join(QStringLiteral(", "));
}

QString noteText(const catalog::PatternDiff& pattern) {
    std::size_t added = 0;
    std::size_t removed = 0;
    std::size_t modified = 0;
    std::size_t moved = 0;
    QStringList properties;
    for (const auto& note : pattern.notes) {
        switch (note.kind) {
            case catalog::ProjectChangeKind::Added: ++added; break;
            case catalog::ProjectChangeKind::Removed: ++removed; break;
            case catalog::ProjectChangeKind::Modified: ++modified; break;
            case catalog::ProjectChangeKind::Moved: ++moved; break;
            case catalog::ProjectChangeKind::Unchanged: break;
        }
        for (const auto& field : note.changed_fields) {
            const auto label = text(field);
            if (!properties.contains(label)) {
                properties.push_back(label);
            }
        }
    }
    QStringList counts;
    if (added) counts.push_back(QStringLiteral("%1 added").arg(added));
    if (removed) counts.push_back(QStringLiteral("%1 removed").arg(removed));
    if (modified) counts.push_back(QStringLiteral("%1 modified").arg(modified));
    if (moved) counts.push_back(QStringLiteral("%1 moved").arg(moved));
    if (!properties.isEmpty()) counts.push_back(properties.join(QStringLiteral(", ")));
    return counts.join(QStringLiteral(" | "));
}

QString clipLabel(const flp::PlaylistClip& clip) {
    if (!clip.name.empty()) {
        return text(clip.name);
    }
    if (!clip.sample_path.empty()) {
        return ui::fileNameHint(text(clip.sample_path));
    }
    return QStringLiteral("%1 %2")
        .arg(QString::fromLatin1(flp::playlist_clip_kind_name(clip.kind)))
        .arg(clip.source_id);
}

void configureTable(QTableWidget* table, const QStringList& headers) {
    table->setObjectName(QStringLiteral("HistoryChangeTable"));
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->setAlternatingRowColors(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setShowGrid(false);
    table->verticalHeader()->setVisible(false);
    table->horizontalHeader()->setStretchLastSection(true);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(headers.size() - 1, QHeaderView::Stretch);
}

void setRow(QTableWidget* table, int row, catalog::ProjectChangeKind kind, const QStringList& values, int dataIndex) {
    table->insertRow(row);
    for (int column = 0; column < values.size(); ++column) {
        auto* item = new QTableWidgetItem(values[column]);
        item->setForeground(kindColor(kind));
        if (column == 0) {
            item->setData(Qt::UserRole, dataIndex);
        }
        table->setItem(row, column, item);
    }
}

template <typename T>
const T* findById(const std::vector<T>& values, std::uint32_t id) {
    const auto found = std::find_if(values.begin(), values.end(), [id](const auto& value) {
        return value.id == id;
    });
    return found == values.end() ? nullptr : &*found;
}

const flp::MixerTrack* findMixer(const std::vector<flp::MixerTrack>& values, int index) {
    const auto found = std::find_if(values.begin(), values.end(), [index](const auto& value) {
        return value.index == index;
    });
    return found == values.end() ? nullptr : &*found;
}

}  // namespace

ProjectHistoryView::ProjectHistoryView(QWidget* parent, bool embedded)
    : QWidget(parent), embedded_(embedded) {
    buildUi();
    clear();
}

QString ProjectHistoryView::selectedGroupKey() const {
    const auto selected = family_combo_ ? family_combo_->currentData().toString() : QString();
    return selected.isEmpty() ? group_key_ : selected;
}

const catalog::ProjectComparison* ProjectHistoryView::comparison() const {
    return comparison_ ? &*comparison_ : nullptr;
}

int ProjectHistoryView::displayMode() const {
    return 0;
}

QWidget* ProjectHistoryView::changesPage() const {
    return changes_page_;
}

void ProjectHistoryView::setFamilies(const std::vector<catalog::GroupRow>& families) {
    const auto selected = selectedGroupKey();
    QString defaultKey;
    family_combo_->blockSignals(true);
    for (const auto& family : families) {
        const auto key = text(family.group_key);
        const auto label = text(family.group_name.empty() ? family.group_key : family.group_name);
        if (defaultKey.isEmpty() && family.file_count > 1) {
            defaultKey = key;
        }
        const auto existing = family_combo_->findData(key);
        if (existing >= 0) {
            family_combo_->setItemText(existing, label);
        } else {
            family_combo_->addItem(label, key);
        }
    }
    family_combo_->model()->sort(0);
    const auto target = !selected.isEmpty() ? selected
        : (!defaultKey.isEmpty() ? defaultKey
                                 : (family_combo_->count() > 0 ? family_combo_->itemData(0).toString() : QString()));
    const auto index = family_combo_->findData(target);
    if (index >= 0) {
        family_combo_->setCurrentIndex(index);
    } else {
        family_combo_->setCurrentIndex(-1);
        family_combo_->setEditText({});
    }
    family_combo_->blockSignals(false);
}

void ProjectHistoryView::activateDefaultFamily(const QString& preferredGroupKey) {
    if (!preferredGroupKey.isEmpty()) {
        const auto preferred = family_combo_->findData(preferredGroupKey);
        if (preferred >= 0) {
            family_combo_->setCurrentIndex(preferred);
        }
    }
    const auto key = family_combo_->currentData().toString();
    if (key.isEmpty()) {
        status_label_->setText(QStringLiteral("Loading project families..."));
        loading_progress_->setVisible(true);
        return;
    }
    if (!history_ || group_key_ != key) {
        showFamily(key);
    }
}

void ProjectHistoryView::showFamily(const QString& groupKey) {
    if (groupKey.isEmpty()) {
        return;
    }
    const auto index = family_combo_->findData(groupKey);
    if (index >= 0) {
        family_combo_->setCurrentIndex(index);
    } else {
        family_combo_->addItem(groupKey, groupKey);
        family_combo_->setCurrentIndex(family_combo_->count() - 1);
    }
    group_key_ = groupKey;
    emit historyRequested(groupKey);
}

void ProjectHistoryView::setHistory(const QString& groupKey, const catalog::ProjectHistory& history) {
    if (!group_key_.isEmpty() && groupKey != group_key_) {
        return;
    }
    group_key_ = groupKey;
    history_ = history;
    requested_before_id_ = 0;
    requested_after_id_ = 0;
    resetComparison();
    populateTimeline();
    populateVersionSelectors();
    status_label_->setText(QStringLiteral("%1 versions, %2 duplicate files")
                               .arg(history.versions.size())
                               .arg(std::accumulate(history.versions.begin(), history.versions.end(), std::size_t{0}, [](auto total, const auto& version) {
                                   return total + version.duplicates.size();
                               })));
    status_label_->setVisible(!embedded_);
    loading_progress_->setVisible(false);
    if (workspace_stack_) {
        workspace_stack_->setEnabled(false);
    }
    requestComparison();
}

void ProjectHistoryView::setComparison(const QString& groupKey, const catalog::ProjectComparison& comparison) {
    if (groupKey != group_key_) {
        return;
    }
    comparison_ = comparison;
    requested_before_id_ = comparison.diff.before_project_id;
    requested_after_id_ = comparison.diff.after_project_id;
    populateComparison();
    if (workspace_stack_) {
        workspace_stack_->setEnabled(true);
    }
    status_label_->setText(comparison.diff.identical
                               ? QStringLiteral("These versions are byte-identical")
                               : QStringLiteral("Comparison ready"));
    status_label_->setVisible(!embedded_ || comparison.diff.identical);
    loading_progress_->setVisible(false);
    updateVersionActions();
    emit visualStateChanged();
}

void ProjectHistoryView::setHistoryLoading(const QString& groupKey) {
    group_key_ = groupKey;
    history_.reset();
    requested_before_id_ = 0;
    requested_after_id_ = 0;
    resetComparison();
    timeline_->clear();
    before_combo_->clear();
    after_combo_->clear();
    if (workspace_stack_) {
        workspace_stack_->setEnabled(false);
    }
    status_label_->setText(QStringLiteral("Loading saved versions..."));
    status_label_->setVisible(true);
    loading_progress_->setVisible(true);
}

void ProjectHistoryView::setComparisonLoading(const QString& groupKey) {
    if (groupKey != group_key_) {
        return;
    }
    if (workspace_stack_ && !comparison_) {
        workspace_stack_->setEnabled(false);
    }
    status_label_->setText(QStringLiteral("Comparing versions..."));
    status_label_->setVisible(true);
    loading_progress_->setVisible(true);
    if (embedded_) {
        for (auto* chip : {added_chip_, removed_chip_, modified_chip_, moved_chip_}) {
            chip->setVisible(false);
        }
        change_summary_label_->setVisible(false);
    }
    updateVersionActions();
}

void ProjectHistoryView::setError(const QString& groupKey, const QString& message) {
    if (!groupKey.isEmpty() && groupKey != group_key_) {
        return;
    }
    requested_before_id_ = 0;
    requested_after_id_ = 0;
    status_label_->setText(message);
    status_label_->setVisible(true);
    loading_progress_->setVisible(false);
    change_summary_label_->setVisible(false);
}

void ProjectHistoryView::clear() {
    group_key_.clear();
    history_.reset();
    requested_before_id_ = 0;
    requested_after_id_ = 0;
    resetComparison();
    family_combo_->clear();
    timeline_->clear();
    before_combo_->clear();
    after_combo_->clear();
    status_label_->setText(QStringLiteral("Select a project to inspect its saved versions."));
    status_label_->setVisible(true);
    loading_progress_->setVisible(false);
    if (workspace_stack_) {
        workspace_stack_->setEnabled(false);
    }
    updateVersionActions();
    emit visualStateChanged();
}

void ProjectHistoryView::focusSearch() {
    if (embedded_) {
        before_combo_->setFocus();
        return;
    }
    family_combo_->setFocus();
    if (family_combo_->lineEdit()) {
        family_combo_->lineEdit()->selectAll();
    }
}

void ProjectHistoryView::refreshTheme() {
    populateComparison();
    if (playlist_canvas_) {
        playlist_canvas_->refreshTheme();
    }
    if (mixer_canvas_) {
        mixer_canvas_->refreshTheme();
    }
}

void ProjectHistoryView::buildUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* surface = ui::makePageSurface(this);
    auto* surfaceLayout = new QVBoxLayout(surface);
    surfaceLayout->setContentsMargins(embedded_ ? 0 : 6, embedded_ ? 0 : 6, embedded_ ? 0 : 6, embedded_ ? 0 : 6);
    surfaceLayout->setSpacing(4);

    auto* commandBar = ui::makeFilterPanel(surface, QStringLiteral("primary"));
    commandBar->setObjectName(QStringLiteral("HistoryCommandBar"));
    auto* commandLayout = new QHBoxLayout(commandBar);
    commandLayout->setContentsMargins(7, 5, 7, 5);
    commandLayout->setSpacing(6);
    auto* title = new QLabel(QStringLiteral("Version Control"), commandBar);
    title->setObjectName(QStringLiteral("HistoryTitle"));
    title->setVisible(!embedded_);
    commandLayout->addWidget(title);
    auto* familyLabel = new QLabel(QStringLiteral("PROJECT FAMILY"), commandBar);
    familyLabel->setObjectName(QStringLiteral("HistorySectionLabel"));
    familyLabel->setVisible(!embedded_);
    commandLayout->addWidget(familyLabel);
    family_combo_ = new QComboBox(commandBar);
    family_combo_->setEditable(true);
    family_combo_->setInsertPolicy(QComboBox::NoInsert);
    family_combo_->setMinimumWidth(300);
    family_combo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    family_combo_->setPlaceholderText(QStringLiteral("Search project families..."));
    family_combo_->setVisible(!embedded_);
    commandLayout->addWidget(family_combo_, 1);
    status_label_ = ui::makeSummaryChip(QString(), commandBar);
    status_label_->setObjectName(QStringLiteral("HistoryStatus"));
    status_label_->setMaximumWidth(240);
    status_label_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    commandLayout->addWidget(status_label_);
    loading_progress_ = new QProgressBar(commandBar);
    loading_progress_->setObjectName(QStringLiteral("HistoryLoadingProgress"));
    loading_progress_->setRange(0, 0);
    loading_progress_->setTextVisible(false);
    loading_progress_->setFixedHeight(3);
    loading_progress_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    loading_progress_->setVisible(false);
    commandLayout->addWidget(loading_progress_);
    versions_button_ = new QToolButton(commandBar);
    versions_button_->setObjectName(QStringLiteral("HistoryToolButton"));
    versions_button_->setCheckable(true);
    versions_button_->setText(QStringLiteral("Versions"));
    versions_button_->setToolButtonStyle(Qt::ToolButtonTextOnly);
    versions_button_->setToolTip(QStringLiteral("Show version browser"));
    commandLayout->addWidget(versions_button_);
    actions_button_ = new QToolButton(commandBar);
    actions_button_->setObjectName(QStringLiteral("HistoryOverflowButton"));
    actions_button_->setText(QString(QChar(0x22EF)));
    actions_button_->setPopupMode(QToolButton::InstantPopup);
    actions_button_->setToolButtonStyle(Qt::ToolButtonTextOnly);
    actions_button_->setFixedWidth(32);
    actions_button_->setToolTip(QStringLiteral("More comparison actions"));
    auto* actionsMenu = new QMenu(actions_button_);
    compare_parent_action_ = actionsMenu->addAction(QStringLiteral("Compare B with its parent"));
    actionsMenu->addSeparator();
    open_before_action_ = actionsMenu->addAction(QStringLiteral("Open version A"));
    reveal_before_action_ = actionsMenu->addAction(QStringLiteral("Reveal version A"));
    actionsMenu->addSeparator();
    open_after_action_ = actionsMenu->addAction(QStringLiteral("Open version B"));
    reveal_after_action_ = actionsMenu->addAction(QStringLiteral("Reveal version B"));
    actions_button_->setMenu(actionsMenu);
    commandLayout->addWidget(actions_button_);
    surfaceLayout->addWidget(commandBar);

    auto* compareBar = ui::makeFilterPanel(surface, QStringLiteral("context"));
    compareBar->setObjectName(QStringLiteral("HistoryCompareBar"));
    compareBar->setProperty("embedded", embedded_);
    auto* compareShellLayout = new QVBoxLayout(compareBar);
    compareShellLayout->setContentsMargins(0, 0, 0, 0);
    compareShellLayout->setSpacing(0);
    auto* compareBarLayout = new QHBoxLayout;
    compareBarLayout->setContentsMargins(embedded_ ? 8 : 5, 5, embedded_ ? 8 : 5, 5);
    compareBarLayout->setSpacing(embedded_ ? 6 : 5);
    compareShellLayout->addLayout(compareBarLayout);

    ui::FilterGroup versionsGroup;
    QWidget* beforeParent = compareBar;
    QWidget* afterParent = compareBar;
    QWidget* swapParent = compareBar;
    QHBoxLayout* beforeLayout = nullptr;
    QHBoxLayout* afterLayout = nullptr;
    if (embedded_) {
        beforeParent = new QWidget(compareBar);
        beforeParent->setObjectName(QStringLiteral("HistoryVersionSlot"));
        beforeParent->setMinimumWidth(260);
        beforeParent->setMaximumWidth(380);
        beforeLayout = new QHBoxLayout(beforeParent);
        beforeLayout->setContentsMargins(6, 0, 4, 0);
        beforeLayout->setSpacing(4);
        compareBarLayout->addWidget(beforeParent);
    } else {
        versionsGroup = ui::makeFilterGroup(compareBar, QStringLiteral("Compare versions"), QStringLiteral("selection"));
        versionsGroup.frame->setProperty("historyRole", QStringLiteral("versions"));
        beforeParent = versionsGroup.frame;
        afterParent = versionsGroup.frame;
        swapParent = versionsGroup.frame;
        beforeLayout = versionsGroup.controls;
        afterLayout = versionsGroup.controls;
    }
    auto* beforeLabel = new QLabel(QStringLiteral("A"), beforeParent);
    beforeLabel->setObjectName(QStringLiteral("HistoryVersionLabel"));
    beforeLabel->setToolTip(QStringLiteral("Base version"));
    beforeLayout->addWidget(beforeLabel);
    before_combo_ = new QComboBox(beforeParent);
    before_combo_->setObjectName(QStringLiteral("HistoryVersionPicker"));
    before_combo_->setMinimumWidth(embedded_ ? 210 : 190);
    before_combo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    before_combo_->setToolTip(QStringLiteral("Choose the base version"));
    beforeLayout->addWidget(before_combo_, 1);
    swap_button_ = new QToolButton(swapParent);
    swap_button_->setObjectName(QStringLiteral("HistorySwapButton"));
    swap_button_->setText(QString(QChar(0x21C4)));
    swap_button_->setToolTip(QStringLiteral("Swap versions A and B"));
    (embedded_ ? compareBarLayout : beforeLayout)->addWidget(swap_button_);
    if (embedded_) {
        afterParent = new QWidget(compareBar);
        afterParent->setObjectName(QStringLiteral("HistoryVersionSlot"));
        afterParent->setMinimumWidth(260);
        afterParent->setMaximumWidth(380);
        afterLayout = new QHBoxLayout(afterParent);
        afterLayout->setContentsMargins(6, 0, 4, 0);
        afterLayout->setSpacing(4);
    }
    auto* afterLabel = new QLabel(QStringLiteral("B"), afterParent);
    afterLabel->setObjectName(QStringLiteral("HistoryVersionLabel"));
    afterLabel->setToolTip(QStringLiteral("Compared version"));
    afterLayout->addWidget(afterLabel);
    after_combo_ = new QComboBox(afterParent);
    after_combo_->setObjectName(QStringLiteral("HistoryVersionPicker"));
    after_combo_->setMinimumWidth(embedded_ ? 210 : 190);
    after_combo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    after_combo_->setToolTip(QStringLiteral("Choose the version to compare"));
    afterLayout->addWidget(after_combo_, 1);
    if (embedded_) {
        compareBarLayout->addWidget(afterParent);
        compareBarLayout->addStretch(1);
    } else {
        ui::addFilterGroup(compareBarLayout, versionsGroup, 1);
    }

    auto changesGroup = embedded_ ? ui::FilterGroup{}
                                  : ui::makeFilterGroup(compareBar, QStringLiteral("Changes"), QStringLiteral("actions"));
    QWidget* changesParent = embedded_ ? compareBar : changesGroup.frame;
    if (!embedded_) {
        changesGroup.frame->setProperty("historyRole", QStringLiteral("changes"));
    }
    added_chip_ = ui::makeStatusChip(QStringLiteral("0 added"), ui::StatusTone::Success, changesParent);
    removed_chip_ = ui::makeStatusChip(QStringLiteral("0 removed"), ui::StatusTone::Error, changesParent);
    modified_chip_ = ui::makeStatusChip(QStringLiteral("0 modified"), ui::StatusTone::Warning, changesParent);
    moved_chip_ = ui::makeStatusChip(QStringLiteral("0 moved"), ui::StatusTone::Info, changesParent);
    if (!embedded_) {
        changesGroup.controls->addWidget(added_chip_);
        changesGroup.controls->addWidget(removed_chip_);
        changesGroup.controls->addWidget(modified_chip_);
        changesGroup.controls->addWidget(moved_chip_);
        ui::addFilterGroup(compareBarLayout, changesGroup);
    }
    change_summary_label_ = new QLabel(compareBar);
    change_summary_label_->setObjectName(QStringLiteral("HistoryChangeSummary"));
    change_summary_label_->setMaximumWidth(360);
    change_summary_label_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    change_summary_label_->setVisible(false);
    if (embedded_) {
        commandBar->setVisible(false);
        compareBarLayout->addWidget(change_summary_label_);
        compareBarLayout->addWidget(status_label_);
        compareBarLayout->addWidget(actions_button_);
        compareShellLayout->addWidget(loading_progress_);
    }
    surfaceLayout->addWidget(compareBar);

    QSplitter* splitter = embedded_ ? nullptr : new QSplitter(Qt::Horizontal, surface);
    if (splitter) {
        splitter->setObjectName(QStringLiteral("HistoryMainSplitter"));
    }
    timeline_ = new QTreeWidget(splitter ? static_cast<QWidget*>(splitter) : surface);
    timeline_->setObjectName(QStringLiteral("HistoryTimeline"));
    timeline_->setHeaderLabels(embedded_
                                   ? QStringList{QStringLiteral("Version"), QStringLiteral("Details"), QStringLiteral("Selection")}
                                   : QStringList{QStringLiteral("Version"), QStringLiteral("Modified"), QStringLiteral("Work"), QStringLiteral("FL")});
    timeline_->setAlternatingRowColors(true);
    timeline_->setRootIsDecorated(false);
    timeline_->setItemsExpandable(false);
    timeline_->setExpandsOnDoubleClick(false);
    timeline_->setIndentation(0);
    timeline_->setUniformRowHeights(true);
    timeline_->setSelectionMode(QAbstractItemView::SingleSelection);
    timeline_->setMinimumWidth(embedded_ ? 670 : 320);
    timeline_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    if (embedded_) {
        timeline_->header()->setVisible(false);
        timeline_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
        timeline_->header()->setSectionResizeMode(2, QHeaderView::Fixed);
        timeline_->setColumnWidth(2, 74);
        timeline_->setVisible(false);
    } else {
        timeline_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        timeline_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
        timeline_->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
        timeline_->setVisible(false);
    }
    if (splitter) {
        splitter->addWidget(timeline_);
    } else if (!embedded_) {
        surfaceLayout->addWidget(timeline_);
    }

    QWidget* workspace = nullptr;
    QVBoxLayout* workspaceLayout = nullptr;
    QHBoxLayout* workspaceBarLayout = nullptr;
    if (!embedded_) {
        workspace = new QWidget(splitter);
        workspaceLayout = new QVBoxLayout(workspace);
        workspaceLayout->setContentsMargins(0, 0, 0, 0);
        workspaceLayout->setSpacing(4);
        auto* workspaceBar = ui::makeFilterPanel(workspace, QStringLiteral("secondary"));
        workspaceBar->setObjectName(QStringLiteral("HistoryWorkspaceBar"));
        workspaceBarLayout = new QHBoxLayout(workspaceBar);
        workspaceBarLayout->setContentsMargins(7, 4, 7, 4);
        workspaceBarLayout->setSpacing(6);
        workspace_tabs_ = new QTabBar(workspaceBar);
        workspace_tabs_->setObjectName(QStringLiteral("HistoryWorkspaceTabs"));
        workspace_tabs_->setExpanding(false);
        workspace_tabs_->addTab(QStringLiteral("Playlist"));
        workspace_tabs_->addTab(QStringLiteral("Channel Rack"));
        workspace_tabs_->addTab(QStringLiteral("Mixer"));
        workspace_tabs_->addTab(QStringLiteral("Changes"));
        workspaceBarLayout->addWidget(workspace_tabs_);
        workspaceBarLayout->addStretch(1);
        workspaceLayout->addWidget(workspaceBar);
    }

    arrangement_combo_ = new QComboBox(workspace);
    arrangement_combo_->setObjectName(QStringLiteral("HistoryArrangementCombo"));
    arrangement_combo_->setMinimumWidth(190);
    arrangement_combo_->setMaximumWidth(420);
    pattern_combo_ = new QComboBox(workspace);
    pattern_combo_->setObjectName(QStringLiteral("HistoryPatternCombo"));
    pattern_combo_->setMinimumWidth(190);
    pattern_combo_->setMaximumWidth(420);
    pattern_combo_->setVisible(false);
    if (workspaceBarLayout) {
        workspaceBarLayout->addWidget(arrangement_combo_);
        workspaceBarLayout->addWidget(pattern_combo_);
    }

    changes_page_ = new QWidget;
    changes_page_->setObjectName(QStringLiteral("HistoryChangesPage"));
    auto* changesPageLayout = new QVBoxLayout(changes_page_);
    changesPageLayout->setContentsMargins(0, 0, 0, 0);
    changesPageLayout->setSpacing(4);
    auto* changesToolbar = ui::makeFilterPanel(changes_page_, QStringLiteral("secondary"));
    auto* changesToolbarLayout = new QHBoxLayout(changesToolbar);
    changesToolbarLayout->setContentsMargins(7, 4, 7, 4);
    changesToolbarLayout->addStretch(1);
    change_type_combo_ = new QComboBox(changesToolbar);
    change_type_combo_->setObjectName(QStringLiteral("HistoryChangeTypeCombo"));
    change_type_combo_->addItems({
        QStringLiteral("Playlist clips"),
        QStringLiteral("Patterns"),
        QStringLiteral("Channels"),
        QStringLiteral("Mixer"),
        QStringLiteral("Assets"),
        QStringLiteral("Metadata"),
    });
    change_type_combo_->setMinimumWidth(140);
    changesToolbarLayout->addWidget(change_type_combo_);
    changesPageLayout->addWidget(changesToolbar);

    changes_stack_ = new QStackedWidget(changes_page_);
    changes_stack_->setObjectName(QStringLiteral("HistoryChangesStack"));
    playlist_table_ = new QTableWidget(changes_stack_);
    configureTable(playlist_table_, {QStringLiteral("Change"), QStringLiteral("Arrangement"), QStringLiteral("Clip"), QStringLiteral("Details")});
    changes_stack_->addWidget(playlist_table_);
    patterns_table_ = new QTableWidget(changes_stack_);
    configureTable(patterns_table_, {QStringLiteral("Change"), QStringLiteral("Pattern"), QStringLiteral("Notes"), QStringLiteral("Details")});
    patterns_table_->setContextMenuPolicy(Qt::CustomContextMenu);
    changes_stack_->addWidget(patterns_table_);
    channels_table_ = new QTableWidget(changes_stack_);
    configureTable(channels_table_, {QStringLiteral("Change"), QStringLiteral("Channel"), QStringLiteral("Details")});
    channels_table_->setContextMenuPolicy(Qt::CustomContextMenu);
    changes_stack_->addWidget(channels_table_);
    mixer_table_ = new QTableWidget(changes_stack_);
    configureTable(mixer_table_, {QStringLiteral("Change"), QStringLiteral("Mixer track"), QStringLiteral("Details")});
    mixer_table_->setContextMenuPolicy(Qt::CustomContextMenu);
    changes_stack_->addWidget(mixer_table_);
    assets_table_ = new QTableWidget(changes_stack_);
    configureTable(assets_table_, {QStringLiteral("Change"), QStringLiteral("Type"), QStringLiteral("Before"), QStringLiteral("After")});
    assets_table_->setContextMenuPolicy(Qt::CustomContextMenu);
    changes_stack_->addWidget(assets_table_);
    metadata_table_ = new QTableWidget(changes_stack_);
    configureTable(metadata_table_, {QStringLiteral("Field"), QStringLiteral("Before"), QStringLiteral("After")});
    changes_stack_->addWidget(metadata_table_);
    changesPageLayout->addWidget(changes_stack_, 1);

    if (!embedded_) {
        workspace_stack_ = new QStackedWidget(workspace);
        workspace_stack_->setObjectName(QStringLiteral("HistoryWorkspace"));
        playlist_canvas_ = new PlaylistPreviewCanvas(workspace_stack_);
        workspace_stack_->addWidget(playlist_canvas_);
        channel_rack_canvas_ = new ChannelRackCanvas(workspace_stack_);
        workspace_stack_->addWidget(channel_rack_canvas_);
        mixer_canvas_ = new MixerPreviewCanvas(workspace_stack_);
        workspace_stack_->addWidget(mixer_canvas_);
        workspace_stack_->addWidget(changes_page_);
        workspaceLayout->addWidget(workspace_stack_, 1);
        splitter->addWidget(workspace);
        splitter->setSizes({0, 1400});
        splitter->setStretchFactor(0, 0);
        splitter->setStretchFactor(1, 1);
        surfaceLayout->addWidget(splitter, 1);
    }
    layout->addWidget(surface, 1);

    connect(family_combo_, qOverload<int>(&QComboBox::activated), this, [this](int index) {
        const auto key = family_combo_->itemData(index).toString();
        if (!key.isEmpty()) {
            group_key_ = key;
            emit historyRequested(key);
        }
    });
    connect(family_combo_->lineEdit(), &QLineEdit::returnPressed, this, [this]() {
        const auto entered = family_combo_->currentText().trimmed();
        auto index = family_combo_->findText(entered, Qt::MatchFixedString);
        if (index < 0) {
            index = family_combo_->findText(entered, Qt::MatchContains);
        }
        if (index >= 0) {
            family_combo_->setCurrentIndex(index);
            showFamily(family_combo_->itemData(index).toString());
        }
    });
    connect(compare_parent_action_, &QAction::triggered, this, &ProjectHistoryView::compareSelectedParent);
    connect(swap_button_, &QToolButton::clicked, this, [this]() {
        selectComparison(after_combo_->currentData().toLongLong(), before_combo_->currentData().toLongLong());
    });
    connect(before_combo_, qOverload<int>(&QComboBox::activated), this, [this]() {
        updateVersionActions();
        QTimer::singleShot(0, this, &ProjectHistoryView::requestComparison);
    });
    connect(after_combo_, qOverload<int>(&QComboBox::activated), this, [this]() {
        updateVersionActions();
        QTimer::singleShot(0, this, &ProjectHistoryView::requestComparison);
    });
    if (!embedded_) {
        connect(versions_button_, &QToolButton::toggled, this, [this, splitter](bool visible) {
            timeline_->setVisible(visible);
            if (visible && splitter) {
                splitter->setSizes({360, std::max(700, splitter->width() - 360)});
            }
        });
    }
    const auto chooseTimelineVersion = [this](QTreeWidgetItem* item) {
        if (!item) {
            return;
        }
        const auto projectId = item->data(0, Qt::UserRole).toLongLong();
        const auto* selectedVersion = version(projectId);
        const auto parentId = selectedVersion && selectedVersion->parent_project_id
            ? *selectedVersion->parent_project_id
            : before_combo_->currentData().toLongLong();
        selectComparison(parentId, projectId);
    };
    connect(timeline_, &QTreeWidget::itemClicked, this, [chooseTimelineVersion](QTreeWidgetItem* item, int) {
        chooseTimelineVersion(item);
    });
    connect(timeline_, &QTreeWidget::itemActivated, this, [chooseTimelineVersion](QTreeWidgetItem* item, int) {
        chooseTimelineVersion(item);
    });
    const auto selectedPath = [this](bool before) {
        const auto* selectedVersion = version((before ? before_combo_ : after_combo_)->currentData().toLongLong());
        return selectedVersion ? text(selectedVersion->project.path) : QString();
    };
    connect(open_before_action_, &QAction::triggered, this, [this, selectedPath]() { emit openFileRequested(selectedPath(true)); });
    connect(reveal_before_action_, &QAction::triggered, this, [this, selectedPath]() { emit revealFileRequested(selectedPath(true)); });
    connect(open_after_action_, &QAction::triggered, this, [this, selectedPath]() { emit openFileRequested(selectedPath(false)); });
    connect(reveal_after_action_, &QAction::triggered, this, [this, selectedPath]() { emit revealFileRequested(selectedPath(false)); });
    if (workspace_tabs_) {
        connect(workspace_tabs_, &QTabBar::currentChanged, this, [this](int index) {
            workspace_stack_->setCurrentIndex(index);
            arrangement_combo_->setVisible(index == 0);
            pattern_combo_->setVisible(index == 1);
        });
    }
    connect(arrangement_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
        if (!playlist_canvas_ || !comparison_ || arrangement_combo_->currentIndex() < 0) {
            return;
        }
        if (displayMode() == 0) {
            playlist_canvas_->setComparison(*comparison_, arrangement_combo_->currentData().toInt());
        } else {
            playlist_canvas_->setArrangementIndex(arrangement_combo_->currentData().toInt());
        }
        playlist_canvas_->fitToWidth();
    });
    if (channel_rack_canvas_) {
        connect(pattern_combo_, qOverload<int>(&QComboBox::currentIndexChanged), channel_rack_canvas_, &ChannelRackCanvas::setPatternIndex);
    }
    connect(change_type_combo_, qOverload<int>(&QComboBox::currentIndexChanged), changes_stack_, &QStackedWidget::setCurrentIndex);
    if (channel_rack_canvas_) {
        connect(channel_rack_canvas_, &ChannelRackCanvas::mixerTrackRequested, this, [this](int insertIndex) {
            if (mixer_canvas_->selectTrackByInsert(insertIndex)) {
                workspace_tabs_->setCurrentIndex(2);
            }
        });
    }
    connect(patterns_table_, &QTableWidget::customContextMenuRequested, this, &ProjectHistoryView::showPatternMenu);
    connect(channels_table_, &QTableWidget::customContextMenuRequested, this, &ProjectHistoryView::showChannelMenu);
    connect(mixer_table_, &QTableWidget::customContextMenuRequested, this, &ProjectHistoryView::showMixerMenu);
    connect(assets_table_, &QTableWidget::customContextMenuRequested, this, &ProjectHistoryView::showAssetMenu);
}

void ProjectHistoryView::populateTimeline() {
    timeline_->setUpdatesEnabled(false);
    timeline_->clear();
    if (!history_ || embedded_) {
        timeline_->setUpdatesEnabled(true);
        return;
    }
    const auto versions = newestVersions(*history_);
    for (std::size_t index = 0; index < versions.size(); ++index) {
        const auto* version = versions[index];
        auto label = text(version->project.file_name);
        if (!version->duplicates.empty()) {
            label += QStringLiteral("  (%1 duplicates)").arg(version->duplicates.size());
        }
        const auto modified = text(version->project.modified);
        const auto work = workTime(version->project.time_spent_seconds);
        const auto flVersion = text(version->project.fl_version);
        auto* item = embedded_
            ? new QTreeWidgetItem({label, QStringLiteral("%1  |  %2 work  |  FL %3").arg(modified, work, flVersion), QString()})
            : new QTreeWidgetItem({label, modified, work, flVersion});
        item->setData(0, Qt::UserRole, version->project_id);
        QStringList paths{text(version->project.path)};
        for (const auto& duplicate : version->duplicates) {
            paths.push_back(text(duplicate.project.path));
        }
        item->setData(0, Qt::UserRole + 1, QStringLiteral("%1 %2 %3 %4 %5")
                                                  .arg(label, modified, work, flVersion, paths.join(QLatin1Char(' '))));
        item->setToolTip(0, paths.join(QLatin1Char('\n')));
        if (!version->parent_reason.empty()) {
            item->setToolTip(1, QStringLiteral("%1 (%2% confidence)")
                                    .arg(text(version->parent_reason))
                                    .arg(qRound(version->parent_confidence * 100.0)));
        }
        if (embedded_) {
            item->setSizeHint(0, QSize(0, 42));
            item->setTextAlignment(2, Qt::AlignCenter);
            if (index == 0) {
                auto font = item->font(0);
                font.setBold(true);
                item->setFont(0, font);
            }
        }
        timeline_->addTopLevelItem(item);
    }
    timeline_->setUpdatesEnabled(true);
    updateVersionActions();
}

void ProjectHistoryView::populateVersionSelectors() {
    before_combo_->blockSignals(true);
    after_combo_->blockSignals(true);
    before_combo_->clear();
    after_combo_->clear();
    if (history_) {
        const auto versions = newestVersions(*history_);
        for (const auto* version : versions) {
            const auto label = QStringLiteral("%1 | %2 | %3")
                                   .arg(text(version->project.file_name),
                                        text(version->project.modified),
                                        workTime(version->project.time_spent_seconds));
            before_combo_->addItem(label, version->project_id);
            after_combo_->addItem(label, version->project_id);
        }
        if (!versions.empty()) {
            const auto* latest = versions.front();
            after_combo_->setCurrentIndex(after_combo_->findData(latest->project_id));
            const auto parent = latest->parent_project_id.value_or(
                versions.size() > 1 ? versions[1]->project_id : latest->project_id);
            before_combo_->setCurrentIndex(before_combo_->findData(parent));
        }
    }
    before_combo_->blockSignals(false);
    after_combo_->blockSignals(false);
    updateVersionActions();
}

void ProjectHistoryView::populatePatternSelector() {
    pattern_combo_->blockSignals(true);
    pattern_combo_->clear();
    int selectedIndex = 0;
    bool selectedChanged = false;
    if (comparison_) {
        const auto mode = displayMode();
        auto patterns = mode == 2 ? comparison_->before.preview.patterns : comparison_->after.preview.patterns;
        if (mode == 0) {
            for (const auto& diff : comparison_->diff.patterns) {
                if (diff.kind != catalog::ProjectChangeKind::Removed || !diff.before_id) {
                    continue;
                }
                const auto found = std::find_if(comparison_->before.preview.patterns.begin(),
                                                comparison_->before.preview.patterns.end(),
                                                [&diff](const flp::PlaylistPattern& pattern) { return pattern.id == *diff.before_id; });
                if (found != comparison_->before.preview.patterns.end()) {
                    patterns.push_back(*found);
                }
            }
        }
        for (std::size_t index = 0; index < patterns.size(); ++index) {
            const auto& pattern = patterns[index];
            const auto label = pattern.name.empty()
                ? QStringLiteral("Pattern %1").arg(pattern.id)
                : text(pattern.name);
            pattern_combo_->addItem(label, static_cast<int>(index));
            if (mode == 0 && !selectedChanged) {
                const auto diff = std::find_if(comparison_->diff.patterns.begin(),
                                               comparison_->diff.patterns.end(),
                                               [&pattern](const catalog::PatternDiff& item) {
                                                   return item.kind != catalog::ProjectChangeKind::Unchanged
                                                       && ((item.after_id && *item.after_id == pattern.id)
                                                           || (item.before_id && *item.before_id == pattern.id));
                                               });
                if (diff != comparison_->diff.patterns.end()) {
                    selectedIndex = static_cast<int>(index);
                    selectedChanged = true;
                }
            }
        }
    }
    pattern_combo_->setCurrentIndex(pattern_combo_->count() > 0 ? selectedIndex : -1);
    pattern_combo_->blockSignals(false);
}

void ProjectHistoryView::populateArrangementSelector() {
    arrangement_combo_->blockSignals(true);
    arrangement_combo_->clear();
    int selectedIndex = 0;
    bool selectedChanged = false;
    if (comparison_) {
        const auto mode = displayMode();
        if (mode == 0) {
            for (std::size_t index = 0; index < comparison_->diff.arrangements.size(); ++index) {
                const auto& arrangement = comparison_->diff.arrangements[index];
                const auto name = !arrangement.after_name.empty() ? text(arrangement.after_name)
                                                                   : text(arrangement.before_name);
                const auto label = arrangement.kind == catalog::ProjectChangeKind::Unchanged
                    ? name
                    : QStringLiteral("%1  %2").arg(kindText(arrangement.kind), name);
                arrangement_combo_->addItem(label.isEmpty() ? QStringLiteral("Arrangement %1").arg(index + 1) : label,
                                            static_cast<int>(index));
                if (!selectedChanged && arrangement.kind != catalog::ProjectChangeKind::Unchanged) {
                    selectedIndex = arrangement_combo_->count() - 1;
                    selectedChanged = true;
                }
            }
        } else {
            const auto& arrangements = mode == 2 ? comparison_->before.preview.arrangements
                                                  : comparison_->after.preview.arrangements;
            for (std::size_t index = 0; index < arrangements.size(); ++index) {
                const auto name = text(arrangements[index].name);
                arrangement_combo_->addItem(name.isEmpty() ? QStringLiteral("Arrangement %1").arg(index + 1) : name,
                                            static_cast<int>(index));
            }
        }
    }
    arrangement_combo_->setCurrentIndex(arrangement_combo_->count() > 0 ? selectedIndex : -1);
    arrangement_combo_->blockSignals(false);
}

void ProjectHistoryView::resetComparison() {
    comparison_.reset();
    if (playlist_canvas_) {
        playlist_canvas_->clearPreview();
    }
    if (channel_rack_canvas_) {
        channel_rack_canvas_->clearPreview();
    }
    if (mixer_canvas_) {
        mixer_canvas_->clearMixer();
    }
    arrangement_combo_->clear();
    pattern_combo_->clear();
    for (auto* table : {playlist_table_, patterns_table_, channels_table_, mixer_table_, assets_table_, metadata_table_}) {
        table->setRowCount(0);
    }
    added_chip_->setText(QStringLiteral("0 added"));
    removed_chip_->setText(QStringLiteral("0 removed"));
    modified_chip_->setText(QStringLiteral("0 modified"));
    moved_chip_->setText(QStringLiteral("0 moved"));
    change_summary_label_->clear();
    change_summary_label_->setVisible(false);
    for (auto* chip : {added_chip_, removed_chip_, modified_chip_, moved_chip_}) {
        chip->setVisible(!embedded_);
    }
}

void ProjectHistoryView::updateVisualPreview() {
    if (!playlist_canvas_ || !channel_rack_canvas_ || !mixer_canvas_) {
        return;
    }
    if (!comparison_) {
        playlist_canvas_->clearPreview();
        channel_rack_canvas_->clearPreview();
        mixer_canvas_->clearMixer();
        return;
    }
    const auto mode = displayMode();
    if (mode == 0) {
        playlist_canvas_->setComparison(*comparison_, arrangement_combo_->currentData().toInt());
        channel_rack_canvas_->setComparison(*comparison_);
        mixer_canvas_->setComparison(*comparison_);
    } else {
        const auto& preview = mode == 2 ? comparison_->before.preview : comparison_->after.preview;
        playlist_canvas_->setPreview(preview);
        playlist_canvas_->setArrangementIndex(arrangement_combo_->currentData().toInt());
        channel_rack_canvas_->setPreview(preview);
        mixer_canvas_->setMixer(preview);
    }
    playlist_canvas_->fitToWidth();
    if (pattern_combo_->currentIndex() >= 0) {
        channel_rack_canvas_->setPatternIndex(pattern_combo_->currentIndex());
    }
}

void ProjectHistoryView::selectComparison(std::int64_t beforeProjectId, std::int64_t afterProjectId) {
    const auto beforeIndex = before_combo_->findData(beforeProjectId);
    const auto afterIndex = after_combo_->findData(afterProjectId);
    if (beforeIndex < 0 || afterIndex < 0) {
        return;
    }
    before_combo_->blockSignals(true);
    after_combo_->blockSignals(true);
    before_combo_->setCurrentIndex(beforeIndex);
    after_combo_->setCurrentIndex(afterIndex);
    before_combo_->blockSignals(false);
    after_combo_->blockSignals(false);
    updateVersionActions();
    requestComparison();
}

void ProjectHistoryView::requestComparison() {
    const auto beforeId = before_combo_->currentData().toLongLong();
    const auto afterId = after_combo_->currentData().toLongLong();
    if (!group_key_.isEmpty() && beforeId > 0 && afterId > 0) {
        if (beforeId == requested_before_id_ && afterId == requested_after_id_) {
            return;
        }
        requested_before_id_ = beforeId;
        requested_after_id_ = afterId;
        emit comparisonRequested(group_key_, beforeId, afterId);
    }
}

void ProjectHistoryView::compareSelectedParent() {
    const auto afterId = after_combo_->currentData().toLongLong();
    const auto* selected = version(afterId);
    if (!selected || !selected->parent_project_id) {
        updateVersionActions();
        return;
    }
    selectComparison(*selected->parent_project_id, afterId);
}

void ProjectHistoryView::updateVersionActions() {
    const auto beforeId = before_combo_->currentData().toLongLong();
    const auto afterId = after_combo_->currentData().toLongLong();
    swap_button_->setEnabled(beforeId > 0 && afterId > 0);
    const auto* afterVersion = version(afterId);
    compare_parent_action_->setEnabled(afterVersion && afterVersion->parent_project_id);
    const auto hasBefore = version(beforeId) != nullptr;
    const auto hasAfter = version(afterId) != nullptr;
    open_before_action_->setEnabled(hasBefore);
    reveal_before_action_->setEnabled(hasBefore);
    open_after_action_->setEnabled(hasAfter);
    reveal_after_action_->setEnabled(hasAfter);
    actions_button_->setEnabled(hasBefore || hasAfter);
    if (timeline_ && embedded_) {
        timeline_->clearSelection();
        for (int row = 0; row < timeline_->topLevelItemCount(); ++row) {
            auto* item = timeline_->topLevelItem(row);
            const auto projectId = item->data(0, Qt::UserRole).toLongLong();
            QStringList markers;
            if (projectId == beforeId) markers.push_back(QStringLiteral("A"));
            if (projectId == afterId) markers.push_back(QStringLiteral("B"));
            item->setText(2, markers.isEmpty() && row == 0 ? QStringLiteral("LATEST") : markers.join(QStringLiteral("  ")));
            item->setForeground(2, markers.isEmpty() ? app_theme::mutedText() : app_theme::accent());
            if (projectId == afterId) {
                timeline_->setCurrentItem(item);
            }
        }
    }
}

void ProjectHistoryView::populateComparison() {
    if (!comparison_) {
        return;
    }
    const auto& summary = comparison_->diff.summary;
    added_chip_->setText(QStringLiteral("%1 added").arg(summary.added));
    removed_chip_->setText(QStringLiteral("%1 removed").arg(summary.removed));
    modified_chip_->setText(QStringLiteral("%1 modified").arg(summary.modified));
    moved_chip_->setText(QStringLiteral("%1 moved").arg(summary.moved));
    if (embedded_) {
        change_summary_label_->setText(QStringLiteral("%1 added, %2 removed, %3 modified, %4 moved")
                                           .arg(summary.added)
                                           .arg(summary.removed)
                                           .arg(summary.modified)
                                           .arg(summary.moved));
        change_summary_label_->setToolTip(change_summary_label_->text());
        change_summary_label_->setVisible(!comparison_->diff.identical);
    }
    populateArrangementSelector();
    populatePatternSelector();
    updateVisualPreview();
    populatePlaylist();
    populatePatterns();
    populateChannels();
    populateMixer();
    populateAssets();
    populateMetadata();
}

void ProjectHistoryView::populatePlaylist() {
    playlist_table_->setRowCount(0);
    if (!comparison_) return;
    int row = 0;
    int flatIndex = 0;
    for (const auto& arrangement : comparison_->diff.arrangements) {
        const auto arrangementName = !arrangement.after_name.empty() ? text(arrangement.after_name)
                                                                     : text(arrangement.before_name);
        if (arrangement.clips.empty() && arrangement.kind != catalog::ProjectChangeKind::Unchanged) {
            setRow(playlist_table_, row++, arrangement.kind,
                   {kindText(arrangement.kind), arrangementName, QString(), QStringLiteral("Arrangement changed")},
                   flatIndex++);
            continue;
        }
        for (const auto& item : arrangement.clips) {
            const auto* clip = item.after ? &*item.after : (item.before ? &*item.before : nullptr);
            setRow(playlist_table_, row++, item.kind,
                   {kindText(item.kind), arrangementName, clip ? clipLabel(*clip) : QString(), fieldsText(item.fields)},
                   flatIndex++);
        }
    }
}

void ProjectHistoryView::populatePatterns() {
    patterns_table_->setRowCount(0);
    if (!comparison_) return;
    int row = 0;
    for (std::size_t index = 0; index < comparison_->diff.patterns.size(); ++index) {
        const auto& item = comparison_->diff.patterns[index];
        const auto name = !item.after_name.empty() ? text(item.after_name) : text(item.before_name);
        setRow(patterns_table_, row++, item.kind,
               {kindText(item.kind), name, noteText(item), fieldsText(item.fields)},
               static_cast<int>(index));
    }
}

void ProjectHistoryView::populateChannels() {
    channels_table_->setRowCount(0);
    if (!comparison_) return;
    int row = 0;
    for (std::size_t index = 0; index < comparison_->diff.channels.size(); ++index) {
        const auto& item = comparison_->diff.channels[index];
        const auto name = !item.after_name.empty() ? text(item.after_name) : text(item.before_name);
        setRow(channels_table_, row++, item.kind,
               {kindText(item.kind), name, fieldsText(item.fields)},
               static_cast<int>(index));
    }
}

void ProjectHistoryView::populateMixer() {
    mixer_table_->setRowCount(0);
    if (!comparison_) return;
    int row = 0;
    for (std::size_t index = 0; index < comparison_->diff.mixer_tracks.size(); ++index) {
        const auto& item = comparison_->diff.mixer_tracks[index];
        const auto name = !item.after_name.empty() ? text(item.after_name) : text(item.before_name);
        setRow(mixer_table_, row++, item.kind,
               {kindText(item.kind), name, fieldsText(item.fields)},
               static_cast<int>(index));
    }
}

void ProjectHistoryView::populateAssets() {
    assets_table_->setRowCount(0);
    if (!comparison_) return;
    int row = 0;
    for (std::size_t index = 0; index < comparison_->diff.assets.size(); ++index) {
        const auto& item = comparison_->diff.assets[index];
        setRow(assets_table_, row++, item.kind,
               {kindText(item.kind), text(item.type), text(item.before), text(item.after)},
               static_cast<int>(index));
    }
}

void ProjectHistoryView::populateMetadata() {
    metadata_table_->setRowCount(0);
    if (!comparison_) return;
    int row = 0;
    for (const auto& item : comparison_->diff.metadata) {
        metadata_table_->insertRow(row);
        metadata_table_->setItem(row, 0, new QTableWidgetItem(text(item.field)));
        metadata_table_->setItem(row, 1, new QTableWidgetItem(text(item.before)));
        metadata_table_->setItem(row, 2, new QTableWidgetItem(text(item.after)));
        ++row;
    }
}

bool ProjectHistoryView::verifySnapshot(const catalog::ProjectSnapshot& snapshot) {
    if (catalog::project_snapshot_file_matches(snapshot)) {
        return true;
    }
    QMessageBox::warning(this,
                         QStringLiteral("Project Changed"),
                         QStringLiteral("This FLP changed after the comparison was loaded. Rescan or compare it again before exporting content."));
    return false;
}

const catalog::ProjectVersion* ProjectHistoryView::version(std::int64_t projectId) const {
    if (!history_) return nullptr;
    const auto found = std::find_if(history_->versions.begin(), history_->versions.end(), [projectId](const auto& item) {
        return item.project_id == projectId;
    });
    return found == history_->versions.end() ? nullptr : &*found;
}

const catalog::ProjectSnapshot* ProjectHistoryView::snapshot(bool before) const {
    if (!comparison_) return nullptr;
    return before ? &comparison_->before : &comparison_->after;
}

void ProjectHistoryView::showPatternMenu(const QPoint& position) {
    if (!comparison_) return;
    const auto row = patterns_table_->rowAt(position.y());
    if (row < 0 || !patterns_table_->item(row, 0)) return;
    const auto index = patterns_table_->item(row, 0)->data(Qt::UserRole).toInt();
    if (index < 0 || static_cast<std::size_t>(index) >= comparison_->diff.patterns.size()) return;
    const auto& item = comparison_->diff.patterns[static_cast<std::size_t>(index)];
    const auto* beforePattern = item.before_id ? findById(comparison_->before.preview.patterns, *item.before_id) : nullptr;
    const auto* afterPattern = item.after_id ? findById(comparison_->after.preview.patterns, *item.after_id) : nullptr;
    QMenu menu(this);
    auto* dragBefore = menu.addAction(QStringLiteral("Drag pattern from A"));
    auto* dragAfter = menu.addAction(QStringLiteral("Drag pattern from B"));
    dragBefore->setEnabled(beforePattern);
    dragAfter->setEnabled(afterPattern);
    const auto selected = menu.exec(patterns_table_->viewport()->mapToGlobal(position));
    if (selected == dragBefore && beforePattern && verifySnapshot(comparison_->before)) {
        startPlaylistPatternDrag(patterns_table_, comparison_->before.preview, *beforePattern);
    } else if (selected == dragAfter && afterPattern && verifySnapshot(comparison_->after)) {
        startPlaylistPatternDrag(patterns_table_, comparison_->after.preview, *afterPattern);
    }
}

void ProjectHistoryView::showChannelMenu(const QPoint& position) {
    if (!comparison_) return;
    const auto row = channels_table_->rowAt(position.y());
    if (row < 0 || !channels_table_->item(row, 0)) return;
    const auto index = channels_table_->item(row, 0)->data(Qt::UserRole).toInt();
    if (index < 0 || static_cast<std::size_t>(index) >= comparison_->diff.channels.size()) return;
    const auto& item = comparison_->diff.channels[static_cast<std::size_t>(index)];
    const auto* beforeChannel = item.before_id ? findById(comparison_->before.preview.channels, *item.before_id) : nullptr;
    const auto* afterChannel = item.after_id ? findById(comparison_->after.preview.channels, *item.after_id) : nullptr;
    QMenu menu(this);
    auto* dragBefore = menu.addAction(QStringLiteral("Drag channel state from A"));
    auto* dragAfter = menu.addAction(QStringLiteral("Drag channel state from B"));
    dragBefore->setEnabled(beforeChannel);
    dragAfter->setEnabled(afterChannel);
    const auto selected = menu.exec(channels_table_->viewport()->mapToGlobal(position));
    if (selected == dragBefore && beforeChannel && verifySnapshot(comparison_->before)) {
        startChannelStateDrag(channels_table_, comparison_->before.preview, *beforeChannel);
    } else if (selected == dragAfter && afterChannel && verifySnapshot(comparison_->after)) {
        startChannelStateDrag(channels_table_, comparison_->after.preview, *afterChannel);
    }
}

void ProjectHistoryView::showMixerMenu(const QPoint& position) {
    if (!comparison_) return;
    const auto row = mixer_table_->rowAt(position.y());
    if (row < 0 || !mixer_table_->item(row, 0)) return;
    const auto index = mixer_table_->item(row, 0)->data(Qt::UserRole).toInt();
    if (index < 0 || static_cast<std::size_t>(index) >= comparison_->diff.mixer_tracks.size()) return;
    const auto& item = comparison_->diff.mixer_tracks[static_cast<std::size_t>(index)];
    const auto* beforeTrack = item.before_index >= 0 ? findMixer(comparison_->before.preview.mixer.tracks, item.before_index) : nullptr;
    const auto* afterTrack = item.after_index >= 0 ? findMixer(comparison_->after.preview.mixer.tracks, item.after_index) : nullptr;
    QMenu menu(this);
    auto* dragBefore = menu.addAction(QStringLiteral("Drag mixer track from A"));
    auto* dragAfter = menu.addAction(QStringLiteral("Drag mixer track from B"));
    dragBefore->setEnabled(beforeTrack);
    dragAfter->setEnabled(afterTrack);
    std::vector<std::tuple<QAction*, bool, const flp::MixerEffectSlot*>> effectActions;
    const auto addEffects = [&](QMenu* effectMenu, const flp::MixerTrack* track, bool before) {
        if (!track || track->effects.empty()) {
            effectMenu->setEnabled(false);
            return;
        }
        for (const auto& effect : track->effects) {
            const auto label = !effect.name.empty() ? text(effect.name)
                : (!effect.display_name.empty() ? text(effect.display_name) : text(effect.internal_name));
            auto* action = effectMenu->addAction(QStringLiteral("Slot %1: %2").arg(effect.index + 1).arg(label));
            effectActions.emplace_back(action, before, &effect);
        }
    };
    menu.addSeparator();
    addEffects(menu.addMenu(QStringLiteral("Effects from A")), beforeTrack, true);
    addEffects(menu.addMenu(QStringLiteral("Effects from B")), afterTrack, false);
    const auto selected = menu.exec(mixer_table_->viewport()->mapToGlobal(position));
    if (selected == dragBefore && beforeTrack && verifySnapshot(comparison_->before)) {
        startMixerTrackStateDrag(mixer_table_, comparison_->before.preview, *beforeTrack);
    } else if (selected == dragAfter && afterTrack && verifySnapshot(comparison_->after)) {
        startMixerTrackStateDrag(mixer_table_, comparison_->after.preview, *afterTrack);
    } else {
        const auto effect = std::find_if(effectActions.begin(), effectActions.end(), [selected](const auto& entry) {
            return std::get<0>(entry) == selected;
        });
        if (effect != effectActions.end()) {
            const auto before = std::get<1>(*effect);
            const auto* source = snapshot(before);
            if (source && verifySnapshot(*source)) {
                startMixerEffectStateDrag(mixer_table_, source->preview, *std::get<2>(*effect));
            }
        }
    }
}

void ProjectHistoryView::showAssetMenu(const QPoint& position) {
    if (!comparison_) return;
    const auto row = assets_table_->rowAt(position.y());
    if (row < 0 || !assets_table_->item(row, 0)) return;
    const auto index = assets_table_->item(row, 0)->data(Qt::UserRole).toInt();
    if (index < 0 || static_cast<std::size_t>(index) >= comparison_->diff.assets.size()) return;
    const auto& item = comparison_->diff.assets[static_cast<std::size_t>(index)];
    if (item.type != "Sample") return;
    QMenu menu(this);
    auto* dragBefore = menu.addAction(QStringLiteral("Drag sample from A"));
    auto* dragAfter = menu.addAction(QStringLiteral("Drag sample from B"));
    dragBefore->setEnabled(!item.before.empty());
    dragAfter->setEnabled(!item.after.empty());
    const auto selected = menu.exec(assets_table_->viewport()->mapToGlobal(position));
    if (selected == dragBefore && !item.before.empty() && verifySnapshot(comparison_->before)) {
        startPlaylistSampleDrag(assets_table_, text(item.before));
    } else if (selected == dragAfter && !item.after.empty() && verifySnapshot(comparison_->after)) {
        startPlaylistSampleDrag(assets_table_, text(item.after));
    }
}
