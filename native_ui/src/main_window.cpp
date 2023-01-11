#include "main_window.h"

#include "app_icons.h"
#include "app_settings.h"
#include "app_theme.h"
#include "analytics_view.h"
#include "catalog_view.h"
#include "crash_reporter.h"
#include "demo_limits.h"
#include "flp_repair.h"
#include "health_view.h"
#include "license_manager.h"
#include "midi_pattern_detail_dialog.h"
#include "midi_patterns_view.h"
#include "playlist_preview_view.h"
#include "scan_errors_view.h"
#include "sample_search_folders_dialog.h"
#include "samples_view.h"
#include "ui_primitives.h"
#include "update_logic.h"
#include "update_manager.h"
#include "catalog_actions.h"

#include <QAction>
#include <QActionGroup>
#include <QAbstractButton>
#include <QApplication>
#include <QBasicTimer>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFileInfoList>
#include <QFormLayout>
#include <QFrame>
#include <QIcon>
#include <QKeyEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPlainTextEdit>
#include <QHash>
#include <QPushButton>
#include <QShortcut>
#include <QShowEvent>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QSysInfo>
#include <QTextStream>
#include <QTextEdit>
#include <QTimer>
#include <QTimerEvent>
#include <QUrl>
#include <QUrlQuery>
#include <QVector>
#include <chrono>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

namespace catalog = session_atlas::catalog;

namespace {

#ifndef SESSION_ATLAS_UPDATE_API_URL
#define SESSION_ATLAS_UPDATE_API_URL "https://session-atlas-delivery.session-atlas.workers.dev/update/latest"
#endif

constexpr int kCatalogPage = 0;
constexpr int kProjectPage = 1;
constexpr int kSamplesPage = 2;
constexpr int kMidiPatternsPage = 3;
constexpr int kAnalyticsPage = 4;
constexpr int kHealthPage = 5;
constexpr int kScanErrorsPage = 6;
constexpr int kPageCount = 7;

constexpr std::array<const char*, kPageCount> kNavLabels = {{
    "Catalog",
    "Project View",
    "Samples",
    "MIDI Patterns",
    "Analytics",
    "Health",
    "Scan Errors",
}};

class SidebarNavDelegate final : public QStyledItemDelegate {
public:
    explicit SidebarNavDelegate(QListWidget* list)
        : QStyledItemDelegate(list), list_(list), hover_amounts_(list ? list->count() : 0, 0.0) {
        if (list_ && list_->viewport()) {
            list_->setMouseTracking(true);
            list_->viewport()->setMouseTracking(true);
            list_->viewport()->installEventFilter(this);
        }
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        auto size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(36);
        return size;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);

        const auto row = index.row();
        const double hover = (row >= 0 && row < hover_amounts_.size()) ? hover_amounts_[row] : 0.0;
        const bool selected = opt.state & QStyle::State_Selected;
        const bool enabled = opt.state & QStyle::State_Enabled;
        const QRectF rowRect = opt.rect.adjusted(4, 2, -4, -2);
        const qreal radius = app_theme::metrics::radiusControl;
        const auto scaledAlpha = [](int alpha, double amount = 1.0) {
            return std::clamp(static_cast<int>(alpha * amount * app_theme::aero::strength), 0, 255);
        };
        auto alphaColor = [](QColor color, int alpha) {
            color.setAlpha(alpha);
            return color;
        };

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(Qt::NoPen);
        Q_UNUSED(scaledAlpha);
        Q_UNUSED(alphaColor);

        // Flat states: a filled row when selected, a fading wash on hover
        if (selected) {
            painter->setBrush(app_theme::color(app_theme::ColorRole::Glass));
            painter->drawRoundedRect(rowRect, radius, radius);
        } else if (hover > 0.001) {
            QColor wash = app_theme::color(app_theme::ColorRole::GlassHover);
            wash.setAlpha(static_cast<int>(150 * hover));
            painter->setBrush(wash);
            painter->drawRoundedRect(rowRect, radius, radius);
        }

        auto textColor = enabled ? app_theme::color(app_theme::ColorRole::TextSecondary)
                                 : app_theme::color(app_theme::ColorRole::TextMuted);
        if (selected) {
            textColor = app_theme::color(app_theme::ColorRole::TextPrimary);
        } else if (hover > 0.001) {
            textColor = app_theme::mix(textColor, app_theme::color(app_theme::ColorRole::TextPrimary), hover);
        }
        if (!enabled) {
            textColor.setAlpha(135);
        }

        static constexpr std::array<app_icons::Icon, kPageCount> icons = {{
            app_icons::Icon::Catalog,
            app_icons::Icon::Project,
            app_icons::Icon::Samples,
            app_icons::Icon::Midi,
            app_icons::Icon::Analytics,
            app_icons::Icon::Health,
            app_icons::Icon::ScanErrors,
        }};
        if (row >= 0 && row < kPageCount) {
            const QColor iconColor = selected ? app_theme::accent() : textColor;
            app_icons::paint(*painter, icons[static_cast<std::size_t>(row)], QRectF(rowRect.left() + 12.0, rowRect.center().y() - 8.0, 16.0, 16.0), iconColor);
        }
        painter->setFont(opt.font);
        painter->setPen(textColor);
        painter->drawText(rowRect.adjusted(38, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, opt.text);
        painter->restore();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (!list_ || watched != list_->viewport()) {
            return QStyledItemDelegate::eventFilter(watched, event);
        }

        if (event->type() == QEvent::MouseMove) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            cursor_pos_ = mouse->position();
            setHoverRow(list_->indexAt(mouse->pos()).row());
            updateRow(hover_row_);
        } else if (event->type() == QEvent::Leave) {
            setHoverRow(-1);
        }
        return QStyledItemDelegate::eventFilter(watched, event);
    }

    void timerEvent(QTimerEvent* event) override {
        if (event->timerId() != hover_timer_.timerId()) {
            QStyledItemDelegate::timerEvent(event);
            return;
        }

        const qint64 elapsed = hover_clock_.isValid() ? hover_clock_.restart() : app_theme::aero::navHoverFrameMs;
        const double dt = std::clamp(elapsed / 1000.0, 0.001, 0.050);
        const double step = 1.0 - std::pow(app_theme::aero::navHoverFadeDecay, dt);
        bool active = false;
        for (int row = 0; row < hover_amounts_.size(); ++row) {
            const double target = row == hover_row_ ? 1.0 : 0.0;
            const double next = hover_amounts_[row] + (target - hover_amounts_[row]) * step;
            if (std::abs(next - hover_amounts_[row]) > 0.001) {
                hover_amounts_[row] = next;
                active = true;
                updateRow(row);
            } else {
                hover_amounts_[row] = target;
            }
        }
        if (!active) {
            hover_timer_.stop();
        }
    }

private:
    void setHoverRow(int row) {
        if (hover_row_ == row) {
            return;
        }
        hover_row_ = row;
        startHoverTimer();
    }

    void startHoverTimer() {
        if (!hover_clock_.isValid()) {
            hover_clock_.start();
        }
        if (!hover_timer_.isActive()) {
            hover_clock_.restart();
            hover_timer_.start(app_theme::aero::navHoverFrameMs, this);
        }
    }

    void updateRow(int row) const {
        if (!list_ || row < 0) {
            return;
        }
        const auto index = list_->model() ? list_->model()->index(row, 0) : QModelIndex{};
        if (index.isValid()) {
            // tiny list, repaint row instead of managing per-item widgets
            list_->viewport()->update(list_->visualRect(index).adjusted(-2, -2, 2, 2));
        }
    }

    QListWidget* list_ = nullptr;
    mutable QPointF cursor_pos_;
    QVector<double> hover_amounts_;
    QElapsedTimer hover_clock_;
    QBasicTimer hover_timer_;
    int hover_row_ = -1;
};

QString elapsedText(qint64 elapsedMs) {
    const auto totalSeconds = elapsedMs / 1000;
    const auto minutes = totalSeconds / 60;
    const auto seconds = totalSeconds % 60;
    if (minutes <= 0) {
        return QStringLiteral("%1s").arg(seconds);
    }
    return QStringLiteral("%1m %2s").arg(minutes).arg(seconds, 2, 10, QLatin1Char('0'));
}

QString diagnosticsStamp() {
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));
}

QString defaultDiagnosticsPath() {
    auto base = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (base.isEmpty()) {
        base = QDir::homePath();
    }
    return QDir(base).filePath(QStringLiteral("SessionAtlasDiagnostics_%1.txt").arg(diagnosticsStamp()));
}

QString licenseDateText(const QDateTime& value) {
    if (!value.isValid()) {
        return QStringLiteral("Unknown");
    }
    return value.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}

QString safeLicenseText(const QString& value, const QString& fallback = QStringLiteral("Unknown")) {
    return value.trimmed().isEmpty() ? fallback : value.trimmed();
}

bool isWebUrl(const QUrl& url) {
    const auto scheme = url.scheme().toLower();
    return url.isValid() && !url.isEmpty() && scheme == QStringLiteral("https");
}

void appendRecentFiles(QTextStream& stream, const QString& title, const QString& folder, const QStringList& patterns, int limit = 8) {
    stream << "\n[" << title << "]\n";
    if (folder.isEmpty() || !QFileInfo::exists(folder)) {
        stream << "folder unavailable: " << folder << "\n";
        return;
    }
    QDir dir(folder);
    const auto entries = dir.entryInfoList(patterns, QDir::Files | QDir::Readable, QDir::Time);
    if (entries.isEmpty()) {
        stream << "none\n";
        return;
    }
    const auto count = std::min(limit, static_cast<int>(entries.size()));
    for (int index = 0; index < count; ++index) {
        const auto& entry = entries[index];
        stream << entry.lastModified().toString(Qt::ISODate) << "  "
               << entry.size() << " bytes  "
               << entry.absoluteFilePath() << "\n";
    }
}

class ReadableProgressBar : public QProgressBar {
public:
    using QProgressBar::QProgressBar;

    ~ReadableProgressBar() override { busy_timer_.stop(); }

protected:
    void timerEvent(QTimerEvent* e) override {
        if (e->timerId() == busy_timer_.timerId()) {
            update();
        } else {
            QProgressBar::timerEvent(e);
        }
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);

        const QRectF outer = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const auto radius = app_theme::metrics::radiusControl;
        painter.setPen(app_theme::color(app_theme::ColorRole::Border));
        painter.setBrush(app_theme::mix(app_theme::color(app_theme::ColorRole::Background),
                                        app_theme::color(app_theme::ColorRole::TableBase),
                                        0.45));
        painter.drawRoundedRect(outer, radius, radius);

        const auto minValue = minimum();
        const auto maxValue = maximum();
        double ratio = 0.0;
        if (maxValue > minValue) {
            ratio = std::clamp(static_cast<double>(value() - minValue) / static_cast<double>(maxValue - minValue), 0.0, 1.0);
        }

        const QRectF inner = outer.adjusted(1.0, 1.0, -1.0, -1.0);
        if (maxValue <= minValue) {
            // busy/indeterminate: animated sliding chunk
            if (!busy_timer_.isActive()) {
                busy_timer_.start(16, this);
            }
            const auto now = std::chrono::steady_clock::now();
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
            const double phase = (ms % 1400) / 1400.0;
            const double chunkRatio = 0.3;
            const double pos = phase * (1.0 + chunkRatio) - chunkRatio;
            QRectF busyChunk = inner;
            busyChunk.setX(inner.x() + inner.width() * pos);
            busyChunk.setWidth(inner.width() * chunkRatio);
            busyChunk = busyChunk.intersected(inner);
            if (busyChunk.width() > 0.5) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(app_theme::color(app_theme::ColorRole::Success));
                painter.drawRoundedRect(busyChunk, radius - 1, radius - 1);
            }
            if (!isTextVisible() || text().isEmpty()) {
                return;
            }
            const QRect textRect = rect().adjusted(8, 0, -8, 0);
            painter.setPen(app_theme::color(app_theme::ColorRole::TextSecondary));
            painter.drawText(textRect, Qt::AlignCenter, text());
            return;
        }
        // determinate: stop the busy animation timer
        busy_timer_.stop();
        QRectF chunk = inner;
        chunk.setWidth(inner.width() * ratio);
        if (chunk.width() > 0.5) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(app_theme::color(app_theme::ColorRole::Success));
            painter.drawRoundedRect(chunk, radius - 1, radius - 1);
        }

        if (!isTextVisible() || text().isEmpty()) {
            return;
        }

        const QRect textRect = rect().adjusted(8, 0, -8, 0);
        painter.setClipRect(rect());
        painter.setPen(app_theme::color(app_theme::ColorRole::TextSecondary));
        painter.drawText(textRect, Qt::AlignCenter, text());

        if (chunk.width() > 0.5) {
            painter.setClipRect(chunk.toAlignedRect());
            painter.setPen(app_theme::color(app_theme::ColorRole::Background));
            painter.drawText(textRect, Qt::AlignCenter, text());
            painter.setClipping(false);
        }
    }

