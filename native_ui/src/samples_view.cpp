#include "samples_view.h"

#include "ui_format.h"

#include "app_theme.h"
#include "demo_limits.h"
#include "filter_widgets.h"
#include "native_browser_delegates.h"
#include "native_browser_players.h"
#include "native_drag_drop.h"
#include "native_preview_controller.h"
#include "row_highlight_delegate.h"
#include "sample_detail_dialog.h"
#include "ui_primitives.h"
#include "waveform_rendering.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QGuiApplication>
#include <QGridLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QFileInfo>
#include <QListView>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableView>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <utility>

namespace catalog = session_atlas::catalog;
namespace ui = session_atlas::ui;

namespace {
// -=-=- visible row scanning helpers for grid and table views (used by repaint and prefetch) -=-=-
struct VisibleGridRows {
    int first = 0;
    int last = -1;
};

using session_atlas::ui::text;

using session_atlas::ui::fileNameHint;

void constrainCombo(QComboBox* combo, int minWidth, int maxWidth) {
    if (!combo) {
        return;
    }
    combo->setMinimumWidth(minWidth);
    combo->setMaximumWidth(maxWidth);
}

void addMinProjectPresets(QHash<QString, int>& counts) {
    for (const auto projects : {1, 2, 3, 5, 10, 25, 50, 100}) {
        session_atlas::ui::addSuggestion(counts, QString::number(projects), 1);
    }
}

void addTempoPresets(QHash<QString, int>& counts) {
    for (const auto bpm : {40, 60, 70, 80, 90, 95, 100, 110, 120, 128, 130, 140, 145, 150, 160, 170, 172, 174, 180, 200, 220, 240}) {
        session_atlas::ui::addSuggestion(counts, QString::number(bpm), 1);
    }
}

QString sampleSortKeyForColumn(int column) {
    switch (column) {
        case SampleTableModel::SampleColumn:
            return QStringLiteral("path");
        case SampleTableModel::StatusColumn:
            return QStringLiteral("status");
        case SampleTableModel::ReferencesColumn:
            return QStringLiteral("references");
        case SampleTableModel::ProjectsColumn:
            return QStringLiteral("projects");
        case SampleTableModel::FilesColumn:
            return QStringLiteral("files");
        case SampleTableModel::KeyColumn:
            return QStringLiteral("key");
        case SampleTableModel::TempoColumn:
            return QStringLiteral("tempo");
        case SampleTableModel::FoundColumn:
            return QStringLiteral("found");
        case SampleTableModel::MissingColumn:
            return QStringLiteral("missing");
        case SampleTableModel::UnverifiedColumn:
            return QStringLiteral("unverified");
        case SampleTableModel::ModifiedColumn:
            return QStringLiteral("latest_modified");
        case SampleTableModel::ResolvedColumn:
            return QStringLiteral("resolved");
        default:
            return {};
    }
}

int sampleSortColumnForKey(const QString& sortKey) {
    for (int column = 0; column < SampleTableModel::ColumnCount; ++column) {
        if (sampleSortKeyForColumn(column) == sortKey) {
            return column;
        }
    }
    return -1;
}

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

VisibleGridRows visibleTableRows(const QTableView* view, int rowCount, int preloadRows) {
    if (!view || !view->viewport() || rowCount <= 0) {
        return {};
    }

    const int firstVisible = view->rowAt(0);
    if (firstVisible < 0) {
        return {};
    }

    int lastVisible = view->rowAt(std::max(0, view->viewport()->height() - 1));
    if (lastVisible < firstVisible) {
        const int rowHeight = std::max(1, view->verticalHeader() ? view->verticalHeader()->defaultSectionSize() : 30);
        lastVisible = firstVisible + std::max(1, view->viewport()->height() / rowHeight);
    }

    return {
        std::max(0, firstVisible - preloadRows),
        std::min(rowCount - 1, lastVisible + preloadRows),
    };
}

}  // namespace

class SamplePlayerWaveformWidget final : public QWidget {
public:
    explicit SamplePlayerWaveformWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumHeight(128);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setCursor(Qt::PointingHandCursor);
    }

    void setPreviewController(NativePreviewController* controller) {
        controller_ = controller;
        rendered_preview_ = {};
        update();
    }

    void setSample(QString previewId, QString path) {
        if (preview_id_ == previewId && path_ == path) {
            update();
            return;
        }
        preview_id_ = std::move(previewId);
        path_ = std::move(path);
        rendered_preview_ = {};
        update();
    }

    const QString& previewId() const noexcept {
        return preview_id_;
    }

    const QString& path() const noexcept {
        return path_;
    }

    void setSeekHandler(std::function<void(double)> handler) {
        seek_handler_ = std::move(handler);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const auto preview = app_theme::previewPalette();
        const auto* waveform = controller_ && !preview_id_.isEmpty() ? controller_->sampleWaveformDetail(preview_id_) : nullptr;
        const bool failed = controller_ && !preview_id_.isEmpty() && controller_->isSampleWaveformFailed(preview_id_);
        // invalidate cached pixmap if ANY render input changed - miss one = ghost frames
        if (rendered_preview_.size() != size()
            || rendered_preview_id_ != preview_id_
            || rendered_waveform_ != waveform
            || rendered_failed_ != failed
            || rendered_panel_top_ != preview.panelTop
            || rendered_surface_ != preview.surface) {
            rendered_preview_ = QPixmap(size());
            rendered_preview_.fill(Qt::transparent);
            QPainter previewPainter(&rendered_preview_);
            drawPreview(previewPainter, waveform, failed);
            rendered_preview_id_ = preview_id_;
            rendered_waveform_ = waveform;
            rendered_failed_ = failed;
            rendered_panel_top_ = preview.panelTop;
            rendered_surface_ = preview.surface;
        }

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.drawPixmap(0, 0, rendered_preview_);

        const QRect waveformRect = rect().adjusted(10, 10, -10, -10);
        if (controller_ && controller_->isPlaying(preview_id_)) {
            const int x = waveformRect.left() + static_cast<int>(std::llround(std::clamp(controller_->progress(), 0.0, 1.0) * waveformRect.width()));
            painter.setPen(QPen(preview.playheadGlow, 6));
            painter.drawLine(x, waveformRect.top() + 2, x, waveformRect.bottom() - 2);
            painter.setPen(QPen(preview.playhead, 2));
            painter.drawLine(x, waveformRect.top() + 2, x, waveformRect.bottom() - 2);
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (!event || event->button() != Qt::LeftButton || !seek_handler_ || preview_id_.isEmpty()) {
            QWidget::mouseReleaseEvent(event);
            return;
        }
        const QRect waveformRect = rect().adjusted(10, 10, -10, -10);
        if (!waveformRect.contains(event->position().toPoint())) {
            QWidget::mouseReleaseEvent(event);
            return;
        }
        const double ratio = static_cast<double>(event->position().x() - waveformRect.left()) / std::max(1, waveformRect.width());
        seek_handler_(std::clamp(ratio, 0.0, 0.98));
    }

private:
    void drawPreview(QPainter& painter, const SampleWaveform* waveform, bool failed) const {
        painter.setRenderHint(QPainter::Antialiasing, true);

        const auto preview = app_theme::previewPalette();
        const QRect panel = rect().adjusted(0, 0, -1, -1);
        QPainterPath border;
        border.addRoundedRect(panel, 7, 7);
        QLinearGradient panelGradient(panel.topLeft(), panel.bottomLeft());
        panelGradient.setColorAt(0.0, preview.panelTop);
        panelGradient.setColorAt(1.0, preview.panelBottom);
        painter.fillPath(border, panelGradient);
        painter.setPen(QPen(preview.panelBorder, 1));
        painter.drawPath(border);

        const QRect waveformRect = panel.adjusted(10, 10, -10, -10);
        QPainterPath clip;
        clip.addRoundedRect(waveformRect, 5, 5);
        painter.setClipPath(clip);
        painter.fillRect(waveformRect, preview.surface);

        painter.setPen(QPen(preview.waveformGrid, 1));
        for (int division = 1; division < 8; ++division) {
            const int x = waveformRect.left() + division * waveformRect.width() / 8;
            painter.drawLine(x, waveformRect.top(), x, waveformRect.bottom());
        }
        painter.setPen(QPen(preview.waveformMidline, 1));
        painter.drawLine(waveformRect.left(), waveformRect.center().y(), waveformRect.right(), waveformRect.center().y());

        if (waveform && !waveform->isEmpty()) {
            // 0.0002 below = silence threshold, step+0.35 avoids zero-width rects that vanish entirely
            const int columns = std::clamp(waveformRect.width(), 2, std::min<int>(1024, waveform->peaks.size()));
            const auto columnData = session_atlas::ui::resampleWaveformColumns(*waveform,
                                                                                columns,
                                                                                0.0,
                                                                                static_cast<double>(waveform->peaks.size()));
            double minBrightness = 1.0;
            double maxBrightness = 0.0;
            for (const auto& column : columnData) {
                if (column.peak > 0.0002 || column.rms > 0.0002) {
                    minBrightness = std::min(minBrightness, column.brightness);
                    maxBrightness = std::max(maxBrightness, column.brightness);
                }
            }
            const double brightnessRange = std::max(0.0001, maxBrightness - minBrightness);
            const double normalizer = std::max(0.0001, static_cast<double>(waveform->display_normalizer));
            const double step = static_cast<double>(waveformRect.width()) / static_cast<double>(columns);
            const double center = waveformRect.center().y();
            QColor lastColor;
            painter.setPen(Qt::NoPen);
            for (int column = 0; column < columns; ++column) {
                const auto& data = columnData[static_cast<std::size_t>(column)];
                if (data.peak <= 0.0002 && data.rms <= 0.0002) {
                    continue;
                }
                const double halfHeight = std::max(0.9,
                                                   session_atlas::ui::displayWaveformAmplitude(data.peak, normalizer)
                                                       * waveformRect.height() * 0.44);
                const double brightness = (data.brightness - minBrightness) / brightnessRange;
                const auto color = session_atlas::ui::waveformFrequencyColor(brightness, false, 224);
                if (color != lastColor) {
                    painter.setBrush(color);
                    lastColor = color;
                }
                const double x = waveformRect.left() + static_cast<double>(column) * step;
                painter.drawRect(QRectF(x, center - halfHeight, std::max(1.0, step + 0.35), std::max(1.4, halfHeight * 2.0)));
            }
        } else {
            painter.setClipping(false);
            painter.setPen(preview.emptyText);
            QString emptyText = QStringLiteral("No sample selected");
            if (!preview_id_.isEmpty()) {
                emptyText = failed ? QStringLiteral("Waveform unavailable") : QStringLiteral("Decoding waveform...");
            }
            painter.drawText(waveformRect, Qt::AlignCenter, emptyText);
            painter.setClipPath(clip);
        }
        painter.setClipping(false);
    }

    NativePreviewController* controller_ = nullptr;
    QString preview_id_;
    QString path_;
    std::function<void(double)> seek_handler_;
    QPixmap rendered_preview_;
    QString rendered_preview_id_;
    const SampleWaveform* rendered_waveform_ = nullptr;
    bool rendered_failed_ = false;
    QColor rendered_panel_top_;
    QColor rendered_surface_;
};

