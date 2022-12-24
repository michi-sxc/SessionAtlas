#pragma once

#include "app_theme.h"

#include <QBasicTimer>
#include <QChildEvent>
#include <QComboBox>
#include <QCursor>
#include <QElapsedTimer>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenuBar>
#include <QPainter>
#include <QPointF>
#include <QStyle>
#include <QTimerEvent>
#include <QVBoxLayout>
#include <QString>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <limits>

namespace session_atlas::ui {

// header-only widget factories: page headers, empty states, status chips, filter panels
inline QString filterPanelName() {
    return QStringLiteral("FilterPanel");
}

inline QString filterGroupName() {
    return QStringLiteral("FilterGroup");
}

inline QString filterGroupTitleName() {
    return QStringLiteral("FilterGroupTitle");
}

inline QString filterGroupControlsName() {
    return QStringLiteral("FilterGroupControls");
}

inline QString summaryChipName() {
    return QStringLiteral("SummaryChip");
}

inline QString breadcrumbName() {
    return QStringLiteral("CatalogBreadcrumb");
}

inline QString projectHeaderName() {
    return QStringLiteral("ProjectHeader");
}

inline QString metricCardName() {
    return QStringLiteral("MetricCard");
}

inline QString metricCardTitleName() {
    return QStringLiteral("MetricCardTitle");
}

inline QString metricCardValueName() {
    return QStringLiteral("MetricCardValue");
}

inline QString metricCardSubName() {
    return QStringLiteral("MetricCardSub");
}

inline QString pageHeaderName() {
    return QStringLiteral("PageHeader");
}

inline QString pageSurfaceName() {
    return QStringLiteral("PageSurface");
}

inline QString pageHeaderTitleName() {
    return QStringLiteral("PageHeaderTitle");
}

inline QString pageHeaderSubtitleName() {
    return QStringLiteral("PageHeaderSubtitle");
}

inline QString emptyStateName() {
    return QStringLiteral("EmptyState");
}

inline QString emptyStateTitleName() {
    return QStringLiteral("EmptyStateTitle");
}

inline QString emptyStateDetailName() {
    return QStringLiteral("EmptyStateDetail");
}

inline QString statusChipName() {
    return QStringLiteral("StatusChip");
}

inline constexpr int allResultsLimit = std::numeric_limits<int>::max();

inline void addShowAllOption(QComboBox* combo) {
    if (combo) {
        combo->addItem(QStringLiteral("Show all"), allResultsLimit);
    }
}

struct PageHeader {
    QFrame* frame = nullptr;
    QLabel* title = nullptr;
    QLabel* subtitle = nullptr;
    QWidget* actions = nullptr;
};

struct EmptyState {
    QFrame* frame = nullptr;
    QLabel* title = nullptr;
    QLabel* detail = nullptr;
};

struct FilterGroup {
    QFrame* frame = nullptr;
    QHBoxLayout* controls = nullptr;
};

enum class StatusTone {
    Neutral,
    Info,
    Success,
    Warning,
    Error,
};

class GlassHoverController : public QObject {
public:
    explicit GlassHoverController(QWidget* owner) : owner_(owner) {
        watchHoverTree(owner_);
    }

    const QPointF* hotSpot() const {
        return hover_amount_ > 0.001 ? &hover_pos_ : nullptr;
    }

    double strength() const {
        return hover_amount_;
    }

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::ChildAdded) {
            if (auto* child = static_cast<QChildEvent*>(event)->child()) {
                if (auto* widget = qobject_cast<QWidget*>(child)) {
                    watchHoverTree(widget);
                }
            }
        } else if (event->type() == QEvent::Enter ||
                   event->type() == QEvent::MouseMove ||
                   event->type() == QEvent::HoverMove) {
            syncHoverTarget();
            if ((hover_inside_ || hover_proximity_ > 0.0) && hover_amount_ <= 0.001) {
                hover_pos_ = hover_target_;
            }
            startHoverLoop();
        } else if (event->type() == QEvent::Leave) {
            syncHoverTarget();
            startHoverLoop();
        } else if (event->type() == QEvent::Show) {
            syncHoverTarget();
            startHoverLoop();
        } else if (event->type() == QEvent::Hide) {
            hover_inside_ = false;
            hover_proximity_ = 0.0;
            startHoverLoop();
        }
        return false;
    }

    void timerEvent(QTimerEvent* event) override {
        if (event->timerId() != hover_timer_.timerId()) {
            QObject::timerEvent(event);
            return;
        }

        const qint64 elapsed = hover_clock_.isValid() ? hover_clock_.restart() : 16;
        const double dt = std::clamp(elapsed / 1000.0, 0.001, 0.050);
        syncHoverTarget();
        const double follow = 1.0 - std::pow(app_theme::aero::hoverFollowDecay, dt);
        const double fade = 1.0 - std::pow(app_theme::aero::hoverFadeDecay, dt);
        hover_pos_ += (hover_target_ - hover_pos_) * follow;
        hover_amount_ += (hover_proximity_ - hover_amount_) * fade;

        // stop when faded out, avoids idle timers
        if (hover_proximity_ <= 0.0 && hover_amount_ < app_theme::aero::hoverStopThreshold) {
            hover_amount_ = 0.0;
            hover_timer_.stop();
        }
        if (owner_) {
            owner_->update();
        }
    }