private:
    QBasicTimer busy_timer_;
};

}

// -=-=- MainWindow: constructor, menu bar, page stack, job panel, navigation -=-=-

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    updates_ = new UpdateManager(this);
    buildUi();
    connectSignals();
    qApp->installEventFilter(this);
    restoreSettings();
    updateActions();
    preview_busy_timer_.setInterval(30);
    connect(&preview_busy_timer_, &QTimer::timeout, this, [this]() {
        if (!progress_bar_ || !preview_loading_active_) {
            return;
        }
        if (progress_bar_->maximum() <= progress_bar_->minimum()) {
            progress_bar_->update();
        } else {
            const int current = progress_bar_->value();
            if (current < preview_progress_target_) {
                progress_bar_->setValue(current + 1);
            }
        }
    });
    QTimer::singleShot(0, this, &MainWindow::showPreviousCrashReportNotice);
    QTimer::singleShot(800, this, &MainWindow::checkForUpdatesOnce);
}

// -=-=- catalog and page refresh slots -=-=-

void MainWindow::createCatalog() {
    createCatalogFromDialog();
}

void MainWindow::chooseCatalog() {
    openCatalogFromDialog();
}

void MainWindow::chooseScanFolder() {
    if (!ensureCatalogForScan()) {
        return;
    }

    const auto folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Scan FL Studio project folder"));
    if (folder.isEmpty()) {
        return;
    }

    const auto recursive = QMessageBox::question(this, QStringLiteral("Scan recursively?"), QStringLiteral("Scan subfolders too?"), QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) == QMessageBox::Yes;
    controller_.startScan(folder, recursive);
}

void MainWindow::refreshCurrentPage() {
    if (!page_stack_) {
        return;
    }
    const auto current = page_stack_->currentWidget();
    if (current == analytics_view_) {
        refreshAnalytics();
    } else if (current == midi_patterns_view_) {
        refreshMidiPatterns();
    } else if (current == playlist_preview_view_) {
        if (playlist_preview_view_->isVersionControlActive()) {
            playlist_preview_view_->refreshVersionControl();
        } else {
            refreshPlaylistPreview();
        }
    } else if (current == samples_view_) {
        refreshSamples();
    } else if (current == health_view_) {
        refreshHealthIssues();
    } else if (current == scan_errors_view_) {
        refreshScanErrors();
    } else {
        refreshProjects();
    }
}

void MainWindow::manageSampleSearchFolders() {
    SampleSearchFoldersDialog dialog(sample_search_folders_, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const auto folders = dialog.folders();
    if (folders == sample_search_folders_) {
        return;
    }
    try {
        controller_.setSampleSearchFolders(folders);
    } catch (const std::exception& error) {
        showError(QString::fromUtf8(error.what()));
        return;
    }
    sample_search_folders_ = folders;
    saveSettings();
    if (controller_.hasCatalog()) {
        controller_.refreshAllHealth();
    } else {
        status_label_->setText(QStringLiteral("Sample search folders saved. They will be indexed during Refresh Health."));
    }
}

void MainWindow::refreshAnalytics() {
    if (!analytics_view_) {
        return;
    }
    controller_.refreshAnalytics(analytics_view_->limit(), analytics_view_->tempoBucketSize());
}

void MainWindow::refreshMidiPatterns() {
    if (!midi_patterns_view_) {
        return;
    }
    controller_.refreshMidiPatterns(midi_patterns_view_->queryOptions());
}

void MainWindow::refreshPlaylistPreview() {
    if (session_atlas::demo::enabled) {
        status_label_->setText(QStringLiteral("Project View is disabled in this demo build."));
        return;
    }
    if (!playlist_preview_view_) {
        return;
    }
    const auto groupKey = selectedGroupKey();
    if (groupKey.isEmpty()) {
        playlist_preview_view_->setError(QStringLiteral("Select a project in the Catalog page first."));
        return;
    }
    requestProjectPreviewLoad(groupKey);
}

void MainWindow::showProjectView(const QString& groupKey) {
    if (session_atlas::demo::enabled) {
        status_label_->setText(QStringLiteral("Project View is disabled in this demo build."));
        return;
    }
    if (groupKey.isEmpty() || !playlist_preview_view_) {
        return;
    }
    active_project_group_key_ = groupKey;
    const bool changedPage = nav_list_ && nav_list_->currentRow() != kProjectPage;
    if (changedPage) {
        nav_list_->setCurrentRow(kProjectPage);
    }
    playlist_preview_view_->showDefaultProjectTab();
    if (!changedPage) {
        requestProjectPreviewLoad(groupKey);
    }
}

void MainWindow::showVersionControl(const QString& groupKey) {
    // version control is WIP, do not ship yet
    status_label_->setText(QStringLiteral("Version Control is coming soon."));
}

void MainWindow::refreshSamples() {
    if (!samples_view_) {
        return;
    }
    controller_.refreshSamples(samples_view_->queryOptions());
}

void MainWindow::loadSampleSources(const QString& samplePath) {
    controller_.loadSampleSources(samplePath);
}

void MainWindow::showMidiPatternDetails(std::int64_t patternRowId) {
    if (auto detail = controller_.cachedMidiPatternDetail(patternRowId)) {
        MidiPatternDetailDialog dialog(*detail, this);
        dialog.exec();
        return;
    }
    pending_midi_detail_dialogs_.insert(patternRowId);
    controller_.requestMidiPatternDetail(patternRowId);
    status_label_->setText(QStringLiteral("Loading MIDI pattern details..."));
}

void MainWindow::exportCatalogCsv() {
    exportCatalog(false);
}

void MainWindow::exportCatalogJson() {
    exportCatalog(true);
}

void MainWindow::refreshAllHealth() {
    controller_.refreshAllHealth();
}

void MainWindow::rescanChangedProjects() {
    controller_.rescanChangedProjects();
}

void MainWindow::pruneDeletedProjects() {
    const auto answer = QMessageBox::question(
        this,
        QStringLiteral("Prune deleted projects"),
        QStringLiteral("Remove catalog entries for project files that no longer exist on disk?"),
        QMessageBox::Yes | QMessageBox::Cancel,
        QMessageBox::Cancel);
    if (answer == QMessageBox::Yes) {
        controller_.pruneDeletedProjects();
    }
}

void MainWindow::optimizeDatabase() {
    controller_.optimizeDatabase();
}

void MainWindow::vacuumDatabase() {
    const auto answer = QMessageBox::question(
        this,
        QStringLiteral("Vacuum database"),
        QStringLiteral("Compact the catalog database now? This can take a little while for large catalogs."),
        QMessageBox::Yes | QMessageBox::Cancel,
        QMessageBox::Yes);
    if (answer == QMessageBox::Yes) {
        controller_.vacuumDatabase();
    }
}

void MainWindow::refreshProjects() {
    if (catalog_view_) {
        controller_.refreshProjects(catalog_view_->queryOptions());
    } else {
        controller_.refreshProjects();
    }
}

void MainWindow::refreshHealthIssues() {
    if (!health_view_) {
        return;
    }
    controller_.refreshHealthIssues(health_view_->queryOptions());
}

void MainWindow::refreshScanErrors() {
    if (!scan_errors_view_) {
        return;
    }
    controller_.refreshScanErrors(scan_errors_view_->limit());
}

void MainWindow::openSelectedProject() {
    controller_.openSelectedProject(selectedGroupKey());
}

void MainWindow::revealSelectedProject() {
    controller_.revealSelectedProject(selectedGroupKey());
}

void MainWindow::repairFlp() {
    const auto source = QFileDialog::getOpenFileName(this,
                                                     QStringLiteral("Repair corrupted FL Studio project"),
                                                     QString(),
                                                     QStringLiteral("FL Studio projects (*.flp);;All files (*.*)"));
    if (source.isEmpty()) {
        return;
    }
    repairFlpPath(source);
}

void MainWindow::repairFlps() {
    const auto sources = QFileDialog::getOpenFileNames(this,
                                                       QStringLiteral("Select corrupted FL Studio projects"),
                                                       QString(),
                                                       QStringLiteral("FL Studio projects (*.flp);;All files (*.*)"));
    repairFlpPaths(sources);
}

void MainWindow::repairFlpPaths(const QStringList& sources, const QStringList& scanErrors) {
    if (sources.isEmpty()) {
        return;
    }
    if (sources.size() == 1) {
        repairFlpPath(sources.front(), scanErrors.value(0));
        return;
    }

    QStringList uniqueSources;
    QHash<QString, QString> errorBySource;
    for (int index = 0; index < sources.size(); ++index) {
        const auto source = QDir::cleanPath(QFileInfo(sources[index]).absoluteFilePath());
        if (QFileInfo(source).suffix().compare(QStringLiteral("flp"), Qt::CaseInsensitive) != 0) {
            continue;
        }
        const auto key = source.toLower();
        if (!uniqueSources.contains(source, Qt::CaseInsensitive)) {
            uniqueSources.push_back(source);
        }
        if (!scanErrors.value(index).isEmpty()) {
            errorBySource.insert(key, scanErrors[index]);
        }
    }
    if (uniqueSources.isEmpty()) {
        QMessageBox::warning(this, QStringLiteral("Batch Repair FLPs"), QStringLiteral("The selection does not contain any FL Studio project files (*.flp)."));
        return;
    }
    if (uniqueSources.size() == 1) {
        repairFlpPath(uniqueSources.front(), errorBySource.value(uniqueSources.front().toLower()));
        return;
    }

    const auto outputFolder = QFileDialog::getExistingDirectory(this,
                                                                 QStringLiteral("Choose folder for repaired FLP copies"),
                                                                 QFileInfo(uniqueSources.front()).absolutePath());
    if (outputFolder.isEmpty()) {
        return;
    }

    const auto text = [](const std::string& value) {
        return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
    };
    QDir outputDir(outputFolder);
    QProgressDialog progress(QStringLiteral("Repairing FLP copies..."), QStringLiteral("Cancel"), 0, uniqueSources.size(), this);
    progress.setWindowTitle(QStringLiteral("Batch Repair FLPs"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);

    QStringList details;
    qulonglong bytesWritten = 0;
    int repairedCount = 0;
    int validCount = 0;
    int refusedCount = 0;
    int failedCount = 0;
    int processedCount = 0;
    for (const auto& source : uniqueSources) {
        progress.setLabelText(QStringLiteral("Inspecting %1 of %2:\n%3")
                                  .arg(processedCount + 1)
                                  .arg(uniqueSources.size())
                                  .arg(source));
        progress.setValue(processedCount);
        QApplication::processEvents();
        if (progress.wasCanceled()) {
            break;
        }

        const QFileInfo sourceInfo(source);
        auto output = outputDir.filePath(sourceInfo.completeBaseName() + QStringLiteral(" - repaired.flp"));
        for (int suffix = 2; QFileInfo::exists(output); ++suffix) {
            output = outputDir.filePath(sourceInfo.completeBaseName() + QStringLiteral(" - repaired %1.flp").arg(suffix));
        }
        const auto scanError = errorBySource.value(source.toLower());
        try {
            const auto repaired = session_atlas::flp::repair_file(source.toStdWString(), output.toStdWString());
            if (!repaired.ok) {
                ++refusedCount;
                details += QStringLiteral("[REFUSED] %1\n%2").arg(source, text(repaired.message));
            } else if (!repaired.changed) {
                ++validCount;
                details += QStringLiteral("[ALREADY VALID] %1\nNo output copy was needed.").arg(source);
            } else {
                ++repairedCount;
                bytesWritten += static_cast<qulonglong>(repaired.bytes_written);
                QString item = QStringLiteral("[REPAIRED] %1\nOutput: %2").arg(source, output);
                for (const auto& change : repaired.changes) {
                    item += QStringLiteral("\n- %1").arg(text(change));
                }
                details += item;
            }
        } catch (const std::exception& error) {
            ++failedCount;
            details += QStringLiteral("[FAILED] %1\n%2").arg(source, QString::fromUtf8(error.what()));
        }
        if (!scanError.isEmpty()) {
            details.last() += QStringLiteral("\nOriginal scan error: %1").arg(scanError);
        }
        ++processedCount;
    }
    progress.setValue(processedCount);

    const auto cancelledCount = uniqueSources.size() - processedCount;
    QString summary = QStringLiteral("Inspected %1 of %2 selected FLPs."
                                     "\n\nRepaired copies written: %3"
                                     "\nAlready structurally valid: %4"
                                     "\nRepair refused safely: %5"
                                     "\nFailed to inspect: %6"
                                     "\nCancelled before inspection: %7"
                                     "\nBytes written: %8"
                                     "\n\nOutput folder:\n%9"
                                     "\n\nRepaired projects were written as normal FLP files. Original projects were left untouched.")
                          .arg(processedCount)
                          .arg(uniqueSources.size())
                          .arg(repairedCount)
                          .arg(validCount)
                          .arg(refusedCount)
                          .arg(failedCount)
                          .arg(cancelledCount)
                          .arg(bytesWritten)
                          .arg(outputFolder);
    QMessageBox box((refusedCount || failedCount) ? QMessageBox::Warning : QMessageBox::Information,
                    QStringLiteral("Batch Repair FLPs"),
                    summary,
                    QMessageBox::Close,
                    this);
    if (!details.isEmpty()) {
        box.setDetailedText(details.join(QStringLiteral("\n\n")));
    }
    auto* revealButton = repairedCount > 0 ? box.addButton(QStringLiteral("Open Output Folder"), QMessageBox::ActionRole) : nullptr;
    box.exec();
    if (revealButton && box.clickedButton() == revealButton) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(outputFolder));
    }

    const auto status = QStringLiteral("Batch FLP repair: %1 repaired, %2 valid, %3 refused, %4 failed")
                            .arg(repairedCount)
                            .arg(validCount)
                            .arg(refusedCount)
                            .arg(failedCount);
    status_label_->setText(status);
}