namespace session_atlas::ui {

QWidget* makeSamplePlayerWaveform(QWidget* parent) {
    return new SamplePlayerWaveformWidget(parent);
}

void setSamplePlayerWaveformController(QWidget* waveform, NativePreviewController* controller) {
    static_cast<SamplePlayerWaveformWidget*>(waveform)->setPreviewController(controller);
}

void setSamplePlayerWaveformSample(QWidget* waveform, QString previewId, QString path) {
    static_cast<SamplePlayerWaveformWidget*>(waveform)->setSample(std::move(previewId), std::move(path));
}

void setSamplePlayerWaveformSeekHandler(QWidget* waveform, std::function<void(double)> handler) {
    static_cast<SamplePlayerWaveformWidget*>(waveform)->setSeekHandler(std::move(handler));
}

const QString& samplePlayerWaveformPreviewId(const QWidget* waveform) {
    return static_cast<const SamplePlayerWaveformWidget*>(waveform)->previewId();
}

}  // namespace session_atlas::ui

// -=-=- SamplesView: list/grid toggle, source project panel, sample player with waveform -=-=-

SamplesView::SamplesView(QWidget* parent) : QWidget(parent) {
    buildUi();
}

catalog::SampleQueryOptions SamplesView::queryOptions() const {
    catalog::SampleQueryOptions options;
    options.page = 0;
    options.page_size = resultLimit();
    options.search = session_atlas::ui::comboFilterText(search_combo_).toStdString();
    options.extension = session_atlas::ui::comboFilterText(extension_combo_).toStdString();
    options.status = selectedData(status_combo_);
    options.key_signature = session_atlas::ui::comboFilterText(key_combo_).toStdString();
    options.sort = sort_combo_ ? sort_combo_->currentData().toString().toStdString() : std::string("latest_modified");
    options.descending = descending_check_ ? descending_check_->isChecked() : true;
    options.min_projects = optionalSize(min_projects_combo_);
    options.tempo_min = optionalDouble(tempo_min_combo_);
    options.tempo_max = optionalDouble(tempo_max_combo_);
    return options;
}

QString SamplesView::selectedSamplePath() const {
    const auto row = sample_model_.rowAt(selectedSampleModelRow());
    if (!row) {
        return {};
    }

    return text(row->sample_path);
}

QString SamplesView::selectedSampleRevealPath() const {
    const auto row = sample_model_.rowAt(selectedSampleModelRow());
    if (!row) {
        return {};
    }

    if (!row->resolved_path.empty()) {
        return text(row->resolved_path);
    }

    const auto samplePath = text(row->sample_path);
    return QFileInfo(samplePath).isAbsolute() ? samplePath : QString();
}

QString SamplesView::selectedSourceGroupKey() const {
    if (!source_table_) {
        return {};
    }
    const auto current = source_table_->currentIndex();
    if (!current.isValid()) {
        return {};
    }

    const auto row = source_model_.rowAt(current.row());
    if (!row) {
        return {};
    }

    return text(row->group_key);
}

void SamplesView::setPreviewController(NativePreviewController* controller) {
    preview_controller_ = controller;
    if (sample_delegate_) {
        sample_delegate_->setPreviewController(controller);
    }
    if (player_waveform_) {
        ui::setSamplePlayerWaveformController(player_waveform_, controller);
    }
    if (controller) {
        // UniqueConnection - called on every controller swap, missing it = duplicate handler leak
        connect(controller, &NativePreviewController::playbackChanged, this, &SamplesView::repaintPreview, Qt::UniqueConnection);
        connect(controller, &NativePreviewController::progressChanged, this, &SamplesView::repaintPreview, Qt::UniqueConnection);
        connect(controller, &NativePreviewController::sampleWaveformChanged, this, &SamplesView::repaintSamplePreviewId, Qt::UniqueConnection);
    }
}

void SamplesView::setRows(std::vector<catalog::SampleRow> rows, const catalog::SampleLibraryStats& stats, std::size_t totalSamples) {
    const auto loaded = rows.size();
    leaveSimilarityMode();
    updateFilterSuggestions(rows);
    sample_model_.setRows(std::move(rows));
    if (sample_content_view_) {
        sample_content_view_->scrollToTop();
    }
    player_history_.clear();
    active_preview_row_ = -1;
    summary_label_->setText(QStringLiteral("%1 shown, %2 matched; %3 unique samples, %4 refs, %5 project families, %6 found")
                                .arg(static_cast<qulonglong>(loaded))
                                .arg(static_cast<qulonglong>(totalSamples))
                                .arg(static_cast<qulonglong>(stats.samples))
                                .arg(static_cast<qulonglong>(stats.references))
                                .arg(static_cast<qulonglong>(stats.project_families))
                                .arg(static_cast<qulonglong>(stats.found)));
    updateSampleActions();
    updateSamplePlayer();
    emit selectionChanged();
    waveform_prefetch_timer_.start();
}

