#include "analytics_view.h"

#include "ui_format.h"

#include "app_theme.h"
#include "row_highlight_delegate.h"
#include "ui_primitives.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTabBar>
#include <QTabWidget>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace catalog = session_atlas::catalog;

namespace {
// -=-=- helper structs and formatters (bytes, time, percentages, colors) -=-=-

struct BarDatum {
    QString label;
    QString detail;
    double value = 0.0;
    QColor color;
    QString valueText;
};

struct OverviewFact {
    QString label;
    QString value;
    QString detail;
};

struct OverviewRatio {
    QString label;
    QString detail;
    double numerator = 0.0;
    double denominator = 0.0;
    QColor color;
};

using session_atlas::ui::text;

QString bytesText(std::uintmax_t bytes) {
    constexpr double gib = 1024.0 * 1024.0 * 1024.0;
    constexpr double mib = 1024.0 * 1024.0;
    if (bytes >= static_cast<std::uintmax_t>(gib)) {
        return QStringLiteral("%1 GiB").arg(static_cast<double>(bytes) / gib, 0, 'f', 1);
    }
    return QStringLiteral("%1 MiB").arg(static_cast<double>(bytes) / mib, 0, 'f', 1);
}

QString timeText(double seconds) {
    const auto total = static_cast<qint64>(seconds + 0.5);
    const auto hours = total / 3600;
    const auto minutes = (total % 3600) / 60;
    if (hours <= 0) {
        return QStringLiteral("%1m").arg(minutes);
    }
    return QStringLiteral("%1h %2m").arg(hours).arg(minutes, 2, 10, QLatin1Char('0'));
}

QString percentText(double numerator, double denominator) {
    if (denominator <= 0.0) {
        return QString();
    }
    return QStringLiteral("%1%").arg((numerator * 100.0) / denominator, 0, 'f', numerator >= denominator ? 0 : 1);
}

QTableWidgetItem* item(const QString& value) {
    auto* cell = new QTableWidgetItem(value);
    cell->setFlags(cell->flags() & ~Qt::ItemIsEditable);
    return cell;
}

QTableWidgetItem* numberItem(std::size_t value) {
    auto* cell = item(QString::number(static_cast<qulonglong>(value)));
    cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    return cell;
}

QTableWidgetItem* percentItem(std::size_t value, std::size_t denominator) {
    auto* cell = item(percentText(static_cast<double>(value), static_cast<double>(denominator)));
    cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    return cell;
}

QTableWidgetItem* timeItem(double seconds) {
    auto* cell = item(timeText(seconds));
    cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    return cell;
}

QColor chartColor(int index) {
    const std::array<QColor, 8> colors{
        app_theme::color(app_theme::ColorRole::Accent),
        app_theme::color(app_theme::ColorRole::Success),
        app_theme::color(app_theme::ColorRole::AccentBlue),
        app_theme::color(app_theme::ColorRole::Warning),
        app_theme::color(app_theme::ColorRole::AccentViolet),
        app_theme::color(app_theme::ColorRole::Error),
        app_theme::mix(app_theme::color(app_theme::ColorRole::AccentBlue), app_theme::color(app_theme::ColorRole::Accent), 0.38),
        app_theme::mix(app_theme::color(app_theme::ColorRole::Warning), app_theme::color(app_theme::ColorRole::Success), 0.20),
    };
    return colors[static_cast<std::size_t>(index) % colors.size()];
}

int comboLimit(const QComboBox* combo, int fallback = 50) {
    if (!combo) {
        return fallback;
    }
    return std::max(1, combo->currentData().toInt());
}

QComboBox* makeLimitCombo(QWidget* parent, int selected) {
    auto* combo = new QComboBox(parent);
    const QList<int> values{12, 24, 50, 100, 200, 500, 1000, 2500};
    for (const auto value : values) {
        combo->addItem(QStringLiteral("Top %L1").arg(value), value);
        if (value == selected) {
            combo->setCurrentIndex(combo->count() - 1);
        }
    }
    session_atlas::ui::addShowAllOption(combo);
    return combo;
}

void configureTable(QTableWidget* table) {
    table->setAlternatingRowColors(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->verticalHeader()->setVisible(false);
    table->horizontalHeader()->setStretchLastSection(true);
    installContinuousRowHighlighting(table);
    table->setSortingEnabled(true);
}

void clearLayout(QLayout* layout) {
    if (!layout) {
        return;
    }
    while (auto* child = layout->takeAt(0)) {
        if (child->widget()) {
            child->widget()->deleteLater();
        }
        delete child;
    }
}

QFrame* metricCard(QWidget* parent, const QString& title, const QString& value, const QString& sub = QString()) {
    auto* frame = new QFrame(parent);
    session_atlas::ui::applyMetricCardRole(frame);
    frame->setFrameShape(QFrame::StyledPanel);
    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(3);

    auto* titleLabel = new QLabel(title, frame);
    layout->addWidget(titleLabel);

    auto* valueLabel = new QLabel(value, frame);
    QFont valueFont = valueLabel->font();
    valueFont.setBold(true);
    valueFont.setPointSize(valueFont.pointSize() + 4);
    valueLabel->setFont(valueFont);
    layout->addWidget(valueLabel);

    auto* subLabel = new QLabel(sub, frame);
    session_atlas::ui::applyMetricLabelRoles(titleLabel, valueLabel, subLabel);
    layout->addWidget(subLabel);
    return frame;
}

QString fallbackText(const QString& value, const QString& fallback = QStringLiteral("Not yet")) {
    return value.trimmed().isEmpty() ? fallback : value;
}

int ratioProgressValue(double numerator, double denominator) {
    if (denominator <= 0.0) {
        return 0;
    }
    const auto value = static_cast<int>(std::round((numerator / denominator) * 1000.0));
    return std::clamp(value, 0, 1000);
}

QString ratioValueText(double numerator, double denominator) {
    if (denominator <= 0.0) {
        return QStringLiteral("No data");
    }
    return QStringLiteral("%1 / %2 (%3)")
        .arg(static_cast<qulonglong>(std::llround(numerator)))
        .arg(static_cast<qulonglong>(std::llround(denominator)))
        .arg(percentText(numerator, denominator));
}

QWidget* overviewFactBlock(QWidget* parent, const OverviewFact& fact) {
    auto* block = new QWidget(parent);
    auto* layout = new QVBoxLayout(block);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);

    auto* label = new QLabel(fact.label, block);
    label->setObjectName(session_atlas::ui::metricCardTitleName());
    label->setWordWrap(true);
    layout->addWidget(label);

    auto* value = new QLabel(fact.value, block);
    value->setObjectName(session_atlas::ui::metricCardValueName());
    value->setWordWrap(true);
    QFont valueFont = value->font();
    valueFont.setBold(true);
    valueFont.setPointSize(valueFont.pointSize() + 2);
    value->setFont(valueFont);
    layout->addWidget(value);

    auto* detail = new QLabel(fact.detail, block);
    detail->setObjectName(session_atlas::ui::metricCardSubName());
    detail->setWordWrap(true);
    detail->setVisible(!fact.detail.isEmpty());
    layout->addWidget(detail);
    return block;
}

void addOverviewRatio(QVBoxLayout* layout, QWidget* parent, const OverviewRatio& ratio) {
    auto* row = new QWidget(parent);
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(8);

    auto* label = new QLabel(ratio.label, row);
    label->setObjectName(session_atlas::ui::metricCardTitleName());
    label->setWordWrap(true);
    rowLayout->addWidget(label, 1);

    auto* value = new QLabel(ratioValueText(ratio.numerator, ratio.denominator), row);
    value->setObjectName(session_atlas::ui::metricCardSubName());
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    rowLayout->addWidget(value);
    layout->addWidget(row);

    auto* progress = new QProgressBar(parent);
    progress->setRange(0, 1000);
    progress->setValue(ratioProgressValue(ratio.numerator, ratio.denominator));
    progress->setTextVisible(false);
    progress->setToolTip(ratio.detail);
    progress->setStyleSheet(QStringLiteral("QProgressBar::chunk { background: %1; border-radius: 4px; }").arg(ratio.color.name(QColor::HexRgb)));
    layout->addWidget(progress);
}

QFrame* overviewSectionCard(QWidget* parent,
                            const QString& title,
                            const QString& subtitle,
                            const QString& status,
                            session_atlas::ui::StatusTone tone,
                            const std::vector<OverviewFact>& facts,
                            const std::vector<OverviewRatio>& ratios) {
    auto* frame = new QFrame(parent);
    session_atlas::ui::applyMetricCardRole(frame);
    frame->setFrameShape(QFrame::StyledPanel);

    auto* layout = new QVBoxLayout(frame);
    layout->setContentsMargins(14, 12, 14, 12);
    layout->setSpacing(10);

    auto* header = new QWidget(frame);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto* titleLabel = new QLabel(title, header);
    titleLabel->setObjectName(session_atlas::ui::metricCardValueName());
    QFont titleFont = titleLabel->font();
    titleFont.setBold(true);
    titleLabel->setFont(titleFont);
    headerLayout->addWidget(titleLabel, 1);

    if (!status.isEmpty()) {
        headerLayout->addWidget(session_atlas::ui::makeStatusChip(status, tone, header));
    }
    layout->addWidget(header);

    auto* subtitleLabel = new QLabel(subtitle, frame);
    subtitleLabel->setObjectName(session_atlas::ui::metricCardSubName());
    subtitleLabel->setWordWrap(true);
    subtitleLabel->setVisible(!subtitle.isEmpty());
    layout->addWidget(subtitleLabel);

    auto* factsGrid = new QGridLayout;
    factsGrid->setContentsMargins(0, 0, 0, 0);
    factsGrid->setHorizontalSpacing(16);
    factsGrid->setVerticalSpacing(10);
    for (int index = 0; index < static_cast<int>(facts.size()); ++index) {
        factsGrid->addWidget(overviewFactBlock(frame, facts[static_cast<std::size_t>(index)]), index / 2, index % 2);
    }
    layout->addLayout(factsGrid);

    if (!ratios.empty()) {
        for (const auto& ratio : ratios) {
            addOverviewRatio(layout, frame, ratio);
        }
    }
    layout->addStretch(1);
    return frame;
}

session_atlas::ui::StatusTone healthTone(std::size_t issues, std::size_t unverified, std::size_t deferred, std::size_t errors) {
    if (issues > 0 || errors > 0) {
        return session_atlas::ui::StatusTone::Error;
    }
    if (unverified > 0 || deferred > 0) {
        return session_atlas::ui::StatusTone::Warning;
    }
    return session_atlas::ui::StatusTone::Success;
}

QString healthStatusText(std::size_t issues, std::size_t unverified, std::size_t deferred, std::size_t errors) {
    if (issues > 0 || errors > 0) {
        return QStringLiteral("Issues");
    }
    if (unverified > 0 || deferred > 0) {
        return QStringLiteral("Review");
    }
    return QStringLiteral("Clean");
}

QString sampleLabel(const QString& path) {
    const auto fileName = QFileInfo(path).fileName();
    return fileName.isEmpty() ? path : fileName;
}

}  // namespace