// -=-=- FLP repair and batch repair logic -=-=-

void MainWindow::repairFlpPath(const QString& source, const QString& scanError) {
    const auto sourceInfo = QFileInfo(source);
    if (sourceInfo.suffix().compare(QStringLiteral("flp"), Qt::CaseInsensitive) != 0) {
        QMessageBox::warning(this,
                             QStringLiteral("Repair FLP"),
                             QStringLiteral("This repair flow only handles FL Studio project files (*.flp).\n\nSelected path:\n%1").arg(source));
        return;
    }
    auto defaultOutput = sourceInfo.dir().filePath(sourceInfo.completeBaseName() + QStringLiteral(" - repaired.flp"));
    for (int suffix = 2; QFileInfo::exists(defaultOutput); ++suffix) {
        defaultOutput = sourceInfo.dir().filePath(sourceInfo.completeBaseName() + QStringLiteral(" - repaired %1.flp").arg(suffix));
    }
    const auto output = QFileDialog::getSaveFileName(this,
                                                     QStringLiteral("Save repaired FL Studio project"),
                                                     defaultOutput,
                                                     QStringLiteral("FL Studio projects (*.flp);;All files (*.*)"));
    if (output.isEmpty()) {
        return;
    }
    const auto text = [](const std::string& value) {
        return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
    };
    const auto setStatus = [this](const QString& message) {
        status_label_->setText(message);
    };
    try {
        const auto repaired = session_atlas::flp::repair_file(source.toStdWString(), output.toStdWString());
        QString report = QStringLiteral("Source project:\n%1").arg(source);
        if (!scanError.isEmpty()) {
            report += QStringLiteral("\n\nOriginal scan error:\n%1").arg(scanError);
        }
        if (!repaired.ok) {
            report += QStringLiteral("\n\nRepair refused:\n%1"
                                     "\n\nNo output file was written. Session Atlas only creates a repaired copy when it can infer the damaged structure and validate the complete FLdt event stream without guessing.")
                          .arg(text(repaired.message));
            QMessageBox::warning(this, QStringLiteral("Repair FLP"), report);
            setStatus(QStringLiteral("FLP repair refused: %1").arg(text(repaired.message)));
            return;
        }
        if (!repaired.changed) {
            report += QStringLiteral("\n\nResult:\n%1"
                                     "\n\nNo output file was written because the selected project is already structurally valid.")
                          .arg(text(repaired.message));
            QMessageBox::information(this, QStringLiteral("Repair FLP"), report);
            setStatus(QStringLiteral("FLP is already structurally valid."));
            return;
        }
        report += QStringLiteral("\n\nCreated repaired project:\n%1"
                                 "\n\nValidation:\n- The reconstructed FLdt event stream passed structural validation."
                                 "\n- The original project was left untouched."
                                 "\n- Wrote %2 bytes."
                                 "\n\nRepairs applied:")
                      .arg(output)
                      .arg(static_cast<qulonglong>(repaired.bytes_written));
        for (const auto& change : repaired.changes) {
            report += QStringLiteral("\n- %1").arg(text(change));
        }
        QMessageBox box(QMessageBox::Information, QStringLiteral("Repair FLP"), report, QMessageBox::Close, this);
        auto* revealButton = box.addButton(QStringLiteral("Reveal Repaired File"), QMessageBox::ActionRole);
        auto* openButton = box.addButton(QStringLiteral("Open in FL Studio"), QMessageBox::ActionRole);
        box.exec();
        if (box.clickedButton() == revealButton) {
            controller_.revealFilePath(output);
        } else if (box.clickedButton() == openButton) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(output));
        }
        setStatus(QStringLiteral("Created repaired FLP: %1").arg(output));
    } catch (const std::exception& error) {
        const auto message = QString::fromUtf8(error.what());
        QMessageBox::warning(this,
                             QStringLiteral("Repair FLP"),
                             QStringLiteral("Could not inspect or repair the selected project.\n\nSource project:\n%1\n\nError:\n%2\n\nNo output file was written.")
                                 .arg(source, message));
        setStatus(QStringLiteral("FLP repair failed: %1").arg(message));
    }
}

// -=-=- keyboard shortcuts, filter reset, and job status -=-=-

void MainWindow::focusCurrentSearch() {
    if (!page_stack_) {
        return;
    }
    const auto current = page_stack_->currentWidget();
    if (current == catalog_view_ && catalog_view_) {
        catalog_view_->focusSearch();
    } else if (current == playlist_preview_view_ && playlist_preview_view_->isVersionControlActive()) {
        playlist_preview_view_->focusVersionControl();
    } else if (current == midi_patterns_view_ && midi_patterns_view_) {
        midi_patterns_view_->focusSearch();
    } else if (current == samples_view_ && samples_view_) {
        samples_view_->focusSearch();
    } else if (current == health_view_ && health_view_) {
        health_view_->focusSearch();
    } else if (current == scan_errors_view_ && scan_errors_view_) {
        scan_errors_view_->focusSearch();
    }
}

void MainWindow::resetCurrentFilters() {
    if (!page_stack_) {
        return;
    }
    const auto current = page_stack_->currentWidget();
    if (current == catalog_view_ && catalog_view_) {
        catalog_view_->resetFilters();
    } else if (current == midi_patterns_view_ && midi_patterns_view_) {
        midi_patterns_view_->resetFilters();
    } else if (current == samples_view_ && samples_view_) {
        samples_view_->resetFilters();
    } else if (current == health_view_ && health_view_) {
        health_view_->resetFilters();
    } else if (current == scan_errors_view_ && scan_errors_view_) {
        scan_errors_view_->resetFilters();
    }
}

void MainWindow::updateJobStatus(const catalog::CatalogJobSnapshot& snapshot) {
    const bool jobVisible = snapshot.exists && snapshot.active && !snapshot.finished;
    catalog_job_active_ = jobVisible;
    updateActions();
    if (job_panel_) {
        job_panel_->setVisible(jobVisible || preview_loading_active_);
    }
    cancel_button_->setEnabled(jobVisible);
    cancel_button_->setVisible(jobVisible);
    progress_bar_->setVisible(jobVisible || preview_loading_active_);

    if (!snapshot.exists) {
        if (preview_loading_active_) {
            updateProjectPreviewProgress();
            return;
        }
        progress_bar_->setValue(0);
        job_timer_active_ = false;
        return;
    }

    if (!jobVisible && preview_loading_active_ && !snapshot.finished) {
        updateProjectPreviewProgress();
        return;
    }

    if (snapshot.active && !job_timer_active_) {
        job_timer_.restart();
        job_timer_active_ = true;
    }
    const auto elapsed = job_timer_active_ ? elapsedText(job_timer_.elapsed()) : QStringLiteral("0s");

    if (snapshot.kind == catalog::CatalogJobKind::Scan
        || snapshot.kind == catalog::CatalogJobKind::RescanChanged
        || snapshot.kind == catalog::CatalogJobKind::SyncRoots
        || snapshot.kind == catalog::CatalogJobKind::BuildMidiFeatures
        || snapshot.kind == catalog::CatalogJobKind::BuildSampleFeatures) {
        const auto total = snapshot.progress.total_files;
        const auto seen = std::max(snapshot.progress.files_seen, snapshot.scan_stats.files_seen);
        if (total > 0) {
            progress_bar_->setMaximum(static_cast<int>(std::min<std::size_t>(total, static_cast<std::size_t>(std::numeric_limits<int>::max()))));
            progress_bar_->setValue(static_cast<int>(std::min<std::size_t>(seen, static_cast<std::size_t>(progress_bar_->maximum()))));
        } else {
            progress_bar_->setMaximum(0);
        }
        progress_bar_->setFormat(QStringLiteral("%1: %2/%3 files, %4 updated, %5 skipped, %6 errors, %7 elapsed")
                                     .arg(QString::fromStdString(snapshot.status))
                                     .arg(static_cast<qulonglong>(seen))
                                     .arg(total > 0 ? QString::number(static_cast<qulonglong>(total)) : QStringLiteral("?"))
                                     .arg(static_cast<qulonglong>(snapshot.scan_stats.projects_upserted))
                                     .arg(static_cast<qulonglong>(snapshot.scan_stats.projects_skipped))
                                     .arg(static_cast<qulonglong>(snapshot.scan_stats.parse_errors))
                                     .arg(elapsed));
    } else if (snapshot.kind == catalog::CatalogJobKind::RefreshHealthAll) {
        const auto total = snapshot.progress.total_files;
        const auto seen = std::max(snapshot.progress.files_seen, snapshot.health_result.projects_checked);
        const auto phase = QString::fromStdString(snapshot.progress.phase);
        const bool indexing = phase == QStringLiteral("indexing_samples");
        const auto currentPath = snapshot.progress.current_path.empty()
                                     ? QString()
                                     : QFileInfo(QString::fromStdWString(snapshot.progress.current_path.wstring())).fileName();
        const auto suffix = currentPath.isEmpty() ? QString() : QStringLiteral(", %1").arg(currentPath);
        if (indexing) {
            // only flip to indeterminate on transition, not every poll, so the animation stays smooth
            if (progress_bar_->maximum() != 0) {
                progress_bar_->setMaximum(0);
            }
            progress_bar_->setFormat(QStringLiteral("Indexing sample search folders... %1 elapsed%2")
                                         .arg(elapsed)
                                         .arg(suffix));
        } else {
            if (total > 0) {
                progress_bar_->setMaximum(static_cast<int>(std::min<std::size_t>(total, static_cast<std::size_t>(std::numeric_limits<int>::max()))));
                progress_bar_->setValue(static_cast<int>(std::min<std::size_t>(seen, static_cast<std::size_t>(progress_bar_->maximum()))));
            } else {
                progress_bar_->setMaximum(0);
            }
            progress_bar_->setFormat(QStringLiteral("Health: %1/%2 projects, %3 elapsed%4")
                                         .arg(static_cast<qulonglong>(seen))
                                         .arg(total > 0 ? QString::number(static_cast<qulonglong>(total)) : QStringLiteral("?"))
                                         .arg(elapsed)
                                         .arg(suffix));
        }
    } else {
        progress_bar_->setMaximum(0);
        progress_bar_->setFormat(QStringLiteral("%1: %2, %3 elapsed").arg(QString::fromStdString(snapshot.kind_name), QString::fromStdString(snapshot.status), elapsed));
    }

    if (snapshot.finished) {
        if (snapshot.status == "cancelled") {
            if (progress_bar_->maximum() <= 0) {
                progress_bar_->setMaximum(1);
                progress_bar_->setValue(0);
            }
        } else if (progress_bar_->maximum() <= 0) {
            progress_bar_->setMaximum(1);
            progress_bar_->setValue(1);
        } else {
            progress_bar_->setValue(progress_bar_->maximum());
        }
        if (job_panel_) {
            job_panel_->setVisible(preview_loading_active_);
        }
        cancel_button_->setVisible(false);
        progress_bar_->setVisible(preview_loading_active_);
        job_timer_active_ = false;
        if (preview_loading_active_) {
            updateProjectPreviewProgress();
        }
    }
}

QString MainWindow::displayNameForGroup(const QString& groupKey) const {
    if (groupKey.isEmpty()) {
        return {};
    }
    for (const auto& row : controller_.projects()) {
        if (QString::fromStdString(row.group_key) != groupKey) {
            continue;
        }
        if (!row.file_name.empty()) {
            return QString::fromStdString(row.file_name);
        }
        if (!row.group_name.empty()) {
            return QString::fromStdString(row.group_name);
        }
        break;
    }
    return {};
}

void MainWindow::beginProjectPreviewProgress(const QString& groupKey) {
    preview_loading_group_key_ = groupKey;
    preview_loading_display_name_ = displayNameForGroup(groupKey);
    // Project view waits for two independent replies: detail + playlist
    preview_loading_remaining_ = 2;
    preview_loading_active_ = true;
    preview_progress_target_ = 10;
    if (progress_bar_) {
        progress_bar_->setRange(0, 100);
        progress_bar_->setValue(0);
    }
    updateProjectPreviewProgress();
    preview_busy_timer_.start();
}