void SamplesView::showSimilarityResults(const catalog::SampleSimilarityResult& result) {
    if (!result.source_available) {
        if (similarity_bar_) {
            similarity_bar_->setVisible(true);
        }
        if (similarity_label_) {
            similarity_label_->setText(QStringLiteral("The selected sample is no longer present in this catalog."));
        }
        summary_label_->setText(QStringLiteral("Related-sample source unavailable"));
        return;
    }

    std::vector<catalog::SampleRow> rows;
    rows.reserve(result.rows.size());
    for (const auto& resultRow : result.rows) {
        auto row = resultRow.row;
        row.similarity_score = resultRow.score;
        row.similarity_cooccurrence_projects = resultRow.cooccurrence_projects;
        rows.push_back(std::move(row));
    }
    sample_model_.setSimilarityMode(true);
    setPrimaryColumn(sample_table_, SampleTableModel::ReferencesColumn);
    sample_model_.setRows(std::move(rows));
    source_model_.setRows({});
    player_history_.clear();
    active_preview_row_ = -1;
    sources_label_->setText(QStringLiteral("0 source projects"));
    if (similarity_bar_) {
        similarity_bar_->setVisible(true);
    }
    if (similarity_label_) {
        similarity_label_->setText(QStringLiteral("Related to %1 | clear or change a filter to return")
                                       .arg(pending_similarity_source_.isEmpty() ? QStringLiteral("selected sample") : pending_similarity_source_));
    }
    summary_label_->setText(QStringLiteral("%1 related samples; %2 candidates scored; %3 acoustic matches")
                                .arg(static_cast<qulonglong>(result.rows.size()))
                                .arg(static_cast<qulonglong>(result.candidates_scored))
                                .arg(static_cast<qulonglong>(result.acoustic_candidates_scored)));
    refreshSampleSortIndicator();
    updateSampleActions();
    updateSourceActions();
    updateSamplePlayer();
    emit sampleSelected({});
    emit selectionChanged();
    waveform_prefetch_timer_.start();
}

void SamplesView::setSources(std::vector<catalog::SampleSourceProject> rows) {
    const auto loaded = rows.size();
    source_model_.setRows(std::move(rows));
    sources_label_->setText(QStringLiteral("%1 source projects").arg(static_cast<qulonglong>(loaded)));
    updateSourceActions();
    emit selectionChanged();
}

bool SamplesView::hasSourceSelection() const {
    return source_table_ && source_table_->currentIndex().isValid();
}

void SamplesView::focusSearch() {
    if (!search_combo_ || !search_combo_->lineEdit()) {
        return;
    }
    search_combo_->lineEdit()->setFocus();
    search_combo_->lineEdit()->selectAll();
}