// -=-=- BarChartWidget: simple bar chart with hover tooltips drawn via QPainter -=-=-
class BarChartWidget : public QWidget {
public:
    explicit BarChartWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setMinimumHeight(180);
    }

    void setData(std::vector<BarDatum> data) {
        data_ = std::move(data);
        hovered_ = -1;
        setMinimumHeight(std::max(180, 52 + static_cast<int>(data_.size()) * rowHeight()));
        updateGeometry();
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.fillRect(rect(), app_theme::color(app_theme::ColorRole::TableBase));

        const QRect panel = rect().adjusted(0, 0, -1, -1);
        painter.setPen(QPen(app_theme::color(app_theme::ColorRole::Border), 1));
        painter.drawRoundedRect(panel, 8, 8);

        if (data_.empty()) {
            painter.setPen(app_theme::color(app_theme::ColorRole::TextMuted));
            painter.drawText(rect(), Qt::AlignCenter, QStringLiteral("No data"));
            return;
        }

        const auto maxIt = std::max_element(data_.begin(), data_.end(), [](const BarDatum& left, const BarDatum& right) {
            return left.value < right.value;
        });
        // maxValue = 1.0 minimum prevents division by zero when all values are 0 (empty catalog)
        const double maxValue = std::max(1.0, maxIt == data_.end() ? 1.0 : maxIt->value);

        const int left = 14;
        const int top = 34;
        const int valueWidth = 78;
        const int labelWidth = std::clamp(width() / 3, 150, 280);
        const int barLeft = left + labelWidth + 12;
        const int barRight = width() - valueWidth - 20;
        const int barWidth = std::max(24, barRight - barLeft);

        painter.setPen(app_theme::color(app_theme::ColorRole::TextSecondary));
        painter.drawText(QRect(left, 8, width() - 2 * left, 18), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("Hover bars for exact values"));

        const QFontMetrics metrics(font());
        for (int index = 0; index < static_cast<int>(data_.size()); ++index) {
            const auto& datum = data_[static_cast<std::size_t>(index)];
            const int y = top + index * rowHeight();
            const QRect rowRect(8, y - 3, width() - 16, rowHeight());
            if (index == hovered_) {
                painter.fillRect(rowRect, app_theme::color(app_theme::ColorRole::TableHover));
            }

            painter.setPen(app_theme::color(app_theme::ColorRole::TextPrimary));
            painter.drawText(QRect(left, y, labelWidth, 20), Qt::AlignVCenter | Qt::AlignLeft, metrics.elidedText(datum.label, Qt::ElideMiddle, labelWidth));

            const QRect track(barLeft, y + 5, barWidth, 10);
            painter.setPen(Qt::NoPen);
            painter.setBrush(app_theme::color(app_theme::ColorRole::SurfaceRaised));
            painter.drawRoundedRect(track, 5, 5);

            const int fillWidth = std::max(2, static_cast<int>(std::round((datum.value / maxValue) * barWidth)));
            const QRect fill(track.left(), track.top(), fillWidth, track.height());
            painter.setBrush(index == hovered_ ? datum.color.lighter(120) : datum.color);
            painter.drawRoundedRect(fill, 5, 5);

            painter.setPen(app_theme::color(app_theme::ColorRole::TextSecondary));
            painter.drawText(QRect(barRight + 8, y, valueWidth, 20),
                             Qt::AlignVCenter | Qt::AlignRight,
                             datum.valueText.isEmpty() ? QString::number(static_cast<qulonglong>(std::llround(datum.value))) : datum.valueText);
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        const int hit = hitTest(event->position().toPoint());
        if (hit != hovered_) {
            hovered_ = hit;
            update();
        }
        if (hit >= 0 && hit < static_cast<int>(data_.size())) {
            const auto& datum = data_[static_cast<std::size_t>(hit)];
            QToolTip::showText(event->globalPosition().toPoint(), datum.detail.isEmpty() ? datum.label : datum.detail, this);
        }
    }

    void leaveEvent(QEvent*) override {
        hovered_ = -1;
        QToolTip::hideText();
        update();
    }

private:
    static int rowHeight() {
        return 28;
    }

    int hitTest(const QPoint& point) const {
        const int index = (point.y() - 34) / rowHeight();
        if (index < 0 || index >= static_cast<int>(data_.size())) {
            return -1;
        }
        return index;
    }

    std::vector<BarDatum> data_;
    int hovered_ = -1;
};