private:
    void startHoverLoop() {
        if (!hover_clock_.isValid()) {
            hover_clock_.start();
        }
        if (!hover_timer_.isActive()) {
            hover_clock_.restart();
            hover_timer_.start(app_theme::aero::hoverFrameMs, this);
        }
    }

    void syncHoverTarget() {
        if (!owner_) {
            hover_inside_ = false;
            hover_proximity_ = 0.0;
            return;
        }
        const QPointF cursor = owner_->mapFromGlobal(QCursor::pos());
        const QRectF r = owner_->rect();
        hover_inside_ = r.contains(cursor.toPoint());

        if (hover_inside_) {
            hover_target_ = cursor;
            hover_proximity_ = 1.0;
            return;
        }

        const QPointF clamped(std::clamp(cursor.x(), r.left(), r.right()),
                              std::clamp(cursor.y(), r.top(), r.bottom()));
        const double dx = cursor.x() - clamped.x();
        const double dy = cursor.y() - clamped.y();
        const double distance = std::sqrt(dx * dx + dy * dy);
        hover_proximity_ = std::clamp(1.0 - (distance / app_theme::aero::hoverProximityPx), 0.0, 1.0);
        if (hover_proximity_ > 0.0) {
            hover_target_ = clamped;
        }
    }

    void watchHoverTree(QWidget* widget) {
        if (!widget || widget->property("_saAeroHoverWatched").toBool()) {
            return;
        }

        // child widgets eat moves, watch the subtree
        widget->setProperty("_saAeroHoverWatched", true);
        widget->setAttribute(Qt::WA_Hover, true);
        widget->setMouseTracking(true);
        widget->installEventFilter(this);
        const auto children = widget->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly);
        for (auto* child : children) {
            watchHoverTree(child);
        }
    }

    QWidget* owner_ = nullptr;
    QPointF hover_pos_;
    QPointF hover_target_;
    QElapsedTimer hover_clock_;
    QBasicTimer hover_timer_;
    double hover_amount_ = 0.0;
    bool hover_inside_ = false;
    double hover_proximity_ = 0.0;
};

class GlassSurfaceFrame : public QFrame {
public:
    explicit GlassSurfaceFrame(app_theme::GlassSurfaceKind kind, QWidget* parent = nullptr)
        : QFrame(parent), kind_(kind), hover_(this) {
        setFrameShape(QFrame::NoFrame);
        setProperty("aeroSurface", true);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        const auto roleProperty = kind_ == app_theme::GlassSurfaceKind::Group ? "groupRole" : "toolbarRole";
        app_theme::paintGlassSurface(painter,
                                     QRectF(rect()),
                                     kind_,
                                     property(roleProperty).toString(),
                                     hover_.hotSpot(),
                                     hover_.strength(),
                                     property("glassSquareCorners").toInt());
    }

private:
    app_theme::GlassSurfaceKind kind_;
    GlassHoverController hover_;
};

class GlassMenuBar : public QMenuBar {
public:
    explicit GlassMenuBar(QWidget* parent = nullptr) : QMenuBar(parent), hover_(this) {
        setAutoFillBackground(false);
        setProperty("aeroSurface", true);
        setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
    }

    QSize sizeHint() const override {
        auto size = QMenuBar::sizeHint();
        // 4px top + 4px bottom padding (symmetric)
        size.setHeight(fontMetrics().height() + 8);
        return size;
    }

