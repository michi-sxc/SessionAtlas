#include "native_browser_players.h"

#include "app_icons.h"
#include "app_theme.h"
#include "catalog_types.h"

#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QRandomGenerator>
#include <QSizePolicy>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace session_atlas::ui {

void BrowserPlayerHistory::clear() {
    rows_.clear();
    cursor_ = -1;
}

void BrowserPlayerHistory::remember(int row) {
    if (row < 0 || (cursor_ >= 0 && rows_[static_cast<std::size_t>(cursor_)] == row)) {
        return;
    }
    rows_.resize(static_cast<std::size_t>(cursor_ + 1));
    constexpr std::size_t kMaxHistory = 256;  // cap to avoid unbounded memory during long shuffle sessions
    if (rows_.size() >= kMaxHistory) {
        rows_.pop_front();
    }
    rows_.push_back(row);
    cursor_ = static_cast<int>(rows_.size()) - 1;
}

int BrowserPlayerHistory::stepRow(int current, int rows, int direction, bool shuffle) {
    if (rows <= 0) {
        return -1;
    }
    current = std::clamp(current, 0, rows - 1);
    if (shuffle) {
        if (direction < 0 && cursor_ > 0) {
            return rows_[static_cast<std::size_t>(--cursor_)];
        }
        if (direction > 0 && cursor_ >= 0 && cursor_ + 1 < static_cast<int>(rows_.size())) {
            return rows_[static_cast<std::size_t>(++cursor_)];
        }
        if (direction > 0 && rows > 1) {
            int next = current;
            while (next == current) {  // keep rolling until we get a different row
                next = QRandomGenerator::global()->bounded(rows);
            }
            return next;
        }
    }
    return (current + (direction < 0 ? -1 : 1) + rows) % rows;
}

BrowserPlayerPanel::BrowserPlayerPanel(QString itemName, QString emptyTitle, QString emptyMeta, QWidget* parent)
    : QFrame(parent), item_name_(std::move(itemName)) {
    setObjectName(QStringLiteral("BrowserPlayerPanel"));
    layout_ = new QVBoxLayout(this);
    layout_->setContentsMargins(12, 12, 12, 12);
    layout_->setSpacing(8);

    auto* head = new QHBoxLayout();
    head->setContentsMargins(0, 0, 0, 0);
    head->setSpacing(8);
    auto* labels = new QVBoxLayout();
    labels->setContentsMargins(0, 0, 0, 0);
    labels->setSpacing(2);
    title_label_ = new QLabel(std::move(emptyTitle), this);
    title_label_->setObjectName(QStringLiteral("BrowserPlayerTitle"));
    title_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    title_label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    labels->addWidget(title_label_);
    meta_label_ = new QLabel(std::move(emptyMeta), this);
    meta_label_->setObjectName(QStringLiteral("BrowserPlayerMeta"));
    meta_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    meta_label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    labels->addWidget(meta_label_);
    head->addLayout(labels, 1);
    time_label_ = new QLabel(QStringLiteral("--:-- / --:--"), this);
    time_label_->setObjectName(QStringLiteral("BrowserPlayerClock"));
    head->addWidget(time_label_);
    layout_->addLayout(head);

    const auto makeButton = [this](QStyle::StandardPixmap icon, const QString& tooltip) {
        auto* button = new QToolButton(this);
        button->setObjectName(QStringLiteral("BrowserTransportButton"));
        button->setIcon(app_theme::mediaIcon(icon));
        button->setIconSize(QSize(18, 18));
        button->setToolTip(tooltip);
        button->setAutoRaise(false);
        return button;
    };
    auto* transport = new QHBoxLayout();
    transport->setContentsMargins(0, 0, 0, 0);
    transport->setSpacing(6);
    previous_button_ = makeButton(QStyle::SP_MediaSkipBackward, QStringLiteral("Previous %1").arg(item_name_));
    play_button_ = makeButton(QStyle::SP_MediaPlay, QStringLiteral("Play or stop selected %1").arg(item_name_));
    stop_button_ = makeButton(QStyle::SP_MediaStop, QStringLiteral("Stop preview"));
    next_button_ = makeButton(QStyle::SP_MediaSkipForward, QStringLiteral("Next %1").arg(item_name_));
    for (auto* button : {previous_button_, play_button_, stop_button_, next_button_}) {
        transport->addWidget(button);
    }
    transport->addSpacing(8);
    shuffle_button_ = new QToolButton(this);
    shuffle_button_->setObjectName(QStringLiteral("BrowserTransportModeButton"));
    shuffle_button_->setIcon(app_icons::icon(app_icons::Icon::Shuffle));
    shuffle_button_->setToolTip(QStringLiteral("Shuffle: choose a random %1 for Next").arg(item_name_));
    shuffle_button_->setCheckable(true);
    transport->addWidget(shuffle_button_);
    repeat_button_ = new QToolButton(this);
    repeat_button_->setObjectName(QStringLiteral("BrowserTransportModeButton"));
    repeat_button_->setIcon(app_icons::icon(app_icons::Icon::Repeat));
    repeat_button_->setToolTip(QStringLiteral("Repeat the selected %1 after the preview ends").arg(item_name_));
    repeat_button_->setCheckable(true);
    transport->addWidget(repeat_button_);
    transport->addStretch(1);
    layout_->addLayout(transport);
    setTransportState(false, false, false, false);
}