AnalyticsView::AnalyticsView(QWidget* parent) : QWidget(parent) {
    buildUi();
}

std::size_t AnalyticsView::limit() const {
    int value = 50;
    for (const auto* combo : {plugins_limit_combo_, vendors_limit_combo_, samples_limit_combo_, versions_limit_combo_, years_limit_combo_, time_limit_combo_}) {
        value = std::max(value, comboLimit(combo, value));
    }
    return static_cast<std::size_t>(value);
}

double AnalyticsView::tempoBucketSize() const {
    if (!tempo_bucket_combo_) {
        return 5.0;
    }
    return tempo_bucket_combo_->currentData().toDouble();
}

void AnalyticsView::setData(const catalog::CatalogStats& stats, const catalog::CatalogAnalytics& analytics) {
    fillOverview(stats, analytics);
    fillUsageSection(plugins_chart_, plugins_table_, plugins_limit_combo_, analytics.plugins, QStringLiteral("Plugin"), stats.groups);
    fillUsageSection(vendors_chart_, vendors_table_, vendors_limit_combo_, analytics.vendors, QStringLiteral("Vendor"), stats.groups);
    fillUsageSection(samples_chart_, samples_table_, samples_limit_combo_, analytics.samples, QStringLiteral("Sample"), stats.groups);
    fillUsageSection(versions_chart_, versions_table_, versions_limit_combo_, analytics.versions, QStringLiteral("FL Version"), stats.groups);
    fillIntegerSection(years_chart_, years_table_, years_limit_combo_, analytics.yearly_activity, QStringLiteral("Year"), stats.groups);
    fillTempoSection(tempo_chart_, tempo_table_, analytics.tempo_histogram, stats.groups);
    fillTimeSection(stats, analytics);
    summary_label_->setText(QStringLiteral("%1 projects, %2 files, %3 MIDI patterns")
                                .arg(static_cast<qulonglong>(stats.groups))
                                .arg(static_cast<qulonglong>(stats.files))
                                .arg(static_cast<qulonglong>(stats.midi_patterns)));
}

void AnalyticsView::clear() {
    summary_label_->setText(QStringLiteral("0 projects, 0 files"));
    clearLayout(metrics_layout_);
    clearLayout(overview_sections_layout_);
    for (auto* chart : {plugins_chart_, vendors_chart_, samples_chart_, versions_chart_, years_chart_, tempo_chart_, time_projects_chart_, time_years_chart_}) {
        if (chart) {
            chart->setData({});
        }
    }
    for (auto* table : {overview_table_, plugins_table_, vendors_table_, samples_table_, versions_table_, years_table_, tempo_table_, time_projects_table_, time_years_table_, health_table_}) {
        if (table) {
            table->setRowCount(0);
        }
    }
}

// -=-=- AnalyticsView: overview tab + 6 ranked tabs, each with chart/table toggle -=-=-