void MainWindow::finishProjectPreviewProgress(const QString& groupKey) {
    if (!preview_loading_active_) {
        return;
    }
    if (!groupKey.isEmpty() && !preview_loading_group_key_.isEmpty() && groupKey != preview_loading_group_key_) {
        return;
    }
    preview_loading_remaining_ = std::max(0, preview_loading_remaining_ - 1);
    if (preview_loading_remaining_ > 0) {
        preview_progress_target_ = 70;
        updateProjectPreviewProgress();
        return;
    }
    preview_loading_active_ = false;
    preview_loading_group_key_.clear();
    preview_progress_target_ = 100;
    if (progress_bar_) {
        progress_bar_->setRange(0, 100);
        progress_bar_->setValue(100);
    }
    preview_busy_timer_.stop();
    if (!catalog_job_active_) {
        if (job_panel_) {
            job_panel_->setVisible(false);
        }
        if (progress_bar_) {
            progress_bar_->setVisible(false);
        }
        if (cancel_button_) {
            cancel_button_->setVisible(false);
        }
    }
}

void MainWindow::updateProjectPreviewProgress() {
    if (!preview_loading_active_ || catalog_job_active_ || !progress_bar_) {
        return;
    }
    if (job_panel_) {
        job_panel_->setVisible(true);
    }
    if (cancel_button_) {
        cancel_button_->setVisible(false);
        cancel_button_->setEnabled(false);
    }
    progress_bar_->setVisible(true);
    progress_bar_->setRange(0, 100);
    if (preview_loading_remaining_ > 1) {
        progress_bar_->setFormat(QStringLiteral("Loading project view: %1 - %2").arg(preview_loading_display_name_.isEmpty() ? QStringLiteral("project") : preview_loading_display_name_, QStringLiteral("reading metadata and playlist")));
    } else {
        progress_bar_->setFormat(QStringLiteral("Loading project view: %1 - %2").arg(preview_loading_display_name_.isEmpty() ? QStringLiteral("project") : preview_loading_display_name_, QStringLiteral("finishing preview")));
    }
}

void MainWindow::showError(const QString& message) {
    QMessageBox::warning(this, QStringLiteral("Session Atlas"), message);
}

bool MainWindow::toggleCurrentPreview() {
    if (!page_stack_) {
        return false;
    }
    if (page_stack_->currentWidget() == midi_patterns_view_ && midi_patterns_view_) {
        return midi_patterns_view_->toggleSelectedPreview();
    }
    if (page_stack_->currentWidget() == samples_view_ && samples_view_) {
        return samples_view_->toggleSelectedPreview();
    }
    if (page_stack_->currentWidget() == playlist_preview_view_ && playlist_preview_view_) {
        return playlist_preview_view_->toggleSelectedPreview();
    }
    return false;
}

void MainWindow::checkForUpdatesOnce() {
    if (update_check_started_) {
        return;
    }
    update_check_started_ = true;
    updates_->checkForUpdates(false);
}

void MainWindow::showUpdateAvailable(const QString& latestVersion, const QUrl& downloadUrl) {
    update_download_url_ = downloadUrl;
    if (!update_button_) {
        return;
    }
    setUpdateButton(QStringLiteral("A new update is available"),
                    latestVersion.isEmpty() ? QStringLiteral("Open the Session Atlas download page")
                                            : QStringLiteral("Session Atlas %1 is available").arg(latestVersion));
}

// The menu bar measures its corner widget only when it is shown, so re-show it when the text changes width
void MainWindow::setUpdateButton(const QString& text, const QString& toolTip) {
    update_button_->setText(text);
    update_button_->setToolTip(toolTip);
    if (!update_button_->isVisible() || update_button_->sizeHint().width() != update_button_->width()) {
        update_button_->setVisible(false);
        update_button_->setVisible(true);
    }
}

void MainWindow::openUpdateDownloadPage() {
    if (!isWebUrl(update_download_url_)) {
        return;
    }
    QDesktopServices::openUrl(update_download_url_);
}

// Ready: install or show the file; downloading: nothing; otherwise the download page as before
void MainWindow::onUpdateButtonClicked() {
    if (update_downloading_) {
        return;
    }
    if (ready_installer_path_.isEmpty()) {
        openUpdateDownloadPage();
        return;
    }
    QMenu menu(this);
    auto* install = menu.addAction(QStringLiteral("Install now"));
    auto* reveal = menu.addAction(QStringLiteral("Show in folder"));
    const auto* chosen = menu.exec(update_button_->mapToGlobal(QPoint(0, update_button_->height())));
    if (chosen == install) {
        // The shell raises the installer's UAC prompt; a plain process start can't elevate
        if (QDesktopServices::openUrl(QUrl::fromLocalFile(ready_installer_path_))) {
            close();
        }
    } else if (chosen == reveal) {
        catalog::reveal_path(std::filesystem::path(ready_installer_path_.toStdWString()));
    }
}

QString MainWindow::diagnosticsText() const {
    QString output;
    QTextStream stream(&output);
    stream << "Session Atlas diagnostics\n";
    stream << "=========================\n";
    stream << "generated_at=" << QDateTime::currentDateTime().toString(Qt::ISODate) << "\n";
    stream << "app_version=" << QCoreApplication::applicationVersion() << "\n";
    stream << "qt_version=" << qVersion() << "\n";
    stream << "os=" << QSysInfo::prettyProductName() << "\n";
    stream << "kernel=" << QSysInfo::kernelType() << " " << QSysInfo::kernelVersion() << "\n";
    stream << "cpu_arch=" << QSysInfo::currentCpuArchitecture() << "\n";
    stream << "exe=" << QCoreApplication::applicationFilePath() << "\n";
    stream << "app_dir=" << QCoreApplication::applicationDirPath() << "\n";
    stream << "app_data=" << QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) << "\n";
    stream << "crash_dir=" << crash_reporter::crashDirectory() << "\n";
    stream << "catalog_open=" << (controller_.hasCatalog() ? "yes" : "no") << "\n";
    stream << "catalog_path=" << controller_.databasePath() << "\n";

    const auto snapshot = controller_.latestJobSnapshot();
    stream << "\n[latest_job]\n";
    stream << "exists=" << (snapshot.exists ? "yes" : "no") << "\n";
    if (snapshot.exists) {
        stream << "job_id=" << snapshot.job_id << "\n";
        stream << "kind=" << QString::fromStdString(snapshot.kind_name) << "\n";
        stream << "status=" << QString::fromStdString(snapshot.status) << "\n";
        stream << "active=" << (snapshot.active ? "yes" : "no") << "\n";
        stream << "finished=" << (snapshot.finished ? "yes" : "no") << "\n";
        stream << "error=" << QString::fromStdString(snapshot.error) << "\n";
        stream << "scan_files_seen=" << static_cast<qulonglong>(snapshot.scan_stats.files_seen) << "\n";
        stream << "scan_projects_upserted=" << static_cast<qulonglong>(snapshot.scan_stats.projects_upserted) << "\n";
        stream << "scan_parse_errors=" << static_cast<qulonglong>(snapshot.scan_stats.parse_errors) << "\n";
        stream << "scan_log=" << QString::fromStdWString(snapshot.scan_stats.log_path.wstring()) << "\n";
    }

    if (controller_.hasCatalog()) {
        const auto& stats = controller_.stats();
        stream << "\n[catalog_stats]\n";
        stream << "groups=" << static_cast<qulonglong>(stats.groups) << "\n";
        stream << "files=" << static_cast<qulonglong>(stats.files) << "\n";
        stream << "samples=" << static_cast<qulonglong>(stats.samples) << "\n";
        stream << "plugins=" << static_cast<qulonglong>(stats.plugin_instances) << "\n";
        stream << "midi_patterns=" << static_cast<qulonglong>(stats.midi_patterns) << "\n";
        stream << "errors=" << static_cast<qulonglong>(stats.errors) << "\n";
    }

    const auto crashReports = crash_reporter::crashReportPaths(5);
    stream << "\n[recent_crashes]\n";
    if (crashReports.isEmpty()) {
        stream << "none\n";
    } else {
        for (const auto& path : crashReports) {
            stream << path << "\n";
        }
        QFile latest(crashReports.front());
        if (latest.open(QIODevice::ReadOnly | QIODevice::Text)) {
            stream << "\n[latest_crash_report]\n";
            stream << QString::fromUtf8(latest.readAll().left(8192)) << "\n";
        }
    }

    appendRecentFiles(stream,
                      QStringLiteral("recent_scan_logs_near_catalog"),
                      QFileInfo(controller_.databasePath()).absolutePath(),
                      QStringList{QStringLiteral("session_atlas_scan_*.txt")});
    appendRecentFiles(stream,
                      QStringLiteral("recent_scan_logs_near_app"),
                      QCoreApplication::applicationDirPath(),
                      QStringList{QStringLiteral("session_atlas_scan_*.txt")});
    return output;
}

void MainWindow::exportDiagnostics() {
    const auto path = QFileDialog::getSaveFileName(this,
                                                   QStringLiteral("Export Diagnostics"),
                                                   defaultDiagnosticsPath(),
                                                   QStringLiteral("Text files (*.txt);;All files (*.*)"));
    if (path.isEmpty()) {
        return;
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        showError(QStringLiteral("Could not write diagnostics file."));
        return;
    }
    QTextStream stream(&file);
    stream << diagnosticsText();
    file.close();
    status_label_->setText(QStringLiteral("Diagnostics exported to %1").arg(path));
}

// -=-=- license dialog, about dialog, update check, diagnostics export -=-=-

void MainWindow::showLicenseDialog() {
    app_theme::LiquidGlassDialog dialog(this);
    dialog.setTitle(QStringLiteral("Session Atlas License"));
    dialog.setWindowIcon(QApplication::windowIcon());
    dialog.setModal(true);
    dialog.setMinimumWidth(520);

    auto* layout = dialog.contentLayout();
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(12);

    auto* title = new QLabel(QStringLiteral("License"), &dialog);
    title->setStyleSheet(QStringLiteral("font-size: 20px; font-weight: 800;"));
    layout->addWidget(title);

    auto* detail = new QLabel(session_atlas::demo::enabled
                                  ? QStringLiteral("This is the demo build. It does not require activation.")
                                  : QStringLiteral("This computer can keep using Session Atlas offline after a successful activation."),
                              &dialog);
    detail->setWordWrap(true);
    layout->addWidget(detail);

    auto* form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignLeft);
    form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);

    session_atlas::LicenseManager licenseManager;
    auto* statusValue = new QLabel(session_atlas::demo::enabled ? QStringLiteral("Demo build") : licenseManager.statusText(), &dialog);
    statusValue->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(QStringLiteral("Status"), statusValue);

    if (!session_atlas::demo::enabled) {
        const auto suffix = licenseManager.licenseCodeSuffix();
        const auto codeText = suffix.isEmpty() ? QStringLiteral("Not stored") : QStringLiteral("Ending %1").arg(suffix);
        const auto machineText = licenseManager.machineId().left(12) + QStringLiteral("...");

        const QList<QPair<QString, QString>> rows = {
            {QStringLiteral("Email"), safeLicenseText(licenseManager.licenseEmail())},
            {QStringLiteral("License code"), codeText},
            {QStringLiteral("License ID"), safeLicenseText(licenseManager.licenseId())},
            {QStringLiteral("Activated"), licenseDateText(licenseManager.activatedAt())},
            {QStringLiteral("Last checked"), licenseDateText(licenseManager.validatedAt())},
            {QStringLiteral("Offline cache"), licenseDateText(licenseManager.cachedAt())},
            {QStringLiteral("This computer"), machineText},
        };

        for (const auto& row : rows) {
            auto* value = new QLabel(row.second, &dialog);
            value->setTextInteractionFlags(Qt::TextSelectableByMouse);
            value->setWordWrap(true);
            form->addRow(row.first, value);
        }
    }

    layout->addLayout(form);

    auto* message = new QLabel(&dialog);
    message->setWordWrap(true);
    message->setStyleSheet(QStringLiteral("color: #b8c7b8;"));
    layout->addWidget(message);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QPushButton* refreshButton = nullptr;
    QPushButton* unregisterButton = nullptr;
    if (!session_atlas::demo::enabled) {
        refreshButton = buttons->addButton(QStringLiteral("Refresh License"), QDialogButtonBox::ActionRole);
        unregisterButton = buttons->addButton(QStringLiteral("Unregister This Computer"), QDialogButtonBox::DestructiveRole);
        refreshButton->setEnabled(licenseManager.hasValidActivation());
        unregisterButton->setEnabled(licenseManager.hasValidActivation());
    }
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons, 0, Qt::AlignRight);

    if (refreshButton) {
        connect(refreshButton, &QPushButton::clicked, &dialog, [this, message, refreshButton, unregisterButton, &licenseManager]() {
            refreshButton->setEnabled(false);
            if (unregisterButton) {
                unregisterButton->setEnabled(false);
            }
            message->setText(QStringLiteral("Refreshing license..."));
            QString error;
            if (licenseManager.refreshActivation(&error)) {
                message->setText(QStringLiteral("License refreshed. Offline activation cache updated."));
                status_label_->setText(QStringLiteral("License refreshed."));
            } else {
                QMessageBox::warning(this,
                                     QStringLiteral("License Refresh Failed"),
                                     error.isEmpty() ? QStringLiteral("The license could not be refreshed.") : error);
                message->setText(QStringLiteral("Refresh failed."));
            }
            refreshButton->setEnabled(licenseManager.hasValidActivation());
            if (unregisterButton) {
                unregisterButton->setEnabled(licenseManager.hasValidActivation());
            }
        });
    }

    if (unregisterButton) {
        connect(unregisterButton, &QPushButton::clicked, &dialog, [this, message, refreshButton, unregisterButton, &licenseManager, &dialog]() {
            const auto answer = QMessageBox::question(this,
                                                      QStringLiteral("Unregister This Computer"),
                                                      QStringLiteral("This will free this computer's activation on the license server and remove the local offline activation cache. Session Atlas will close afterwards."),
                                                      QMessageBox::Cancel | QMessageBox::Yes,
                                                      QMessageBox::Cancel);
            if (answer != QMessageBox::Yes) {
                return;
            }

            refreshButton->setEnabled(false);
            unregisterButton->setEnabled(false);
            message->setText(QStringLiteral("Unregistering this computer..."));
            QString error;
            if (licenseManager.unregisterThisMachine(&error)) {
                QMessageBox::information(this,
                                         QStringLiteral("Computer Unregistered"),
                                         QStringLiteral("This computer was unregistered. Reopen Session Atlas to activate again."));
                dialog.accept();
                QTimer::singleShot(0, qApp, &QApplication::quit);
                return;
            }

            const auto fallback = QMessageBox::question(this,
                                                        QStringLiteral("Unregister Failed"),
                                                        (error.isEmpty() ? QStringLiteral("The license server could not unregister this computer.")
                                                                         : error)
                                                            + QStringLiteral("\n\nRemove only the local offline activation cache? This will not free the activation slot on the server."),
                                                        QMessageBox::Cancel | QMessageBox::Yes,
                                                        QMessageBox::Cancel);
            if (fallback == QMessageBox::Yes) {
                licenseManager.clearLocalActivation();
                QMessageBox::information(this,
                                         QStringLiteral("Local Activation Removed"),
                                         QStringLiteral("The local activation cache was removed. Reopen Session Atlas to activate again."));
                dialog.accept();
                QTimer::singleShot(0, qApp, &QApplication::quit);
                return;
            }

            message->setText(QStringLiteral("Unregister failed."));
            refreshButton->setEnabled(licenseManager.hasValidActivation());
            unregisterButton->setEnabled(licenseManager.hasValidActivation());
        });
    }

    dialog.exec();
}