void SamplesView::resetFilters() {
    // every combo needs a blocker - forget one and reset triggers refreshNow() mid-reset = partial state
    const QSignalBlocker searchBlocker(search_combo_);
    const QSignalBlocker searchLineBlocker(search_combo_ ? search_combo_->lineEdit() : nullptr);
    const QSignalBlocker extensionBlocker(extension_combo_);
    const QSignalBlocker extensionLineBlocker(extension_combo_ ? extension_combo_->lineEdit() : nullptr);
    const QSignalBlocker minProjectsBlocker(min_projects_combo_);
    const QSignalBlocker minProjectsLineBlocker(min_projects_combo_ ? min_projects_combo_->lineEdit() : nullptr);
    const QSignalBlocker keyBlocker(key_combo_);
    const QSignalBlocker keyLineBlocker(key_combo_ ? key_combo_->lineEdit() : nullptr);
    const QSignalBlocker tempoMinBlocker(tempo_min_combo_);
    const QSignalBlocker tempoMinLineBlocker(tempo_min_combo_ ? tempo_min_combo_->lineEdit() : nullptr);
    const QSignalBlocker tempoMaxBlocker(tempo_max_combo_);
    const QSignalBlocker tempoMaxLineBlocker(tempo_max_combo_ ? tempo_max_combo_->lineEdit() : nullptr);
    const QSignalBlocker statusBlocker(status_combo_);
    const QSignalBlocker sortBlocker(sort_combo_);
    const QSignalBlocker viewBlocker(view_combo_);
    const QSignalBlocker limitBlocker(result_limit_combo_);
    const QSignalBlocker descendingBlocker(descending_check_);

    if (search_combo_) {
        search_combo_->setEditText({});
    }
    if (extension_combo_) {
        extension_combo_->setEditText({});
    }
    if (min_projects_combo_) {
        min_projects_combo_->setEditText({});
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
    if (status_combo_) {
        status_combo_->setCurrentIndex(0);
    }
    if (sort_combo_) {
        sort_combo_->setCurrentIndex(0);
    }
    if (view_combo_) {
        view_combo_->setCurrentIndex(0);
    }
    if (sample_stack_) {
        sample_stack_->setCurrentIndex(0);
    }
    updateViewModeChrome();
    if (result_limit_combo_) {
        result_limit_combo_->setCurrentIndex(std::min(2, result_limit_combo_->count() - 1));
    }
    if (descending_check_) {
        descending_check_->setChecked(true);
    }

    refreshNow();
}

// -=-=- buildUi: filter toolbar, stacked result views, source panel, player -=-=-

void SamplesView::buildUi() {
    refresh_timer_.setSingleShot(true);
    refresh_timer_.setInterval(320);  // debounce: shorter = DB spam, longer = sluggish
    connect(&refresh_timer_, &QTimer::timeout, this, &SamplesView::refreshNow);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    const auto header = session_atlas::ui::makePageHeader(this, QStringLiteral("Samples"), QStringLiteral("Referenced audio, resolution status, and source projects"));
    layout->addWidget(header.frame);

    auto* top_panel = session_atlas::ui::makePageSurface(this);
    auto* top_layout = new QVBoxLayout(top_panel);
    top_layout->setContentsMargins(8, 8, 8, 8);
    top_layout->setSpacing(8);

    auto* top_filters = session_atlas::ui::makeFilterPanel(top_panel, QStringLiteral("primary"));
    auto* filter_layout = new QHBoxLayout(top_filters);
    filter_layout->setContentsMargins(6, 6, 6, 6);
    filter_layout->setSpacing(6);

    const auto searchGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Search"), QStringLiteral("search"));
    search_combo_ = session_atlas::ui::makeFilterCombo(searchGroup.frame, QStringLiteral("Samples and projects..."), 32);
    searchGroup.controls->addWidget(search_combo_, 1);
    session_atlas::ui::addFilterGroup(filter_layout, searchGroup, 1);

    const auto browseGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Browse"));
    status_combo_ = new QComboBox(browseGroup.frame);
    status_combo_->addItem(QStringLiteral("All statuses"), QStringLiteral("all"));
    status_combo_->addItem(QStringLiteral("Found"), QStringLiteral("found"));
    status_combo_->addItem(QStringLiteral("Missing"), QStringLiteral("missing"));
    status_combo_->addItem(QStringLiteral("Unverified"), QStringLiteral("unresolved"));
    status_combo_->addItem(QStringLiteral("Unchecked"), QStringLiteral("unchecked"));
    browseGroup.controls->addWidget(status_combo_);

    sort_combo_ = new QComboBox(browseGroup.frame);
    sort_combo_->addItem(QStringLiteral("Modified"), QStringLiteral("latest_modified"));
    sort_combo_->addItem(QStringLiteral("Path"), QStringLiteral("path"));
    sort_combo_->addItem(QStringLiteral("References"), QStringLiteral("references"));
    sort_combo_->addItem(QStringLiteral("Projects"), QStringLiteral("projects"));
    sort_combo_->addItem(QStringLiteral("Files"), QStringLiteral("files"));
    sort_combo_->addItem(QStringLiteral("Key"), QStringLiteral("key"));
    sort_combo_->addItem(QStringLiteral("Status"), QStringLiteral("status"));
    sort_combo_->addItem(QStringLiteral("Tempo"), QStringLiteral("tempo"));
    sort_combo_->addItem(QStringLiteral("Found"), QStringLiteral("found"));
    sort_combo_->addItem(QStringLiteral("Missing"), QStringLiteral("missing"));
    sort_combo_->addItem(QStringLiteral("Unverified"), QStringLiteral("unverified"));
    sort_combo_->addItem(QStringLiteral("Resolved"), QStringLiteral("resolved"));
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
        result_limit_combo_->addItem(QStringLiteral("Show 100"), static_cast<int>(session_atlas::demo::sample_limit));
        result_limit_combo_->setEnabled(false);
    }
    browseGroup.controls->addWidget(result_limit_combo_);
    session_atlas::ui::addFilterGroup(filter_layout, browseGroup);

    const auto actionsGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Actions"), QStringLiteral("actions"));
    auto* refresh_button = new QPushButton(QStringLiteral("Refresh"), actionsGroup.frame);
    session_atlas::ui::setControlRole(refresh_button, QStringLiteral("primary"));
    actionsGroup.controls->addWidget(refresh_button);
    auto* clear_button = new QPushButton(QStringLiteral("Clear"), actionsGroup.frame);
    session_atlas::ui::setControlRole(clear_button, QStringLiteral("quiet"));
    actionsGroup.controls->addWidget(clear_button);
    session_atlas::ui::addFilterGroup(filter_layout, actionsGroup);

    const auto selectionGroup = session_atlas::ui::makeFilterGroup(top_filters, QStringLiteral("Selection"), QStringLiteral("selection"));
    reveal_sample_button_ = new QPushButton(QStringLiteral("Reveal Sample"), selectionGroup.frame);
    reveal_sample_button_->setEnabled(false);
    selectionGroup.controls->addWidget(reveal_sample_button_);

    similar_button_ = new QPushButton(QStringLiteral("Find Similar"), selectionGroup.frame);
    similar_button_->setEnabled(false);
    selectionGroup.controls->addWidget(similar_button_);
    session_atlas::ui::addFilterGroup(filter_layout, selectionGroup);
    top_layout->addWidget(top_filters);

    auto* detail_filters = session_atlas::ui::makeFilterPanel(top_panel, QStringLiteral("secondary"));
    auto* detail_layout = new QHBoxLayout(detail_filters);
    detail_layout->setContentsMargins(6, 6, 6, 6);
    detail_layout->setSpacing(6);

    const auto propertiesGroup = session_atlas::ui::makeFilterGroup(detail_filters, QStringLiteral("Sample filters"));
    extension_combo_ = session_atlas::ui::makeFilterCombo(propertiesGroup.frame, QStringLiteral("Extension"), 8);
    constrainCombo(extension_combo_, 104, 128);
    propertiesGroup.controls->addWidget(extension_combo_);

    min_projects_combo_ = session_atlas::ui::makeFilterCombo(propertiesGroup.frame, QStringLiteral("Min projects"), 8);
    constrainCombo(min_projects_combo_, 112, 136);
    propertiesGroup.controls->addWidget(min_projects_combo_);

    key_combo_ = session_atlas::ui::makeFilterCombo(propertiesGroup.frame, QStringLiteral("Key"), 12);
    constrainCombo(key_combo_, 112, 156);
    propertiesGroup.controls->addWidget(key_combo_);

    tempo_min_combo_ = session_atlas::ui::makeFilterCombo(propertiesGroup.frame, QStringLiteral("Min BPM"), 8);
    constrainCombo(tempo_min_combo_, 104, 128);
    propertiesGroup.controls->addWidget(tempo_min_combo_);

    tempo_max_combo_ = session_atlas::ui::makeFilterCombo(propertiesGroup.frame, QStringLiteral("Max BPM"), 8);
    constrainCombo(tempo_max_combo_, 104, 128);
    propertiesGroup.controls->addWidget(tempo_max_combo_);
    session_atlas::ui::addFilterGroup(detail_layout, propertiesGroup);

    const auto resultsGroup = session_atlas::ui::makeFilterGroup(detail_filters, QStringLiteral("Results"), QStringLiteral("summary"));
    summary_label_ = session_atlas::ui::makeSummaryChip(QStringLiteral("0 shown, 0 matched"), resultsGroup.frame);
    resultsGroup.controls->addWidget(summary_label_);
    session_atlas::ui::addFilterGroup(detail_layout, resultsGroup, 1);
    top_layout->addWidget(detail_filters);

    similarity_bar_ = session_atlas::ui::makeFilterPanel(top_panel, QStringLiteral("context"));
    auto* similarity_layout = new QHBoxLayout(similarity_bar_);
    similarity_layout->setContentsMargins(10, 6, 8, 6);
    similarity_layout->setSpacing(8);
    similarity_label_ = new QLabel(similarity_bar_);
    similarity_label_->setWordWrap(true);
    similarity_layout->addWidget(similarity_label_, 1);
    auto* leave_similarity_button = new QPushButton(QStringLiteral("Back to Samples Catalog"), similarity_bar_);
    similarity_layout->addWidget(leave_similarity_button);
    similarity_bar_->setVisible(false);
    top_layout->addWidget(similarity_bar_);

    // stacked widget switches between table list (index 0) and card grid (index 1)
    sample_stack_ = new QStackedWidget(top_panel);

    sample_table_ = new DragSampleTableView(top_panel);
    static_cast<DragSampleTableView*>(sample_table_)->setSampleModel(&sample_model_);
    sample_table_->setModel(&sample_model_);
    sample_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    sample_table_->setSelectionMode(QAbstractItemView::SingleSelection);
    const bool dragEnabled = !session_atlas::demo::enabled;
    sample_table_->setDragEnabled(dragEnabled);
    sample_table_->setDragDropMode(dragEnabled ? QAbstractItemView::DragOnly : QAbstractItemView::NoDragDrop);
    sample_table_->setAlternatingRowColors(true);
    installContinuousRowHighlighting(sample_table_);
    setPrimaryColumn(sample_table_, SampleTableModel::SampleColumn);
    sample_table_->setSortingEnabled(false);  // sorting is server-side (SQL ORDER BY); indicator is manual
    sample_table_->horizontalHeader()->setStretchLastSection(true);
    sample_table_->horizontalHeader()->setSectionsClickable(true);
    sample_table_->horizontalHeader()->setSortIndicatorShown(true);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::SampleColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::StatusColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::ReferencesColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::ProjectsColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::FilesColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::KeyColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::TempoColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::LengthColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::FoundColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::MissingColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::UnverifiedColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::ModifiedColumn, QHeaderView::Interactive);
    sample_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::ResolvedColumn, QHeaderView::Interactive);
    sample_stack_->addWidget(sample_table_);

    sample_content_view_ = new DragSampleListView(top_panel);
    static_cast<DragSampleListView*>(sample_content_view_)->setSampleModel(&sample_model_);
    sample_content_view_->setModel(&sample_model_);
    sample_content_view_->setViewMode(QListView::IconMode);
    sample_content_view_->setFlow(QListView::LeftToRight);
    sample_content_view_->setWrapping(true);
    sample_content_view_->setResizeMode(QListView::Adjust);
    sample_content_view_->setLayoutMode(QListView::SinglePass);
    sample_content_view_->setMovement(QListView::Static);
    sample_content_view_->setSelectionMode(QAbstractItemView::SingleSelection);
    sample_content_view_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    sample_content_view_->setDragEnabled(dragEnabled);
    sample_content_view_->setDragDropMode(dragEnabled ? QAbstractItemView::DragOnly : QAbstractItemView::NoDragDrop);
    sample_content_view_->setUniformItemSizes(true);
    static_cast<DragSampleListView*>(sample_content_view_)->setResponsiveGridSize(QSize(330, 190));
    sample_content_view_->setSpacing(8);
    sample_delegate_ = new SampleCardDelegate(&sample_model_, sample_content_view_);
    sample_content_view_->setItemDelegate(sample_delegate_);
    sample_stack_->addWidget(sample_content_view_);
    top_layout->addWidget(sample_stack_, 1);

    auto* bottom_panel = session_atlas::ui::makePageSurface(this);
    auto* bottom_layout = new QVBoxLayout(bottom_panel);
    bottom_layout->setContentsMargins(8, 8, 8, 8);
    bottom_layout->setSpacing(8);

    auto* bottom_splitter = new QSplitter(Qt::Horizontal, bottom_panel);
    bottom_splitter->setChildrenCollapsible(false);
    bottom_splitter->setOpaqueResize(false);

    auto* sources_panel = new QWidget(bottom_splitter);
    auto* sources_layout = new QVBoxLayout(sources_panel);
    sources_layout->setContentsMargins(0, 0, 0, 0);
    sources_layout->setSpacing(8);

    auto* source_header = new QWidget(sources_panel);
    auto* source_header_layout = new QHBoxLayout(source_header);
    source_header_layout->setContentsMargins(0, 0, 0, 0);
    source_header_layout->setSpacing(8);

    sources_label_ = session_atlas::ui::makeSummaryChip(QStringLiteral("0 source projects"), source_header);
    source_header_layout->addWidget(sources_label_, 1);

    open_project_button_ = new QPushButton(QStringLiteral("Open Project"), source_header);
    open_project_button_->setEnabled(false);
    source_header_layout->addWidget(open_project_button_);

    reveal_project_button_ = new QPushButton(QStringLiteral("Reveal Project"), source_header);
    reveal_project_button_->setEnabled(false);
    source_header_layout->addWidget(reveal_project_button_);
    sources_layout->addWidget(source_header);

    source_table_ = new QTableView(sources_panel);
    source_table_->setModel(&source_model_);
    source_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    source_table_->setSelectionMode(QAbstractItemView::SingleSelection);
    source_table_->setContextMenuPolicy(Qt::CustomContextMenu);
    source_table_->setAlternatingRowColors(true);
    installContinuousRowHighlighting(source_table_);
    setPrimaryColumn(source_table_, SampleSourceTableModel::ProjectColumn);
    source_table_->setSortingEnabled(true);
    source_table_->horizontalHeader()->setStretchLastSection(true);
    source_table_->horizontalHeader()->setSectionResizeMode(SampleSourceTableModel::ProjectColumn, QHeaderView::Interactive);
    source_table_->horizontalHeader()->setSectionResizeMode(SampleSourceTableModel::FileColumn, QHeaderView::Interactive);
    source_table_->horizontalHeader()->setSectionResizeMode(SampleSourceTableModel::ReferencesColumn, QHeaderView::Interactive);
    source_table_->horizontalHeader()->setSectionResizeMode(SampleSourceTableModel::FilesColumn, QHeaderView::Interactive);
    source_table_->horizontalHeader()->setSectionResizeMode(SampleSourceTableModel::TempoColumn, QHeaderView::Interactive);
    source_table_->horizontalHeader()->setSectionResizeMode(SampleSourceTableModel::VersionColumn, QHeaderView::Interactive);
    source_table_->horizontalHeader()->setSectionResizeMode(SampleSourceTableModel::ModifiedColumn, QHeaderView::Interactive);
    sources_layout->addWidget(source_table_, 1);
    bottom_splitter->addWidget(sources_panel);

    sample_player_panel_ = new ui::BrowserPlayerPanel(QStringLiteral("sample"),
                                                      QStringLiteral("No sample selected"),
                                                      QStringLiteral("Length --:--"),
                                                      bottom_splitter);
    auto* player_panel = sample_player_panel_;
    player_panel->setMinimumWidth(420);
    player_waveform_ = ui::makeSamplePlayerWaveform(player_panel);
    ui::setSamplePlayerWaveformSeekHandler(player_waveform_, [this](double ratio) {
        playSelectedSample(ratio);
    });
    player_panel->setVisualizer(player_waveform_);
    bottom_splitter->addWidget(player_panel);
    bottom_splitter->setStretchFactor(0, 3);
    bottom_splitter->setStretchFactor(1, 2);
    bottom_splitter->setSizes({780, 520});
    bottom_layout->addWidget(bottom_splitter, 1);

    waveform_prefetch_timer_.setSingleShot(true);
    waveform_prefetch_timer_.setInterval(90);  // scroll debounce: without this, fast scroll floods the decoder queue
    connect(&waveform_prefetch_timer_, &QTimer::timeout, this, &SamplesView::prefetchVisibleWaveforms);

    auto* splitter = new QSplitter(Qt::Vertical, this);
    splitter->addWidget(top_panel);
    splitter->addWidget(bottom_panel);
    // The sample list is the page; sources and preview are secondary
    splitter->setStretchFactor(0, 5);
    splitter->setStretchFactor(1, 2);
    splitter->setChildrenCollapsible(false);
    splitter->setOpaqueResize(false);
    layout->addWidget(splitter, 1);

    const auto connectComboFilter = [this](QComboBox* combo) {
        connect(combo->lineEdit(), &QLineEdit::textEdited, this, &SamplesView::scheduleRefresh);
        connect(combo->lineEdit(), &QLineEdit::returnPressed, this, &SamplesView::refreshNow);
        connect(combo, qOverload<int>(&QComboBox::activated), this, [this, combo](int index) {
            const auto value = combo->itemData(index).toString();
            if (!value.isEmpty()) {
                combo->setEditText(value);
            }
            refreshNow();
        });
    };
    connectComboFilter(search_combo_);
    connectComboFilter(extension_combo_);
    connectComboFilter(min_projects_combo_);
    connectComboFilter(key_combo_);
    connectComboFilter(tempo_min_combo_);
    connectComboFilter(tempo_max_combo_);
    connect(status_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &SamplesView::refreshNow);
    connect(sort_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
        refreshSampleSortIndicator();
        refreshNow();
    });
    connect(descending_check_, &QCheckBox::toggled, this, [this]() {
        refreshSampleSortIndicator();
        refreshNow();
    });
    connect(sample_table_->horizontalHeader(), &QHeaderView::sectionClicked, this, &SamplesView::sortSamplesFromHeader);
    connect(result_limit_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, &SamplesView::refreshNow);
    connect(view_combo_, qOverload<int>(&QComboBox::currentIndexChanged), sample_stack_, &QStackedWidget::setCurrentIndex);
    connect(view_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
        updateViewModeChrome();
        const auto row = selectedSampleModelRow();
        if (row >= 0) {
            const auto modelIndex = sample_model_.index(row, 0);
            if (index == 0 && sample_table_) {
                sample_table_->setCurrentIndex(modelIndex);
            } else if (sample_content_view_) {
                sample_content_view_->setCurrentIndex(modelIndex);
            }
        }
        active_preview_row_ = -1;
        updateSampleActions();
        repaintPreview();
        waveform_prefetch_timer_.start();
        emit selectionChanged();
    });
    connect(refresh_button, &QPushButton::clicked, this, &SamplesView::refreshNow);
    connect(clear_button, &QPushButton::clicked, this, &SamplesView::resetFilters);
    connect(leave_similarity_button, &QPushButton::clicked, this, &SamplesView::resetFilters);
    connect(reveal_sample_button_, &QPushButton::clicked, this, [this]() {
        const auto path = selectedSampleRevealPath();
        if (!path.isEmpty()) {
            emit revealSampleRequested(path);
        }
    });
    connect(similar_button_, &QPushButton::clicked, this, &SamplesView::findSelectedSimilar);
    connect(static_cast<DragSampleTableView*>(sample_table_), &DragSampleTableView::findSimilarRequested, this, &SamplesView::findSelectedSimilar);
    connect(static_cast<DragSampleListView*>(sample_content_view_), &DragSampleListView::findSimilarRequested, this, &SamplesView::findSelectedSimilar);
    connect(open_project_button_, &QPushButton::clicked, this, [this]() {
        const auto groupKey = selectedSourceGroupKey();
        if (!groupKey.isEmpty()) {
            emit openProjectRequested(groupKey);
        }
    });
    connect(reveal_project_button_, &QPushButton::clicked, this, [this]() {
        const auto groupKey = selectedSourceGroupKey();
        if (!groupKey.isEmpty()) {
            emit revealProjectRequested(groupKey);
        }
    });
    connect(sample_player_panel_->previousButton(), &QToolButton::clicked, this, [this]() {
        stepSamplePlayer(-1);
    });
    connect(sample_player_panel_->playButton(), &QToolButton::clicked, this, [this]() { toggleSelectedPreview(); });
    connect(sample_player_panel_->stopButton(), &QToolButton::clicked, this, [this]() {
        player_stop_requested_ = true;
        if (preview_controller_) {
            preview_controller_->stop();
        }
    });
    connect(sample_player_panel_->nextButton(), &QToolButton::clicked, this, [this]() {
        stepSamplePlayer(1);
    });
    connect(source_table_, &QTableView::doubleClicked, this, [this]() {
        const auto groupKey = selectedSourceGroupKey();
        if (!groupKey.isEmpty()) {
            emit openProjectRequested(groupKey);
        }
    });
    connect(source_table_, &QTableView::customContextMenuRequested, this, [this](const QPoint& position) {
        const auto index = source_table_->indexAt(position);
        if (!index.isValid()) {
            return;
        }
        source_table_->setCurrentIndex(index);
        const auto* row = source_model_.rowAt(index.row());
        if (!row) {
            return;
        }
        const auto groupKey = text(row->group_key);
        if (groupKey.isEmpty()) {
            return;
        }

        QMenu menu(this);
        auto* viewAction = menu.addAction(QStringLiteral("View Project"));
        viewAction->setEnabled(!session_atlas::demo::enabled);
        menu.addSeparator();
        auto* openAction = menu.addAction(QStringLiteral("Open in FL Studio"));
        auto* revealAction = menu.addAction(QStringLiteral("Reveal in Explorer"));
        menu.addSeparator();
        auto* copyPathAction = menu.addAction(QStringLiteral("Copy Project Path"));
        auto* copyNameAction = menu.addAction(QStringLiteral("Copy Project Name"));
        auto* copyKeyAction = menu.addAction(QStringLiteral("Copy Group Key"));
        const auto selected = menu.exec(source_table_->viewport()->mapToGlobal(position));
        if (selected == viewAction) {
            emit viewProjectRequested(groupKey);
        } else if (selected == openAction) {
            emit openProjectRequested(groupKey);
        } else if (selected == revealAction) {
            emit revealProjectRequested(groupKey);
        } else if (selected == copyPathAction) {
            QGuiApplication::clipboard()->setText(text(row->path));
        } else if (selected == copyNameAction) {
            QGuiApplication::clipboard()->setText(text(row->group_name));
        } else if (selected == copyKeyAction) {
            QGuiApplication::clipboard()->setText(groupKey);
        }
    });
    connect(sample_table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        updateSampleActions();
        updateSamplePlayer();
        emit sampleSelected(selectedSamplePath());
        emit selectionChanged();
    });
    connect(sample_content_view_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        updateSampleActions();
        updateSamplePlayer();
        emit sampleSelected(selectedSamplePath());
        emit selectionChanged();
    });
    connect(sample_content_view_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        waveform_prefetch_timer_.start();
    });
    connect(sample_table_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        waveform_prefetch_timer_.start();
    });
    connect(sample_delegate_, &SampleCardDelegate::previewClicked, this, [this](int row, double startRatio) {
        const auto modelIndex = sample_model_.index(row, 0);
        if (modelIndex.isValid() && sample_content_view_) {
            sample_content_view_->setCurrentIndex(modelIndex);
        }
        const auto* item = sample_model_.rowAt(row);
        if (!item) {
            return;
        }
        const auto path = !item->resolved_path.empty() ? text(item->resolved_path) : text(item->sample_path);
        emit samplePreviewRequested(QStringLiteral("sample:%1").arg(path), path, startRatio);
    });
    connect(sample_delegate_, &SampleCardDelegate::detailsClicked, this, [this](int row) {
        const auto modelIndex = sample_model_.index(row, 0);
        if (modelIndex.isValid() && sample_content_view_) {
            sample_content_view_->setCurrentIndex(modelIndex);
        }
        if (const auto* item = sample_model_.rowAt(row)) {
            SampleDetailDialog dialog(*item, this);
            dialog.exec();
        }
    });
    connect(source_table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this]() {
        updateSourceActions();
        emit selectionChanged();
    });

    refreshSampleSortIndicator();
    updateViewModeChrome();
    updateSamplePlayer();
}