void AnalyticsView::buildUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);

    const auto header = session_atlas::ui::makePageHeader(this, QStringLiteral("Analytics"), QStringLiteral("Catalog totals, useful distributions, and library health"));
    layout->addWidget(header.frame);

    auto* page_surface = session_atlas::ui::makePageSurface(this);
    auto* page_layout = new QVBoxLayout(page_surface);
    page_layout->setContentsMargins(8, 8, 8, 8);
    page_layout->setSpacing(8);

    auto* controls = session_atlas::ui::makeFilterPanel(page_surface, QStringLiteral("primary"));
    auto* controlsLayout = new QHBoxLayout(controls);
    controlsLayout->setContentsMargins(6, 6, 6, 6);
    controlsLayout->setSpacing(6);

    const auto viewGroup = session_atlas::ui::makeFilterGroup(controls, QStringLiteral("View"));
    view_mode_combo_ = new QComboBox(viewGroup.frame);
    view_mode_combo_->addItem(QStringLiteral("Visual view"), QStringLiteral("chart"));
    view_mode_combo_->addItem(QStringLiteral("List view"), QStringLiteral("list"));
    viewGroup.controls->addWidget(view_mode_combo_);
    session_atlas::ui::addFilterGroup(controlsLayout, viewGroup);

    const auto actionsGroup = session_atlas::ui::makeFilterGroup(controls, QStringLiteral("Actions"), QStringLiteral("actions"));
    refresh_button_ = new QPushButton(QStringLiteral("Refresh"), actionsGroup.frame);
    session_atlas::ui::setControlRole(refresh_button_, QStringLiteral("primary"));
    actionsGroup.controls->addWidget(refresh_button_);
    session_atlas::ui::addFilterGroup(controlsLayout, actionsGroup);

    const auto summaryGroup = session_atlas::ui::makeFilterGroup(controls, QStringLiteral("Catalog summary"), QStringLiteral("summary"));
    summary_label_ = session_atlas::ui::makeSummaryChip(QStringLiteral("0 projects, 0 files"), summaryGroup.frame);
    summaryGroup.controls->addWidget(summary_label_);
    session_atlas::ui::addFilterGroup(controlsLayout, summaryGroup, 1);
    page_layout->addWidget(controls);

    tabs_ = new QTabWidget(page_surface);
    // qss squares the pane where the first tab plugs in
    tabs_->setObjectName(QStringLiteral("AnalyticsTabs"));
    tabs_->setFocusPolicy(Qt::NoFocus);
    tabs_->tabBar()->setFocusPolicy(Qt::NoFocus);
    page_layout->addWidget(tabs_, 1);
    layout->addWidget(page_surface, 1);

    auto* overview = new QWidget(tabs_);
    auto* overviewLayout = new QVBoxLayout(overview);
    overviewLayout->setContentsMargins(8, 8, 8, 8);
    metrics_layout_ = new QGridLayout;
    metrics_layout_->setHorizontalSpacing(8);
    metrics_layout_->setVerticalSpacing(8);
    overviewLayout->addLayout(metrics_layout_);

    overview_summary_widget_ = new QScrollArea(overview);
    auto* overviewSummaryScroll = qobject_cast<QScrollArea*>(overview_summary_widget_);
    overviewSummaryScroll->setWidgetResizable(true);
    auto* overviewSummaryContent = new QWidget(overviewSummaryScroll);
    overview_sections_layout_ = new QGridLayout(overviewSummaryContent);
    overview_sections_layout_->setContentsMargins(0, 0, 0, 0);
    overview_sections_layout_->setHorizontalSpacing(8);
    overview_sections_layout_->setVerticalSpacing(8);
    overviewSummaryScroll->setWidget(overviewSummaryContent);
    overviewLayout->addWidget(overview_summary_widget_, 1);

    overview_table_ = new QTableWidget(overview);
    configureTable(overview_table_);
    overviewLayout->addWidget(overview_table_, 1);
    tabs_->addTab(overview, QStringLiteral("Overview"));

    const auto rankedPage = [this](const QString& label, QComboBox** combo, BarChartWidget** chart, QTableWidget** table, int defaultLimit) {
        auto* page = new QWidget(tabs_);
        auto* pageLayout = new QVBoxLayout(page);
        pageLayout->setContentsMargins(8, 8, 8, 8);
        auto* controls = new QWidget(page);
        auto* controlsLayout = new QHBoxLayout(controls);
        controlsLayout->setContentsMargins(0, 0, 0, 0);
        auto* title = new QLabel(label, controls);
        controlsLayout->addWidget(title, 1);
        *combo = makeLimitCombo(controls, defaultLimit);
        controlsLayout->addWidget(*combo);
        pageLayout->addWidget(controls);

        auto* splitter = new QSplitter(Qt::Vertical, page);
        auto* scroll = new QScrollArea(splitter);
        scroll->setWidgetResizable(true);
        *chart = new BarChartWidget(scroll);
        scroll->setWidget(*chart);
        *table = new QTableWidget(splitter);
        configureTable(*table);
        splitter->addWidget(scroll);
        splitter->addWidget(*table);
        splitter->setStretchFactor(0, 3);
        splitter->setStretchFactor(1, 2);
        pageLayout->addWidget(splitter, 1);
        return page;
    };

    tabs_->addTab(rankedPage(QStringLiteral("Plugin usage"), &plugins_limit_combo_, &plugins_chart_, &plugins_table_, 50), QStringLiteral("Plugins"));
    tabs_->addTab(rankedPage(QStringLiteral("Vendor usage"), &vendors_limit_combo_, &vendors_chart_, &vendors_table_, 50), QStringLiteral("Vendors"));
    tabs_->addTab(rankedPage(QStringLiteral("Sample usage"), &samples_limit_combo_, &samples_chart_, &samples_table_, 50), QStringLiteral("Samples"));
    tabs_->addTab(rankedPage(QStringLiteral("FL version spread"), &versions_limit_combo_, &versions_chart_, &versions_table_, 24), QStringLiteral("Versions"));
    tabs_->addTab(rankedPage(QStringLiteral("Project activity by year"), &years_limit_combo_, &years_chart_, &years_table_, 100), QStringLiteral("Years"));

    auto* tempoPage = new QWidget(tabs_);
    auto* tempoLayout = new QVBoxLayout(tempoPage);
    tempoLayout->setContentsMargins(8, 8, 8, 8);
    auto* tempoControls = new QWidget(tempoPage);
    auto* tempoControlsLayout = new QHBoxLayout(tempoControls);
    tempoControlsLayout->setContentsMargins(0, 0, 0, 0);
    tempoControlsLayout->addWidget(new QLabel(QStringLiteral("Tempo buckets"), tempoControls), 1);
    tempo_bucket_combo_ = new QComboBox(tempoControls);
    tempo_bucket_combo_->addItem(QStringLiteral("2 BPM"), 2.0);
    tempo_bucket_combo_->addItem(QStringLiteral("5 BPM"), 5.0);
    tempo_bucket_combo_->addItem(QStringLiteral("10 BPM"), 10.0);
    tempo_bucket_combo_->setCurrentIndex(1);
    tempoControlsLayout->addWidget(tempo_bucket_combo_);
    tempoLayout->addWidget(tempoControls);

    auto* tempoSplitter = new QSplitter(Qt::Vertical, tempoPage);
    auto* tempoScroll = new QScrollArea(tempoSplitter);
    tempoScroll->setWidgetResizable(true);
    tempo_chart_ = new BarChartWidget(tempoScroll);
    tempoScroll->setWidget(tempo_chart_);
    tempo_table_ = new QTableWidget(tempoSplitter);
    configureTable(tempo_table_);
    tempoSplitter->addWidget(tempoScroll);
    tempoSplitter->addWidget(tempo_table_);
    tempoSplitter->setStretchFactor(0, 3);
    tempoSplitter->setStretchFactor(1, 2);
    tempoLayout->addWidget(tempoSplitter, 1);
    tabs_->addTab(tempoPage, QStringLiteral("Tempo"));

    auto* timePage = new QWidget(tabs_);
    auto* timeLayout = new QVBoxLayout(timePage);
    timeLayout->setContentsMargins(8, 8, 8, 8);
    auto* timeControls = new QWidget(timePage);
    auto* timeControlsLayout = new QHBoxLayout(timeControls);
    timeControlsLayout->setContentsMargins(0, 0, 0, 0);
    timeControlsLayout->addWidget(new QLabel(QStringLiteral("Project time"), timeControls), 1);
    time_limit_combo_ = makeLimitCombo(timeControls, 50);
    timeControlsLayout->addWidget(time_limit_combo_);
    timeLayout->addWidget(timeControls);

    auto* timeSplitter = new QSplitter(Qt::Vertical, timePage);
    auto* timeProjectsScroll = new QScrollArea(timeSplitter);
    timeProjectsScroll->setWidgetResizable(true);
    time_projects_chart_ = new BarChartWidget(timeProjectsScroll);
    timeProjectsScroll->setWidget(time_projects_chart_);
    time_projects_table_ = new QTableWidget(timeSplitter);
    configureTable(time_projects_table_);
    auto* timeYearsScroll = new QScrollArea(timeSplitter);
    timeYearsScroll->setWidgetResizable(true);
    time_years_chart_ = new BarChartWidget(timeYearsScroll);
    timeYearsScroll->setWidget(time_years_chart_);
    time_years_table_ = new QTableWidget(timeSplitter);
    configureTable(time_years_table_);
    timeSplitter->addWidget(timeProjectsScroll);
    timeSplitter->addWidget(time_projects_table_);
    timeSplitter->addWidget(timeYearsScroll);
    timeSplitter->addWidget(time_years_table_);
    timeSplitter->setStretchFactor(0, 2);
    timeSplitter->setStretchFactor(1, 2);
    timeSplitter->setStretchFactor(2, 2);
    timeSplitter->setStretchFactor(3, 2);
    timeLayout->addWidget(timeSplitter, 1);
    tabs_->addTab(timePage, QStringLiteral("Time"));

    auto* healthPage = new QWidget(tabs_);
    auto* healthLayout = new QVBoxLayout(healthPage);
    healthLayout->setContentsMargins(8, 8, 8, 8);
    health_table_ = new QTableWidget(healthPage);
    configureTable(health_table_);
    healthLayout->addWidget(health_table_);
    tabs_->addTab(healthPage, QStringLiteral("Health"));

    connect(refresh_button_, &QPushButton::clicked, this, &AnalyticsView::refreshRequested);
    connect(view_mode_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
        updateViewMode();
    });
    for (auto* combo : {plugins_limit_combo_, vendors_limit_combo_, samples_limit_combo_, versions_limit_combo_, years_limit_combo_, time_limit_combo_, tempo_bucket_combo_}) {
        connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this]() {
            emit refreshRequested();
        });
    }
    updateViewMode();
}