void MainWindow::showPreviousCrashReportNotice() {
    const auto latest = crash_reporter::latestCrashReportPath();
    if (latest.isEmpty()) {
        return;
    }

    auto settings = app_settings::open();
    if (settings->value(QStringLiteral("crashReporter/lastSeenReport")).toString() == latest) {
        return;
    }
    settings->setValue(QStringLiteral("crashReporter/lastSeenReport"), latest);

    QMessageBox box(this);
    box.setWindowTitle(QStringLiteral("Previous Crash Detected"));
    box.setIcon(QMessageBox::Warning);
    box.setText(QStringLiteral("Session Atlas found a crash report from a previous run."));
    box.setInformativeText(QStringLiteral("You can export diagnostics from Help if you want to send a report."));
    auto* diagnosticsButton = box.addButton(QStringLiteral("Export Diagnostics"), QMessageBox::ActionRole);
    auto* folderButton = box.addButton(QStringLiteral("Open Crash Folder"), QMessageBox::ActionRole);
    box.addButton(QMessageBox::Close);
    box.exec();

    if (box.clickedButton() == diagnosticsButton) {
        exportDiagnostics();
    } else if (box.clickedButton() == folderButton) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(crash_reporter::crashDirectory()));
    }
}

void MainWindow::showAboutDialog() {
    app_theme::LiquidGlassDialog dialog(this);
    dialog.setObjectName(QStringLiteral("AboutDialog"));
    dialog.setTitle(QStringLiteral("About Session Atlas"));
    dialog.setWindowIcon(QApplication::windowIcon());
    dialog.setModal(true);

    auto* layout = dialog.contentLayout();
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(12);

    auto* card = new QFrame(&dialog);
    card->setObjectName(QStringLiteral("AboutCard"));
    auto* cardLayout = new QHBoxLayout(card);
    cardLayout->setContentsMargins(18, 18, 18, 18);
    cardLayout->setSpacing(16);

    auto* logo = new QLabel(card);
    logo->setObjectName(QStringLiteral("AboutLogo"));
    logo->setAlignment(Qt::AlignCenter);
    const QPixmap logoPixmap(QStringLiteral(":/app/sessionatlaslogo.png"));
    if (!logoPixmap.isNull()) {
        logo->setPixmap(logoPixmap.scaled(QSize(92, 92), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    }
    logo->setFixedSize(102, 102);
    cardLayout->addWidget(logo, 0, Qt::AlignTop);

    auto* textWrap = new QWidget(card);
    textWrap->setObjectName(QStringLiteral("AboutText"));
    auto* textLayout = new QVBoxLayout(textWrap);
    textLayout->setContentsMargins(0, 2, 0, 0);
    textLayout->setSpacing(6);

    auto* title = new QLabel(QStringLiteral("Session Atlas"), textWrap);
    title->setObjectName(QStringLiteral("AboutTitle"));
    textLayout->addWidget(title);

    auto* subtitle = new QLabel(QStringLiteral("FL Studio project explorer"), textWrap);
    subtitle->setObjectName(QStringLiteral("AboutSubtitle"));
    textLayout->addWidget(subtitle);

    auto* detail = new QLabel(QStringLiteral("Browse and open .flp projects, export samples, midi patterns and presets, view analytics and more."), textWrap);
    detail->setObjectName(QStringLiteral("AboutDetail"));
    detail->setWordWrap(true);
    textLayout->addWidget(detail);

    const auto appVersion = QCoreApplication::applicationVersion();
    auto* version = new QLabel(appVersion.isEmpty()
                                   ? QStringLiteral("Parasocial 2026")
                                   : QStringLiteral("Version %1%2").arg(appVersion, session_atlas::demo::enabled ? QStringLiteral(" Demo") : QString()),
                               textWrap);
    version->setObjectName(QStringLiteral("AboutVersion"));
    textLayout->addWidget(version);
    textLayout->addStretch(1);
    cardLayout->addWidget(textWrap, 1);
    layout->addWidget(card);

    dialog.resize(500, 250);
    dialog.exec();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    saveSettings();
    controller_.shutdown();
    QMainWindow::closeEvent(event);
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyPress && isActiveWindow()) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        auto* focus = QApplication::focusWidget();
        const bool pageHasFocus = focus && page_stack_ && (focus == page_stack_ || page_stack_->isAncestorOf(focus));
        const bool focusedControlOwnsSpace = qobject_cast<QLineEdit*>(focus)
            || qobject_cast<QTextEdit*>(focus)
            || qobject_cast<QPlainTextEdit*>(focus)
            || qobject_cast<QAbstractButton*>(focus);
        if (pageHasFocus
            && !focusedControlOwnsSpace
            && keyEvent->key() == Qt::Key_Space
            && keyEvent->modifiers() == Qt::NoModifier) {
            if (!keyEvent->isAutoRepeat()) {
                return toggleCurrentPreview();
            }
            return page_stack_->currentWidget() == midi_patterns_view_
                || page_stack_->currentWidget() == samples_view_
                || page_stack_->currentWidget() == playlist_preview_view_;
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    app_theme::applyWindowChrome(*this);
}

void MainWindow::applyTheme(app_theme::Theme theme, bool persist) {
    app_theme::setTheme(theme);
    if (auto* app = qobject_cast<QApplication*>(QApplication::instance())) {
        app_theme::apply(*app);
    }
    app_theme::applyWindowChrome(*this);
    updateThemeActions();
    if (playlist_preview_view_) {
        playlist_preview_view_->refreshTheme();
    }
    for (auto* widget : QApplication::topLevelWidgets()) {
        widget->update();
    }
    if (persist) {
        auto settings = app_settings::open();
        settings->setValue(QStringLiteral("ui/theme"), app_theme::themeKey(app_theme::currentTheme()));
        settings->setValue(QStringLiteral("ui/themeVersion"), 2);
    }
}

void MainWindow::updateThemeActions() {
    const auto activeKey = app_theme::themeKey(app_theme::currentTheme());
    for (auto it = theme_actions_.cbegin(); it != theme_actions_.cend(); ++it) {
        it.value()->setChecked(it.key() == activeKey);
    }
}

QString MainWindow::selectedGroupKey() const {
    if (page_stack_ && page_stack_->currentWidget() == playlist_preview_view_ && !active_project_group_key_.isEmpty()) {
        return active_project_group_key_;
    }
    if (page_stack_ && page_stack_->currentWidget() == midi_patterns_view_ && midi_patterns_view_) {
        return midi_patterns_view_->selectedGroupKey();
    }
    if (page_stack_ && page_stack_->currentWidget() == samples_view_ && samples_view_) {
        return samples_view_->selectedSourceGroupKey();
    }
    return catalog_view_ ? catalog_view_->selectedGroupKey() : QString();
}

catalog::CatalogQueryOptions MainWindow::catalogExportOptions() const {
    if (catalog_view_) {
        return catalog_view_->queryOptions();
    }
    catalog::CatalogQueryOptions options;
    options.page = 0;
    options.page_size = 500;
    return options;
}

void MainWindow::exportCatalog(bool json) {
    if (!controller_.hasCatalog()) {
        showError(QStringLiteral("Open a catalog first."));
        return;
    }

    const auto suffix = json ? QStringLiteral(".json") : QStringLiteral(".csv");
    const auto filter = json ? QStringLiteral("JSON files (*.json);;All files (*.*)") : QStringLiteral("CSV files (*.csv);;All files (*.*)");
    auto path = QFileDialog::getSaveFileName(this, json ? QStringLiteral("Export catalog JSON") : QStringLiteral("Export catalog CSV"), QStringLiteral("session_atlas%1").arg(suffix), filter);
    if (path.isEmpty()) {
        return;
    }
    if (QFileInfo(path).suffix().isEmpty()) {
        path += suffix;
    }

    const auto options = catalogExportOptions();
    if (json) {
        controller_.exportCatalogJson(options, path);
    } else {
        controller_.exportCatalogCsv(options, path);
    }
}

bool MainWindow::createCatalogFromDialog() {
    auto path = QFileDialog::getSaveFileName(this, QStringLiteral("Create catalog"), QStringLiteral("session_atlas.sqlite3"), QStringLiteral("SQLite catalog (*.sqlite3);;All files (*.*)"));
    if (path.isEmpty()) {
        return false;
    }

    if (QFileInfo(path).suffix().isEmpty()) {
        path += QStringLiteral(".sqlite3");
    }

    QString sqliteDllPath;
    if (!resolveSqliteDll(sqliteDllPath)) {
        return false;
    }

    controller_.openCatalog(path, sqliteDllPath);
    return controller_.hasCatalog();
}

bool MainWindow::openCatalogFromDialog() {
    const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("Open existing catalog"), QString(), QStringLiteral("SQLite catalog (*.sqlite3);;All files (*.*)"));
    if (path.isEmpty()) {
        return false;
    }

    QString sqliteDllPath;
    if (!resolveSqliteDll(sqliteDllPath)) {
        return false;
    }

    controller_.openCatalog(path, sqliteDllPath);
    return controller_.hasCatalog();
}

bool MainWindow::ensureCatalogForScan() {
    if (controller_.hasCatalog()) {
        return true;
    }

    const auto answer = QMessageBox::question(
        this,
        QStringLiteral("Create catalog"),
        QStringLiteral("No catalog is open yet. Create a catalog database now, then scan a folder into it?"),
        QMessageBox::Yes | QMessageBox::Cancel,
        QMessageBox::Yes);

    if (answer != QMessageBox::Yes) {
        return false;
    }

    return createCatalogFromDialog();
}

bool MainWindow::resolveSqliteDll(QString& sqliteDllPath, bool allowPrompt) {
    sqliteDllPath.clear();

    const auto appDir = QCoreApplication::applicationDirPath();
    // search order: portable -> packaged native -> packaged demo -> PyInstaller bundle -> manual pick
    const QStringList candidates = {
        QDir(appDir).absoluteFilePath(QStringLiteral("sqlite3.dll")),
        QDir(appDir).absoluteFilePath(QStringLiteral("../../dist/SessionAtlasApp/sqlite3.dll")),
        QDir(appDir).absoluteFilePath(QStringLiteral("../../dist/SessionAtlasDemoApp/sqlite3.dll")),
        QDir(appDir).absoluteFilePath(QStringLiteral("../../dist/SessionAtlas/_internal/sqlite3.dll")),
    };
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate)) {
            sqliteDllPath = candidate;
            return true;
        }
    }

    if (!allowPrompt) {
        return false;
    }
    sqliteDllPath = QFileDialog::getOpenFileName(this, QStringLiteral("Select sqlite3.dll"), QString(), QStringLiteral("sqlite3.dll (sqlite3.dll);;DLL files (*.dll);;All files (*.*)"));
    return !sqliteDllPath.isEmpty();
}