    QSize minimumSizeHint() const override {
        auto size = QMenuBar::minimumSizeHint();
        size.setHeight(sizeHint().height());
        return size;
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        app_theme::paintGlassSurface(painter,
                                     QRectF(rect()),
                                     app_theme::GlassSurfaceKind::Toolbar,
                                     QString(),
                                     hover_.hotSpot(),
                                     hover_.strength(),
                                     app_theme::GlassSquareTopLeft
                                         | app_theme::GlassSquareTopRight
                                         | app_theme::GlassSquareBottomLeft
                                         | app_theme::GlassSquareBottomRight);
        for (auto* action : actions()) {
            if (!action || !action->isVisible() || action->isSeparator()) {
                continue;
            }
            const auto itemRect = actionGeometry(action);
            if (!itemRect.isValid()) {
                continue;
            }
            const bool selected = action->isEnabled() && action == activeAction();
            if (selected) {
                auto fill = app_theme::mix(app_theme::color(app_theme::ColorRole::Glass),
                                           app_theme::color(app_theme::ColorRole::SelectionText),
                                           0.10);
                fill.setAlpha(105);
                auto border = app_theme::color(app_theme::ColorRole::BorderStrong);
                border.setAlpha(72);
                painter.setPen(QPen(border, 1.0));
                painter.setBrush(fill);
                painter.drawRoundedRect(QRectF(itemRect.x() + 2.0, 2.0, itemRect.width() - 4.0, height() - 4.0), 5.0, 5.0);
            }

            auto label = action->text();
            label.remove(QLatin1Char('&'));
            painter.setFont(font());
            painter.setPen(!action->isEnabled()
                               ? app_theme::color(app_theme::ColorRole::TextMuted)
                               : selected
                                   ? app_theme::color(app_theme::ColorRole::TextPrimary)
                                   : app_theme::color(app_theme::ColorRole::TextSecondary));
            // center vertically against the full bar height to avoid actionGeometry offsets
            painter.drawText(QRect(itemRect.x(), 0, itemRect.width(), height()), Qt::AlignCenter | Qt::TextSingleLine, label);
        }
    }

private:
    GlassHoverController hover_;
};

inline void setUiRole(QWidget* widget, const char* property, const QString& role) {
    if (widget && !role.isEmpty()) {
        widget->setProperty(property, role);
    }
}

// Toolbars are flat rows; the page surface already frames them
inline QWidget* makeFilterPanel(QWidget* parent = nullptr, const QString& role = QString()) {
    auto* panel = new QWidget(parent);
    panel->setObjectName(filterPanelName());
    setUiRole(panel, "toolbarRole", role);
    return panel;
}

inline QWidget* makePageSurface(QWidget* parent = nullptr) {
    auto* surface = new QWidget(parent);
    surface->setObjectName(pageSurfaceName());
    return surface;
}

inline QString filterGroupDividerName() {
    return QStringLiteral("FilterGroupDivider");
}

// semantic groups keep future reskins in app_theme; the title is spoken, not drawn
inline FilterGroup makeFilterGroup(QWidget* parent, const QString& title, const QString& role = QString()) {
    FilterGroup group;
    group.frame = new QFrame(parent);
    group.frame->setObjectName(filterGroupName());
    group.frame->setFrameShape(QFrame::NoFrame);
    group.frame->setAccessibleName(title);
    setUiRole(group.frame, "groupRole", role);

    auto* layout = new QVBoxLayout(group.frame);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* controls = new QWidget(group.frame);
    controls->setObjectName(filterGroupControlsName());
    group.controls = new QHBoxLayout(controls);
    group.controls->setContentsMargins(0, 0, 0, 0);
    group.controls->setSpacing(6);
    layout->addWidget(controls);
    return group;
}

// Thin rules separate neighbouring groups instead of boxing each one
inline void addFilterGroup(QHBoxLayout* layout, const FilterGroup& group, int stretch = 0) {
    if (!layout || !group.frame) {
        return;
    }
    const bool summary = group.frame->property("groupRole").toString() == QStringLiteral("summary");
    if (layout->count() > 0 && !summary) {
        auto* divider = new QFrame(group.frame->parentWidget());
        divider->setObjectName(filterGroupDividerName());
        divider->setFrameShape(QFrame::NoFrame);
        divider->setFixedWidth(1);
        layout->addWidget(divider);
    }
    layout->addWidget(group.frame, stretch);
}