// -=-=- fill methods: overview cards, usage charts, tempo buckets, time tracking -=-=-

void AnalyticsView::fillOverview(const catalog::CatalogStats& stats, const catalog::CatalogAnalytics& analytics) {
    clearLayout(metrics_layout_);

    const auto healthIssues = analytics.health.missing_samples + analytics.health.missing_plugin_paths;
    const auto healthDeferred = analytics.health.deferred_samples + analytics.health.deferred_plugin_paths;
    const auto midiCoverage = percentText(static_cast<double>(stats.midi_projects), static_cast<double>(stats.groups));
    const auto duplicateRate = percentText(static_cast<double>(stats.duplicates), static_cast<double>(stats.groups));
    const std::vector<QFrame*> cards{
        metricCard(this, QStringLiteral("Project Families"), QString::number(static_cast<qulonglong>(stats.groups)), session_atlas::ui::countText(stats.files, QStringLiteral("file"), QStringLiteral("files"))),
        metricCard(this, QStringLiteral("MIDI Coverage"), midiCoverage, session_atlas::ui::countText(stats.midi_patterns, QStringLiteral("pattern"), QStringLiteral("patterns"))),
        metricCard(this, QStringLiteral("MIDI Notes"), QString::number(static_cast<qulonglong>(stats.midi_notes)), QStringLiteral("%1 MIDI projects").arg(static_cast<qulonglong>(stats.midi_projects))),
        metricCard(this, QStringLiteral("Plugins"), QString::number(static_cast<qulonglong>(stats.plugin_instances)), QStringLiteral("%1 unique names").arg(static_cast<qulonglong>(stats.plugin_names))),
        metricCard(this, QStringLiteral("Samples"), QString::number(static_cast<qulonglong>(stats.sample_refs)), QStringLiteral("%1 unique paths").arg(static_cast<qulonglong>(stats.samples))),
        metricCard(this, QStringLiteral("Average Load"), QStringLiteral("%1 plugins / %2 samples").arg(stats.avg_plugins, 0, 'f', 1).arg(stats.avg_samples, 0, 'f', 1), QStringLiteral("per project family")),
        metricCard(this, QStringLiteral("Disk Footprint"), bytesText(stats.physical_size), QStringLiteral("%1 canonical").arg(bytesText(stats.canonical_size))),
        metricCard(this, QStringLiteral("Tracked Time"), timeText(stats.canonical_time_seconds), QStringLiteral("%1 projects with time").arg(static_cast<qulonglong>(stats.timed_projects))),
        metricCard(this, QStringLiteral("Time Shape"), timeText(stats.avg_time_seconds), QStringLiteral("average, %1 max").arg(timeText(stats.max_time_seconds))),
        metricCard(this, QStringLiteral("Duplicates"), QString::number(static_cast<qulonglong>(stats.exact_duplicate_files)), QStringLiteral("exact file copies, %1 families").arg(duplicateRate)),
        metricCard(this, QStringLiteral("Health Issues"), QString::number(static_cast<qulonglong>(healthIssues)), QStringLiteral("%1 check needed, %2 scan errors").arg(static_cast<qulonglong>(healthDeferred)).arg(static_cast<qulonglong>(stats.errors))),
    };
    for (int index = 0; index < static_cast<int>(cards.size()); ++index) {
        metrics_layout_->addWidget(cards[static_cast<std::size_t>(index)], index / 4, index % 4);
    }

    clearLayout(overview_sections_layout_);
    const auto unverifiedHealth = analytics.health.unresolved_samples + analytics.health.unresolved_plugin_paths;
    const auto sampleHealthTotal = analytics.health.checked_samples + analytics.health.missing_samples + analytics.health.unresolved_samples + analytics.health.deferred_samples;
    const auto pluginHealthTotal = analytics.health.checked_plugin_paths + analytics.health.missing_plugin_paths + analytics.health.unresolved_plugin_paths + analytics.health.deferred_plugin_paths;
    const auto addOverviewSection = [this](QFrame* card, int index) {
        if (overview_sections_layout_) {
            overview_sections_layout_->addWidget(card, index / 2, index % 2);
        }
    };
    const std::vector<QFrame*> sections{
        overviewSectionCard(this,
                            QStringLiteral("Catalog Shape"),
                            QStringLiteral("How many project families are represented, and how much of the catalog is variants or duplicate material."),
                            QStringLiteral("Inventory"),
                            session_atlas::ui::StatusTone::Info,
                            {
                                {QStringLiteral("Families"), QString::number(static_cast<qulonglong>(stats.groups)), QStringLiteral("representative projects")},
                                {QStringLiteral("Files"), QString::number(static_cast<qulonglong>(stats.files)), QStringLiteral("all cataloged FLPs")},
                                {QStringLiteral("Variants"), QString::number(static_cast<qulonglong>(stats.variant_files)), QStringLiteral("alternate files")},
                                {QStringLiteral("Duplicate families"), QString::number(static_cast<qulonglong>(stats.duplicates)), QStringLiteral("exact matches grouped")},
                            },
                            {
                                {QStringLiteral("Representative coverage"), QStringLiteral("families out of all files"), static_cast<double>(stats.groups), static_cast<double>(stats.files), chartColor(0)},
                                {QStringLiteral("Variant share"), QStringLiteral("variant files out of all files"), static_cast<double>(stats.variant_files), static_cast<double>(stats.files), chartColor(1)},
                            }),
        overviewSectionCard(this,
                            QStringLiteral("Musical Content"),
                            QStringLiteral("MIDI extraction is summarized as coverage plus raw musical density, without comparing notes to projects or files."),
                            midiCoverage.isEmpty() ? QStringLiteral("No MIDI") : midiCoverage,
                            session_atlas::ui::StatusTone::Info,
                            {
                                {QStringLiteral("MIDI projects"), QString::number(static_cast<qulonglong>(stats.midi_projects)), QStringLiteral("families with patterns")},
                                {QStringLiteral("Patterns"), QString::number(static_cast<qulonglong>(stats.midi_patterns)), QStringLiteral("extracted patterns")},
                                {QStringLiteral("Notes"), QString::number(static_cast<qulonglong>(stats.midi_notes)), QStringLiteral("captured MIDI notes")},
                                {QStringLiteral("FL versions"), QString::number(static_cast<qulonglong>(stats.versions)), QStringLiteral("unique versions")},
                            },
                            {
                                {QStringLiteral("MIDI coverage"), QStringLiteral("projects with MIDI data out of all families"), static_cast<double>(stats.midi_projects), static_cast<double>(stats.groups), chartColor(2)},
                            }),
        overviewSectionCard(this,
                            QStringLiteral("Dependencies"),
                            QStringLiteral("Plugins and samples are shown as workload facts: totals, unique names, and average load per family."),
                            QStringLiteral("Load"),
                            session_atlas::ui::StatusTone::Info,
                            {
                                {QStringLiteral("Plugin instances"), QString::number(static_cast<qulonglong>(stats.plugin_instances)), QStringLiteral("across representative projects")},
                                {QStringLiteral("Plugin names"), QString::number(static_cast<qulonglong>(stats.plugin_names)), QStringLiteral("unique names")},
                                {QStringLiteral("Sample refs"), QString::number(static_cast<qulonglong>(stats.sample_refs)), QStringLiteral("project references")},
                                {QStringLiteral("Sample paths"), QString::number(static_cast<qulonglong>(stats.samples)), QStringLiteral("unique paths")},
                                {QStringLiteral("Avg plugins"), QString::number(stats.avg_plugins, 'f', 1), QStringLiteral("per family")},
                                {QStringLiteral("Avg samples"), QString::number(stats.avg_samples, 'f', 1), QStringLiteral("per family")},
                            },
                            {
                                {QStringLiteral("Sample reuse"), QStringLiteral("unique sample paths out of total sample references"), static_cast<double>(stats.samples), static_cast<double>(stats.sample_refs), chartColor(3)},
                            }),
        overviewSectionCard(this,
                            QStringLiteral("Footprint & Time"),
                            QStringLiteral("Storage and FL project time stay in their own lane, with coverage only where it is a true part-of-whole measure."),
                            QStringLiteral("Archive"),
                            session_atlas::ui::StatusTone::Info,
                            {
                                {QStringLiteral("Physical size"), bytesText(stats.physical_size), QStringLiteral("all files on disk")},
                                {QStringLiteral("Canonical size"), bytesText(stats.canonical_size), QStringLiteral("representative set")},
                                {QStringLiteral("Tracked time"), timeText(stats.canonical_time_seconds), QStringLiteral("representative projects")},
                                {QStringLiteral("Average time"), timeText(stats.avg_time_seconds), QStringLiteral("per timed project")},
                                {QStringLiteral("Max time"), timeText(stats.max_time_seconds), QStringLiteral("largest recorded project")},
                                {QStringLiteral("Timed projects"), QString::number(static_cast<qulonglong>(stats.timed_projects)), QStringLiteral("with FL time metadata")},
                            },
                            {
                                {QStringLiteral("Tracked-time coverage"), QStringLiteral("projects with time metadata out of all families"), static_cast<double>(stats.timed_projects), static_cast<double>(stats.groups), chartColor(6)},
                            }),
        overviewSectionCard(this,
                            QStringLiteral("Library Health"),
                            QStringLiteral("Health uses confidence ratios inside each check type, so found, missing, unverified, and deferred paths are never mixed with unrelated catalog totals."),
                            healthStatusText(healthIssues, unverifiedHealth, healthDeferred, stats.errors),
                            healthTone(healthIssues, unverifiedHealth, healthDeferred, stats.errors),
                            {
                                {QStringLiteral("Missing paths"), QString::number(static_cast<qulonglong>(healthIssues)), QStringLiteral("samples + plugin paths")},
                                {QStringLiteral("Unverified paths"), QString::number(static_cast<qulonglong>(unverifiedHealth)), QStringLiteral("need search paths or review")},
                                {QStringLiteral("Deferred checks"), QString::number(static_cast<qulonglong>(healthDeferred)), QStringLiteral("queued for later")},
                                {QStringLiteral("Scan errors"), QString::number(static_cast<qulonglong>(stats.errors)), QStringLiteral("project parse issues")},
                                {QStringLiteral("Last checked"), fallbackText(text(analytics.health.checked_at)), QStringLiteral("health snapshot")},
                                {QStringLiteral("Projects checked"), QString::number(static_cast<qulonglong>(analytics.health.checked)), QStringLiteral("health pass coverage")},
                            },
                            {
                                {QStringLiteral("Health check coverage"), QStringLiteral("projects checked out of health-trackable projects"), static_cast<double>(analytics.health.checked), static_cast<double>(analytics.health.projects), chartColor(0)},
                                {QStringLiteral("Sample path confidence"), QStringLiteral("checked sample paths out of all sample health states"), static_cast<double>(analytics.health.checked_samples), static_cast<double>(sampleHealthTotal), chartColor(1)},
                                {QStringLiteral("Plugin path confidence"), QStringLiteral("checked plugin paths out of all plugin path health states"), static_cast<double>(analytics.health.checked_plugin_paths), static_cast<double>(pluginHealthTotal), chartColor(2)},
                            }),
    };
    for (int index = 0; index < static_cast<int>(sections.size()); ++index) {
        addOverviewSection(sections[static_cast<std::size_t>(index)], index);
    }
    if (overview_sections_layout_) {
        overview_sections_layout_->setRowStretch(2, 1);
    }

    struct Row {
        QString name;
        QString value;
    };
    const std::vector<Row> rows{
        {QStringLiteral("Exact duplicate file copies"), QString::number(static_cast<qulonglong>(stats.exact_duplicate_files))},
        {QStringLiteral("Duplicate families"), QString::number(static_cast<qulonglong>(stats.duplicates))},
        {QStringLiteral("Projects with time spent"), QString::number(static_cast<qulonglong>(stats.timed_projects))},
        {QStringLiteral("Average time spent"), timeText(stats.avg_time_seconds)},
        {QStringLiteral("Max time spent"), timeText(stats.max_time_seconds)},
        {QStringLiteral("Unique FL versions"), QString::number(static_cast<qulonglong>(stats.versions))},
        {QStringLiteral("Plugin paths"), QString::number(static_cast<qulonglong>(stats.plugin_paths))},
        {QStringLiteral("Checked projects"), QStringLiteral("%1 / %2").arg(static_cast<qulonglong>(analytics.health.checked)).arg(static_cast<qulonglong>(analytics.health.projects))},
        {QStringLiteral("Last health check"), text(analytics.health.checked_at)},
    };
    overview_table_->setSortingEnabled(false);
    overview_table_->setColumnCount(2);
    overview_table_->setHorizontalHeaderLabels({QStringLiteral("Metric"), QStringLiteral("Value")});
    overview_table_->setRowCount(static_cast<int>(rows.size()));
    for (int row = 0; row < static_cast<int>(rows.size()); ++row) {
        overview_table_->setItem(row, 0, item(rows[static_cast<std::size_t>(row)].name));
        overview_table_->setItem(row, 1, item(rows[static_cast<std::size_t>(row)].value));
    }

    const std::vector<Row> healthRows{
        {QStringLiteral("Projects checked"), QStringLiteral("%1 / %2").arg(static_cast<qulonglong>(analytics.health.checked)).arg(static_cast<qulonglong>(analytics.health.projects))},
        {QStringLiteral("Checked samples"), QString::number(static_cast<qulonglong>(analytics.health.checked_samples))},
        {QStringLiteral("Missing samples"), QString::number(static_cast<qulonglong>(analytics.health.missing_samples))},
        {QStringLiteral("Unverified samples"), QString::number(static_cast<qulonglong>(analytics.health.unresolved_samples))},
        {QStringLiteral("Deferred samples"), QString::number(static_cast<qulonglong>(analytics.health.deferred_samples))},
        {QStringLiteral("Checked plugin paths"), QString::number(static_cast<qulonglong>(analytics.health.checked_plugin_paths))},
        {QStringLiteral("Missing plugin paths"), QString::number(static_cast<qulonglong>(analytics.health.missing_plugin_paths))},
        {QStringLiteral("Unverified plugin paths"), QString::number(static_cast<qulonglong>(analytics.health.unresolved_plugin_paths))},
        {QStringLiteral("Deferred plugin paths"), QString::number(static_cast<qulonglong>(analytics.health.deferred_plugin_paths))},
        {QStringLiteral("Checked at"), text(analytics.health.checked_at)},
    };
    health_table_->setSortingEnabled(false);
    health_table_->setColumnCount(2);
    health_table_->setHorizontalHeaderLabels({QStringLiteral("Metric"), QStringLiteral("Value")});
    health_table_->setRowCount(static_cast<int>(healthRows.size()));
    for (int row = 0; row < static_cast<int>(healthRows.size()); ++row) {
        health_table_->setItem(row, 0, item(healthRows[static_cast<std::size_t>(row)].name));
        health_table_->setItem(row, 1, item(healthRows[static_cast<std::size_t>(row)].value));
    }
}

