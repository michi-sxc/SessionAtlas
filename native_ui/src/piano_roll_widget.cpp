#include "piano_roll_widget.h"

#include "app_theme.h"
#include "catalog_types.h"
#include "native_preview_controller.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>

namespace catalog = session_atlas::catalog;
using app_theme::ColorRole;

namespace {

constexpr double kKeyboardWidth = 46.0;
constexpr double kRulerHeight = 20.0;
constexpr double kLegendHeight = 22.0;
constexpr double kOverviewHeight = 16.0;
constexpr double kVelocityHeight = 46.0;
constexpr double kMinRowHeight = 3.0;
constexpr double kMaxRowHeight = 22.0;
// Fitting stops short of the zoom limit so short notes don't turn into tall slivers
constexpr double kFitMaxRowHeight = 16.0;
constexpr std::size_t kVectorNoteLimit = 6000;
constexpr int kOtherSlot = 8;

QColor role(ColorRole value) {
    return app_theme::color(value);
}

double luma(const QColor& color) {
    return color.red() * 0.299 + color.green() * 0.587 + color.blue() * 0.114;
}

bool darkCanvas() {
    return luma(role(ColorRole::TableBase)) < 128.0;
}

bool isBlackKey(int pitch) {
    const int note = ((pitch % 12) + 12) % 12;
    return note == 1 || note == 3 || note == 6 || note == 8 || note == 10;
}

QString noteName(int pitch) {
    static constexpr std::array<const char*, 12> names{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const int clamped = std::clamp(pitch, 0, 127);
    return QStringLiteral("%1%2").arg(QString::fromLatin1(names[static_cast<std::size_t>(clamped % 12)])).arg(clamped / 12 - 1);
}

// FL Studio's 16 default note color groups (docs/flp-fst-format.md)
QColor flNoteGroupColor(int group) {
    static const std::array<QColor, 16> colors{
        QColor(153, 207, 164), QColor(153, 210, 185), QColor(155, 213, 206), QColor(158, 201, 214),
        QColor(161, 183, 216), QColor(165, 166, 219), QColor(186, 166, 219), QColor(209, 165, 219),
        QColor(222, 165, 211), QColor(220, 163, 190), QColor(219, 160, 167), QColor(215, 172, 161),
        QColor(212, 191, 160), QColor(208, 208, 158), QColor(186, 207, 158), QColor(165, 207, 157),
    };
    return colors[static_cast<std::size_t>(std::clamp(group, 0, 15))];
}

// One OKLCH lightness (0.66) and chroma (0.13) in the dataviz slot order: soft, never neon, and
// validated against the dark canvas (worst adjacent CVD dE 7.8, carried by tags and tooltips)
QColor channelSlotColor(int slot) {
    static const std::array<QColor, 8> dark{
        QColor(0x58, 0x94, 0xe0), QColor(0xd2, 0x76, 0x4a), QColor(0x00, 0xab, 0x8e), QColor(0xb6, 0x8b, 0x16),
        QColor(0xcf, 0x6e, 0x96), QColor(0x65, 0xa5, 0x56), QColor(0x98, 0x81, 0xd9), QColor(0xd6, 0x6f, 0x6e),
    };
    static const std::array<QColor, 8> light{
        QColor(0x2a, 0x78, 0xd6), QColor(0xeb, 0x68, 0x34), QColor(0x1b, 0xaf, 0x7a), QColor(0xed, 0xa1, 0x00),
        QColor(0xe8, 0x7b, 0xa4), QColor(0x00, 0x83, 0x00), QColor(0x4a, 0x3a, 0xa7), QColor(0xe3, 0x49, 0x48),
    };
    if (slot < 0 || slot >= 8) {
        return app_theme::mix(role(ColorRole::TextMuted), role(ColorRole::TableBase), 0.2);
    }
    return darkCanvas() ? dark[static_cast<std::size_t>(slot)] : light[static_cast<std::size_t>(slot)];
}

double jsonNumber(const QJsonObject& object, const char* key, double fallback) {
    const auto value = object.value(QLatin1String(key));
    return value.isDouble() ? value.toDouble() : fallback;
}

QString elidedText(const QFontMetrics& metrics, const QString& value, int width) {
    return metrics.elidedText(value, Qt::ElideRight, std::max(0, width));
}

}  // namespace

PianoRollWidget::PianoRollWidget(QWidget* parent) : QWidget(parent) {
    setMinimumHeight(220);
    setMouseTracking(true);
    setFocusPolicy(Qt::ClickFocus);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
}

void PianoRollWidget::setPreviewController(NativePreviewController* controller) {
    controller_ = controller;
    update();
}

void PianoRollWidget::setSeekHandler(std::function<void(double)> handler) {
    seek_handler_ = std::move(handler);
}

const QString& PianoRollWidget::previewId() const {
    return preview_id_;
}

void PianoRollWidget::setPattern(const QString& previewId, const catalog::MidiPatternRow* row) {
    const bool samePattern = previewId == preview_id_ && valid_ && row != nullptr;
    preview_id_ = previewId;
    valid_ = row != nullptr;
    waiting_ = false;
    notes_.clear();
    prefix_end_.clear();
    slot_colors_.clear();
    slot_names_.clear();
    hover_note_ = nullptr;
    overview_cache_ = QImage();
    velocity_varies_ = false;
    if (!samePattern) {
        focus_slot_ = -1;
    }
    if (!row) {
        update();
        return;
    }

    ppq_ = std::max<int>(24, row->pattern.ppq == 0 ? 96 : row->pattern.ppq);
    duration_ = std::max<double>(row->pattern.duration_ticks, row->pattern.duration_beats * ppq_);
    const auto& json = row->pattern.notes_json;
    if (json.empty() || json == "[]") {
        waiting_ = row->pattern.note_count > 0;
        update();
        return;
    }

    std::map<int, QString> channelNames;
    const auto channels = QJsonDocument::fromJson(QByteArray::fromStdString(row->pattern.channels_json)).array();
    for (const auto value : channels) {
        const auto channel = value.toObject();
        channelNames[channel.value(QStringLiteral("id")).toInt()] = channel.value(QStringLiteral("name")).toString();
    }

    struct RawNote {
        Note note;
        int channel = 0;
        int group = 0;
    };
    std::vector<RawNote> raw;
    const auto array = QJsonDocument::fromJson(QByteArray::fromStdString(json)).array();
    raw.reserve(static_cast<std::size_t>(array.size()));
    std::map<int, int> channelCounts;
    for (const auto value : array) {
        const auto object = value.toObject();
        RawNote item;
        item.note.start = std::max(0.0, jsonNumber(object, "start_tick", jsonNumber(object, "start", 0.0) * ppq_));
        item.note.length = std::max(1.0, jsonNumber(object, "duration_ticks", jsonNumber(object, "duration", 0.25) * ppq_));
        item.note.pitch = std::clamp(static_cast<int>(std::lround(jsonNumber(object, "pitch", 60.0))), 0, 127);
        item.note.velocity = std::clamp(static_cast<int>(std::lround(jsonNumber(object, "velocity", 100.0))), 0, 128);
        item.channel = static_cast<int>(jsonNumber(object, "channel", 0.0));
        item.group = static_cast<int>(jsonNumber(object, "midi_channel", 0.0));
        ++channelCounts[item.channel];
        raw.push_back(item);
    }

    // Color follows the instrument: fixed slots by channel order, extras fold into "Other"
    std::map<int, int> slotForChannel;
    const bool multiChannel = channelCounts.size() > 1;
    if (multiChannel) {
        int slot = 0;
        for (const auto& [channel, count] : channelCounts) {
            const int assigned = slot < kOtherSlot ? slot : kOtherSlot;
            slotForChannel[channel] = assigned;
            if (assigned < kOtherSlot) {
                slot_colors_.push_back(channelSlotColor(assigned));
                const auto name = channelNames.count(channel) ? channelNames[channel].trimmed() : QString();
                slot_names_.push_back(name.isEmpty() ? QStringLiteral("Channel %1").arg(channel + 1) : name);
            }
            ++slot;
        }
        if (static_cast<int>(channelCounts.size()) > kOtherSlot) {
            slot_colors_.push_back(channelSlotColor(kOtherSlot));
            slot_names_.push_back(QStringLiteral("Other"));
        }
    }

    pitch_min_ = 127;
    pitch_max_ = 0;
    notes_.reserve(raw.size());
    for (auto& item : raw) {
        if (multiChannel) {
            item.note.slot = std::min(slotForChannel[item.channel], kOtherSlot);
        } else {
            // Single-instrument patterns keep FL's own note-group colors
            item.note.slot = 100 + std::clamp(item.group, 0, 15);
        }
        pitch_min_ = std::min(pitch_min_, item.note.pitch);
        pitch_max_ = std::max(pitch_max_, item.note.pitch);
        duration_ = std::max(duration_, item.note.start + item.note.length);
        notes_.push_back(item.note);
    }
    std::sort(notes_.begin(), notes_.end(), [](const Note& left, const Note& right) {
        return left.start < right.start;
    });
    assignLayers();
    if (!notes_.empty()) {
        const auto [quietest, loudest] = std::minmax_element(notes_.begin(), notes_.end(), [](const Note& left, const Note& right) {
            return left.velocity < right.velocity;
        });
        // A lane of identical stems says nothing; show it only when dynamics vary
        velocity_varies_ = loudest->velocity - quietest->velocity >= 3;
    }
    if (focus_slot_ >= slot_names_.size()) {
        focus_slot_ = -1;
    }
    prefix_end_.reserve(notes_.size());
    double runningEnd = 0.0;
    for (const auto& note : notes_) {
        runningEnd = std::max(runningEnd, note.start + note.length);
        prefix_end_.push_back(runningEnd);
    }
    // Round the timeline up to whole bars
    const double barTicks = ppq_ * 4.0;
    duration_ = std::max(barTicks, std::ceil(duration_ / barTicks) * barTicks);
    if (notes_.empty()) {
        pitch_min_ = 48;
        pitch_max_ = 72;
    }
    if (!samePattern) {
        fitted_ = true;
    }
    if (fitted_) {
        fitAll();
    }
    update();
}

// Layered sounds play the same note on several channels: those fold into one leader note.
// Different notes that still overlap on one pitch get their own band, greedy by start.
void PianoRollWidget::assignLayers() {
    std::vector<std::size_t> order(notes_.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [this](std::size_t a, std::size_t b) {
        const auto& left = notes_[a];
        const auto& right = notes_[b];
        if (left.pitch != right.pitch) {
            return left.pitch < right.pitch;
        }
        if (left.start != right.start) {
            return left.start < right.start;
        }
        if (left.length != right.length) {
            return left.length < right.length;
        }
        return left.slot < right.slot;
    });
    const double touch = ppq_ / 96.0;
    has_stacks_ = false;
    std::vector<std::size_t> leaders;
    leaders.reserve(order.size());
    for (const auto index : order) {
        auto& note = notes_[index];
        if (!leaders.empty()) {
            auto& leader = notes_[leaders.back()];
            if (leader.pitch == note.pitch && std::abs(leader.start - note.start) <= touch && std::abs(leader.length - note.length) <= touch) {
                note.copies = 0;
                leader.copies = static_cast<std::uint8_t>(std::min(255, leader.copies + 1));
                has_stacks_ = true;
                continue;
            }
        }
        leaders.push_back(index);
    }
    order = std::move(leaders);
    std::vector<std::size_t> cluster;
    std::vector<double> bandEnds;
    const auto finish = [&]() {
        bandEnds.clear();
        for (const auto index : cluster) {
            auto& note = notes_[index];
            std::size_t band = 0;
            while (band < bandEnds.size() && bandEnds[band] > note.start + touch) {
                ++band;
            }
            if (band == bandEnds.size()) {
                bandEnds.push_back(0.0);
            }
            bandEnds[band] = note.start + note.length;
            note.layer = static_cast<std::uint8_t>(std::min<std::size_t>(band, 255));
        }
        const auto layers = static_cast<std::uint8_t>(std::clamp<std::size_t>(bandEnds.size(), 1, 255));
        for (const auto index : cluster) {
            notes_[index].layers = layers;
        }
        cluster.clear();
    };
    int clusterPitch = -1;
    double clusterEnd = 0.0;
    for (const auto index : order) {
        const auto& note = notes_[index];
        if (!cluster.empty() && (note.pitch != clusterPitch || note.start >= clusterEnd - touch)) {
            finish();
        }
        if (cluster.empty()) {
            clusterPitch = note.pitch;
            clusterEnd = 0.0;
        }
        cluster.push_back(index);
        clusterEnd = std::max(clusterEnd, note.start + note.length);
    }
    if (!cluster.empty()) {
        finish();
    }
}

PianoRollWidget::Layout PianoRollWidget::layout() const {
    Layout result;
    const QRectF bounds = QRectF(rect()).adjusted(0, 0, -1, -1);
    double top = bounds.top();
    if (slot_names_.size() >= 2) {
        result.legend = QRectF(bounds.left(), top, bounds.width(), kLegendHeight);
        top += kLegendHeight;
    }
    if (showsOverview()) {
        result.overview = QRectF(bounds.left() + kKeyboardWidth, top, bounds.width() - kKeyboardWidth, kOverviewHeight);
        top += kOverviewHeight;
    }
    result.ruler = QRectF(bounds.left() + kKeyboardWidth, top, bounds.width() - kKeyboardWidth, kRulerHeight);
    top += kRulerHeight;
    const double velocityHeight = velocity_varies_ && bounds.height() > 280.0 ? kVelocityHeight : 0.0;
    const double gridHeight = std::max(20.0, bounds.bottom() - top - velocityHeight);
    result.keyboard = QRectF(bounds.left(), top, kKeyboardWidth, gridHeight);
    result.grid = QRectF(bounds.left() + kKeyboardWidth, top, bounds.width() - kKeyboardWidth, gridHeight);
    if (velocityHeight > 0.0) {
        result.velocityLabel = QRectF(bounds.left(), result.grid.bottom(), kKeyboardWidth, velocityHeight);
        result.velocity = QRectF(result.grid.left(), result.grid.bottom(), result.grid.width(), velocityHeight);
    }
    return result;
}

bool PianoRollWidget::showsOverview() const {
    const double gridWidth = std::max(1.0, width() - kKeyboardWidth);
    return valid_ && !notes_.empty() && gridWidth * ticks_per_pixel_ < duration_ * 0.995;
}

double PianoRollWidget::visibleTicks(const Layout& layout) const {
    return layout.grid.width() * ticks_per_pixel_;
}

double PianoRollWidget::xForTick(const Layout& layout, double tick) const {
    return layout.grid.left() + (tick - view_start_) / ticks_per_pixel_;
}

double PianoRollWidget::tickForX(const Layout& layout, double x) const {
    return view_start_ + (x - layout.grid.left()) * ticks_per_pixel_;
}

double PianoRollWidget::yForPitch(const Layout& layout, int pitch) const {
    return layout.grid.top() + (top_pitch_ - pitch) * row_height_;
}

void PianoRollWidget::fitAll() {
    fitted_ = true;
    const auto current = layout();
    ticks_per_pixel_ = duration_ / std::max(1.0, current.grid.width());
    view_start_ = 0.0;
    const int low = std::max(0, pitch_min_ - 2);
    const int high = std::min(127, pitch_max_ + 2);
    const int span = std::max(24, high - low + 1);
    row_height_ = std::clamp(current.grid.height() / span, kMinRowHeight, kFitMaxRowHeight);
    const double visibleRows = current.grid.height() / row_height_;
    const double center = (low + high) * 0.5;
    top_pitch_ = center + visibleRows * 0.5;
    clampView(current);
}

void PianoRollWidget::clampView(const Layout& layout) {
    const double fitTicks = duration_ / std::max(1.0, layout.grid.width());
    ticks_per_pixel_ = std::clamp(ticks_per_pixel_, ppq_ / 96.0, std::max(fitTicks, ppq_ / 96.0));
    view_start_ = std::clamp(view_start_, 0.0, std::max(0.0, duration_ - visibleTicks(layout)));
    const double visibleRows = layout.grid.height() / row_height_;
    top_pitch_ = std::clamp(top_pitch_, std::min(127.0, visibleRows - 1.0), 127.0);
}

void PianoRollWidget::zoomTime(const Layout& layout, double factor, double anchorX) {
    const double anchorTick = tickForX(layout, anchorX);
    ticks_per_pixel_ *= factor;
    clampView(layout);
    view_start_ = anchorTick - (anchorX - layout.grid.left()) * ticks_per_pixel_;
    clampView(layout);
}

void PianoRollWidget::zoomRows(const Layout& layout, double factor, double anchorY) {
    const double anchorPitch = top_pitch_ - (anchorY - layout.grid.top()) / row_height_;
    row_height_ = std::clamp(row_height_ * factor, kMinRowHeight, kMaxRowHeight);
    top_pitch_ = anchorPitch + (anchorY - layout.grid.top()) / row_height_;
    clampView(layout);
}

std::pair<std::size_t, std::size_t> PianoRollWidget::visibleRange(double startTick, double endTick) const {
    const auto first = std::lower_bound(prefix_end_.begin(), prefix_end_.end(), startTick);
    const auto last = std::upper_bound(notes_.begin(), notes_.end(), endTick, [](double tick, const Note& note) {
        return tick < note.start;
    });
    return {static_cast<std::size_t>(std::distance(prefix_end_.begin(), first)),
            static_cast<std::size_t>(std::distance(notes_.begin(), last))};
}

QColor PianoRollWidget::noteColor(const Note& note) const {
    QColor base;
    if (note.slot >= 100) {
        base = flNoteGroupColor(note.slot - 100);
        if (!darkCanvas()) {
            base = base.darker(150);
        }
    } else if (note.copies > 1 && focus_slot_ < 0) {
        base = app_theme::mix(role(ColorRole::TextPrimary), role(ColorRole::TableBase), 0.20);
    } else {
        base = channelSlotColor(note.slot);
    }
    // Velocity nudges lightness; the velocity lane carries the exact value
    const double velocity = std::clamp(note.velocity / 128.0, 0.0, 1.0);
    return app_theme::mix(role(ColorRole::TableBase), base, 0.62 + 0.38 * velocity);
}

const PianoRollWidget::Note* PianoRollWidget::noteAt(const QPointF& position) const {
    const auto current = layout();
    if (!current.grid.contains(position) || notes_.empty()) {
        return nullptr;
    }
    const double tick = tickForX(current, position.x());
    const double slack = 2.0 * ticks_per_pixel_;
    const auto [first, last] = visibleRange(tick - slack, tick + slack);
    const Note* ghostHit = nullptr;
    for (std::size_t index = last; index-- > first;) {
        const auto& note = notes_[index];
        if (isFoldedCopy(note) || !noteRect(current, note).adjusted(-2.0, 0.0, 2.0, 0.0).contains(position)) {
            continue;
        }
        if (!isGhost(note)) {
            return &note;
        }
        if (!ghostHit) {
            ghostHit = &note;
        }
    }
    return ghostHit;
}

bool PianoRollWidget::isGhost(const Note& note) const {
    return focus_slot_ >= 0 && note.slot != focus_slot_;
}

// With every channel shown, folded copies draw as their leader
bool PianoRollWidget::isFoldedCopy(const Note& note) const {
    return focus_slot_ < 0 && note.copies == 0;
}

QStringList PianoRollWidget::layerNames(const Note& note) const {
    QStringList names;
    const double touch = ppq_ / 96.0;
    const auto [first, last] = visibleRange(note.start - touch, note.start + touch);
    for (std::size_t index = first; index < last; ++index) {
        const auto& other = notes_[index];
        if (other.pitch == note.pitch && std::abs(other.start - note.start) <= touch && std::abs(other.length - note.length) <= touch
            && other.slot < slot_names_.size() && !names.contains(slot_names_[other.slot])) {
            names.push_back(slot_names_[other.slot]);
        }
    }
    return names;
}

QRectF PianoRollWidget::noteRect(const Layout& layout, const Note& note) const {
    const double inset = row_height_ >= 6.0 ? 1.0 : 0.0;
    const double height = std::max(1.0, row_height_ - inset);
    double top = yForPitch(layout, note.pitch) + inset * 0.5;
    double bandHeight = height;
    // Stacked layers split the row; with a focused channel, notes stay whole over the ghosts
    if (note.layers > 1 && focus_slot_ < 0 && height / note.layers >= 2.0) {
        bandHeight = height / note.layers;
        top += bandHeight * note.layer;
    }
    const double x0 = xForTick(layout, note.start);
    const double x1 = xForTick(layout, note.start + note.length);
    return QRectF(x0, top, std::max(1.5, x1 - x0 - (x1 - x0 > 4.0 ? 1.0 : 0.0)), bandHeight);
}

std::vector<QRectF> PianoRollWidget::legendTags(const Layout& layout) const {
    std::vector<QRectF> tags;
    if (layout.legend.isEmpty()) {
        return tags;
    }
    QFont tagFont = font();
    tagFont.setPointSizeF(std::max(7.0, tagFont.pointSizeF() - 0.5));
    const QFontMetrics metrics(tagFont);
    double x = layout.legend.left() + 8.0;
    const double centerY = layout.legend.center().y();
    for (const auto& name : slot_names_) {
        const int textWidth = std::min(150, metrics.horizontalAdvance(name));
        if (x + 28.0 + textWidth > layout.legend.right() - 8.0) {
            break;
        }
        tags.emplace_back(x, centerY - 9.0, textWidth + 24.0, 18.0);
        x += textWidth + 30.0;
    }
    return tags;
}

void PianoRollWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), app_theme::mix(role(ColorRole::Surface), role(ColorRole::Background), 0.25));
    const auto current = layout();
    if (!valid_ || notes_.empty()) {
        drawRows(painter, current);
        drawKeyboard(painter, current);
        painter.setPen(role(ColorRole::TextSecondary));
        const auto message = !valid_ ? QStringLiteral("Select a MIDI pattern")
                                     : waiting_ ? QStringLiteral("Loading notes...") : QStringLiteral("This pattern has no notes");
        painter.drawText(current.grid, Qt::AlignCenter, message);
        return;
    }
    drawLegend(painter, current);
    drawOverview(painter, current);
    drawRuler(painter, current);
    drawRows(painter, current);
    drawNotes(painter, current);
    drawKeyboard(painter, current);
    drawVelocity(painter, current);
    drawPlayhead(painter, current);
}