// -=-=- refresh and query helpers -=-=-

void SamplesView::scheduleRefresh() {
    refresh_timer_.start();
}

void SamplesView::refreshNow() {
    refresh_timer_.stop();
    leaveSimilarityMode();
    emit refreshRequested();
}

void SamplesView::refreshSampleSortIndicator() {
    if (!sample_table_ || !sample_table_->horizontalHeader() || !sort_combo_) {
        return;
    }

    auto* header = sample_table_->horizontalHeader();
    if (sample_model_.similarityMode()) {
        header->setSortIndicatorShown(true);
        header->setSortIndicator(SampleTableModel::SampleColumn, Qt::DescendingOrder);
        return;
    }
    const auto sortKey = sort_combo_->currentData().toString();
    const auto column = sampleSortColumnForKey(sortKey);
    header->setSortIndicatorShown(column >= 0);
    if (column >= 0) {
        header->setSortIndicator(column, descending_check_ && descending_check_->isChecked() ? Qt::DescendingOrder : Qt::AscendingOrder);
    }
}

void SamplesView::sortSamplesFromHeader(int column) {
    if (!sort_combo_ || !descending_check_) {
        return;
    }

    if (sample_model_.similarityMode()) {
        auto* header = sample_table_->horizontalHeader();
        const auto order = header->sortIndicatorSection() == column && header->sortIndicatorOrder() == Qt::DescendingOrder
                               ? Qt::AscendingOrder
                               : Qt::DescendingOrder;
        sample_model_.sort(column, order);
        header->setSortIndicator(column, order);
        return;
    }

    const auto sortKey = sampleSortKeyForColumn(column);
    const auto sortIndex = sort_combo_->findData(sortKey);
    if (sortKey.isEmpty() || sortIndex < 0) {
        return;
    }

    const bool sameSort = sort_combo_->currentData().toString() == sortKey;
    const QSignalBlocker sortBlocker(sort_combo_);
    const QSignalBlocker descendingBlocker(descending_check_);
    sort_combo_->setCurrentIndex(sortIndex);
    descending_check_->setChecked(sameSort ? !descending_check_->isChecked() : false);
    refreshSampleSortIndicator();
    refreshNow();
}