void AnalyticsView::fillUsageSection(BarChartWidget* chart,
                                     QTableWidget* table,
                                     QComboBox* limitCombo,
                                     const std::vector<catalog::UsageRecord>& records,
                                     const QString& nameHeader,
                                     std::size_t denominator) {
    const int limit = std::min<int>(comboLimit(limitCombo), static_cast<int>(records.size()));
    std::vector<BarDatum> data;
    data.reserve(static_cast<std::size_t>(limit));
    for (int row = 0; row < limit; ++row) {
        const auto& record = records[static_cast<std::size_t>(row)];
        const auto label = nameHeader == QStringLiteral("Sample") ? sampleLabel(text(record.name)) : text(record.name);
        data.push_back(BarDatum{label,
                                QStringLiteral("%1\n%2 projects (%3)")
                                    .arg(text(record.name))
                                    .arg(static_cast<qulonglong>(record.count))
                                    .arg(percentText(static_cast<double>(record.count), static_cast<double>(denominator))),
                                static_cast<double>(record.count),
                                chartColor(row)});
    }
    chart->setData(std::move(data));

    table->setSortingEnabled(false);
    table->setColumnCount(3);
    table->setHorizontalHeaderLabels({nameHeader, QStringLiteral("Projects"), QStringLiteral("Share")});
    table->setRowCount(limit);
    for (int row = 0; row < limit; ++row) {
        const auto& record = records[static_cast<std::size_t>(row)];
        table->setItem(row, 0, item(text(record.name)));
        table->setItem(row, 1, numberItem(record.count));
        table->setItem(row, 2, percentItem(record.count, denominator));
    }
    table->setSortingEnabled(true);
}