void PianoRollWidget::drawLegend(QPainter& painter, const Layout& layout) const {
    if (layout.legend.isEmpty()) {
        return;
    }
    painter.save();
    QFont font = painter.font();
    font.setPointSizeF(std::max(7.0, font.pointSizeF() - 0.5));
    painter.setFont(font);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const auto tags = legendTags(layout);
    for (std::size_t index = 0; index < tags.size(); ++index) {
        const QRectF& tag = tags[index];
        const int slot = static_cast<int>(index);
        const bool focused = focus_slot_ == slot;
        const bool dimmed = focus_slot_ >= 0 && !focused;
        const QColor swatch = slot_colors_[slot];
        if (focused) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(app_theme::mix(role(ColorRole::SurfaceRaised), swatch, 0.22));
            painter.drawRoundedRect(tag, 3.0, 3.0);
        }
        painter.setPen(Qt::NoPen);
        QColor dot = swatch;
        if (dimmed) {
            dot = app_theme::mix(swatch, role(ColorRole::Background), 0.55);
        }
        painter.setBrush(dot);
        painter.drawRoundedRect(QRectF(tag.left() + 7.0, tag.center().y() - 3.5, 7.0, 7.0), 1.5, 1.5);
        painter.setPen(focused ? role(ColorRole::TextPrimary) : dimmed ? role(ColorRole::TextMuted) : role(ColorRole::TextSecondary));
        painter.drawText(tag.adjusted(19.0, 0.0, -5.0, 0.0), Qt::AlignVCenter | Qt::AlignLeft,
                         elidedText(painter.fontMetrics(), slot_names_[slot], static_cast<int>(tag.width() - 24.0)));
    }
    double x = tags.empty() ? layout.legend.left() + 8.0 : tags.back().right() + 6.0;
    if (tags.size() < static_cast<std::size_t>(slot_names_.size())) {
        const auto more = QStringLiteral("+%1").arg(slot_names_.size() - static_cast<int>(tags.size()));
        painter.setPen(role(ColorRole::TextMuted));
        painter.drawText(QRectF(x, layout.legend.top(), 40.0, layout.legend.height()), Qt::AlignVCenter | Qt::AlignLeft, more);
        x += painter.fontMetrics().horizontalAdvance(more) + 12.0;
    }
    if (has_stacks_ && focus_slot_ < 0) {
        const QString label = QStringLiteral("Layered");
        if (x + 24.0 + painter.fontMetrics().horizontalAdvance(label) < layout.legend.right()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(app_theme::mix(role(ColorRole::TextPrimary), role(ColorRole::TableBase), 0.20));
            painter.drawRoundedRect(QRectF(x + 7.0, layout.legend.center().y() - 3.5, 7.0, 7.0), 1.5, 1.5);
            painter.setPen(role(ColorRole::TextMuted));
            painter.drawText(QRectF(x + 19.0, layout.legend.top(), layout.legend.right() - x - 19.0, layout.legend.height()),
                             Qt::AlignVCenter | Qt::AlignLeft, label);
        }
    }
    painter.restore();
}