// -=-=- sample player transport and playback control -=-=-

void SamplesView::updateSamplePlayer() {
    const auto rowIndex = selectedSampleModelRow();
    const auto* row = sample_model_.rowAt(rowIndex);
    const bool valid = row && player_waveform_;
    const auto path = valid ? (!row->resolved_path.empty() ? text(row->resolved_path) : text(row->sample_path)) : QString();
    const auto previewId = path.isEmpty() ? QString() : QStringLiteral("sample:%1").arg(path);

    if (sample_player_panel_) {
        sample_player_panel_->setTitle(valid ? fileNameHint(path.isEmpty() ? text(row->sample_path) : path) : QStringLiteral("No sample selected"));
    }
    if (player_waveform_) {
        ui::setSamplePlayerWaveformSample(player_waveform_, previewId, path);
        if (preview_controller_ && !previewId.isEmpty()) {
            preview_controller_->requestSampleWaveform(previewId, path, true);
        }
    }

    if (valid && preview_controller_) {
        if (const auto* waveform = preview_controller_->sampleWaveformDetail(previewId); waveform && waveform->duration_ms > 0.0f) {
            sample_model_.setDurationMs(path, waveform->duration_ms);
        }
    }
    updateSamplePlayerTransport();
}

void SamplesView::updateSamplePlayerTransport() {
    const auto rowIndex = selectedSampleModelRow();
    const auto* row = sample_model_.rowAt(rowIndex);
    const bool valid = row && player_waveform_ && !ui::samplePlayerWaveformPreviewId(player_waveform_).isEmpty();
    const auto* waveform = valid && preview_controller_ ? preview_controller_->sampleWaveformDetail(ui::samplePlayerWaveformPreviewId(player_waveform_)) : nullptr;
    const double durationMs = waveform && waveform->duration_ms > 0.0f
                                  ? static_cast<double>(waveform->duration_ms)
                                  : valid && row->duration_ms ? *row->duration_ms : 0.0;
    const bool active = valid && preview_controller_ && preview_controller_->isPlaying(ui::samplePlayerWaveformPreviewId(player_waveform_));
    const double elapsedMs = active && durationMs > 0.0 ? durationMs * std::clamp(preview_controller_->progress(), 0.0, 1.0) : 0.0;

    if (sample_player_panel_) {
        if (!valid) {
            sample_player_panel_->setMeta(QStringLiteral("Length --:--"));
        } else {
            QStringList details;
            details.push_back(session_atlas::ui::countText(row->reference_count, QStringLiteral("ref"), QStringLiteral("refs")));
            details.push_back(session_atlas::ui::countText(row->project_families, QStringLiteral("project"), QStringLiteral("projects")));
            if (!row->key_signatures.empty()) {
                const auto keys = text(row->key_signatures);
                details.push_back(QStringLiteral("Key %1").arg(keys.size() > 52 ? keys.left(49) + QStringLiteral("...") : keys));
            }
            if (row->tempo_min_bpm) {
                details.push_back(QStringLiteral("Tempo %1 BPM").arg(*row->tempo_min_bpm, 0, 'f', 1));
            }
            details.push_back(QStringLiteral("Length %1").arg(ui::browserPlayerClockText(durationMs)));
            sample_player_panel_->setMeta(details.join(QStringLiteral(" | ")));
        }
    }
    if (sample_player_panel_) {
        sample_player_panel_->setTime(QStringLiteral("%1 / %2").arg(ui::browserPlayerClockText(elapsedMs), ui::browserPlayerClockText(durationMs)));
        sample_player_panel_->setTransportState(valid,
                                                active,
                                                preview_controller_ && !preview_controller_->activeId().isEmpty(),
                                                sample_model_.rowCount() > 1);
    }
    if (player_waveform_) {
        player_waveform_->update();
    }
}