void BrowserPlayerPanel::setVisualizer(QWidget* visualizer) {
    if (!visualizer || visualizer_ == visualizer) {
        return;
    }
    visualizer_ = visualizer;
    layout_->insertWidget(1, visualizer_, 1);
}

void BrowserPlayerPanel::setTitle(const QString& title) {
    title_label_->setText(title);
}

void BrowserPlayerPanel::setMeta(const QString& meta) {
    meta_label_->setText(meta);
}

void BrowserPlayerPanel::setTime(const QString& time) {
    time_label_->setText(time);
}

void BrowserPlayerPanel::setTransportState(bool valid, bool active, bool canStop, bool canStep) {
    transport_active_ = active;
    play_button_->setEnabled(valid);
    refreshTransportIcons();
    play_button_->setToolTip(active ? QStringLiteral("Stop selected %1").arg(item_name_)
                                    : QStringLiteral("Play selected %1").arg(item_name_));
    stop_button_->setEnabled(canStop);
    previous_button_->setEnabled(canStep);
    next_button_->setEnabled(canStep);
}

void BrowserPlayerPanel::changeEvent(QEvent* event) {
    QFrame::changeEvent(event);
    if (event && (event->type() == QEvent::StyleChange || event->type() == QEvent::PaletteChange)) {
        refreshTransportIcons();
    }
}

void BrowserPlayerPanel::refreshTransportIcons() {
    if (previous_button_) {
        previous_button_->setIcon(app_theme::mediaIcon(QStyle::SP_MediaSkipBackward));
    }
    if (play_button_) {
        play_button_->setIcon(app_theme::mediaIcon(transport_active_ ? QStyle::SP_MediaPause : QStyle::SP_MediaPlay));
    }
    if (stop_button_) {
        stop_button_->setIcon(app_theme::mediaIcon(QStyle::SP_MediaStop));
    }
    if (next_button_) {
        next_button_->setIcon(app_theme::mediaIcon(QStyle::SP_MediaSkipForward));
    }
}

bool BrowserPlayerPanel::shuffleEnabled() const {
    return shuffle_button_->isChecked();
}

bool BrowserPlayerPanel::repeatEnabled() const {
    return repeat_button_->isChecked();
}

QToolButton* BrowserPlayerPanel::previousButton() const {
    return previous_button_;
}

QToolButton* BrowserPlayerPanel::playButton() const {
    return play_button_;
}

QToolButton* BrowserPlayerPanel::stopButton() const {
    return stop_button_;
}

QToolButton* BrowserPlayerPanel::nextButton() const {
    return next_button_;
}

QString browserPlayerClockText(double durationMs) {
    if (!std::isfinite(durationMs) || durationMs <= 0.0) {
        return QStringLiteral("--:--");
    }
    const auto totalMs = static_cast<qlonglong>(std::llround(durationMs));
    const auto minutes = totalMs / 60000;
    const auto seconds = (totalMs / 1000) % 60;
    const auto milliseconds = totalMs % 1000;
    return QStringLiteral("%1:%2.%3").arg(minutes).arg(seconds, 2, 10, QLatin1Char('0')).arg(milliseconds, 3, 10, QLatin1Char('0'));
}

double midiPlayerDurationMs(const catalog::MidiPatternRow& row) {
    const double tempo = std::clamp(row.pattern.tempo_bpm.value_or(120.0), 20.0, 300.0);
    if (row.pattern.duration_beats > 0.0) {
        return row.pattern.duration_beats * 60000.0 / tempo;
    }
    const double ppq = std::max<int>(24, row.pattern.ppq == 0 ? 96 : row.pattern.ppq);
    return row.pattern.duration_ticks > 0 ? row.pattern.duration_ticks * 60000.0 / tempo / ppq : 0.0;
}

}  // namespace session_atlas::ui