inline void setControlRole(QWidget* widget, const QString& role) {
    setUiRole(widget, "controlRole", role);
}

inline QLabel* makeSummaryChip(const QString& text, QWidget* parent = nullptr) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(summaryChipName());
    label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    // Prefer the full text, but a long summary may clip instead of widening the window
    label->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    label->setMinimumWidth(40);
    return label;
}

inline QString statusToneName(StatusTone tone) {
    switch (tone) {
    case StatusTone::Info:
        return QStringLiteral("info");
    case StatusTone::Success:
        return QStringLiteral("success");
    case StatusTone::Warning:
        return QStringLiteral("warning");
    case StatusTone::Error:
        return QStringLiteral("error");
    case StatusTone::Neutral:
    default:
        return QStringLiteral("neutral");
    }
}

inline void setStatusTone(QLabel* label, StatusTone tone) {
    if (!label) {
        return;
    }
    label->setProperty("tone", statusToneName(tone));
    label->style()->unpolish(label);
    label->style()->polish(label);
}

inline QLabel* makeStatusChip(const QString& text, StatusTone tone = StatusTone::Neutral, QWidget* parent = nullptr) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(statusChipName());
    setStatusTone(label, tone);
    return label;
}

// One compact line: title, muted subtitle, actions on the right
inline PageHeader makePageHeader(QWidget* parent, const QString& title, const QString& subtitle = QString()) {
    PageHeader header;
    header.frame = new QFrame(parent);
    header.frame->setObjectName(pageHeaderName());
    header.frame->setFrameShape(QFrame::NoFrame);

    auto* layout = new QHBoxLayout(header.frame);
    layout->setContentsMargins(4, 2, 2, 2);
    layout->setSpacing(10);

    header.title = new QLabel(title, header.frame);
    header.title->setObjectName(pageHeaderTitleName());
    layout->addWidget(header.title, 0, Qt::AlignBottom);
    header.subtitle = new QLabel(subtitle, header.frame);
    header.subtitle->setObjectName(pageHeaderSubtitleName());
    header.subtitle->setVisible(!subtitle.isEmpty());
    header.subtitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(header.subtitle, 1, Qt::AlignBottom);

    header.actions = new QWidget(header.frame);
    auto* actionsLayout = new QHBoxLayout(header.actions);
    actionsLayout->setContentsMargins(0, 0, 0, 0);
    actionsLayout->setSpacing(8);
    layout->addWidget(header.actions, 0, Qt::AlignRight | Qt::AlignVCenter);
    return header;
}

inline EmptyState makeEmptyState(QWidget* parent, const QString& title, const QString& detail = QString()) {
    EmptyState state;
    state.frame = new QFrame(parent);
    state.frame->setObjectName(emptyStateName());
    state.frame->setFrameShape(QFrame::StyledPanel);

    auto* layout = new QVBoxLayout(state.frame);
    layout->setContentsMargins(18, 18, 18, 18);
    layout->setSpacing(6);
    layout->addStretch(1);
    state.title = new QLabel(title, state.frame);
    state.title->setObjectName(emptyStateTitleName());
    state.title->setAlignment(Qt::AlignCenter);
    layout->addWidget(state.title);
    state.detail = new QLabel(detail, state.frame);
    state.detail->setObjectName(emptyStateDetailName());
    state.detail->setAlignment(Qt::AlignCenter);
    state.detail->setWordWrap(true);
    state.detail->setVisible(!detail.isEmpty());
    layout->addWidget(state.detail);
    layout->addStretch(1);
    return state;
}

inline void applyBreadcrumbRole(QLabel* label) {
    if (label) {
        label->setObjectName(breadcrumbName());
    }
}

inline void applyProjectHeaderRole(QFrame* frame) {
    if (frame) {
        frame->setObjectName(projectHeaderName());
    }
}

inline void applyMetricCardRole(QFrame* frame) {
    if (frame) {
        frame->setObjectName(metricCardName());
    }
}

inline void applyMetricLabelRoles(QLabel* title, QLabel* value, QLabel* sub) {
    if (title) {
        title->setObjectName(metricCardTitleName());
    }
    if (value) {
        value->setObjectName(metricCardValueName());
    }
    if (sub) {
        sub->setObjectName(metricCardSubName());
    }
}

}  // namespace session_atlas::ui