void PianoRollWidget::drawOverview(QPainter& painter, const Layout& layout) const {
    if (layout.overview.isEmpty()) {
        return;
    }
    painter.save();
    const QRect area = layout.overview.toRect();
    painter.fillRect(area, app_theme::mix(role(ColorRole::Background), role(ColorRole::Surface), 0.35));
    if (overview_cache_.size() != area.size()) {
        overview_cache_ = QImage(area.size(), QImage::Format_ARGB32_Premultiplied);
        overview_cache_.fill(Qt::transparent);
        const int span = std::max(1, pitch_max_ - pitch_min_ + 1);
        QColor ink = app_theme::mix(role(ColorRole::TextSecondary), role(ColorRole::Background), 0.15);
        const auto pixel = ink.rgba();
        for (const auto& note : notes_) {
            const int x0 = std::clamp(static_cast<int>(note.start / duration_ * area.width()), 0, area.width() - 1);
            const int x1 = std::clamp(static_cast<int>((note.start + note.length) / duration_ * area.width()), x0, area.width() - 1);
            const int y = std::clamp(static_cast<int>((pitch_max_ - note.pitch) * (area.height() - 3) / span) + 1, 0, area.height() - 1);
            auto* line = reinterpret_cast<QRgb*>(overview_cache_.scanLine(y));
            for (int x = x0; x <= x1; ++x) {
                line[x] = pixel;
            }
        }
    }
    painter.drawImage(area.topLeft(), overview_cache_);
    // The visible window, as a lens over the whole pattern
    const double left = area.left() + view_start_ / duration_ * area.width();
    const double right = area.left() + (view_start_ + visibleTicks(layout)) / duration_ * area.width();
    const QRectF window(left, area.top() + 0.5, std::max(4.0, right - left), area.height() - 1.0);
    QColor lens = role(ColorRole::Accent);
    lens.setAlpha(36);
    painter.fillRect(window, lens);
    lens.setAlpha(190);
    painter.setPen(QPen(lens, 1.0));
    painter.drawRect(window);
    painter.restore();
}