void SamplesView::updateViewModeChrome() {
    const bool contentMode = sample_stack_ && sample_content_view_ && sample_stack_->currentWidget() == sample_content_view_;
    if (sample_player_panel_) {
        sample_player_panel_->setVisible(!contentMode);
    }
}

void SamplesView::playSampleRow(int row, double startRatio) {
    const auto* item = sample_model_.rowAt(row);
    if (!item) {
        return;
    }
    const auto modelIndex = sample_model_.index(row, 0);
    if (sample_table_) {
        sample_table_->setCurrentIndex(modelIndex);
    }
    if (sample_content_view_) {
        sample_content_view_->setCurrentIndex(modelIndex);
    }
    const auto path = !item->resolved_path.empty() ? text(item->resolved_path) : text(item->sample_path);
    if (path.isEmpty()) {
        return;
    }
    player_stop_requested_ = false;
    player_history_.remember(row);
    emit samplePreviewRequested(QStringLiteral("sample:%1").arg(path), path, startRatio);
    updateSamplePlayer();
}

void SamplesView::playSelectedSample(double startRatio) {
    playSampleRow(selectedSampleModelRow(), startRatio);
}

bool SamplesView::toggleSelectedPreview() {
    if (selectedSampleModelRow() < 0) {
        return false;
    }
    if (preview_controller_ && player_waveform_ && preview_controller_->isPlaying(ui::samplePlayerWaveformPreviewId(player_waveform_))) {
        player_stop_requested_ = true;
        preview_controller_->stop();
    } else {
        playSelectedSample();
    }
    return true;
}

void SamplesView::stepSamplePlayer(int direction) {
    const auto row = nextSampleRow(direction);
    if (row >= 0) {
        playSampleRow(row);
    }
}

int SamplesView::nextSampleRow(int direction) {
    const int rows = sample_model_.rowCount();
    if (rows <= 0) {
        return -1;
    }
    const int current = std::max(0, selectedSampleModelRow());
    return player_history_.stepRow(current, rows, direction, sample_player_panel_ && sample_player_panel_->shuffleEnabled());
}

std::size_t SamplesView::resultLimit() const {
    if (session_atlas::demo::enabled) {
        return session_atlas::demo::sample_limit;
    }
    if (!result_limit_combo_) {
        return 2500;
    }
    return static_cast<std::size_t>(std::max(1, result_limit_combo_->currentData().toInt()));
}

int SamplesView::selectedSampleModelRow() const {
    // check which view is active first - both table and grid have separate selection models
    if (sample_stack_ && sample_stack_->currentIndex() == 1 && sample_content_view_) {
        const auto current = sample_content_view_->currentIndex();
        if (current.isValid()) {
            return current.row();
        }
    }
    if (sample_table_) {
        const auto current = sample_table_->currentIndex();
        if (current.isValid()) {
            return current.row();
        }
        // selection without a current index (UI Automation, screen readers)
        const auto selected = sample_table_->selectionModel() ? sample_table_->selectionModel()->selectedRows() : QModelIndexList{};
        if (!selected.isEmpty()) {
            return selected.front().row();
        }
    }
    return -1;
}

std::string SamplesView::selectedData(const QComboBox* combo) const {
    if (!combo) {
        return {};
    }
    return combo->currentData().toString().toStdString();
}