// -=-=- buildUi: menu bar, navigation list, page stack, job panel, status bar -=-=-

void MainWindow::buildUi() {
    setWindowTitle(session_atlas::demo::enabled ? QStringLiteral("Session Atlas Demo") : QStringLiteral("Session Atlas"));
    setMenuBar(new session_atlas::ui::GlassMenuBar(this));

    new_catalog_action_ = new QAction(QStringLiteral("New Catalog"), this);
    open_catalog_action_ = new QAction(QStringLiteral("Open Existing Catalog"), this);
    scan_action_ = new QAction(QStringLiteral("Scan Folder"), this);
    refresh_action_ = new QAction(QStringLiteral("Refresh"), this);
    focus_search_action_ = new QAction(QStringLiteral("Find"), this);
    clear_filters_action_ = new QAction(QStringLiteral("Clear Filters"), this);
    open_project_action_ = new QAction(QStringLiteral("Open Project"), this);
    reveal_project_action_ = new QAction(QStringLiteral("Reveal Project"), this);
    version_control_action_ = new QAction(QStringLiteral("Version Control"), this);
    repair_flp_action_ = new QAction(QStringLiteral("Repair Corrupted FLP..."), this);
    batch_repair_flps_action_ = new QAction(QStringLiteral("Batch Repair FLPs..."), this);
    export_csv_action_ = new QAction(QStringLiteral("Catalog CSV"), this);
    export_json_action_ = new QAction(QStringLiteral("Catalog JSON"), this);
    sample_search_folders_action_ = new QAction(QStringLiteral("Sample Search Folders..."), this);
    refresh_health_action_ = new QAction(QStringLiteral("Refresh Health"), this);
    rescan_changed_action_ = new QAction(QStringLiteral("Rescan Changed Cataloged Projects"), this);
    build_midi_similarity_action_ = new QAction(QStringLiteral("Build MIDI Similarity Index"), this);
    build_sample_acoustic_action_ = new QAction(QStringLiteral("Build Sample Acoustic Index"), this);
    prune_deleted_action_ = new QAction(QStringLiteral("Prune Deleted Projects"), this);
    optimize_database_action_ = new QAction(QStringLiteral("Optimize Database"), this);
    vacuum_database_action_ = new QAction(QStringLiteral("Vacuum Database"), this);
    export_diagnostics_action_ = new QAction(QStringLiteral("Export Diagnostics"), this);
    license_action_ = new QAction(QStringLiteral("License"), this);
    about_action_ = new QAction(QStringLiteral("About Session Atlas"), this);

    new_catalog_action_->setShortcut(QKeySequence::New);
    open_catalog_action_->setShortcut(QKeySequence::Open);
    scan_action_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")));
    refresh_action_->setShortcut(QKeySequence::Refresh);
    focus_search_action_->setShortcut(QKeySequence::Find);
    clear_filters_action_->setShortcut(QKeySequence(QStringLiteral("Ctrl+L")));
    open_project_action_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+O")));
    reveal_project_action_->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+R")));
    export_csv_action_->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));

    menuBar()->setObjectName(QStringLiteral("MainMenuBar"));
    update_button_ = new QPushButton(QStringLiteral("A new update is available"), menuBar());
    update_button_->setObjectName(QStringLiteral("UpdateAvailableButton"));
    update_button_->setCursor(Qt::PointingHandCursor);
    update_button_->setFocusPolicy(Qt::NoFocus);
    update_button_->setVisible(false);
    menuBar()->setCornerWidget(update_button_, Qt::TopRightCorner);

    auto* catalog_menu = menuBar()->addMenu(QStringLiteral("Catalog"));
    catalog_menu->addAction(new_catalog_action_);
    catalog_menu->addAction(open_catalog_action_);
    catalog_menu->addAction(scan_action_);
    catalog_menu->addSeparator();
    catalog_menu->addAction(refresh_action_);

    auto* export_menu = new QMenu(QStringLiteral("Export"), this);
    export_menu->addAction(export_csv_action_);
    export_menu->addAction(export_json_action_);

    auto* view_menu = menuBar()->addMenu(QStringLiteral("View"));
    view_menu->addAction(focus_search_action_);
    view_menu->addAction(clear_filters_action_);

    auto* project_menu = menuBar()->addMenu(QStringLiteral("Project"));
    project_menu->addAction(open_project_action_);
    project_menu->addAction(reveal_project_action_);
    project_menu->addAction(version_control_action_);
    project_menu->addSeparator();
    project_menu->addAction(repair_flp_action_);
    project_menu->addAction(batch_repair_flps_action_);

    menuBar()->addMenu(export_menu);

    auto* settings_menu = new QMenu(QStringLiteral("Settings"), this);
    auto* theme_menu = settings_menu->addMenu(QStringLiteral("Theme"));
    auto* theme_group = new QActionGroup(theme_menu);
    theme_group->setExclusive(true);
    for (const auto theme : app_theme::availableThemes()) {
        if (theme == app_theme::Theme::White || theme == app_theme::Theme::Graphite) {
            theme_menu->addSeparator();
        }
        auto* action = theme_menu->addAction(app_theme::themeLabel(theme));
        const auto key = app_theme::themeKey(theme);
        action->setCheckable(true);
        action->setData(key);
        theme_group->addAction(action);
        theme_actions_.insert(key, action);
    }
    updateThemeActions();
    connect(theme_group, &QActionGroup::triggered, this, [this](QAction* action) {
        if (!action) {
            return;
        }
        applyTheme(app_theme::themeFromKey(action->data().toString()), true);
    });
    settings_menu->addAction(sample_search_folders_action_);
    settings_menu->addSeparator();
    settings_menu->addAction(refresh_health_action_);
    settings_menu->addAction(rescan_changed_action_);
    settings_menu->addAction(build_midi_similarity_action_);
    settings_menu->addAction(build_sample_acoustic_action_);
    settings_menu->addSeparator();
    auto* auto_sync_action = settings_menu->addAction(QStringLiteral("Keep catalog updated automatically"));
    auto_sync_action->setCheckable(true);
    auto_sync_action->setChecked(controller_.autoSyncEnabled());
    connect(auto_sync_action, &QAction::toggled, &controller_, &CatalogController::setAutoSyncEnabled);
    settings_menu->addAction(prune_deleted_action_);
    settings_menu->addSeparator();
    settings_menu->addAction(optimize_database_action_);
    settings_menu->addAction(vacuum_database_action_);
    settings_menu->addSeparator();
    auto* updates_menu = settings_menu->addMenu(QStringLiteral("Updates"));
    auto* auto_download_action = updates_menu->addAction(QStringLiteral("Download updates automatically"));
    auto_download_action->setCheckable(true);
    auto_download_action->setChecked(updates_->autoDownload());
    connect(auto_download_action, &QAction::toggled, updates_, &UpdateManager::setAutoDownload);
    connect(updates_menu->addAction(QStringLiteral("Download folder\u2026")), &QAction::triggered, this, [this]() {
        const auto folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Update download folder"), updates_->downloadFolder());
        if (!folder.isEmpty()) {
            updates_->setDownloadFolder(folder);
        }
    });
    connect(updates_menu->addAction(QStringLiteral("Check for updates now")), &QAction::triggered, this, [this]() {
        updates_->checkForUpdates(true);
    });
    menuBar()->addMenu(settings_menu);

    auto* help_menu = menuBar()->addMenu(QStringLiteral("Help"));
    help_menu->addAction(license_action_);
    help_menu->addSeparator();
    help_menu->addAction(export_diagnostics_action_);
    help_menu->addSeparator();
    help_menu->addAction(about_action_);

    auto* root = new QWidget(this);
    root->setObjectName(QStringLiteral("AppRoot"));
    auto* layout = new QVBoxLayout(root);
    layout->setContentsMargins(8, 8, 8, 6);
    layout->setSpacing(7);

    // The open catalog lives in the status bar, not a row of its own
    catalog_label_ = new QLabel(QStringLiteral("No catalog opened"), this);
    session_atlas::ui::applyBreadcrumbRole(catalog_label_);
    catalog_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    auto* content = new QWidget(root);
    content->setObjectName(QStringLiteral("ContentShell"));
    auto* content_layout = new QHBoxLayout(content);
    content_layout->setContentsMargins(0, 0, 0, 0);
    content_layout->setSpacing(7);

    nav_list_ = new QListWidget(content);
    nav_list_->setObjectName(QStringLiteral("SidebarNav"));
    nav_list_->setFrameShape(QFrame::NoFrame);
    nav_list_->setFocusPolicy(Qt::NoFocus);
    nav_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    nav_list_->setFixedWidth(172);
    for (const auto* navLabel : kNavLabels) {
        new QListWidgetItem(QString::fromLatin1(navLabel), nav_list_);
    }
    for (int row = 0; row < nav_list_->count(); ++row) {
        if (auto* item = nav_list_->item(row)) {
            item->setToolTip(QStringLiteral("Alt+%1").arg(row + 1));
        }
    }
    nav_list_->setItemDelegate(new SidebarNavDelegate(nav_list_));
    if (session_atlas::demo::enabled) {
        if (auto* item = nav_list_->item(kProjectPage)) {
            item->setFlags(item->flags() & ~Qt::ItemIsEnabled);
            item->setToolTip(QStringLiteral("Project View is disabled in this demo build."));
        }
    }
    content_layout->addWidget(nav_list_);

    page_stack_ = new QStackedWidget(content);
    page_stack_->setObjectName(QStringLiteral("PageStack"));
    catalog_view_ = new CatalogView(page_stack_);
    page_stack_->addWidget(catalog_view_);
    playlist_preview_view_ = new PlaylistPreviewView(page_stack_);
    playlist_preview_view_->setPreviewController(&preview_controller_);
    page_stack_->addWidget(playlist_preview_view_);
    samples_view_ = new SamplesView(page_stack_);
    samples_view_->setPreviewController(&preview_controller_);
    page_stack_->addWidget(samples_view_);
    midi_patterns_view_ = new MidiPatternsView(page_stack_);
    midi_patterns_view_->setPreviewController(&preview_controller_);
    page_stack_->addWidget(midi_patterns_view_);
    analytics_view_ = new AnalyticsView(page_stack_);
    page_stack_->addWidget(analytics_view_);
    health_view_ = new HealthView(page_stack_);
    page_stack_->addWidget(health_view_);
    scan_errors_view_ = new ScanErrorsView(page_stack_);
    page_stack_->addWidget(scan_errors_view_);
    content_layout->addWidget(page_stack_, 1);
    layout->addWidget(content, 1);
    decoratePageActions(page_stack_);
    nav_list_->setCurrentRow(kCatalogPage);

    job_panel_ = new QWidget(root);
    job_panel_->setObjectName(QStringLiteral("JobPanel"));
    job_panel_->setVisible(false);
    auto* job_layout = new QHBoxLayout(job_panel_);
    job_layout->setContentsMargins(6, 5, 6, 5);
    job_layout->setSpacing(8);

    progress_bar_ = new ReadableProgressBar(job_panel_);
    progress_bar_->setVisible(false);
    progress_bar_->setTextVisible(true);
    job_layout->addWidget(progress_bar_, 1);

    cancel_button_ = new QPushButton(QStringLiteral("Cancel Job"), job_panel_);
    cancel_button_->setObjectName(QStringLiteral("CancelJobButton"));
    cancel_button_->setEnabled(false);
    cancel_button_->setVisible(false);
    job_layout->addWidget(cancel_button_);
    layout->addWidget(job_panel_);

    setCentralWidget(root);

    status_label_ = new QLabel(QStringLiteral("Ready"), this);
    // Long messages clip instead of widening the window
    status_label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    statusBar()->addPermanentWidget(status_label_, 1);
    statusBar()->addPermanentWidget(catalog_label_);

    for (int row = 0; row < kPageCount; ++row) {
        auto* shortcut = new QShortcut(QKeySequence(QStringLiteral("Alt+%1").arg(row + 1)), this);
        connect(shortcut, &QShortcut::activated, this, [this, row]() {
            if (session_atlas::demo::enabled && row == kProjectPage) {
                status_label_->setText(QStringLiteral("Project View is disabled in this demo build."));
                return;
            }
            if (nav_list_ && row < nav_list_->count()) {
                nav_list_->setCurrentRow(row);
            }
        });
    }
}