void AnalyticsView::fillIntegerSection(BarChartWidget* chart,
                                       QTableWidget* table,
                                       QComboBox* limitCombo,
                                       const std::vector<catalog::IntegerUsageRecord>& records,
                                       const QString& nameHeader,
                                       std::size_t denominator) {
    const int limit = std::min<int>(comboLimit(limitCombo), static_cast<int>(records.size()));
    std::vector<BarDatum> data;
    data.reserve(static_cast<std::size_t>(limit));
    for (int row = 0; row < limit; ++row) {
        const auto& record = records[static_cast<std::size_t>(row)];
        data.push_back(BarDatum{QString::number(record.value),
                                QStringLiteral("%1: %2 projects (%3)")
                                    .arg(record.value)
                                    .arg(static_cast<qulonglong>(record.count))
                                    .arg(percentText(static_cast<double>(record.count), static_cast<double>(denominator))),
                                static_cast<double>(record.count),
                                chartColor(row)});
    }
    chart->setData(std::move(data));

    table->setSortingEnabled(false);
    table->setColumnCount(3);
    table->setHorizontalHeaderLabels({nameHeader, QStringLiteral("Projects"), QStringLiteral("Share")});
    table->setRowCount(limit);
    for (int row = 0; row < limit; ++row) {
        const auto& record = records[static_cast<std::size_t>(row)];
        table->setItem(row, 0, item(QString::number(record.value)));
        table->setItem(row, 1, numberItem(record.count));
        table->setItem(row, 2, percentItem(record.count, denominator));
    }
    table->setSortingEnabled(true);
}