std::optional<std::size_t> SamplesView::optionalSize(const QComboBox* combo) const {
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

std::optional<double> SamplesView::optionalDouble(const QComboBox* combo) const {
    const auto valueText = session_atlas::ui::comboFilterText(combo);
    if (valueText.isEmpty()) {
        return std::nullopt;
    }
    bool ok = false;
    const auto value = valueText.toDouble(&ok);
    return ok ? std::optional<double>(value) : std::nullopt;
}

void SamplesView::updateSampleActions() {
    similar_button_->setEnabled(selectedSampleModelRow() >= 0);
    reveal_sample_button_->setEnabled(!selectedSampleRevealPath().isEmpty());
}

void SamplesView::findSelectedSimilar() {
    const auto* row = sample_model_.rowAt(selectedSampleModelRow());
    if (!row || row->sample_key.empty()) {
        return;
    }
    findSimilarTo(text(row->sample_key), fileNameHint(text(row->sample_path)));
}

void SamplesView::findSimilarTo(const QString& sampleKey, const QString& sampleName) {
    pending_similarity_source_ = sampleName;
    if (similarity_bar_) {
        similarity_bar_->setVisible(true);
    }
    if (similarity_label_) {
        similarity_label_->setText(QStringLiteral("Finding samples related to %1...").arg(pending_similarity_source_));
    }
    emit similarityRequested(sampleKey);
}

void SamplesView::leaveSimilarityMode() {
    pending_similarity_source_.clear();
    sample_model_.setSimilarityMode(false);
    setPrimaryColumn(sample_table_, SampleTableModel::SampleColumn);
    if (similarity_bar_) {
        similarity_bar_->setVisible(false);
    }
    refreshSampleSortIndicator();
}

void SamplesView::updateSourceActions() {
    const auto selected = hasSourceSelection();
    open_project_button_->setEnabled(selected);
    reveal_project_button_->setEnabled(selected);
}

// -=-=- preview repaint, row matching, and waveform prefetch -=-=-

void SamplesView::repaintPreview() {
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
        repaintSampleContentRow(active_preview_row_);
        if (sample_table_ && sample_table_->viewport()) {
            sample_table_->viewport()->update();
        }
        active_preview_id_ = activeId;
        active_preview_row_ = findVisibleSamplePreviewRow(active_preview_id_);
    }
    repaintSampleContentRow(active_preview_row_);
    updateSamplePlayerTransport();

    const bool selectedSampleEnded = activeId.isEmpty()
                                     && player_waveform_
                                     && !ui::samplePlayerWaveformPreviewId(player_waveform_).isEmpty()
                                     && previousPlayerId == ui::samplePlayerWaveformPreviewId(player_waveform_)
                                     && previousPlayerProgress >= 0.995
                                     && !player_stop_requested_;
    if (selectedSampleEnded && sample_player_panel_ && sample_player_panel_->repeatEnabled()) {
        // singleShot(0) defers to the event loop so we don't re-enter playback during this signal handler
        QTimer::singleShot(0, this, [this]() {
            playSelectedSample();
        });
    } else if (selectedSampleEnded && sample_player_panel_ && sample_player_panel_->shuffleEnabled()) {
        QTimer::singleShot(0, this, [this]() {
            stepSamplePlayer(1);
        });
    }
    if (activeId.isEmpty()) {
        player_stop_requested_ = false;
        player_last_progress_ = 0.0;
    }
}

void SamplesView::repaintSamplePreviewId(const QString& previewId) {
    if (!sample_content_view_ || !sample_content_view_->viewport()) {
        return;
    }
    if (previewId.isEmpty()) {
        sample_content_view_->viewport()->update();
        return;
    }
    if (preview_controller_) {
        if (const auto* waveform = preview_controller_->sampleWaveformDetail(previewId); waveform && waveform->duration_ms > 0.0f) {
            sample_model_.setDurationMs(previewId.mid(QStringLiteral("sample:").size()), waveform->duration_ms);
        }
    }
    if (player_waveform_ && ui::samplePlayerWaveformPreviewId(player_waveform_) == previewId) {
        updateSamplePlayerTransport();
    }
    repaintSampleContentRow(findVisibleSamplePreviewRow(previewId));
}

void SamplesView::repaintSampleContentRow(int row) {
    if (!sample_content_view_ || !sample_content_view_->viewport() || row < 0) {
        return;
    }
    const auto rect = sample_content_view_->visualRect(sample_model_.index(row, 0));
    if (rect.isValid()) {
        // +-4 = include selection glow shadow outside the item rect, remove it and glow gets clipped
        sample_content_view_->viewport()->update(rect.adjusted(-4, -4, 4, 4));
    } else {
        // batched icon layout can lag one tick
        sample_content_view_->viewport()->update();
    }
}

int SamplesView::findVisibleSamplePreviewRow(const QString& previewId) const {
    if (previewId.isEmpty()) {
        return -1;
    }

    const int rowCount = sample_model_.rowCount();
    for (int row = 0; row < rowCount; ++row) {
        if (samplePreviewRowMatches(row, previewId)) {
            return row;
        }
    }
    return -1;
}

bool SamplesView::samplePreviewRowMatches(int row, const QString& previewId) const {
    return row >= 0 && samplePreviewIdForRow(row) == previewId;
}

QString SamplesView::samplePreviewIdForRow(int row) const {
    const auto* item = sample_model_.rowAt(row);
    if (!item) {
        return {};
    }
    const auto path = !item->resolved_path.empty() ? text(item->resolved_path) : text(item->sample_path);
    return path.isEmpty() ? QString() : QStringLiteral("sample:%1").arg(path);
}

void SamplesView::prefetchVisibleWaveforms() {
    if (!preview_controller_ || !sample_stack_) {
        return;
    }

    VisibleGridRows range;
    if (sample_stack_->currentWidget() == sample_content_view_) {
        range = visibleGridRows(sample_content_view_, sample_model_.rowCount(), 240);
    } else if (sample_stack_->currentWidget() == sample_table_) {
        range = visibleTableRows(sample_table_, sample_model_.rowCount(), 8);
    }
    if (range.last < range.first) {
        return;
    }

    int requested = 0;
    for (int row = range.first; row <= range.last; ++row) {
        const auto* item = sample_model_.rowAt(row);
        if (!item) {
            continue;
        }

        const auto path = !item->resolved_path.empty() ? text(item->resolved_path) : text(item->sample_path);
        if (path.isEmpty()) {
            continue;
        }

        // cap at 48: huge scroll jumps would otherwise queue hundreds of waveforms and choke the workers
        if (preview_controller_->requestSampleWaveform(QStringLiteral("sample:%1").arg(path), path)
            && ++requested >= 48) {
            break;
        }
    }
}

void SamplesView::updateFilterSuggestions(const std::vector<catalog::SampleRow>& rows) {
    QHash<QString, int> searchCounts;
    QHash<QString, int> extensionCounts;
    QHash<QString, int> minProjectCounts;
    QHash<QString, int> keyCounts;
    QHash<QString, int> tempoCounts;
    addMinProjectPresets(minProjectCounts);
    addTempoPresets(tempoCounts);

    for (const auto& row : rows) {
        const auto samplePath = text(row.sample_path);
        const auto resolvedPath = text(row.resolved_path);
        const auto fileName = fileNameHint(samplePath);
        session_atlas::ui::addSuggestion(searchCounts, fileName, static_cast<int>(std::max<std::size_t>(1, row.reference_count)));
        if (!resolvedPath.isEmpty()) {
            session_atlas::ui::addSuggestion(searchCounts, fileNameHint(resolvedPath), 1);
        }
        const auto suffix = QFileInfo(fileName).suffix().toLower();
        if (!suffix.isEmpty()) {
            session_atlas::ui::addSuggestion(extensionCounts, suffix, static_cast<int>(std::max<std::size_t>(1, row.reference_count)));
        }
        if (row.project_families > 0) {
            session_atlas::ui::addSuggestion(minProjectCounts, QString::number(static_cast<qulonglong>(row.project_families)));
        }
        for (const auto& key : text(row.key_signatures).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            session_atlas::ui::addSuggestion(keyCounts, key.trimmed());
        }
        if (row.tempo_min_bpm) {
            session_atlas::ui::addSuggestion(tempoCounts, QString::number(static_cast<int>(std::lround(*row.tempo_min_bpm))));
        }
        if (row.tempo_max_bpm) {
            session_atlas::ui::addSuggestion(tempoCounts, QString::number(static_cast<int>(std::lround(*row.tempo_max_bpm))));
        }
    }

    session_atlas::ui::setComboSuggestions(search_combo_, searchCounts, 180);
    session_atlas::ui::setComboSuggestions(extension_combo_, extensionCounts, 80);
    session_atlas::ui::setComboSuggestions(min_projects_combo_, minProjectCounts, 80);
    session_atlas::ui::setComboSuggestions(key_combo_, keyCounts, 96);
    session_atlas::ui::setComboSuggestions(tempo_min_combo_, tempoCounts, 80);
    session_atlas::ui::setComboSuggestions(tempo_max_combo_, tempoCounts, 80);
}