void MainWindow::decoratePageActions(QWidget* root) {
    static const QHash<QString, app_icons::Icon> iconForLabel{
        {QStringLiteral("Refresh"), app_icons::Icon::Refresh},
        {QStringLiteral("Clear"), app_icons::Icon::Clear},
        {QStringLiteral("Reveal Sample"), app_icons::Icon::Reveal},
        {QStringLiteral("Reveal Project"), app_icons::Icon::Reveal},
        {QStringLiteral("Reveal"), app_icons::Icon::Reveal},
        {QStringLiteral("Find Similar"), app_icons::Icon::Similar},
        {QStringLiteral("Export MIDI"), app_icons::Icon::Export},
        {QStringLiteral("Details"), app_icons::Icon::Details},
        {QStringLiteral("Open Project"), app_icons::Icon::Open},
    };
    for (auto* button : root->findChildren<QPushButton*>()) {
        if (const auto found = iconForLabel.constFind(button->text()); found != iconForLabel.cend()) {
            button->setIcon(app_icons::icon(found.value()));
            button->setIconSize(QSize(14, 14));
        }
    }
}

// -=-=- connectSignals: central router wiring every view to CatalogController -=-=-

void MainWindow::connectSignals() {
    // central signal router: every view talks to CatalogController through here
    connect(new_catalog_action_, &QAction::triggered, this, &MainWindow::createCatalog);
    connect(open_catalog_action_, &QAction::triggered, this, &MainWindow::chooseCatalog);
    connect(scan_action_, &QAction::triggered, this, &MainWindow::chooseScanFolder);
    connect(refresh_action_, &QAction::triggered, this, &MainWindow::refreshCurrentPage);
    connect(focus_search_action_, &QAction::triggered, this, &MainWindow::focusCurrentSearch);
    connect(clear_filters_action_, &QAction::triggered, this, &MainWindow::resetCurrentFilters);
    connect(open_project_action_, &QAction::triggered, this, &MainWindow::openSelectedProject);
    connect(reveal_project_action_, &QAction::triggered, this, &MainWindow::revealSelectedProject);
    connect(version_control_action_, &QAction::triggered, this, [this]() {
        showVersionControl(selectedGroupKey());
    });
    connect(repair_flp_action_, &QAction::triggered, this, &MainWindow::repairFlp);
    connect(batch_repair_flps_action_, &QAction::triggered, this, &MainWindow::repairFlps);
    connect(export_csv_action_, &QAction::triggered, this, &MainWindow::exportCatalogCsv);
    connect(export_json_action_, &QAction::triggered, this, &MainWindow::exportCatalogJson);
    connect(sample_search_folders_action_, &QAction::triggered, this, &MainWindow::manageSampleSearchFolders);
    connect(refresh_health_action_, &QAction::triggered, this, &MainWindow::refreshAllHealth);
    connect(rescan_changed_action_, &QAction::triggered, this, &MainWindow::rescanChangedProjects);
    connect(build_midi_similarity_action_, &QAction::triggered, &controller_, &CatalogController::buildMidiSimilarityIndex);
    connect(build_sample_acoustic_action_, &QAction::triggered, &controller_, &CatalogController::buildSampleAcousticIndex);
    connect(prune_deleted_action_, &QAction::triggered, this, &MainWindow::pruneDeletedProjects);
    connect(optimize_database_action_, &QAction::triggered, this, &MainWindow::optimizeDatabase);
    connect(vacuum_database_action_, &QAction::triggered, this, &MainWindow::vacuumDatabase);
    connect(license_action_, &QAction::triggered, this, &MainWindow::showLicenseDialog);
    connect(export_diagnostics_action_, &QAction::triggered, this, &MainWindow::exportDiagnostics);
    connect(about_action_, &QAction::triggered, this, &MainWindow::showAboutDialog);
    connect(update_button_, &QPushButton::clicked, this, &MainWindow::onUpdateButtonClicked);
    connect(updates_, &UpdateManager::updateAvailable, this, [this](const session_atlas::updates::UpdateInfo& info) {
        showUpdateAvailable(info.latestVersion, info.downloadPageUrl);
    });
    connect(updates_, &UpdateManager::downloadProgress, this, [this](const QString& version, int percent) {
        update_downloading_ = true;
        setUpdateButton(QStringLiteral("Downloading %1\u2026 %2%").arg(version).arg(percent), QString());
    });
    connect(updates_, &UpdateManager::installerReady, this, [this](const QString& version, const QString& path) {
        update_downloading_ = false;
        ready_installer_path_ = path;
        setUpdateButton(QStringLiteral("Session Atlas %1 is ready").arg(version), QDir::toNativeSeparators(path));
    });
    connect(updates_, &UpdateManager::downloadFailed, this, [this](const QString& version) {
        update_downloading_ = false;
        showUpdateAvailable(version, update_download_url_);
    });
    connect(updates_, &UpdateManager::upToDate, this, [this]() {
        status_label_->setText(QStringLiteral("You're on the latest version"));
    });
    connect(updates_, &UpdateManager::checkFailed, this, [this]() {
        status_label_->setText(QStringLiteral("Couldn't reach the update server"));
    });
    connect(cancel_button_, &QPushButton::clicked, &controller_, &CatalogController::cancelJob);
    connect(nav_list_, &QListWidget::currentRowChanged, page_stack_, &QStackedWidget::setCurrentIndex);
    // Assistive tech selects items without moving the current row
    connect(nav_list_, &QListWidget::itemSelectionChanged, this, [this]() {
        const auto selected = nav_list_->selectedItems();
        if (!selected.isEmpty() && nav_list_->row(selected.front()) != nav_list_->currentRow()) {
            nav_list_->setCurrentItem(selected.front());
        }
    });
    connect(nav_list_, &QListWidget::currentRowChanged, this, [this]() {
        if (page_stack_->currentWidget() == analytics_view_ && controller_.hasCatalog() && !controller_.analyticsLoaded()) {
            refreshAnalytics();
        }
        if (page_stack_->currentWidget() == midi_patterns_view_ && controller_.hasCatalog() && controller_.midiPatterns().empty()) {
            refreshMidiPatterns();
        }
        if (page_stack_->currentWidget() == playlist_preview_view_ && controller_.hasCatalog()) {
            refreshPlaylistPreview();
        }
        if (page_stack_->currentWidget() == samples_view_ && controller_.hasCatalog() && controller_.samples().empty()) {
            refreshSamples();
        }
        if (page_stack_->currentWidget() == health_view_ && controller_.hasCatalog() && controller_.healthIssues().empty()) {
            refreshHealthIssues();
        }
        if (page_stack_->currentWidget() == scan_errors_view_ && controller_.hasCatalog() && controller_.scanErrors().empty()) {
            refreshScanErrors();
        }
        updateActions();
        saveSettings();
    });
    connect(catalog_view_, &CatalogView::refreshRequested, this, &MainWindow::refreshProjects);
    connect(catalog_view_, &CatalogView::viewProjectRequested, this, &MainWindow::showProjectView);
    connect(catalog_view_, &CatalogView::versionControlRequested, this, &MainWindow::showVersionControl);
    connect(catalog_view_, &CatalogView::openProjectRequested, &controller_, &CatalogController::openSelectedProject);
    connect(catalog_view_, &CatalogView::revealProjectRequested, &controller_, &CatalogController::revealSelectedProject);
    connect(catalog_view_, &CatalogView::repairProjectsRequested, this, [this](const QStringList& paths) {
        repairFlpPaths(paths);
    });
    connect(catalog_view_, &CatalogView::favoriteChangeRequested, &controller_, &CatalogController::setFavorite);
    connect(catalog_view_, &CatalogView::tagChangeRequested, &controller_, &CatalogController::setTag);
    connect(catalog_view_, &CatalogView::selectionChanged, this, [this]() {
        const auto groupKey = catalog_view_->selectedGroupKey();
        if (!groupKey.isEmpty()) {
            active_project_group_key_ = groupKey;
        }
        updateActions();
    });
    connect(midi_patterns_view_, &MidiPatternsView::refreshRequested, this, &MainWindow::refreshMidiPatterns);
    connect(midi_patterns_view_, &MidiPatternsView::openProjectRequested, &controller_, &CatalogController::openSelectedProject);
    connect(midi_patterns_view_, &MidiPatternsView::revealProjectRequested, &controller_, &CatalogController::revealSelectedProject);
    connect(midi_patterns_view_, &MidiPatternsView::detailsRequested, this, &MainWindow::showMidiPatternDetails);
    connect(midi_patterns_view_, &MidiPatternsView::detailPrefetchRequested, &controller_, &CatalogController::requestMidiPatternDetail);
    connect(midi_patterns_view_, &MidiPatternsView::similarityRequested, &controller_, &CatalogController::findSimilarMidiPatterns);
    connect(midi_patterns_view_, &MidiPatternsView::buildSimilarityIndexRequested, &controller_, &CatalogController::buildMidiSimilarityIndex);
    connect(midi_patterns_view_, &MidiPatternsView::statusMessage, this, [this](const QString& message) {
        status_label_->setText(message);
    });
    connect(midi_patterns_view_, &MidiPatternsView::previewRequested, this, [this](std::int64_t patternRowId, double startRatio) {
        const auto previewId = QStringLiteral("midi:%1").arg(patternRowId);
        if (preview_controller_.isPlaying(previewId) && startRatio <= 0.001) {
            preview_controller_.stop();
            return;
        }
        if (auto detail = controller_.cachedMidiPatternDetail(patternRowId)) {
            midi_patterns_view_->updatePatternDetail(*detail);
            preview_controller_.playMidiPattern(previewId, *detail, startRatio);
            return;
        }
        pending_midi_previews_.insert(patternRowId, startRatio);
        controller_.requestMidiPatternDetail(patternRowId);
        status_label_->setText(QStringLiteral("Loading actual MIDI notes..."));
    });
    connect(midi_patterns_view_, &MidiPatternsView::selectionChanged, this, [this]() {
        const auto groupKey = midi_patterns_view_->selectedGroupKey();
        if (!groupKey.isEmpty()) {
            active_project_group_key_ = groupKey;
        }
        updateActions();
    });
    connect(playlist_preview_view_, &PlaylistPreviewView::refreshRequested, this, &MainWindow::refreshPlaylistPreview);
    connect(playlist_preview_view_, &PlaylistPreviewView::versionHistoryRequested, &controller_, &CatalogController::requestProjectHistory);
    connect(playlist_preview_view_, &PlaylistPreviewView::versionComparisonRequested, &controller_, &CatalogController::requestProjectComparison);
    connect(playlist_preview_view_, &PlaylistPreviewView::versionOpenFileRequested, &controller_, &CatalogController::openFilePath);
    connect(playlist_preview_view_, &PlaylistPreviewView::versionRevealFileRequested, &controller_, &CatalogController::revealFilePath);
    connect(samples_view_, &SamplesView::refreshRequested, this, &MainWindow::refreshSamples);
    connect(samples_view_, &SamplesView::sampleSelected, this, &MainWindow::loadSampleSources);
    connect(samples_view_, &SamplesView::samplePreviewRequested, this, [this](const QString& previewId, const QString& path, double startRatio) {
        preview_controller_.playSample(previewId, path, startRatio);
    });
    connect(samples_view_, &SamplesView::similarityRequested, &controller_, &CatalogController::findSimilarSamples);
    connect(playlist_preview_view_, &PlaylistPreviewView::similarSamplesRequested, this, [this](const QString& sampleKey, const QString& sampleName) {
        // Results show on the Samples page, which holds the player and the similarity list
        nav_list_->setCurrentRow(kSamplesPage);
        samples_view_->findSimilarTo(sampleKey, sampleName);
    });
    connect(samples_view_, &SamplesView::revealSampleRequested, &controller_, &CatalogController::revealFilePath);
    connect(samples_view_, &SamplesView::viewProjectRequested, this, &MainWindow::showProjectView);
    connect(samples_view_, &SamplesView::openProjectRequested, &controller_, &CatalogController::openSelectedProject);
    connect(samples_view_, &SamplesView::revealProjectRequested, &controller_, &CatalogController::revealSelectedProject);
    connect(samples_view_, &SamplesView::selectionChanged, this, [this]() {
        const auto groupKey = samples_view_->selectedSourceGroupKey();
        if (!groupKey.isEmpty()) {
            active_project_group_key_ = groupKey;
        }
        updateActions();
    });
    connect(analytics_view_, &AnalyticsView::refreshRequested, this, &MainWindow::refreshAnalytics);
    connect(health_view_, &HealthView::refreshRequested, this, &MainWindow::refreshHealthIssues);
    connect(scan_errors_view_, &ScanErrorsView::refreshRequested, this, &MainWindow::refreshScanErrors);
    connect(scan_errors_view_, &ScanErrorsView::revealRequested, &controller_, &CatalogController::revealFilePath);
    connect(scan_errors_view_, &ScanErrorsView::repairRequested, this, [this](const QStringList& paths, const QStringList& scanErrors) {
        repairFlpPaths(paths, scanErrors);
    });
    connect(&controller_, &CatalogController::midiPatternDetailLoaded, this, [this](std::int64_t patternRowId, const session_atlas::catalog::MidiPatternRow& row) {
        midi_patterns_view_->updatePatternDetail(row);
        preview_controller_.prepareMidiPattern(QStringLiteral("midi:%1").arg(patternRowId), row);
        if (pending_midi_detail_dialogs_.remove(patternRowId) > 0) {
            MidiPatternDetailDialog dialog(row, this);
            dialog.exec();
        }
        const auto pending = pending_midi_previews_.find(patternRowId);
        if (pending == pending_midi_previews_.end()) {
            return;
        }
        const auto startRatio = *pending;
        pending_midi_previews_.erase(pending);
        preview_controller_.playMidiPattern(QStringLiteral("midi:%1").arg(patternRowId), row, startRatio);
    });
    connect(&controller_, &CatalogController::midiPatternDetailFailed, this, [this](std::int64_t patternRowId, const QString& message) {
        pending_midi_detail_dialogs_.remove(patternRowId);
        pending_midi_previews_.remove(patternRowId);
        status_label_->setText(message);
    });
    connect(&controller_, &CatalogController::playlistPreviewLoaded, this, [this](const QString& groupKey, const session_atlas::flp::PlaylistPreview& preview) {
        if (!isCurrentProjectPreviewResponse(groupKey)) {
            return;
        }
        finishProjectPreviewProgress(groupKey);
        playlist_preview_view_->setPreview(groupKey, preview);
    });
    connect(&controller_, &CatalogController::playlistPreviewFailed, this, [this](const QString& groupKey, const QString& message) {
        if (!isCurrentProjectPreviewResponse(groupKey)) {
            return;
        }
        playlist_preview_view_->setError(message);
        finishProjectPreviewProgress(groupKey);
        status_label_->setText(message);
    });
    connect(&controller_, &CatalogController::projectDetailLoading, this, [this](const QString& groupKey) {
        if (isCurrentProjectPreviewResponse(groupKey)) {
            if (preview_loading_active_ && preview_progress_target_ < 35) {
                preview_progress_target_ = 35;
            }
            playlist_preview_view_->setProjectDetailLoading(groupKey);
        }
    });
    connect(&controller_, &CatalogController::projectDetailLoaded, this, [this](const QString& groupKey, const session_atlas::catalog::GroupDetail& detail) {
        if (!isCurrentProjectPreviewResponse(groupKey)) {
            return;
        }
        finishProjectPreviewProgress(groupKey);
        playlist_preview_view_->setProjectDetail(groupKey, detail);
    });
    connect(&controller_, &CatalogController::projectDetailFailed, this, [this](const QString& groupKey, const QString& message) {
        if (!isCurrentProjectPreviewResponse(groupKey)) {
            return;
        }
        playlist_preview_view_->setProjectDetailError(groupKey, message);
        finishProjectPreviewProgress(groupKey);
    });
    connect(&controller_, &CatalogController::projectHistoryLoading, playlist_preview_view_, &PlaylistPreviewView::setVersionControlHistoryLoading);
    connect(&controller_, &CatalogController::projectHistoryLoaded, playlist_preview_view_, &PlaylistPreviewView::setVersionControlHistory);
    connect(&controller_, &CatalogController::projectHistoryFailed, playlist_preview_view_, &PlaylistPreviewView::setVersionControlError);
    connect(&controller_, &CatalogController::projectComparisonLoading, this, [this](const QString& groupKey, std::int64_t, std::int64_t) {
        playlist_preview_view_->setVersionControlComparisonLoading(groupKey);
    });
    connect(&controller_, &CatalogController::projectComparisonLoaded, playlist_preview_view_, &PlaylistPreviewView::setVersionControlComparison);
    connect(&controller_, &CatalogController::projectComparisonFailed, playlist_preview_view_, &PlaylistPreviewView::setVersionControlError);
    connect(&preview_controller_, &NativePreviewController::errorOccurred, this, [this](const QString& message) {
        status_label_->setText(message);
    });

    connect(&controller_, &CatalogController::catalogOpened, this, [this](const QString& path) {
        catalog_label_->setText(QDir::toNativeSeparators(path));
        catalog_label_->setToolTip(QDir::toNativeSeparators(path));
        setWindowTitle(QStringLiteral("%1 - %2").arg(QFileInfo(path).fileName(), QApplication::applicationDisplayName()));
        active_project_group_key_.clear();
        analytics_view_->clear();
        midi_patterns_view_->setRows({}, {}, 0);
        playlist_preview_view_->clear();
        samples_view_->setRows({}, {}, 0);
        samples_view_->setSources({});
        pending_midi_detail_dialogs_.clear();
        pending_midi_previews_.clear();
        health_view_->setRows({}, 0);
        scan_errors_view_->setRows({});
        updateActions();
        saveSettings();
        refreshProjects();
        if (page_stack_->currentWidget() == analytics_view_) {
            refreshAnalytics();
        } else if (page_stack_->currentWidget() == midi_patterns_view_) {
            refreshMidiPatterns();
        } else if (page_stack_->currentWidget() == playlist_preview_view_) {
            refreshPlaylistPreview();
        } else if (page_stack_->currentWidget() == samples_view_) {
            refreshSamples();
        } else if (page_stack_->currentWidget() == health_view_) {
            refreshHealthIssues();
        } else if (page_stack_->currentWidget() == scan_errors_view_) {
            refreshScanErrors();
        }
    });
    connect(&controller_, &CatalogController::lookupsChanged, this, [this]() {
        catalog_view_->setFilterLookups(controller_.lookups());
    });
    connect(&controller_, &CatalogController::projectsChanged, this, [this]() {
        catalog_view_->setRows(controller_.projects(), controller_.projectTotal());
        updateActions();
    });
    connect(&controller_, &CatalogController::midiSimilarPatternsLoaded, midi_patterns_view_, &MidiPatternsView::showSimilarityResults);
    connect(&controller_, &CatalogController::similarSamplesLoaded, samples_view_, &SamplesView::showSimilarityResults);
    connect(&controller_, &CatalogController::favoriteChanged, this, [this](const QString& groupKey, bool favorite) {
        catalog_view_->setFavorite(groupKey, favorite);
    });
    connect(&controller_, &CatalogController::analyticsChanged, this, [this]() {
        analytics_view_->setData(controller_.stats(), controller_.analytics());
    });
    connect(&controller_, &CatalogController::midiPatternsChanged, this, [this]() {
        midi_patterns_view_->setRows(controller_.midiPatterns(), controller_.midiStats(), controller_.midiPatternTotal());
    });
    connect(&controller_, &CatalogController::samplesChanged, this, [this]() {
        samples_view_->setRows(controller_.samples(), controller_.sampleStats(), controller_.sampleTotal());
    });
    connect(&controller_, &CatalogController::sampleSourcesChanged, this, [this]() {
        samples_view_->setSources(controller_.sampleSources());
    });
    connect(&controller_, &CatalogController::healthIssuesChanged, this, [this]() {
        health_view_->setRows(controller_.healthIssues(), controller_.healthIssueTotal());
    });
    connect(&controller_, &CatalogController::scanErrorsChanged, this, [this]() {
        scan_errors_view_->setRows(controller_.scanErrors());
    });
    connect(&controller_, &CatalogController::statusChanged, this, [this](const QString& message) {
        status_label_->setText(message);
    });
    connect(&controller_, &CatalogController::jobChanged, this, &MainWindow::updateJobStatus);
    connect(&controller_, &CatalogController::errorOccurred, this, &MainWindow::showError);
}