void AnalyticsView::fillTempoSection(BarChartWidget* chart, QTableWidget* table, const std::vector<catalog::DoubleBucketRecord>& records, std::size_t denominator) {
    std::vector<BarDatum> data;
    data.reserve(records.size());
    for (int row = 0; row < static_cast<int>(records.size()); ++row) {
        const auto& record = records[static_cast<std::size_t>(row)];
        const auto label = QStringLiteral("%1-%2 BPM").arg(record.start, 0, 'f', 0).arg(record.end, 0, 'f', 0);
        data.push_back(BarDatum{label,
                                QStringLiteral("%1: %2 projects (%3)")
                                    .arg(label)
                                    .arg(static_cast<qulonglong>(record.count))
                                    .arg(percentText(static_cast<double>(record.count), static_cast<double>(denominator))),
                                static_cast<double>(record.count),
                                chartColor(row)});
    }
    chart->setData(std::move(data));

    table->setSortingEnabled(false);
    table->setColumnCount(3);
    table->setHorizontalHeaderLabels({QStringLiteral("Tempo"), QStringLiteral("Projects"), QStringLiteral("Share")});
    table->setRowCount(static_cast<int>(records.size()));
    for (int row = 0; row < static_cast<int>(records.size()); ++row) {
        const auto& record = records[static_cast<std::size_t>(row)];
        table->setItem(row, 0, item(QStringLiteral("%1-%2 BPM").arg(record.start, 0, 'f', 0).arg(record.end, 0, 'f', 0)));
        table->setItem(row, 1, numberItem(record.count));
        table->setItem(row, 2, percentItem(record.count, denominator));
    }
    table->setSortingEnabled(true);
}

void AnalyticsView::fillTimeSection(const catalog::CatalogStats& stats, const catalog::CatalogAnalytics& analytics) {
    const int projectLimit = std::min<int>(comboLimit(time_limit_combo_), static_cast<int>(analytics.time_projects.size()));
    std::vector<BarDatum> projectData;
    projectData.reserve(static_cast<std::size_t>(projectLimit));
    for (int row = 0; row < projectLimit; ++row) {
        const auto& record = analytics.time_projects[static_cast<std::size_t>(row)];
        projectData.push_back(BarDatum{text(record.name),
                                       QStringLiteral("%1\n%2 tracked").arg(text(record.name), timeText(static_cast<double>(record.count))),
                                       static_cast<double>(record.count),
                                       chartColor(row),
                                       timeText(static_cast<double>(record.count))});
    }
    time_projects_chart_->setData(std::move(projectData));

    time_projects_table_->setSortingEnabled(false);
    time_projects_table_->setColumnCount(3);
    time_projects_table_->setHorizontalHeaderLabels({QStringLiteral("Project"), QStringLiteral("Time"), QStringLiteral("Share")});
    time_projects_table_->setRowCount(projectLimit);
    for (int row = 0; row < projectLimit; ++row) {
        const auto& record = analytics.time_projects[static_cast<std::size_t>(row)];
        time_projects_table_->setItem(row, 0, item(text(record.name)));
        time_projects_table_->setItem(row, 1, timeItem(static_cast<double>(record.count)));
        time_projects_table_->setItem(row, 2, item(percentText(static_cast<double>(record.count), stats.canonical_time_seconds)));
    }
    time_projects_table_->setSortingEnabled(true);

    std::vector<BarDatum> yearData;
    yearData.reserve(analytics.time_years.size());
    for (int row = 0; row < static_cast<int>(analytics.time_years.size()); ++row) {
        const auto& record = analytics.time_years[static_cast<std::size_t>(row)];
        yearData.push_back(BarDatum{text(record.name),
                                    QStringLiteral("%1\n%2 tracked").arg(text(record.name), timeText(static_cast<double>(record.count))),
                                    static_cast<double>(record.count),
                                    chartColor(row),
                                    timeText(static_cast<double>(record.count))});
    }
    time_years_chart_->setData(std::move(yearData));

    time_years_table_->setSortingEnabled(false);
    time_years_table_->setColumnCount(3);
    time_years_table_->setHorizontalHeaderLabels({QStringLiteral("Year"), QStringLiteral("Time"), QStringLiteral("Share")});
    time_years_table_->setRowCount(static_cast<int>(analytics.time_years.size()));
    for (int row = 0; row < static_cast<int>(analytics.time_years.size()); ++row) {
        const auto& record = analytics.time_years[static_cast<std::size_t>(row)];
        time_years_table_->setItem(row, 0, item(text(record.name)));
        time_years_table_->setItem(row, 1, timeItem(static_cast<double>(record.count)));
        time_years_table_->setItem(row, 2, item(percentText(static_cast<double>(record.count), stats.canonical_time_seconds)));
    }
    time_years_table_->setSortingEnabled(true);
}

void AnalyticsView::updateViewMode() {
    // toggles between bar charts + summary cards and plain sortable tables per section
    const bool chartMode = !view_mode_combo_ || view_mode_combo_->currentData().toString() != QStringLiteral("list");
    const auto setPair = [chartMode](BarChartWidget* chart, QTableWidget* table) {
        if (chart) {
            QWidget* container = chart;
            while (container && !qobject_cast<QScrollArea*>(container) && container->parentWidget()) {
                container = container->parentWidget();
            }
            if (container) {
                container->setVisible(chartMode);
            }
        }
        if (table) {
            table->setVisible(!chartMode);
        }
    };

    if (overview_summary_widget_) {
        overview_summary_widget_->setVisible(chartMode);
    }
    if (overview_table_) {
        overview_table_->setVisible(!chartMode);
    }
    setPair(plugins_chart_, plugins_table_);
    setPair(vendors_chart_, vendors_table_);
    setPair(samples_chart_, samples_table_);
    setPair(versions_chart_, versions_table_);
    setPair(years_chart_, years_table_);
    setPair(tempo_chart_, tempo_table_);
    setPair(time_projects_chart_, time_projects_table_);
    setPair(time_years_chart_, time_years_table_);
}