void PianoRollWidget::drawRuler(QPainter& painter, const Layout& layout) const {
    painter.save();
    const QColor fill = app_theme::mix(role(ColorRole::Surface), role(ColorRole::Background), 0.15);
    painter.fillRect(layout.ruler, fill);
    const QRectF corner(0, layout.ruler.top(), kKeyboardWidth, layout.ruler.height());
    painter.fillRect(corner, fill);
    // Fit control: four corner brackets, lit when the view is zoomed
    {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QColor glyph = fitted_ ? role(ColorRole::TextMuted) : role(ColorRole::Accent);
        painter.setPen(QPen(glyph, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QRectF box(corner.center().x() - 6.0, corner.center().y() - 5.0, 12.0, 10.0);
        const double arm = 3.5;
        painter.drawPolyline(QPolygonF{{box.left(), box.top() + arm}, box.topLeft(), {box.left() + arm, box.top()}});
        painter.drawPolyline(QPolygonF{{box.right() - arm, box.top()}, box.topRight(), {box.right(), box.top() + arm}});
        painter.drawPolyline(QPolygonF{{box.right(), box.bottom() - arm}, box.bottomRight(), {box.right() - arm, box.bottom()}});
        painter.drawPolyline(QPolygonF{{box.left() + arm, box.bottom()}, box.bottomLeft(), {box.left(), box.bottom() - arm}});
        painter.restore();
    }
    painter.setClipRect(layout.ruler);
    const double barTicks = ppq_ * 4.0;
    const double barPixels = barTicks / ticks_per_pixel_;
    int labelStep = 1;
    while (labelStep * barPixels < 40.0) {
        labelStep *= 2;
    }
    QFont font = painter.font();
    font.setPointSizeF(std::max(7.0, font.pointSizeF() - 0.5));
    painter.setFont(font);
    const int firstBar = static_cast<int>(std::floor(view_start_ / barTicks));
    const int lastBar = static_cast<int>(std::ceil((view_start_ + visibleTicks(layout)) / barTicks));
    for (int bar = firstBar; bar <= lastBar; ++bar) {
        const double x = std::floor(xForTick(layout, bar * barTicks)) + 0.5;
        if (bar % labelStep == 0) {
            painter.setPen(app_theme::mix(role(ColorRole::TextMuted), fill, 0.2));
            painter.drawLine(QPointF(x, layout.ruler.bottom() - 8.0), QPointF(x, layout.ruler.bottom()));
            painter.setPen(role(ColorRole::TextSecondary));
            painter.drawText(QRectF(x + 3.0, layout.ruler.top(), 50.0, layout.ruler.height() - 2.0), Qt::AlignVCenter | Qt::AlignLeft, QString::number(bar + 1));
        } else if (barPixels >= 8.0) {
            painter.setPen(app_theme::mix(role(ColorRole::TextMuted), fill, 0.55));
            painter.drawLine(QPointF(x, layout.ruler.bottom() - 4.0), QPointF(x, layout.ruler.bottom()));
        }
    }
    painter.restore();
}

void PianoRollWidget::drawRows(QPainter& painter, const Layout& layout) const {
    painter.save();
    painter.setClipRect(layout.grid);
    const QColor whiteRow = role(ColorRole::TableBase);
    const QColor blackRow = app_theme::mix(whiteRow, role(ColorRole::Background), darkCanvas() ? 0.42 : 0.10);
    const QColor octaveLine = app_theme::mix(whiteRow, darkCanvas() ? QColor(0, 0, 0) : QColor(90, 100, 110), darkCanvas() ? 0.55 : 0.35);
    painter.fillRect(layout.grid, whiteRow);

    const int topPitch = std::min(127, static_cast<int>(std::ceil(top_pitch_)));
    const int bottomPitch = std::max(0, static_cast<int>(std::floor(top_pitch_ - layout.grid.height() / row_height_)));
    if (row_height_ >= 3.0) {
        for (int pitch = topPitch; pitch >= bottomPitch; --pitch) {
            if (isBlackKey(pitch)) {
                painter.fillRect(QRectF(layout.grid.left(), yForPitch(layout, pitch), layout.grid.width(), row_height_), blackRow);
            }
        }
    }

    // Alternate bars, then bar, beat and sixteenth lines by zoom
    const double barTicks = ppq_ * 4.0;
    const double barPixels = barTicks / ticks_per_pixel_;
    const int firstBar = static_cast<int>(std::floor(view_start_ / barTicks));
    const int lastBar = static_cast<int>(std::ceil((view_start_ + visibleTicks(layout)) / barTicks));
    if (barPixels >= 14.0) {
        QColor shade = darkCanvas() ? QColor(0, 0, 0, 22) : QColor(0, 0, 0, 10);
        for (int bar = firstBar; bar <= lastBar; ++bar) {
            if (bar % 2 == 1) {
                const double left = xForTick(layout, bar * barTicks);
                painter.fillRect(QRectF(left, layout.grid.top(), barPixels, layout.grid.height()), shade);
            }
        }
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
    QColor line = octaveLine;
    const double beatPixels = ppq_ / ticks_per_pixel_;
    const double stepPixels = beatPixels / 4.0;
    for (int bar = firstBar; bar <= lastBar; ++bar) {
        for (int step = 0; step < 16; ++step) {
            const bool barLine = step == 0;
            const bool beatLine = step % 4 == 0;
            if (!barLine && !(beatLine && beatPixels >= 7.0) && !(stepPixels >= 7.0)) {
                continue;
            }
            if (barLine && barPixels < 3.0 && bar % 4 != 0) {
                continue;
            }
            line.setAlpha(barLine ? 255 : beatLine ? 120 : 52);
            painter.setPen(line);
            const int x = static_cast<int>(std::floor(xForTick(layout, bar * barTicks + step * ppq_ / 4.0)));
            painter.drawLine(x, static_cast<int>(layout.grid.top()), x, static_cast<int>(layout.grid.bottom()));
        }
    }
    // Octave boundary below every C
    if (row_height_ >= 2.0) {
        QColor octave = octaveLine;
        octave.setAlpha(210);
        painter.setPen(octave);
        for (int pitch = topPitch; pitch >= bottomPitch; --pitch) {
            if (pitch % 12 == 0) {
                const int y = static_cast<int>(std::floor(yForPitch(layout, pitch) + row_height_));
                painter.drawLine(static_cast<int>(layout.grid.left()), y, static_cast<int>(layout.grid.right()), y);
            }
        }
    }
    painter.restore();
}

void PianoRollWidget::drawNotes(QPainter& painter, const Layout& layout) const {
    const double viewEnd = view_start_ + visibleTicks(layout);
    const auto [first, last] = visibleRange(view_start_, viewEnd);
    if (first >= last) {
        return;
    }
    const QColor ghostFill = app_theme::mix(role(ColorRole::TableBase), role(ColorRole::TextMuted), darkCanvas() ? 0.30 : 0.22);

    if (last - first > kVectorNoteLimit) {
        // Dense patterns: write pixels directly, no per-note paint calls
        const QRect area = layout.grid.toRect();
        QImage image(area.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        for (const bool ghostPass : {true, false}) {
            for (std::size_t index = first; index < last; ++index) {
                const auto& note = notes_[index];
                if (isGhost(note) != ghostPass || isFoldedCopy(note)) {
                    continue;
                }
                const QRectF box = noteRect(layout, note).translated(-area.left(), -area.top());
                if (box.bottom() < 0.0 || box.top() > area.height()) {
                    continue;
                }
                const int x0 = std::clamp(static_cast<int>(box.left()), 0, area.width() - 1);
                const int x1 = std::clamp(static_cast<int>(box.right()) - 1, x0, area.width() - 1);
                const int y0 = std::clamp(static_cast<int>(box.top()), 0, area.height() - 1);
                const int y1 = std::clamp(static_cast<int>(box.bottom()) - 1, y0, area.height() - 1);
                const auto pixel = (ghostPass ? ghostFill : noteColor(note)).rgba();
                for (int y = y0; y <= y1; ++y) {
                    auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
                    std::fill(line + x0, line + x1 + 1, pixel);
                }
            }
        }
        painter.drawImage(area.topLeft(), image);
        return;
    }

    painter.save();
    painter.setClipRect(layout.grid);
    painter.setRenderHint(QPainter::Antialiasing, row_height_ >= 8.0);
    QFont labelFont = painter.font();
    labelFont.setPointSizeF(std::max(6.5, std::min(labelFont.pointSizeF() - 1.0, row_height_ * 0.55)));
    painter.setFont(labelFont);
    const bool labels = row_height_ >= 12.0;
    for (const bool ghostPass : {true, false}) {
        for (std::size_t index = first; index < last; ++index) {
            const auto& note = notes_[index];
            if (isGhost(note) != ghostPass || isFoldedCopy(note)) {
                continue;
            }
            const QRectF box = noteRect(layout, note);
            if (box.bottom() < layout.grid.top() || box.top() > layout.grid.bottom()) {
                continue;
            }
            if (ghostPass) {
                painter.fillRect(box, ghostFill);
                continue;
            }
            const QColor fill = noteColor(note);
            if (box.width() >= 4.0 && box.height() >= 5.0) {
                painter.setPen(QPen(fill.darker(darkCanvas() ? 220 : 145), 1.0));
                painter.setBrush(fill);
                const double radius = box.height() >= 8.0 ? 1.0 : 0.0;
                painter.drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
            } else {
                painter.fillRect(box, fill);
            }
            if (&note == hover_note_) {
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(role(ColorRole::TextPrimary), 1.5));
                painter.drawRect(box.adjusted(-1.0, -1.0, 1.0, 1.0));
            }
            if (labels && note.layers == 1 && box.width() >= 26.0) {
                painter.setPen(luma(fill) > 140.0 ? QColor(18, 24, 28) : QColor(245, 248, 250));
                painter.drawText(box.adjusted(4.0, 0.0, -2.0, 0.0), Qt::AlignVCenter | Qt::AlignLeft, noteName(note.pitch));
            }
        }
    }
    painter.restore();
}

// White keys span 1.5 or 2 semitone rows like a real keyboard; black keys sit on their own row
void PianoRollWidget::drawKeyboard(QPainter& painter, const Layout& layout) const {
    painter.save();
    painter.setClipRect(layout.keyboard);
    const bool dark = darkCanvas();
    const QColor whiteKey = dark ? QColor(0xc8, 0xce, 0xd1) : QColor(250, 251, 252);
    const QColor whiteKeyShade = whiteKey.darker(112);
    const QColor blackKey = dark ? QColor(0x15, 0x1a, 0x1e) : QColor(48, 54, 60);
    const QColor seam = dark ? QColor(0x7d, 0x87, 0x8c) : QColor(196, 202, 206);
    painter.fillRect(layout.keyboard, whiteKey);
    std::map<int, QColor> sounding;
    if (controller_ && controller_->isPlaying(preview_id_) && !notes_.empty()) {
        const double tick = std::clamp(controller_->progress(), 0.0, 1.0) * duration_;
        const auto [first, last] = visibleRange(tick, tick);
        for (std::size_t index = first; index < last; ++index) {
            const auto& note = notes_[index];
            if (!isGhost(note) && !isFoldedCopy(note) && note.start <= tick && tick < note.start + note.length) {
                sounding.emplace(note.pitch, noteColor(note));
            }
        }
    }
    const int topPitch = std::min(127, static_cast<int>(std::ceil(top_pitch_)) + 1);
    const int bottomPitch = std::max(0, static_cast<int>(std::floor(top_pitch_ - layout.keyboard.height() / row_height_)) - 1);
    // Upper edge of each white key in semitone rows above its own row bottom
    const auto whiteKeyTop = [](int noteInOctave) {
        switch (noteInOctave) {
            case 0: return 1.5;   // C reaches halfway into C#
            case 2: return 1.5;   // D
            case 4: return 1.0;   // E meets F directly
            case 5: return 1.5;   // F
            case 7: return 1.5;   // G
            case 9: return 1.5;   // A
            default: return 1.0;  // B meets C directly
        }
    };
    painter.setRenderHint(QPainter::Antialiasing, false);
    for (int pitch = topPitch; pitch >= bottomPitch; --pitch) {
        const int note = pitch % 12;
        if (isBlackKey(pitch)) {
            continue;
        }
        const double rowBottom = yForPitch(layout, pitch) + row_height_;
        const double keyTop = rowBottom - whiteKeyTop(note) * row_height_;
        if (const auto lit = sounding.find(pitch); lit != sounding.end()) {
            painter.fillRect(QRectF(layout.keyboard.left(), keyTop, layout.keyboard.width(), rowBottom - keyTop),
                             app_theme::mix(whiteKey, lit->second, 0.78));
        } else if (pitch % 12 == 0) {
            // Octave C keys carry a faint shade so octaves read as blocks
            painter.fillRect(QRectF(layout.keyboard.left(), keyTop, layout.keyboard.width(), rowBottom - keyTop), whiteKeyShade);
        }
        if (row_height_ >= 2.5) {
            painter.setPen(seam);
            const int y = static_cast<int>(std::floor(keyTop));
            painter.drawLine(static_cast<int>(layout.keyboard.left()), y, static_cast<int>(layout.keyboard.right()), y);
        }
    }
    painter.setRenderHint(QPainter::Antialiasing, row_height_ >= 6.0);
    painter.setPen(Qt::NoPen);
    for (int pitch = topPitch; pitch >= bottomPitch; --pitch) {
        if (isBlackKey(pitch)) {
            const double y = yForPitch(layout, pitch);
            const auto lit = sounding.find(pitch);
            painter.setBrush(lit != sounding.end() ? app_theme::mix(blackKey, lit->second, 0.7) : blackKey);
            painter.drawRoundedRect(QRectF(layout.keyboard.left() - 2.0, y + 0.5, layout.keyboard.width() * 0.62 + 2.0, std::max(1.0, row_height_ - 1.0)), 1.5, 1.5);
        }
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
    // C labels; on tight zoom they share one label per octave pair
    QFont labelFont = painter.font();
    labelFont.setPointSizeF(std::max(6.5, labelFont.pointSizeF() - 1.5));
    painter.setFont(labelFont);
    const int labelHeight = painter.fontMetrics().height();
    const int octaveStride = row_height_ * 12.0 >= labelHeight + 2 ? 1 : 2;
    painter.setPen(dark ? QColor(0x3a, 0x44, 0x4a) : QColor(70, 78, 86));
    for (int pitch = topPitch; pitch >= bottomPitch; --pitch) {
        if (pitch % 12 != 0 || (pitch / 12) % octaveStride != 0) {
            continue;
        }
        const double rowBottom = yForPitch(layout, pitch) + row_height_;
        const double keyCenter = rowBottom - row_height_ * 0.75;
        painter.drawText(QRectF(layout.keyboard.left(), keyCenter - labelHeight * 0.5, layout.keyboard.width() - 6.0, labelHeight),
                         Qt::AlignVCenter | Qt::AlignRight, noteName(pitch));
    }
    painter.setClipping(false);
    painter.setPen(role(ColorRole::Border));
    painter.drawLine(QPointF(layout.keyboard.right(), layout.keyboard.top()), QPointF(layout.keyboard.right(), layout.keyboard.bottom()));
    painter.restore();
}

void PianoRollWidget::drawVelocity(QPainter& painter, const Layout& layout) const {
    if (layout.velocity.isEmpty()) {
        return;
    }
    painter.save();
    const QColor fill = app_theme::mix(role(ColorRole::TableBase), role(ColorRole::Background), 0.30);
    painter.fillRect(layout.velocity, fill);
    painter.fillRect(layout.velocityLabel, app_theme::mix(role(ColorRole::Surface), role(ColorRole::Background), 0.15));
    painter.setPen(app_theme::mix(fill, QColor(0, 0, 0), 0.45));
    painter.drawLine(QPointF(layout.velocityLabel.left(), layout.velocity.top()), QPointF(layout.velocity.right(), layout.velocity.top()));

    painter.setClipRect(layout.velocity);
    painter.setRenderHint(QPainter::Antialiasing, false);
    const QRectF lane = layout.velocity.adjusted(0, 7, 0, -3);
    const QColor stem = app_theme::mix(role(ColorRole::TextMuted), fill, 0.30);
    const QColor stemTop = role(ColorRole::TextSecondary);
    // Loudest note per pixel column, so dense passages read as one contour
    const int columns = std::max(1, static_cast<int>(lane.width()));
    std::vector<int> loudest(static_cast<std::size_t>(columns), -1);
    const auto [first, last] = visibleRange(view_start_, view_start_ + visibleTicks(layout));
    for (std::size_t index = first; index < last; ++index) {
        const auto& note = notes_[index];
        if (isGhost(note)) {
            continue;
        }
        const int column = static_cast<int>(xForTick(layout, note.start) - lane.left());
        if (column >= 0 && column < columns) {
            auto& value = loudest[static_cast<std::size_t>(column)];
            value = std::max(value, note.velocity);
        }
    }
    for (int column = 0; column < columns; ++column) {
        const int velocity = loudest[static_cast<std::size_t>(column)];
        if (velocity < 0) {
            continue;
        }
        const double top = std::round(lane.bottom() - lane.height() * std::clamp(velocity / 128.0, 0.0, 1.0));
        painter.fillRect(QRectF(lane.left() + column, top, 1.0, lane.bottom() - top), stem);
        painter.fillRect(QRectF(lane.left() + column, top, 1.0, 2.0), stemTop);
    }
    if (hover_note_ && !isGhost(*hover_note_)) {
        const double x = std::floor(xForTick(layout, hover_note_->start));
        const double top = std::round(lane.bottom() - lane.height() * std::clamp(hover_note_->velocity / 128.0, 0.0, 1.0));
        painter.fillRect(QRectF(x, top, 1.0, lane.bottom() - top), role(ColorRole::TextPrimary));
    }
    painter.restore();
}

void PianoRollWidget::drawPlayhead(QPainter& painter, const Layout& layout) {
    if (!controller_ || !controller_->isPlaying(preview_id_)) {
        return;
    }
    const double tick = std::clamp(controller_->progress(), 0.0, 1.0) * duration_;
    // Page along with playback when zoomed in
    if (!fitted_ && !dragging_ && (tick < view_start_ || tick > view_start_ + visibleTicks(layout) * 0.92)) {
        view_start_ = tick - visibleTicks(layout) * 0.08;
        clampView(layout);
    }
    const double x = xForTick(layout, tick);
    QColor head = role(ColorRole::Accent);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (x >= layout.grid.left() && x <= layout.grid.right()) {
        const double bottom = layout.velocity.isEmpty() ? layout.grid.bottom() : layout.velocity.bottom();
        painter.setPen(QPen(head, 1.5));
        painter.drawLine(QPointF(x, layout.ruler.top()), QPointF(x, bottom));
        QPainterPath marker;
        marker.moveTo(x - 5.0, layout.ruler.top());
        marker.lineTo(x + 5.0, layout.ruler.top());
        marker.lineTo(x, layout.ruler.top() + 7.0);
        marker.closeSubpath();
        painter.fillPath(marker, head);
    }
    if (!layout.overview.isEmpty()) {
        const double overviewX = layout.overview.left() + tick / duration_ * layout.overview.width();
        painter.setPen(QPen(head, 1.0));
        painter.drawLine(QPointF(overviewX, layout.overview.top()), QPointF(overviewX, layout.overview.bottom()));
    }
    painter.restore();
}

void PianoRollWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    overview_cache_ = QImage();
    if (fitted_) {
        fitAll();
    } else {
        clampView(layout());
    }
}

void PianoRollWidget::wheelEvent(QWheelEvent* event) {
    if (!valid_ || notes_.empty()) {
        QWidget::wheelEvent(event);
        return;
    }
    const auto current = layout();
    const double steps = event->angleDelta().y() / 120.0 + event->angleDelta().x() / 120.0;
    const auto modifiers = event->modifiers();
    fitted_ = false;
    if ((modifiers & Qt::ControlModifier) && (modifiers & Qt::ShiftModifier)) {
        zoomRows(current, std::pow(1.15, steps), event->position().y());
    } else if (modifiers & Qt::ControlModifier) {
        zoomTime(current, std::pow(1.0 / 1.25, steps), std::clamp(event->position().x(), current.grid.left(), current.grid.right()));
    } else if ((modifiers & Qt::ShiftModifier) || event->angleDelta().x() != 0) {
        view_start_ -= steps * 90.0 * ticks_per_pixel_;
        clampView(current);
    } else {
        top_pitch_ += steps * 3.0;
        clampView(current);
    }
    update();
    event->accept();
}

void PianoRollWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton && event->button() != Qt::MiddleButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    const auto current = layout();
    if (QRectF(0, current.ruler.top(), kKeyboardWidth, current.ruler.height()).contains(event->position())) {
        fitAll();
        update();
        return;
    }
    if (current.legend.contains(event->position())) {
        const auto tags = legendTags(current);
        for (std::size_t index = 0; index < tags.size(); ++index) {
            if (tags[index].contains(event->position())) {
                focus_slot_ = focus_slot_ == static_cast<int>(index) ? -1 : static_cast<int>(index);
                hover_note_ = nullptr;
                update();
                break;
            }
        }
        return;
    }
    pressed_ = true;
    dragging_ = false;
    press_position_ = event->position().toPoint();
    press_view_start_ = view_start_;
    press_top_pitch_ = top_pitch_;
    overview_drag_ = current.overview.contains(event->position());
    if (overview_drag_) {
        fitted_ = false;
        view_start_ = (event->position().x() - current.overview.left()) / current.overview.width() * duration_ - visibleTicks(current) * 0.5;
        clampView(current);
        update();
    }
}

void PianoRollWidget::mouseMoveEvent(QMouseEvent* event) {
    const auto current = layout();
    if (pressed_) {
        const QPoint delta = event->position().toPoint() - press_position_;
        if (overview_drag_) {
            view_start_ = (event->position().x() - current.overview.left()) / current.overview.width() * duration_ - visibleTicks(current) * 0.5;
            clampView(current);
            update();
            return;
        }
        if (!dragging_ && delta.manhattanLength() >= 4) {
            dragging_ = true;
            fitted_ = false;
            setCursor(Qt::ClosedHandCursor);
        }
        if (dragging_) {
            view_start_ = press_view_start_ - delta.x() * ticks_per_pixel_;
            top_pitch_ = press_top_pitch_ + delta.y() / row_height_;
            clampView(current);
            update();
        }
        return;
    }
    if (current.legend.contains(event->position())) {
        const auto tags = legendTags(current);
        const bool onTag = std::any_of(tags.begin(), tags.end(), [&](const QRectF& tag) {
            return tag.contains(event->position());
        });
        if (onTag) {
            setCursor(Qt::PointingHandCursor);
        } else {
            unsetCursor();
        }
    } else if (!dragging_) {
        unsetCursor();
    }
    const auto* note = noteAt(event->position());
    if (note != hover_note_) {
        hover_note_ = note;
        update();
    }
    if (note) {
        const double beats = note->start / ppq_;
        const int bar = static_cast<int>(beats / 4.0) + 1;
        const double beatInBar = std::fmod(beats, 4.0) + 1.0;
        auto tip = QStringLiteral("%1   velocity %2   bar %3 beat %4   %5 beats")
                       .arg(noteName(note->pitch))
                       .arg(note->velocity)
                       .arg(bar)
                       .arg(beatInBar, 0, 'f', 2)
                       .arg(note->length / ppq_, 0, 'f', 2);
        if (note->copies > 1 && focus_slot_ < 0) {
            tip += QStringLiteral("\n") + layerNames(*note).join(QStringLiteral(", "));
        } else if (note->slot < slot_names_.size()) {
            tip += QStringLiteral("\n") + slot_names_[note->slot];
        }
        QToolTip::showText(event->globalPosition().toPoint(), tip, this);
    } else {
        QToolTip::hideText();
    }
}

void PianoRollWidget::mouseReleaseEvent(QMouseEvent* event) {
    const bool clicked = pressed_ && !dragging_ && !overview_drag_;
    pressed_ = false;
    overview_drag_ = false;
    if (dragging_) {
        dragging_ = false;
        unsetCursor();
        return;
    }
    const auto current = layout();
    if (clicked && event->button() == Qt::LeftButton && seek_handler_ && valid_
        && (current.grid.contains(event->position()) || current.ruler.contains(event->position()))) {
        seek_handler_(std::clamp(tickForX(current, event->position().x()) / duration_, 0.0, 0.98));
    }
}

void PianoRollWidget::mouseDoubleClickEvent(QMouseEvent*) {
    fitAll();
    update();
}

void PianoRollWidget::leaveEvent(QEvent* event) {
    hover_note_ = nullptr;
    QToolTip::hideText();
    update();
    QWidget::leaveEvent(event);
}