void MainWindow::restoreSettings() {
    auto settings = app_settings::open();
    auto themeKey = settings->value(QStringLiteral("ui/theme"), app_theme::themeKey(app_theme::currentTheme())).toString();
    if (settings->value(QStringLiteral("ui/themeVersion"), 0).toInt() < 2
        && (themeKey == QStringLiteral("umber") || themeKey == QStringLiteral("graphite"))) {
        themeKey = app_theme::themeKey(app_theme::Theme::FLStudio);
    }
    applyTheme(app_theme::themeFromKey(themeKey), false);
    restoreGeometry(settings->value(QStringLiteral("mainWindow/geometry")).toByteArray());
    restoreState(settings->value(QStringLiteral("mainWindow/state")).toByteArray());
    sample_search_folders_ = settings->value(QStringLiteral("health/sampleSearchFolders")).toStringList();
    controller_.setSampleSearchFolders(sample_search_folders_);

    if (nav_list_) {
        const auto pageName = settings->value(QStringLiteral("ui/pageName"), QStringLiteral("Catalog")).toString();
        int page = pageName == QStringLiteral("Project View") ? kProjectPage : kCatalogPage;
        for (int row = 0; row < nav_list_->count(); ++row) {
            if (nav_list_->item(row) && nav_list_->item(row)->text() == pageName) {
                page = row;
                break;
            }
        }
        if (session_atlas::demo::enabled && page == kProjectPage) {
            page = kCatalogPage;
        }
        nav_list_->setCurrentRow(page);
    }

    const auto catalogPath = settings->value(QStringLiteral("catalog/lastPath")).toString();
    // auto-open last catalog but only if sqlite3.dll is found silently - don't prompt on every startup
    if (!catalogPath.isEmpty() && QFileInfo::exists(catalogPath)) {
        QString sqliteDllPath;
        if (resolveSqliteDll(sqliteDllPath, false)) {
            controller_.openCatalog(catalogPath, sqliteDllPath);
        }
    }
}

void MainWindow::saveSettings() {
    auto settings = app_settings::open();
    settings->setValue(QStringLiteral("mainWindow/geometry"), saveGeometry());
    settings->setValue(QStringLiteral("mainWindow/state"), saveState());
    settings->setValue(QStringLiteral("ui/theme"), app_theme::themeKey(app_theme::currentTheme()));
    settings->setValue(QStringLiteral("ui/themeVersion"), 2);
    if (nav_list_ && nav_list_->currentItem()) {
        settings->setValue(QStringLiteral("ui/pageName"), nav_list_->currentItem()->text());
    }
    settings->setValue(QStringLiteral("health/sampleSearchFolders"), sample_search_folders_);
    if (controller_.hasCatalog()) {
        settings->setValue(QStringLiteral("catalog/lastPath"), controller_.databasePath());
    }
}

// -=-=- action state and theme management -=-=-

void MainWindow::updateActions() {
    const auto hasCatalog = controller_.hasCatalog();
    const auto onCatalogPage = !page_stack_ || page_stack_->currentWidget() == catalog_view_;
    const auto onMidiPatternsPage = page_stack_ && page_stack_->currentWidget() == midi_patterns_view_;
    const auto onPlaylistPreviewPage = page_stack_ && page_stack_->currentWidget() == playlist_preview_view_;
    const auto onSamplesPage = page_stack_ && page_stack_->currentWidget() == samples_view_;
    const auto hasSelection = (onCatalogPage && catalog_view_ && catalog_view_->hasSelection())
                              || (onMidiPatternsPage && midi_patterns_view_ && midi_patterns_view_->hasSelection())
                              || (onPlaylistPreviewPage && !active_project_group_key_.isEmpty())
                              || (onSamplesPage && samples_view_ && samples_view_->hasSourceSelection());
    scan_action_->setEnabled(true);
    refresh_action_->setEnabled(hasCatalog);
    focus_search_action_->setEnabled(true);
    clear_filters_action_->setEnabled(hasCatalog);
    open_project_action_->setEnabled(hasCatalog && hasSelection);
    reveal_project_action_->setEnabled(hasCatalog && hasSelection);
    version_control_action_->setEnabled(false); // TEMPORARILY DISABLED - WIP
    export_csv_action_->setEnabled(hasCatalog);
    export_json_action_->setEnabled(hasCatalog);
    sample_search_folders_action_->setEnabled(!catalog_job_active_);
    refresh_health_action_->setEnabled(hasCatalog);
    rescan_changed_action_->setEnabled(hasCatalog);
    build_midi_similarity_action_->setEnabled(hasCatalog);
    build_sample_acoustic_action_->setEnabled(hasCatalog);
    prune_deleted_action_->setEnabled(hasCatalog);
    optimize_database_action_->setEnabled(hasCatalog);
    vacuum_database_action_->setEnabled(hasCatalog);
}

void MainWindow::requestProjectPreviewLoad(const QString& groupKey) {
    if (session_atlas::demo::enabled) {
        return;
    }
    if (groupKey.isEmpty() || !playlist_preview_view_) {
        return;
    }
    active_project_group_key_ = groupKey;
    beginProjectPreviewProgress(groupKey);
    playlist_preview_view_->setLoading(groupKey);
    playlist_preview_view_->setProjectDetailLoading(groupKey);
    controller_.requestProjectDetail(groupKey);
    controller_.requestPlaylistPreview(groupKey);
}

bool MainWindow::isCurrentProjectPreviewResponse(const QString& groupKey) const {
    if (groupKey.isEmpty()) {
        return false;
    }
    if (!preview_loading_group_key_.isEmpty()) {
        return groupKey == preview_loading_group_key_;
    }
    return active_project_group_key_.isEmpty() || groupKey == active_project_group_key_;
}
