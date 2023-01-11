#include "playlist_preview_view.h"

#include "catalog_builder.h"
#include "flp_parser.h"
#include "ui_format.h"

#include "app_icons.h"
#include "app_theme.h"
#include "demo_limits.h"
#include "midi_pattern_detail_dialog.h"
#include "native_browser_delegates.h"
#include "native_browser_players.h"
#include "native_drag_drop.h"
#include "native_preview_controller.h"
#include "project_history_view.h"
#include "row_highlight_delegate.h"
#include "sample_detail_dialog.h"
#include "ui_primitives.h"
#include "waveform_rendering.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QImage>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLinearGradient>
#include <QListView>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPushButton>
#include <QRegularExpression>
#include <QRadialGradient>
#include <QScrollBar>
#include <QSet>
#include <QSizePolicy>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QStyleOptionComboBox>
#include <QStylePainter>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <exception>
#include <functional>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace flp = session_atlas::flp;
namespace catalog = session_atlas::catalog;
namespace ui = session_atlas::ui;

namespace {

// visual constants shared across PlaylistPreviewCanvas, ChannelRackCanvas, and MixerPreviewCanvas
using ThemeRole = app_theme::ColorRole;

// layout dims for the timeline ruler and track headers in the playlist canvas
constexpr int kRulerHeight = 30;
constexpr int kTrackHeaderWidth = 152;
constexpr int kBaseTrackHeight = 40;
constexpr int kTrackGap = 0;
constexpr int kMinTimelineWidth = 1200;
constexpr int kMaxDrawnNotesPerClip = 2600;
constexpr int kCompactClipHeight = 30;
constexpr double kMinHorizontalZoom = 0.006;
constexpr double kMaxHorizontalZoom = 12.0;
constexpr double kMinVerticalZoom = 0.48;
constexpr double kMaxVerticalZoom = 2.8;
constexpr int kMixerStripWidth = 72;
constexpr int kMixerStripGap = 0;
constexpr int kMixerRackWidth = 304;
// Route control center from the strip bottom, and how far below the strips cables hang
constexpr int kMixerRouteFromBottom = 38;
constexpr int kMixerCableBelowBottom = 14;
constexpr double kMixerSendKnobRadius = 10.0;
constexpr int kMixerHeaderHeight = 32;
constexpr int kMixerTopHeight = 58;
// Inspector slot rows; painting and hit-testing share these
constexpr int kMixerSlotTop = 127;
constexpr int kMixerSlotHeight = 30;
constexpr double kMixerKnobStartDeg = 225.0;
constexpr double kMixerKnobSweepDeg = 270.0;
constexpr double kMixerPanCenterDeg = 90.0;
constexpr double kMixerPanSweepDeg = 180.0;
constexpr int kMixerPanKnobRadius = 18;
constexpr int kMixerPanKnobOffsetX = 39;
constexpr int kMixerPowerLedOffsetX = 12;
constexpr double kMixerCustomBodyMix = 0.72;
constexpr double kMixerCustomHeaderMix = 0.80;
constexpr int kRackRowHeight = 30;
constexpr int kRackFixedWidth = 474;
constexpr int kRackNameLeft = 120;
constexpr int kRackNameWidth = 204;
constexpr int kRackColorStripWidth = 8;
constexpr int kRackStepWidth = 14;
constexpr int kRackStepGap = 3;
// Keep four-step color grouping, but do not add timing width at group boundaries.
constexpr int kRackStepGroupGap = 0;
constexpr int kRackMaxSteps = 2048;
constexpr int kRackLedX = 18;
constexpr int kRackKnobPanX = 43;
constexpr int kRackKnobVolumeX = 68;
constexpr int kRackControlCenterY = 13;
constexpr int kRackRouteLeft = 82;
constexpr int kRackRouteWidth = 32;
constexpr int kRackVerticalInset = 4;
constexpr int kRackGridInset = 8;

using session_atlas::ui::text;


QString numberText(std::size_t value);
QString numberText(std::uint16_t value);
QString maybeTempoText(const std::optional<double>& value);
QString bytesText(std::uintmax_t bytes);




// -=-=- theme and color helpers -=-=-

bool isAutomationFilterName(const QString& group) {
    return group.compare(QStringLiteral("Automation"), Qt::CaseInsensitive) == 0;
}

QColor theme(ThemeRole role) {
    return app_theme::color(role);
}

QColor themeAlpha(ThemeRole role, int alpha) {
    return app_theme::withAlpha(role, alpha);
}

QColor themeMix(ThemeRole from, ThemeRole to, double amount) {
    return app_theme::mix(theme(from), theme(to), amount);
}

double colorLuma(const QColor& color);

QColor playlistGridBandColor(bool alternate) {
    const QColor base = theme(ThemeRole::TableBase);
    return alternate ? base.darker(colorLuma(base) > 128.0 ? 105 : 112) : base;
}

QColor playlistGridLineColor(int alpha) {
    QColor color = app_theme::mix(theme(ThemeRole::Background), QColor(0, 0, 0), colorLuma(theme(ThemeRole::Background)) > 128.0 ? 0.16 : 0.42);
    color.setAlpha(alpha);
    return color;
}

QString htmlColor(ThemeRole role) {
    return app_theme::cssColor(role);
}

QString htmlSpan(const QString& value, ThemeRole role) {
    return QStringLiteral("<span style='color:%1'>%2</span>").arg(htmlColor(role), value.toHtmlEscaped());
}





// -=-=- time signature and tick math -=-=-

int signatureBeatTicks(int ppq, int denominator) {
    return std::max(1, ppq * 4 / std::max(1, denominator));
}

int signatureBarTicks(int ppq, int numerator, int denominator) {
    const int beatTicks = signatureBeatTicks(ppq, denominator);
    return std::max(beatTicks, beatTicks * std::max(1, numerator));
}

struct SignatureSegment {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    int numerator = 4;
    int denominator = 4;
    int start_bar = 0;
};

std::vector<SignatureSegment> signatureSegments(const flp::PlaylistPreview& preview, const flp::PlaylistArrangement& arrangement, std::uint32_t timelineEnd) {
    const int ppq = std::max<int>(1, preview.ppq);
    int numerator = std::max<int>(1, preview.time_sig_numerator);
    int denominator = std::max<int>(1, preview.time_sig_denominator);
    std::uint32_t segmentStart = 0;
    int barNumber = 0;
    std::vector<SignatureSegment> segments;
    auto append = [&](std::uint32_t end) {
        if (end <= segmentStart) {
            return;
        }
        segments.push_back(SignatureSegment{segmentStart, end, numerator, denominator, barNumber});
        const auto length = static_cast<std::uint64_t>(end - segmentStart);
        const auto barTicks = static_cast<std::uint64_t>(signatureBarTicks(ppq, numerator, denominator));
        barNumber += static_cast<int>((length + barTicks - 1) / barTicks);
        segmentStart = end;
    };
    for (const auto& marker : arrangement.time_markers) {
        if (!marker.signature) {
            continue;
        }
        append(marker.position_ticks);
        numerator = std::clamp<int>(marker.numerator ? marker.numerator : preview.time_sig_numerator, 1, 64);
        denominator = std::clamp<int>(marker.denominator ? marker.denominator : preview.time_sig_denominator, 1, 64);
        segmentStart = marker.position_ticks;
    }
    const auto trailingBars = static_cast<std::uint64_t>(signatureBarTicks(ppq, numerator, denominator) * 2);
    const auto arrangementEnd = static_cast<std::uint64_t>(arrangement.duration_ticks) + trailingBars;
    append(std::max(timelineEnd, static_cast<std::uint32_t>(std::min<std::uint64_t>(arrangementEnd, std::numeric_limits<std::uint32_t>::max()))));
    if (segments.empty()) {
        segments.push_back(SignatureSegment{0, std::max<std::uint32_t>(timelineEnd, 1), numerator, denominator, 0});
    }
    return segments;
}

QColor colorFromFl(std::uint32_t raw) {
    // read_u32 keeps FL color bytes as R,G,B,A in low-to-high order
    const auto rgb = raw & 0x00FFFFFFu;
    if (rgb == 0x00FFFFFFu) {
        return {};
    }
    const int r = static_cast<int>(raw & 0xFF);
    const int g = static_cast<int>((raw >> 8) & 0xFF);
    const int b = static_cast<int>((raw >> 16) & 0xFF);
    if (std::max(r, std::max(g, b)) < 8) {
        return {};
    }
    return QColor(r, g, b);
}

QColor defaultPatternColor() {
    // FL default when pattern color is unset
    return QColor(0x48, 0x51, 0x56);
}

QColor fallbackClipColor(const flp::PlaylistClip& clip) {
    switch (clip.kind) {
        case flp::PlaylistClipKind::Pattern: return defaultPatternColor();
        case flp::PlaylistClipKind::Audio: return QColor(104, 130, 118);
        case flp::PlaylistClipKind::Automation: return QColor(145, 78, 76);
        case flp::PlaylistClipKind::Channel: return QColor(101, 87, 132);
        case flp::PlaylistClipKind::Unknown: return theme(ThemeRole::TextSecondary);
    }
    return theme(ThemeRole::TextSecondary);
}

QString mixerEffectLabel(const flp::MixerEffectSlot& slot) {
    if (!slot.display_name.empty()) {
        return text(slot.display_name);
    }
    if (!slot.name.empty()) {
        return text(slot.name);
    }
    if (!slot.internal_name.empty()) {
        return text(slot.internal_name);
    }
    return QStringLiteral("Slot %1").arg(slot.index + 1);
}

QColor fallbackMixerColor(int index) {
    return app_theme::mix(theme(ThemeRole::Glass), theme(ThemeRole::AccentMuted), (index % 5) * 0.045);
}

QColor mixerColor(const flp::MixerTrack& track) {
    if (track.color) {
        const auto parsed = colorFromFl(*track.color);
        if (parsed.isValid()) {
            return parsed;
        }
    }
    return fallbackMixerColor(track.index);
}





// -=-=- mixer track helpers (colors, labels, routes, slots) -=-=-

bool hasMixerColor(const flp::MixerTrack& track) {
    if (!track.color) {
        return false;
    }
    return colorFromFl(*track.color).isValid();
}

QString mixerTrackTitle(const flp::MixerTrack& track) {
    const auto name = text(track.name);
    if (!name.isEmpty()) {
        return name;
    }
    return track.index == 0 ? QStringLiteral("Master") : QStringLiteral("Insert %1").arg(track.index);
}

QString safeFilePart(QString value, const QString& fallback) {
    value = value.trimmed();
    if (value.isEmpty()) {
        value = fallback;
    }
    value.replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|]+)")), QStringLiteral("_"));
    value.replace(QRegularExpression(QStringLiteral(R"(\s+)")), QStringLiteral(" "));
    return value.isEmpty() ? fallback : value;
}

QString withSuffix(QString path, const QString& suffix) {
    if (!path.isEmpty() && !suffix.isEmpty() && QFileInfo(path).suffix().isEmpty()) {
        path += QStringLiteral(".") + suffix;
    }
    return path;
}

QString saveFileName(QWidget* parent, const QString& title, const QString& suggestedPath, const QString& filter, const QString& suffix) {
    return withSuffix(QFileDialog::getSaveFileName(parent, title, suggestedPath, filter), suffix);
}

void showSaveFailure(QWidget* parent, const QString& label) {
    QMessageBox::warning(parent, QStringLiteral("Save failed"), QStringLiteral("Could not save %1.").arg(label));
}

QString previewDirectory(const std::optional<flp::PlaylistPreview>& preview) {
    if (preview && !preview->path.empty()) {
        const QFileInfo info(QString::fromStdWString(preview->path.wstring()));
        if (info.absoluteDir().exists()) {
            return info.absolutePath();
        }
    }
    return QDir::homePath();
}

QString previewPathText(const flp::PlaylistPreview& preview) {
    return preview.path.empty() ? QString() : QString::fromStdWString(preview.path.wstring());
}

QString normalizedProjectPath(QString path) {
    path = QDir::fromNativeSeparators(path.trimmed());
    while (path.endsWith(QLatin1Char('/'))) {
        path.chop(1);
    }
    return path.toCaseFolded();
}

bool sameProjectPath(const QString& left, const QString& right) {
    return !left.isEmpty() && !right.isEmpty() && normalizedProjectPath(left) == normalizedProjectPath(right);
}

class CenteredComboBox : public QComboBox {
public:
    explicit CenteredComboBox(QWidget* parent = nullptr) : QComboBox(parent) {}

protected:
    void paintEvent(QPaintEvent*) override {
        QStylePainter painter(this);
        QStyleOptionComboBox option;
        initStyleOption(&option);
        const auto label = option.currentText;
        option.currentText.clear();
        painter.drawComplexControl(QStyle::CC_ComboBox, option);

        const auto editRect = style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, this);
        const auto textRect = editRect.adjusted(0, 0, -2, 0);
        const QFontMetrics metrics(font());
        const auto elided = metrics.elidedText(label, Qt::ElideRight, textRect.width());
        const auto paletteGroup = isEnabled() ? QPalette::Active : QPalette::Disabled;
        painter.setFont(font());
        painter.setPen(option.palette.color(paletteGroup, QPalette::ButtonText));
        // qt's default combo text rendering sits too low, draw centered ourselves
        painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, elided);
    }
};

QString projectDateRaw(const catalog::ProjectRecord& project) {
    if (!project.modified.empty()) {
        return text(project.modified).trimmed();
    }
    if (!project.created_fs.empty()) {
        return text(project.created_fs).trimmed();
    }
    return text(project.parsed_at).trimmed();
}

QString compactDateText(const QString& raw) {
    if (raw.isEmpty()) {
        return QStringLiteral("-");
    }
    auto date = QDateTime::fromString(raw, Qt::ISODateWithMs);
    if (!date.isValid()) {
        date = QDateTime::fromString(raw, Qt::ISODate);
    }
    if (!date.isValid()) {
        date = QDateTime::fromString(raw.left(19), QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    }
    return date.isValid() ? date.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")) : raw;
}

QString compactProjectDateText(const catalog::ProjectRecord& project) {
    return compactDateText(projectDateRaw(project));
}

QString projectVersionLabel(const catalog::ProjectRecord& project, int index, int total) {
    const auto fileName = text(!project.file_name.empty() ? project.file_name : project.path);
    QStringList parts;
    if (total > 1) {
        parts << (index == 0 ? QStringLiteral("Latest") : QStringLiteral("Older %1").arg(index));
    }
    parts << (fileName.isEmpty() ? QStringLiteral("Untitled project") : fileName);
    const auto modified = compactProjectDateText(project);
    if (modified != QStringLiteral("-")) {
        parts << modified;
    }
    return parts.join(QStringLiteral("  |  "));
}

QString projectVersionToolTip(const catalog::ProjectRecord& project, int index, int total) {
    const auto dateRaw = projectDateRaw(project);
    QStringList lines;
    lines << projectVersionLabel(project, index, total)
          << QStringLiteral("Path: %1").arg(text(project.path))
          << QStringLiteral("Modified: %1").arg(dateRaw.isEmpty() ? QStringLiteral("-") : dateRaw)
          << QStringLiteral("Size: %1").arg(bytesText(project.size))
          << QStringLiteral("Channels: %1").arg(numberText(project.channel_count))
          << QStringLiteral("Samples: %1").arg(numberText(project.sample_count))
          << QStringLiteral("Plugins: %1").arg(numberText(project.plugin_count));
    return lines.join(QLatin1Char('\n'));
}

// Catalog order, newest first: the first file is the one the project opens with
std::vector<const catalog::ProjectRecord*> sortedProjectFiles(const catalog::GroupDetail& detail) {
    std::vector<const catalog::ProjectRecord*> files;
    files.reserve(detail.files.size());
    for (const auto& file : detail.files) {
        files.push_back(&file);
    }
    return files;
}

QString faderText(int value) {
    if (value <= 0) {
        return QStringLiteral("-inf");
    }
    const double ratio = static_cast<double>(value) / 12800.0;
    const double db = 20.0 * std::log10(std::max(0.0001, ratio));
    return QStringLiteral("%1 dB").arg(db, 0, 'f', 1);
}

double bipolarRatio(int value, double base = 6400.0) {
    return std::clamp(static_cast<double>(value) / base, -1.0, 1.0);
}

QString signedPercentText(int value, int base = 6400) {
    const int percent = static_cast<int>(std::round(bipolarRatio(value, static_cast<double>(base)) * 100.0));
    if (percent > 0) {
        return QStringLiteral("+%1%").arg(percent);
    }
    return QStringLiteral("%1%").arg(percent);
}

QString percentText(int value, int base = 12800) {
    return QStringLiteral("%1%").arg(static_cast<int>(std::round(static_cast<double>(value) * 100.0 / static_cast<double>(std::max(1, base)))));
}

QString channelSwingText(int value) {
    if (value <= 128) {
        return QStringLiteral("0%");
    }
    if (value <= 256) {
        return percentText(value - 128, 128);
    }
    return percentText(value);
}

double routeLevelRatio(const flp::MixerRoute& route) {
    if (route.sidechain) {
        return 0.0;
    }
    return std::clamp(static_cast<double>(route.level) / 12800.0, 0.0, 1.0);
}

QString routeLabel(const flp::MixerRoute& route, int endpointIndex, bool incoming = false) {
    const QString direction = incoming ? QStringLiteral("From") : QStringLiteral("To");
    if (route.sidechain) {
        return QStringLiteral("%1 %2 SC").arg(direction).arg(endpointIndex);
    }
    return QStringLiteral("%1 %2 %3").arg(direction).arg(endpointIndex).arg(percentText(route.level));
}

QColor mixColor(const QColor& from, const QColor& to, double amount) {
    amount = std::clamp(amount, 0.0, 1.0);
    const double keep = 1.0 - amount;
    return QColor(static_cast<int>(from.red() * keep + to.red() * amount),
                  static_cast<int>(from.green() * keep + to.green() * amount),
                  static_cast<int>(from.blue() * keep + to.blue() * amount),
                  static_cast<int>(from.alpha() * keep + to.alpha() * amount));
}

double colorLuma(const QColor& color) {
    return color.red() * 0.299 + color.green() * 0.587 + color.blue() * 0.114;
}

QColor readableTextForFill(const QColor& fill) {
    if (colorLuma(fill) > 150.0) {
        return QColor(20, 29, 32);
    }
    return theme(ThemeRole::SelectionText);
}

const flp::MixerSlotState* mixerSlotState(const flp::MixerTrack& track, int index) {
    const auto found = std::find_if(track.slot_states.begin(), track.slot_states.end(), [index](const flp::MixerSlotState& state) {
        return state.index == index;
    });
    return found == track.slot_states.end() ? nullptr : &*found;
}

// FL stores -1 for an unassigned audio device port
QString mixerPortText(const std::optional<std::int32_t>& port) {
    if (!port) {
        return QStringLiteral("n/a");
    }
    return *port < 0 ? QStringLiteral("none") : QString::number(*port);
}

QString latencyText(const flp::MixerTrack& track) {
    return track.latency_samples ? QStringLiteral("%1 spl").arg(*track.latency_samples) : QStringLiteral("n/a");
}

QColor alphaColor(QColor color, int alpha) {
    color.setAlpha(std::clamp(alpha, 0, 255));
    return color;
}

QLinearGradient verticalGradient(const QRectF& rect, QColor top, QColor bottom) {
    QLinearGradient gradient(rect.topLeft(), rect.bottomLeft());
    gradient.setColorAt(0.0, top);
    gradient.setColorAt(1.0, bottom);
    return gradient;
}

QColor clipColor(const flp::PlaylistClip& clip) {
    QColor color;
    if (clip.color) {
        color = colorFromFl(*clip.color);
    }
    if (!color.isValid()) {
        color = fallbackClipColor(clip);
    }
    return color;
}

// FL colors range from neon to near-black; clamp them so content reads on the dark canvas
QColor normalizedContentColor(const QColor& color) {
    if (!color.isValid()) {
        return color;
    }
    float hue = 0.0f;
    float saturation = 0.0f;
    float lightness = 0.0f;
    float alpha = 1.0f;
    color.getHslF(&hue, &saturation, &lightness, &alpha);
    return QColor::fromHslF(std::max(0.0f, hue), std::min(saturation, 0.58f), std::clamp(lightness, 0.42f, 0.62f), 1.0f);
}

struct ContentPalette {
    QColor header;
    QColor body;
    QColor border;
    QColor content;
    QColor headerText;
    QColor headerContent;
};

// Soft halo behind a lit control, like FL's glowing buttons
void drawGlow(QPainter& painter, const QPointF& center, double radius, const QColor& color, double strength = 1.0) {
    QRadialGradient glow(center, radius);
    QColor inner = color;
    inner.setAlphaF(std::clamp(0.50 * strength, 0.0, 1.0));
    QColor middle = color;
    middle.setAlphaF(std::clamp(0.18 * strength, 0.0, 1.0));
    QColor outer = color;
    outer.setAlphaF(0.0);
    glow.setColorAt(0.0, inner);
    glow.setColorAt(0.45, middle);
    glow.setColorAt(1.0, outer);
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(glow);
    painter.drawEllipse(center, radius, radius);
    painter.restore();
}

QColor mixerIdleGlyph() {
    return mixColor(theme(ThemeRole::TextMuted), theme(ThemeRole::TableBase), 0.15);
}

// Icon from the shared set; lit icons glow in their state color
void drawMixerIcon(QPainter& painter, app_icons::Icon icon, const QPointF& c, double size, bool lit, const QColor& litColor) {
    if (lit) {
        drawGlow(painter, c, size * 1.15, litColor);
    }
    app_icons::paint(painter, icon, QRectF(c.x() - size / 2.0, c.y() - size / 2.0, size, size), lit ? litColor.lighter(118) : mixerIdleGlyph());
}

void drawMixerLed(QPainter& painter, const QPointF& c, bool on, const QColor& color) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (on) {
        drawGlow(painter, c, 10.0, color);
        painter.setPen(Qt::NoPen);
        painter.setBrush(color.lighter(125));
    } else {
        painter.setPen(QPen(mixColor(theme(ThemeRole::TextMuted), theme(ThemeRole::TableBase), 0.35), 1.0));
        painter.setBrush(mixColor(theme(ThemeRole::Background), QColor(0, 0, 0), 0.30));
    }
    painter.drawEllipse(c, 3.8, 3.8);
    painter.restore();
}

void drawMixerArrowsGlyph(QPainter& painter, const QPointF& c, bool vertical, bool lit, const QColor& litColor) {
    if (lit) {
        drawGlow(painter, c, 9.0, litColor);
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(lit ? litColor.lighter(118) : mixerIdleGlyph());
    QPolygonF first;
    QPolygonF second;
    if (vertical) {
        first << QPointF(c.x(), c.y() - 5.5) << QPointF(c.x() - 3.5, c.y() - 1.2) << QPointF(c.x() + 3.5, c.y() - 1.2);
        second << QPointF(c.x(), c.y() + 5.5) << QPointF(c.x() - 3.5, c.y() + 1.2) << QPointF(c.x() + 3.5, c.y() + 1.2);
    } else {
        first << QPointF(c.x() - 5.5, c.y()) << QPointF(c.x() - 1.2, c.y() - 3.5) << QPointF(c.x() - 1.2, c.y() + 3.5);
        second << QPointF(c.x() + 5.5, c.y()) << QPointF(c.x() + 1.2, c.y() - 3.5) << QPointF(c.x() + 1.2, c.y() + 3.5);
    }
    painter.drawPolygon(first);
    painter.drawPolygon(second);
}

QPointF knobPoint(const QPointF& c, double radius, double ratio) {
    const double angle = (225.0 - std::clamp(ratio, 0.0, 1.0) * 270.0) * 3.14159265358979323846 / 180.0;
    return QPointF(c.x() + std::cos(angle) * radius, c.y() - std::sin(angle) * radius);
}

// Arc knob: a hairline track, the value as a heavier arc and a bright dot; no cap at all
void drawMixerArcKnob(QPainter& painter, const QPointF& c, double radius, double ratio, bool bipolar, const QColor& valueColor) {
    ratio = std::clamp(ratio, 0.0, 1.0);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF ring(c.x() - radius, c.y() - radius, radius * 2.0, radius * 2.0);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(mixColor(theme(ThemeRole::TextMuted), theme(ThemeRole::TableBase), 0.45), 1.2, Qt::SolidLine, Qt::FlatCap));
    painter.drawArc(ring, 225 * 16, -270 * 16);
    painter.setPen(QPen(valueColor, 2.4, Qt::SolidLine, Qt::FlatCap));
    if (bipolar) {
        const int span = static_cast<int>(std::lround((ratio - 0.5) * 270.0));
        if (span != 0) {
            painter.drawArc(ring, 90 * 16, -span * 16);
        }
    } else if (ratio > 0.0) {
        painter.drawArc(ring, 225 * 16, -static_cast<int>(std::lround(ratio * 270.0)) * 16);
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(theme(ThemeRole::TextPrimary));
    painter.drawEllipse(knobPoint(c, radius, ratio), 2.4, 2.4);
    painter.restore();
}

// Encoder with an LED ring: dots lit from the center detent to the value, a flat cap and a pointer
void drawMixerDotKnob(QPainter& painter, const QPointF& c, double radius, double ratio, const QColor& litColor) {
    ratio = std::clamp(ratio, 0.0, 1.0);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    constexpr int kDots = 13;
    const QColor idle = mixColor(theme(ThemeRole::TextMuted), theme(ThemeRole::TableBase), 0.25);
    const double low = std::min(0.5, ratio) - 0.01;
    const double high = std::max(0.5, ratio) + 0.01;
    for (int dot = 0; dot < kDots; ++dot) {
        const double position = static_cast<double>(dot) / (kDots - 1);
        const bool on = position >= low && position <= high;
        painter.setBrush(on ? litColor : idle);
        painter.drawEllipse(knobPoint(c, radius, position), on ? 1.6 : 1.25, on ? 1.6 : 1.25);
    }
    const double cap = radius - 5.0;
    painter.setBrush(mixColor(theme(ThemeRole::Background), QColor(0, 0, 0), 0.35));
    painter.setPen(QPen(mixColor(theme(ThemeRole::TextMuted), theme(ThemeRole::TableBase), 0.40), 1.0));
    painter.drawEllipse(c, cap, cap);
    painter.setPen(QPen(theme(ThemeRole::TextPrimary), 1.8, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(knobPoint(c, cap * 0.25, ratio), knobPoint(c, cap - 1.0, ratio));
    painter.restore();
}

// FL-style fader cap seen slightly from above: a lit top face over a shaded front face with a grip
// groove. Inserts get chrome caps; the master a dark cap with a red index line.
void drawFaderHandle(QPainter& painter, const QRectF& cap, bool master) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    constexpr double kRadius = 3.0;
    painter.setPen(Qt::NoPen);
    // Shadow falls below the cap only
    painter.setBrush(QColor(0, 0, 0, 40));
    painter.drawRoundedRect(cap.adjusted(1.0, cap.height() * 0.5, -1.0, 5.0), kRadius + 1.0, kRadius + 1.0);
    painter.setBrush(QColor(0, 0, 0, 80));
    painter.drawRoundedRect(cap.adjusted(0.5, cap.height() * 0.5, -0.5, 2.5), kRadius, kRadius);

    QPainterPath outline;
    outline.addRoundedRect(cap, kRadius, kRadius);
    const double split = std::round(cap.top() + cap.height() * 0.40);
    const QRectF topFace(cap.left(), cap.top(), cap.width(), split - cap.top());
    const QRectF frontFace(cap.left(), split, cap.width(), cap.bottom() - split);
    QLinearGradient top(topFace.topLeft(), topFace.bottomLeft());
    QLinearGradient front(frontFace.topLeft(), frontFace.bottomLeft());
    if (master) {
        top.setColorAt(0.0, QColor(0x5a, 0x61, 0x67));
        top.setColorAt(1.0, QColor(0x33, 0x39, 0x3e));
        front.setColorAt(0.0, QColor(0x2a, 0x2f, 0x33));
        front.setColorAt(1.0, QColor(0x14, 0x17, 0x19));
    } else {
        top.setColorAt(0.0, QColor(0xf6, 0xf8, 0xf9));
        top.setColorAt(1.0, QColor(0xc4, 0xc9, 0xcd));
        front.setColorAt(0.0, QColor(0xa7, 0xad, 0xb2));
        front.setColorAt(0.55, QColor(0x8a, 0x91, 0x96));
        front.setColorAt(1.0, QColor(0x62, 0x68, 0x6d));
    }
    painter.save();
    painter.setClipPath(outline);
    painter.fillRect(topFace, top);
    painter.fillRect(frontFace, front);
    // Rounded body: edges fall off to the sides
    QLinearGradient sides(cap.topLeft(), cap.topRight());
    sides.setColorAt(0.0, QColor(0, 0, 0, 70));
    sides.setColorAt(0.22, QColor(0, 0, 0, 0));
    sides.setColorAt(0.78, QColor(0, 0, 0, 0));
    sides.setColorAt(1.0, QColor(0, 0, 0, 80));
    painter.fillRect(cap, sides);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(QRectF(cap.left(), split - 1.0, cap.width(), 1.0), master ? QColor(0x0d, 0x0f, 0x11) : QColor(0x4c, 0x52, 0x57));
    painter.fillRect(QRectF(cap.left(), split, cap.width(), 1.0), QColor(255, 255, 255, master ? 25 : 70));
    const double gripY = std::round(frontFace.center().y());
    if (master) {
        painter.fillRect(QRectF(cap.left(), gripY - 1.0, cap.width(), 2.0), QColor(0xe2, 0x3d, 0x33));
    } else {
        painter.fillRect(QRectF(cap.left() + 5.0, gripY - 1.0, cap.width() - 10.0, 2.0), QColor(0x22, 0x26, 0x29));
        painter.fillRect(QRectF(cap.left() + 5.0, gripY + 1.0, cap.width() - 10.0, 1.0), QColor(255, 255, 255, 60));
    }
    painter.restore();
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(0x15, 0x18, 0x1a), 1.0));
    painter.drawRoundedRect(cap.adjusted(0.5, 0.5, -0.5, -0.5), kRadius, kRadius);
    painter.restore();
}

// Engraved tick ladder beside the fader slot, as on FL's sliders
void drawFaderLadder(QPainter& painter, const QRectF& column, const QColor& surface) {
    const bool light = surface.lightnessF() > 0.55;
    const QColor tick = mixColor(surface, QColor(0, 0, 0), light ? 0.22 : 0.42);
    const QColor lip = mixColor(surface, QColor(255, 255, 255), light ? 0.30 : 0.05);
    const int step = 6;
    for (int y = static_cast<int>(column.top()); y <= column.bottom(); y += step) {
        painter.fillRect(QRectF(column.left(), y, column.width(), 1.0), tick);
        painter.fillRect(QRectF(column.left(), y + 1, column.width(), 1.0), lip);
    }
}

// Fader and meter slots: a dark capsule cut into the strip
void drawRecessedSlot(QPainter& painter, const QRectF& slot, const QColor& surface) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(mixColor(surface, QColor(255, 255, 255), surface.lightnessF() > 0.55 ? 0.35 : 0.06), 1.0));
    painter.setBrush(QColor(0x17, 0x19, 0x1b));
    const double radius = slot.width() / 2.0;
    painter.drawRoundedRect(slot.adjusted(-0.5, -0.5, 0.5, 0.5), radius, radius);
    painter.restore();
}

// One recipe for every colored block: clips, rack channels and mixer strips
ContentPalette contentPalette(const QColor& source, const QColor& canvas, bool muted) {
    ContentPalette palette;
    const QColor base = normalizedContentColor(source.isValid() ? source : QColor(120, 132, 140));
    const QColor grey = app_theme::mix(canvas, QColor(150, 156, 160), 0.35);
    palette.header = muted ? app_theme::mix(base, grey, 0.72) : base;
    palette.body = app_theme::mix(canvas, palette.header, muted ? 0.10 : 0.22);
    palette.border = palette.header.darker(165);
    palette.content = app_theme::mix(palette.header, QColor(255, 255, 255), muted ? 0.18 : 0.42);
    if (muted) {
        palette.content.setAlpha(150);
    }
    const bool lightHeader = palette.header.red() * 0.299 + palette.header.green() * 0.587 + palette.header.blue() * 0.114 > 150.0;
    palette.headerText = lightHeader ? QColor(16, 22, 26) : QColor(248, 250, 251);
    palette.headerContent = lightHeader ? palette.header.darker(185) : palette.header.lighter(175);
    return palette;
}

QColor diffColor(catalog::ProjectChangeKind kind) {
    switch (kind) {
        case catalog::ProjectChangeKind::Added: return app_theme::diffAdded();
        case catalog::ProjectChangeKind::Removed: return app_theme::diffRemoved();
        case catalog::ProjectChangeKind::Modified: return app_theme::diffModified();
        case catalog::ProjectChangeKind::Moved: return app_theme::diffMoved();
        case catalog::ProjectChangeKind::Unchanged: return app_theme::mutedText();
    }
    return app_theme::mutedText();
}

QString diffTag(catalog::ProjectChangeKind kind) {
    switch (kind) {
        case catalog::ProjectChangeKind::Added: return QStringLiteral("+");
        case catalog::ProjectChangeKind::Removed: return QStringLiteral("-");
        case catalog::ProjectChangeKind::Modified: return QStringLiteral("~");
        case catalog::ProjectChangeKind::Moved: return QStringLiteral("M");
        case catalog::ProjectChangeKind::Unchanged: return {};
    }
    return {};
}

int diffPriority(catalog::ProjectChangeKind kind) {
    switch (kind) {
        case catalog::ProjectChangeKind::Removed: return 4;
        case catalog::ProjectChangeKind::Moved: return 3;
        case catalog::ProjectChangeKind::Modified: return 2;
        case catalog::ProjectChangeKind::Added: return 1;
        case catalog::ProjectChangeKind::Unchanged: return 0;
    }
    return 0;
}

std::uint64_t clipVisualKey(const flp::PlaylistClip& clip) {
    std::uint64_t key = 1469598103934665603ull;
    const auto add = [&key](std::uint64_t value) {
        key ^= value;
        key *= 1099511628211ull;
    };
    add(static_cast<std::uint64_t>(clip.kind));
    add(clip.position_ticks);
    add(clip.length_ticks);
    add(clip.source_id);
    add(clip.item_index);
    add(static_cast<std::uint32_t>(clip.track_index));
    return key;
}

QColor neutralDiffClipColor() {
    return themeMix(ThemeRole::SurfaceRaised, ThemeRole::TextSecondary, 0.30);
}





// -=-=- channel rack helpers (colors, steps, piano roll preview) -=-=-

bool isAutomationChannel(const flp::PlaylistChannel& channel) {
    return channel.type == 5 || !channel.automation_points.empty();
}

QColor fallbackChannelColor(const flp::PlaylistChannel& channel) {
    if (isAutomationChannel(channel)) {
        return QColor(185, 88, 139);
    }
    if (channel.type == 2) {
        return QColor(82, 92, 98);
    }
    return QColor(92, 101, 106);
}

QColor channelColor(const flp::PlaylistChannel& channel) {
    QColor color;
    if (channel.color) {
        color = colorFromFl(*channel.color);
    }
    if (!color.isValid()) {
        color = fallbackChannelColor(channel);
    }
    if (!channel.enabled) {
        color = mixColor(color, QColor(35, 44, 49), 0.26);
    }
    return color;
}

QColor rackDisplayColor(QColor color, bool enabled) {
    if (!enabled || !color.isValid()) {
        return color;
    }
    int hue = 0;
    int saturation = 0;
    int value = 0;
    int alpha = 255;
    color.getHsv(&hue, &saturation, &value, &alpha);
    const int rgbMax = std::max(color.red(), std::max(color.green(), color.blue()));
    const int rgbMin = std::min(color.red(), std::min(color.green(), color.blue()));
    if (hue < 0 || saturation < 14 || (rgbMax - rgbMin <= 18 && value < 156)) {
        return color;
    }
    saturation = std::clamp(static_cast<int>(std::round(saturation * 1.62 + 20.0)), saturation, 255);
    value = std::clamp(static_cast<int>(std::round(value * 1.14 + 14.0)), value, 255);
    return QColor::fromHsv(hue, saturation, value, alpha);
}

QString channelTitle(const flp::PlaylistChannel& channel) {
    if (!channel.name.empty()) {
        return text(channel.name);
    }
    return QStringLiteral("Channel %1").arg(static_cast<unsigned int>(channel.id) + 1U);
}

std::pair<double, double> automationRange(const flp::PlaylistChannel& channel) {
    if (channel.automation_min || channel.automation_max) {
        const double minValue = std::clamp(channel.automation_min.value_or(0) / 10000.0, 0.0, 1.0);
        const double maxValue = std::clamp(channel.automation_max.value_or(10000) / 10000.0, 0.0, 1.0);
        return {minValue, maxValue};
    }
    if (channel.automation_points.empty()) {
        return {0.0, 1.0};
    }
    double minValue = 1.0;
    double maxValue = 0.0;
    for (const auto& point : channel.automation_points) {
        minValue = std::min(minValue, std::clamp(point.value, 0.0, 1.0));
        maxValue = std::max(maxValue, std::clamp(point.value, 0.0, 1.0));
    }
    return {minValue, maxValue};
}

std::uint32_t clampedTickEnd(std::uint32_t start, std::uint32_t length) {
    const auto end = static_cast<std::uint64_t>(start) + static_cast<std::uint64_t>(std::max<std::uint32_t>(1, length));
    return end > std::numeric_limits<std::uint32_t>::max() ? std::numeric_limits<std::uint32_t>::max() : static_cast<std::uint32_t>(end);
}

std::uint32_t patternContentDuration(const flp::PlaylistPattern* pattern, int ppq) {
    std::uint32_t duration = pattern ? pattern->duration_ticks : 0;
    if (pattern) {
        for (const auto& note : pattern->notes) {
            duration = std::max(duration, clampedTickEnd(note.start_tick, note.duration_ticks));
        }
    }
    return std::max<std::uint32_t>(duration, static_cast<std::uint32_t>(std::max(1, ppq) * 4));
}

int firstPatternWithNotes(const flp::PlaylistPreview* preview) {
    if (!preview || preview->patterns.empty()) {
        return 0;
    }
    for (int index = 0; index < static_cast<int>(preview->patterns.size()); ++index) {
        const auto& pattern = preview->patterns[static_cast<std::size_t>(index)];
        if (pattern.note_count > 0 || !pattern.notes.empty()) {
            return index;
        }
    }
    return 0;
}

int rackStepOffset(int step) {
    return step * (kRackStepWidth + kRackStepGap) + (step / 4) * kRackStepGroupGap;
}

double rackStepX(int gridLeft, int step) {
    return static_cast<double>(gridLeft + kRackGridInset + rackStepOffset(step));
}

int rackStepsWidth(int steps) {
    if (steps <= 0) {
        return 0;
    }
    return rackStepOffset(steps - 1) + kRackStepWidth;
}





// -=-=- rack paint helpers (knobs, LEDs, name plates, step buttons, mini piano roll) -=-=-

QString elided(const QFontMetrics& metrics, const QString& value, int width);

struct RackPalette {
    QColor viewport;
    QColor fixedPanel;
    QColor gridPanel;
    QColor divider;
    QColor row;
    QColor disabledMix;
    QColor gridRow;
    QColor metaFill;
    QColor metaText;
    QColor automationLane;
};

RackPalette rackPalette() {
    return {theme(ThemeRole::TableBase),
            theme(ThemeRole::PlaylistTrackHeader),
            theme(ThemeRole::TableBase),
            theme(ThemeRole::Border),
            theme(ThemeRole::PlaylistTrackHeader),
            theme(ThemeRole::Background),
            theme(ThemeRole::TableBase),
            theme(ThemeRole::Glass),
            theme(ThemeRole::TextMuted),
            theme(ThemeRole::Surface)};
}

struct RackRowLayout {
    int y = 0;
    QPoint ledCenter;
    QPoint panKnobCenter;
    QPoint volumeKnobCenter;
    QRect route;
    QRect name;
    QRect colorStrip;
    QRect meta;
    QRect gridClip;
    QRect gridFill;
    int gridLeft = 0;
};

struct RackNotePreview {
    std::vector<const flp::Note*> notes;
    std::uint16_t pitchMin = 0;
    std::uint16_t pitchMax = 0;
    bool usePianoRoll = false;
};

QFont rackBaseFont() {
    QFont font = QApplication::font();
    font.setPointSizeF(std::max(7.5, font.pointSizeF()));
    return font;
}





// -=-=- rack step grid and piano roll math -=-=-

int rackStepTicks(int ppq) {
    return std::max(1, ppq / 4);
}

int rackStepCount(const flp::PlaylistPattern* pattern, int ppq) {
    const int duration = static_cast<int>(std::min<std::uint32_t>(patternContentDuration(pattern, ppq), static_cast<std::uint32_t>(std::numeric_limits<int>::max())));
    const int stepTicks = rackStepTicks(ppq);
    return std::clamp((duration + stepTicks - 1) / stepTicks, 16, kRackMaxSteps);
}

QRect rackRouteRect(int rowTop) {
    return QRect(kRackRouteLeft, rowTop + kRackVerticalInset, kRackRouteWidth, kRackRowHeight - kRackVerticalInset * 2);
}

RackRowLayout rackRowLayout(const QRect& rowRect, int hscroll) {
    RackRowLayout layout;
    layout.y = rowRect.top();
    layout.ledCenter = QPoint(kRackLedX, layout.y + kRackRowHeight / 2);
    layout.panKnobCenter = QPoint(kRackKnobPanX, layout.y + kRackControlCenterY);
    layout.volumeKnobCenter = QPoint(kRackKnobVolumeX, layout.y + kRackControlCenterY);
    layout.route = rackRouteRect(layout.y);
    layout.name = QRect(kRackNameLeft, layout.y + 3, kRackNameWidth, kRackRowHeight - 6);
    layout.colorStrip = QRect(layout.name.right() + 10, layout.y + kRackVerticalInset, kRackColorStripWidth, kRackRowHeight - kRackVerticalInset * 2);
    layout.meta = QRect(layout.colorStrip.right() + 8,
                        layout.y + kRackVerticalInset,
                        kRackFixedWidth - layout.colorStrip.right() - 16,
                        kRackRowHeight - kRackVerticalInset * 2);
    layout.gridLeft = kRackFixedWidth - hscroll;
    layout.gridClip = QRect(kRackFixedWidth, rowRect.top(), std::max(0, rowRect.width() - kRackFixedWidth), rowRect.height());
    layout.gridFill = QRect(kRackFixedWidth, layout.y, std::max(0, rowRect.width() - kRackFixedWidth), rowRect.height());
    return layout;
}

QColor rackRowFill(bool enabled) {
    const auto colors = rackPalette();
    return enabled ? colors.row : mixColor(colors.row, colors.disabledMix, 0.45);
}

double rackTickToX(std::uint32_t tick, int gridLeft, int stepTicks, int steps) {
    const double stepPosition = static_cast<double>(tick) / static_cast<double>(std::max(1, stepTicks));
    const int rawStep = std::max(0, static_cast<int>(std::floor(stepPosition)));
    const int wholeStep = std::clamp(rawStep, 0, steps);
    const double fraction = rawStep == wholeStep ? std::clamp(stepPosition - static_cast<double>(rawStep), 0.0, 1.0) : 1.0;
    return rackStepX(gridLeft, wholeStep) + fraction * static_cast<double>(kRackStepWidth + kRackStepGap);
}

RackNotePreview rackNotePreview(const flp::PlaylistChannel& channel, const flp::PlaylistPattern* pattern, int stepTicks, bool automation) {
    RackNotePreview preview;
    if (pattern) {
        for (const auto& note : pattern->notes) {
            if (note.channel == channel.id) {
                preview.notes.push_back(&note);
            }
        }
    }
    if (preview.notes.empty()) {
        return preview;
    }

    preview.pitchMin = preview.notes.front()->pitch;
    preview.pitchMax = preview.notes.front()->pitch;
    std::array<bool, 128> pitchUsed{};
    int distinctPitches = 0;
    bool sustainedNote = false;
    bool offGridTiming = false;
    const auto stepTicksU = static_cast<std::uint32_t>(std::max(1, stepTicks));
    const auto sustainThreshold = stepTicksU + stepTicksU / 2;

    for (const auto* note : preview.notes) {
        preview.pitchMin = std::min(preview.pitchMin, note->pitch);
        preview.pitchMax = std::max(preview.pitchMax, note->pitch);
        if (note->pitch < pitchUsed.size() && !pitchUsed[note->pitch]) {
            pitchUsed[note->pitch] = true;
            ++distinctPitches;
        }
        if (note->duration_ticks > sustainThreshold) {
            sustainedNote = true;
        }
        if ((note->start_tick % stepTicksU) != 0) {
            offGridTiming = true;
        }
    }

    preview.usePianoRoll = !automation && (distinctPitches > 1 || sustainedNote || offGridTiming);
    return preview;
}

// Flat status dot: filled when the channel plays, a hollow ring when muted
void drawRackLed(QPainter& painter, const QPoint& center, bool enabled) {
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (enabled) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(theme(ThemeRole::Accent));
        painter.drawEllipse(QPointF(center), 3.5, 3.5);
    } else {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(theme(ThemeRole::TextMuted), 1.3));
        painter.drawEllipse(QPointF(center), 3.2, 3.2);
    }
}

// Arc dial: a quiet track ring and a value arc, pan arcs grow from the top center
void drawRackDial(QPainter& painter, const QPoint& center, double ratio, bool bipolar, bool enabled) {
    const QRectF ring(center.x() - 7.0, center.y() - 7.0, 14.0, 14.0);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(mixColor(theme(ThemeRole::TextMuted), theme(ThemeRole::TableBase), 0.55), 2.0, Qt::SolidLine, Qt::FlatCap));
    painter.drawArc(ring, (225) * 16, -270 * 16);
    const QColor value = enabled ? theme(ThemeRole::TextSecondary) : theme(ThemeRole::TextMuted);
    painter.setPen(QPen(value, 2.0, Qt::SolidLine, Qt::FlatCap));
    ratio = std::clamp(ratio, 0.0, 1.0);
    if (bipolar) {
        const int span = static_cast<int>(std::lround((ratio - 0.5) * 270.0));
        if (span != 0) {
            painter.drawArc(ring, 90 * 16, -span * 16);
        } else {
            painter.drawLine(QPointF(center.x(), ring.top() - 1.0), QPointF(center.x(), ring.top() + 2.0));
        }
    } else {
        painter.drawArc(ring, 225 * 16, -static_cast<int>(std::lround(ratio * 270.0)) * 16);
    }
    const double angle = (225.0 - ratio * 270.0) * 3.14159265358979323846 / 180.0;
    painter.setPen(QPen(value, 1.6, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPointF(center), QPointF(center.x() + std::cos(angle) * 5.5, center.y() - std::sin(angle) * 5.5));
}

void drawRackKnobs(QPainter& painter, const RackRowLayout& layout, const flp::PlaylistChannel& channel, bool automation) {
    const auto [automationMin, automationMax] = automationRange(channel);
    const double panRatio = std::clamp((channel.pan + 6400.0) / 12800.0, 0.0, 1.0);
    const double volumeRatio = std::clamp(channel.volume / 12800.0, 0.0, 1.0);
    const QPoint panCenter(layout.panKnobCenter.x(), layout.y + kRackRowHeight / 2);
    const QPoint volumeCenter(layout.volumeKnobCenter.x(), layout.y + kRackRowHeight / 2);
    drawRackDial(painter, panCenter, automation ? automationMin : panRatio, !automation, channel.enabled);
    drawRackDial(painter, volumeCenter, automation ? automationMax : volumeRatio, false, channel.enabled);
}

// Small line glyphs identify sample, plugin and automation channels
void drawRackKindGlyph(QPainter& painter, const QRectF& box, const flp::PlaylistChannel& channel, bool automation, const QColor& color) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(color, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    const QPointF c = box.center();
    if (automation) {
        QPainterPath curve;
        curve.moveTo(box.left() + 1.0, box.bottom() - 2.0);
        curve.cubicTo(c.x() - 1.0, box.bottom() - 2.0, c.x() + 1.0, box.top() + 2.0, box.right() - 1.0, box.top() + 2.0);
        painter.drawPath(curve);
    } else if (!channel.sample_path.empty()) {
        const double heights[] = {0.25, 0.7, 0.45, 1.0, 0.55, 0.3};
        for (int index = 0; index < 6; ++index) {
            const double x = box.left() + 1.5 + index * (box.width() - 3.0) / 5.0;
            const double half = heights[index] * box.height() * 0.42;
            painter.drawLine(QPointF(x, c.y() - half), QPointF(x, c.y() + half));
        }
    } else {
        painter.drawRoundedRect(box.adjusted(1.0, 2.0, -1.0, -2.0), 1.5, 1.5);
        for (int index = 1; index <= 3; ++index) {
            const double x = box.left() + 1.0 + index * (box.width() - 2.0) / 4.0;
            painter.drawLine(QPointF(x, box.top() + 2.0), QPointF(x, c.y() + 1.0));
        }
    }
    painter.restore();
}

void drawRackRouteBadge(QPainter& painter, const RackRowLayout& layout, const flp::PlaylistChannel& channel, const QColor& rackAccent, bool automation, const QFont& baseFont) {
    Q_UNUSED(rackAccent);
    if (automation) {
        return;
    }
    const QRectF badge = QRectF(layout.route).adjusted(1.5, 2.5, -1.5, -2.5);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const bool routed = channel.mixer_track && *channel.mixer_track > 0;
    painter.setPen(QPen(routed ? theme(ThemeRole::BorderStrong) : mixColor(theme(ThemeRole::BorderStrong), theme(ThemeRole::TableBase), 0.5), 1.0));
    painter.setBrush(routed ? QBrush(theme(ThemeRole::Glass)) : QBrush(Qt::NoBrush));
    painter.drawRoundedRect(badge, 3.0, 3.0);
    auto routeFont = baseFont;
    routeFont.setPointSizeF(std::max(7.0, routeFont.pointSizeF() - 0.5));
    painter.setFont(routeFont);
    painter.setPen(routed ? theme(ThemeRole::TextPrimary) : theme(ThemeRole::TextMuted));
    painter.drawText(badge, Qt::AlignCenter, routed ? QString::number(*channel.mixer_track) : QStringLiteral("-"));
    painter.setFont(baseFont);
}

// FL's channel button, drawn flat in the channel color
void drawRackNamePlate(QPainter& painter, const RackRowLayout& layout, const flp::PlaylistChannel& channel, const QColor& rackAccent, bool automation, const QFont& baseFont) {
    Q_UNUSED(rackAccent);
    const auto tones = contentPalette(channelColor(channel), theme(ThemeRole::TableBase), !channel.enabled);
    const QRectF plate = QRectF(layout.name).adjusted(0.5, 1.5, -0.5, -1.5);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(tones.border, 1.0));
    painter.setBrush(tones.header);
    painter.drawRoundedRect(plate, 3.0, 3.0);
    QColor glyphColor = tones.headerText;
    glyphColor.setAlpha(170);
    drawRackKindGlyph(painter, QRectF(plate.left() + 6.0, plate.center().y() - 6.0, 14.0, 12.0), channel, automation, glyphColor);
    painter.setFont(baseFont);
    painter.setPen(tones.headerText);
    const QRect textRect = layout.name.adjusted(26, 0, -8, 0);
    painter.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, elided(painter.fontMetrics(), channelTitle(channel), textRect.width()));
}

void drawRackMeta(QPainter& painter, const RackRowLayout& layout, const flp::PlaylistChannel& channel, const QColor& rackAccent, const QFont& baseFont) {
    Q_UNUSED(rackAccent);
    // Color tab beside the button, as in FL's rack
    const auto tones = contentPalette(channelColor(channel), theme(ThemeRole::TableBase), !channel.enabled);
    painter.fillRect(layout.colorStrip.adjusted(2, 2, -2, -2), tones.header);
    // Filter group and swing, quiet but always present
    auto smallFont = baseFont;
    smallFont.setPointSizeF(std::max(7.0, smallFont.pointSizeF() - 1.0));
    painter.setFont(smallFont);
    painter.setPen(theme(ThemeRole::TextMuted));
    const QRect meta = layout.meta.adjusted(2, 0, -2, 0);
    const QString group = text(channel.group_name);
    const QString swing = QStringLiteral("Swing %1").arg(channelSwingText(channel.swing));
    const int swingWidth = painter.fontMetrics().horizontalAdvance(swing);
    painter.drawText(meta, Qt::AlignVCenter | Qt::AlignRight, swing);
    painter.drawText(meta.adjusted(0, 0, -(swingWidth + 8), 0), Qt::AlignVCenter | Qt::AlignLeft, elided(painter.fontMetrics(), group, meta.width() - swingWidth - 8));
    painter.setFont(baseFont);
}

void drawRackAutomationPreview(QPainter& painter,
                               const flp::PlaylistChannel& channel,
                               const std::vector<const flp::PlaylistClip*>& clips,
                               const RackRowLayout& layout,
                               int stepTicks,
                               int gridWidth) {
    const auto colors = rackPalette();
    const QColor accent = channelColor(channel);
    const double pxPerTick = static_cast<double>(kRackStepWidth + kRackStepGap) / static_cast<double>(std::max(1, stepTicks));

    if (clips.empty() && !channel.automation_points.empty()) {
        const QRectF curveRect(layout.gridLeft + 6, layout.y + 5, std::max<double>(gridWidth - 18, 100.0), kRackRowHeight - 10);
        painter.fillRect(curveRect, colors.automationLane);
        QPainterPath curve;
        const double maxPosition = std::max(0.0001, channel.automation_points.back().position);
        for (std::size_t index = 0; index < channel.automation_points.size(); ++index) {
            const auto& point = channel.automation_points[index];
            const double x = curveRect.left() + curveRect.width() * std::clamp(point.position / maxPosition, 0.0, 1.0);
            const double yy = curveRect.bottom() - curveRect.height() * std::clamp(point.value, 0.0, 1.0);
            if (index == 0) {
                curve.moveTo(x, yy);
            } else {
                curve.lineTo(x, yy);
            }
        }
        painter.setPen(QPen(accent.lighter(156), 1.4));
        painter.drawPath(curve);
    }

    for (const auto* clip : clips) {
        const int clipWidth = std::max(6, static_cast<int>(std::round(std::max<std::uint32_t>(1, clip->length_ticks) * pxPerTick)));
        const QRectF curveRect(layout.gridLeft + 6, layout.y + 5, clipWidth, kRackRowHeight - 10);
        painter.fillRect(curveRect, mixColor(accent, colors.automationLane, 0.72));
        painter.setPen(QColor(34, 45, 50));
        painter.drawRect(curveRect.adjusted(0, 0, -1, -1));

        const auto& points = clip->automation_points.empty() ? channel.automation_points : clip->automation_points;
        if (points.empty()) {
            continue;
        }
        QPainterPath curve;
        const double maxPosition = std::max(0.0001, points.back().position);
        for (std::size_t index = 0; index < points.size(); ++index) {
            const auto& point = points[index];
            const double x = curveRect.left() + curveRect.width() * std::clamp(point.position / maxPosition, 0.0, 1.0);
            const double yy = curveRect.bottom() - curveRect.height() * std::clamp(point.value, 0.0, 1.0);
            if (index == 0) {
                curve.moveTo(x, yy);
            } else {
                curve.lineTo(x, yy);
            }
        }
        painter.setPen(QPen(accent.lighter(168), 1.4));
        painter.drawPath(curve);
    }
}

void drawRackPianoRollPreview(QPainter& painter, const RackNotePreview& preview, const RackRowLayout& layout, const QRect& rowRect, int steps, int stepTicks, bool enabled, const RackPalette& colors, const QColor& tone) {
    Q_UNUSED(colors);
    const QRectF rollRect(layout.gridLeft + kRackGridInset, layout.y + kRackVerticalInset, rackStepsWidth(steps), kRackRowHeight - kRackVerticalInset * 2);
    const QColor laneBase = mixColor(theme(ThemeRole::TableBase), theme(ThemeRole::TextPrimary), 0.05);
    const QColor laneAlt = mixColor(theme(ThemeRole::TableBase), theme(ThemeRole::TextPrimary), 0.09);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    for (int step = 0; step < steps; step += 4) {
        const double bandLeft = rackStepX(layout.gridLeft, step);
        const double bandRight = rackStepX(layout.gridLeft, std::min(steps, step + 4)) - kRackStepGap;
        painter.fillRect(QRectF(bandLeft, rollRect.top(), std::max(2.0, bandRight - bandLeft), rollRect.height()), ((step / 4) % 2) == 0 ? laneBase : laneAlt);
    }

    const int pitchRange = static_cast<int>(preview.pitchMax) - static_cast<int>(preview.pitchMin);
    const double pitchSpan = static_cast<double>(std::max<int>(1, pitchRange));
    const double laneTop = rollRect.top() + 2.0;
    const double laneBottom = rollRect.bottom() - 2.0;
    const double laneHeight = std::max(1.0, laneBottom - laneTop);
    const std::size_t maxDrawnNotes = 3200;
    const std::size_t stride = std::max<std::size_t>(1, (preview.notes.size() + maxDrawnNotes - 1) / maxDrawnNotes);
    const double visibleLeft = std::max(rollRect.left(), static_cast<double>(kRackFixedWidth));
    const double visibleRight = std::min(rollRect.right(), static_cast<double>(rowRect.right()));
    const double noteHeight = (preview.notes.size() > 900 || pitchRange > 28) ? 2.0 : 3.0;
    QColor noteColor = tone;
    if (!enabled) {
        noteColor = mixColor(noteColor, theme(ThemeRole::TableBase), 0.55);
    }
    for (std::size_t index = 0; index < preview.notes.size(); index += stride) {
        const auto* note = preview.notes[index];
        const double noteX = rackTickToX(note->start_tick, layout.gridLeft, stepTicks, steps);
        const double noteEndX = rackTickToX(clampedTickEnd(note->start_tick, note->duration_ticks), layout.gridLeft, stepTicks, steps);
        if (noteEndX < visibleLeft || noteX > visibleRight) {
            continue;
        }
        const double pitchNorm = (pitchRange == 0) ? 0.5 : std::clamp((static_cast<double>(note->pitch) - static_cast<double>(preview.pitchMin)) / pitchSpan, 0.0, 1.0);
        const double centerY = laneBottom - pitchNorm * laneHeight;
        const double x1 = std::max(noteX, visibleLeft);
        const double x2 = std::max(x1 + 3.0, std::min(noteEndX - 1.0, visibleRight));
        painter.fillRect(QRectF(x1, std::round(centerY - noteHeight * 0.5), x2 - x1, noteHeight), noteColor);
    }
    painter.restore();
}

// Flat steps: quiet cells grouped in fours, active steps filled with the channel tone
void drawRackStepGrid(QPainter& painter, const RackNotePreview& preview, const RackRowLayout& layout, const QRect& rowRect, int steps, int stepTicks, const QColor& tone, bool enabled) {
    std::vector<bool> activeSteps(static_cast<std::size_t>(steps), false);
    for (const auto* note : preview.notes) {
        const int step = std::clamp<int>(static_cast<int>(note->start_tick / stepTicks), 0, steps - 1);
        activeSteps[static_cast<std::size_t>(step)] = true;
    }
    // Idle cells recede so active steps and previews carry the row
    const QColor rowFill = rackRowFill(enabled);
    const QColor idle = mixColor(rowFill, theme(ThemeRole::TextPrimary), 0.06);
    const QColor idleAlt = mixColor(rowFill, theme(ThemeRole::TextPrimary), 0.11);
    const QColor on = enabled ? tone : mixColor(tone, theme(ThemeRole::TableBase), 0.5);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    for (int step = 0; step < steps; ++step) {
        const int cellX = static_cast<int>(std::round(rackStepX(layout.gridLeft, step)));
        const QRectF cell(cellX, layout.y + kRackVerticalInset + 2, kRackStepWidth, kRackRowHeight - kRackVerticalInset * 2 - 4);
        if (cell.right() < kRackFixedWidth || cell.left() > rowRect.right()) {
            continue;
        }
        const bool active = activeSteps[static_cast<std::size_t>(step)];
        painter.setBrush(active ? on : (((step / 4) % 2) == 1 ? idleAlt : idle));
        painter.drawRoundedRect(cell, 2.0, 2.0);
    }
}

QString kindLabel(flp::PlaylistClipKind kind) {
    switch (kind) {
        case flp::PlaylistClipKind::Pattern: return QStringLiteral("Pattern");
        case flp::PlaylistClipKind::Audio: return QStringLiteral("Audio");
        case flp::PlaylistClipKind::Automation: return QStringLiteral("Automation");
        case flp::PlaylistClipKind::Channel: return QStringLiteral("Channel");
        case flp::PlaylistClipKind::Unknown: return QStringLiteral("Unknown");
    }
    return QStringLiteral("Unknown");
}

QString elided(const QFontMetrics& metrics, const QString& value, int width) {
    return metrics.elidedText(value, Qt::ElideRight, std::max(8, width));
}

// -=-=- playlist track helpers (clip rects, rounded paths, track colors, signatures) -=-=-

QRectF playlistClipRect(int rowY, int height, int clipLeft, int clipRight, int hscroll) {
    return QRectF(kTrackHeaderWidth + clipLeft - hscroll,
                  rowY,
                  std::max(2, clipRight - clipLeft),
                  std::max(4, height));
}

QPainterPath roundedCornersPath(const QRectF& rect, qreal radius, bool topLeft, bool topRight, bool bottomRight, bool bottomLeft) {
    radius = std::min(radius, std::min(rect.width(), rect.height()) * 0.5);
    QPainterPath path;
    path.moveTo(rect.left() + (topLeft ? radius : 0.0), rect.top());
    path.lineTo(rect.right() - (topRight ? radius : 0.0), rect.top());
    if (topRight) {
        path.quadTo(rect.right(), rect.top(), rect.right(), rect.top() + radius);
    } else {
        path.lineTo(rect.right(), rect.top());
    }
    path.lineTo(rect.right(), rect.bottom() - (bottomRight ? radius : 0.0));
    if (bottomRight) {
        path.quadTo(rect.right(), rect.bottom(), rect.right() - radius, rect.bottom());
    } else {
        path.lineTo(rect.right(), rect.bottom());
    }
    path.lineTo(rect.left() + (bottomLeft ? radius : 0.0), rect.bottom());
    if (bottomLeft) {
        path.quadTo(rect.left(), rect.bottom(), rect.left(), rect.bottom() - radius);
    } else {
        path.lineTo(rect.left(), rect.bottom());
    }
    path.lineTo(rect.left(), rect.top() + (topLeft ? radius : 0.0));
    if (topLeft) {
        path.quadTo(rect.left(), rect.top(), rect.left() + radius, rect.top());
    } else {
        path.lineTo(rect.left(), rect.top());
    }
    path.closeSubpath();
    return path;
}

QPainterPath roundedCornersPath(const QRectF& rect, qreal topLeftRadius, qreal topRightRadius, qreal bottomRightRadius, qreal bottomLeftRadius) {
    const qreal maxRadius = std::max<qreal>(0.0, std::min(rect.width(), rect.height()) * 0.5);
    topLeftRadius = std::clamp(topLeftRadius, 0.0, maxRadius);
    topRightRadius = std::clamp(topRightRadius, 0.0, maxRadius);
    bottomRightRadius = std::clamp(bottomRightRadius, 0.0, maxRadius);
    bottomLeftRadius = std::clamp(bottomLeftRadius, 0.0, maxRadius);
    QPainterPath path;
    path.moveTo(rect.left() + topLeftRadius, rect.top());
    path.lineTo(rect.right() - topRightRadius, rect.top());
    if (topRightRadius > 0.0) {
        path.quadTo(rect.right(), rect.top(), rect.right(), rect.top() + topRightRadius);
    } else {
        path.lineTo(rect.right(), rect.top());
    }
    path.lineTo(rect.right(), rect.bottom() - bottomRightRadius);
    if (bottomRightRadius > 0.0) {
        path.quadTo(rect.right(), rect.bottom(), rect.right() - bottomRightRadius, rect.bottom());
    } else {
        path.lineTo(rect.right(), rect.bottom());
    }
    path.lineTo(rect.left() + bottomLeftRadius, rect.bottom());
    if (bottomLeftRadius > 0.0) {
        path.quadTo(rect.left(), rect.bottom(), rect.left(), rect.bottom() - bottomLeftRadius);
    } else {
        path.lineTo(rect.left(), rect.bottom());
    }
    path.lineTo(rect.left(), rect.top() + topLeftRadius);
    if (topLeftRadius > 0.0) {
        path.quadTo(rect.left(), rect.top(), rect.left() + topLeftRadius, rect.top());
    } else {
        path.lineTo(rect.left(), rect.top());
    }
    path.closeSubpath();
    return path;
}

QString playlistTrackTitle(const flp::PlaylistTrack& track) {
    const auto value = text(track.name).trimmed();
    return value.isEmpty() ? QStringLiteral("Track %1").arg(track.index + 1) : value;
}

bool isDefaultPlaylistTrackName(const QString& value) {
    static const QRegularExpression pattern(QStringLiteral(R"(^Track\s+\d+$)"), QRegularExpression::CaseInsensitiveOption);
    return pattern.match(value.trimmed()).hasMatch();
}

QString visualTrackGroupKey(const flp::PlaylistTrack& track) {
    auto value = playlistTrackTitle(track).trimmed();
    if (value.isEmpty() || isDefaultPlaylistTrackName(value)) {
        return {};
    }
    value.replace(QRegularExpression(QStringLiteral(R"(\s+#\d+$)")), QString());
    return value.trimmed().toCaseFolded();
}

bool sameVisualTrackGroup(const flp::PlaylistTrack& left, const flp::PlaylistTrack& right) {
    const auto leftKey = visualTrackGroupKey(left);
    const auto rightKey = visualTrackGroupKey(right);
    return !leftKey.isEmpty() && leftKey == rightKey;
}

bool isDefaultPlaylistTrackColor(std::uint32_t raw) {
    const auto rgb = raw & 0x00FFFFFFu;
    return rgb == 0x00565148u || rgb == 0x00221F1Bu;
}

QColor generatedPlaylistTrackColor(const flp::PlaylistTrack& track) {
    static const std::array<QColor, 10> palette{
        QColor(91, 145, 123),
        QColor(101, 124, 88),
        QColor(140, 123, 88),
        QColor(91, 92, 126),
        QColor(95, 143, 86),
        QColor(138, 103, 89),
        QColor(82, 132, 126),
        QColor(131, 92, 137),
        QColor(132, 87, 91),
        QColor(129, 116, 80),
    };
    const auto key = playlistTrackTitle(track).toUtf8();
    std::uint32_t hash = 2166136261u;
    for (const auto byte : key) {
        hash ^= static_cast<unsigned char>(byte);
        hash *= 16777619u;
    }
    return app_theme::mix(palette[hash % palette.size()], theme(ThemeRole::TableBase), 0.10);
}

QColor playlistTrackColor(const flp::PlaylistTrack& track) {
    const auto parsed = colorFromFl(track.color);
    if (parsed.isValid() && !isDefaultPlaylistTrackColor(track.color)) {
        return parsed;
    }
    if (!visualTrackGroupKey(track).isEmpty()) {
        return generatedPlaylistTrackColor(track);
    }
    return themeMix(ThemeRole::SurfaceRaised, ThemeRole::Background, 0.08);
}

// Only a clear majority names an unnamed track; automation lanes never do
QString dominantClipName(const flp::PlaylistTrack& track) {
    QHash<QString, int> counts;
    int considered = 0;
    for (const auto& clip : track.clips) {
        if (clip.kind != flp::PlaylistClipKind::Audio && clip.kind != flp::PlaylistClipKind::Pattern) {
            continue;
        }
        const auto name = text(clip.name).trimmed();
        if (!name.isEmpty()) {
            ++counts[name];
            ++considered;
        }
    }
    for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
        if (it.value() * 10 >= considered * 6) {
            return it.key();
        }
    }
    return {};
}

bool hasPlaylistTrackColor(const flp::PlaylistTrack& track) {
    return (colorFromFl(track.color).isValid() && !isDefaultPlaylistTrackColor(track.color)) || !visualTrackGroupKey(track).isEmpty();
}

QString signatureLabelFor(const flp::PlaylistPreview& preview, const flp::PlaylistTimeMarker& marker) {
    const int numerator = std::clamp<int>(marker.numerator ? marker.numerator : preview.time_sig_numerator, 1, 64);
    const int denominator = std::clamp<int>(marker.denominator ? marker.denominator : preview.time_sig_denominator, 1, 64);
    return QStringLiteral("%1/%2").arg(numerator).arg(denominator);
}

// A meter change on the very first beat is the project's meter, already shown in the ruler corner
bool openingSignatureMarker(const flp::PlaylistTimeMarker& marker) {
    return marker.signature && marker.position_ticks == 0;
}

QString rulerSignatureLabel(const flp::PlaylistPreview& preview, const flp::PlaylistArrangement& arrangement, std::uint32_t visibleStartTick) {
    const flp::PlaylistTimeMarker* active = nullptr;
    for (const auto& marker : arrangement.time_markers) {
        if (!marker.signature) {
            continue;
        }
        if (marker.position_ticks <= visibleStartTick) {
            active = &marker;
            continue;
        }
        break;
    }
    if (active) {
        return signatureLabelFor(preview, *active);
    }
    const int ppq = std::max<int>(1, preview.ppq);
    const int defaultBarTicks = signatureBarTicks(ppq, preview.time_sig_numerator, preview.time_sig_denominator);
    for (const auto& marker : arrangement.time_markers) {
        if (marker.signature && marker.position_ticks <= static_cast<std::uint32_t>(defaultBarTicks)) {
            return signatureLabelFor(preview, marker);
        }
    }
    if (preview.time_sig_numerator != 4 || preview.time_sig_denominator != 4) {
        return QStringLiteral("%1/%2").arg(static_cast<int>(preview.time_sig_numerator)).arg(static_cast<int>(preview.time_sig_denominator));
    }
    return {};
}

void drawSyntheticWaveform(QPainter& painter, const flp::PlaylistClip& clip, const QRectF& rect, const QColor& color, int alpha) {
    if (rect.width() < 2.0 || rect.height() < 3.0) {
        return;
    }
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setClipRect(rect.adjusted(-1, -1, 1, 1));
    painter.setPen(QPen(QColor(color.red(), color.green(), color.blue(), alpha), std::max(1.0, rect.width() / 220.0)));
    const int columns = std::clamp(static_cast<int>(std::ceil(rect.width())), 5, 220);
    const double center = rect.center().y();
    const auto seedText = text(clip.name);
    for (int column = 0; column < columns; ++column) {
        const double x = rect.left() + (static_cast<double>(column) + 0.5) * rect.width() / static_cast<double>(columns);
        const double phase = static_cast<double>((column * 37 + seedText.size() * 11) % 29) / 28.0;
        const double amp = 0.18 + std::abs(std::sin(phase * 6.283185307179586)) * 0.34;
        const double halfHeight = std::max(1.0, amp * rect.height() * 0.48);
        painter.drawLine(QPointF(x, center - halfHeight), QPointF(x, center + halfHeight));
    }
    painter.restore();
}

using session_atlas::ui::displayWaveformAmplitude;





// -=-=- automation curve helpers (smoothstep, FL curve shapes, bezier sampling (which still needs work)) -=-=-

using session_atlas::ui::resampleWaveformColumns;

double smoothStepRatio(double ratio) {
    ratio = std::clamp(ratio, 0.0, 1.0);
    return ratio * ratio * (3.0 - 2.0 * ratio);
}

double curvedAutomationRatio(double ratio, double tension, double strength) {
    ratio = std::clamp(ratio, 0.0, 1.0);
    tension = std::clamp(tension, -1.0, 1.0);
    if (std::abs(tension) < 0.001) {
        return ratio;
    }
    const double exponent = std::pow(8.0, std::abs(tension) * strength);
    return tension > 0.0 ? std::pow(ratio, exponent) : 1.0 - std::pow(1.0 - ratio, exponent);
}

void appendSampledAutomation(QPainterPath& path, const QPointF& from, const QPointF& to, int steps, const std::function<double(double)>& ratioFunction) {
    steps = std::max(2, steps);
    for (int step = 1; step <= steps; ++step) {
        const double ratio = static_cast<double>(step) / static_cast<double>(steps);
        const double shaped = std::clamp(ratioFunction(ratio), 0.0, 1.0);
        path.lineTo(from.x() + (to.x() - from.x()) * ratio, from.y() + (to.y() - from.y()) * shaped);
    }
}

void appendAutomationSegment(QPainterPath& path, const QPointF& from, const QPointF& to, const flp::PlaylistAutomationPoint& point, double height) {
    const double tension = std::clamp(static_cast<double>(point.tension), -1.0, 1.0);
    switch (point.shape) {
        case 1:
            path.lineTo(to.x(), from.y());
            path.lineTo(to);
            break;
        case 2:
            appendSampledAutomation(path, from, to, 32, [=](double ratio) {
                return curvedAutomationRatio(ratio, tension, 0.62);
            });
            break;
        case 3:
            appendSampledAutomation(path, from, to, 32, [=](double ratio) {
                return curvedAutomationRatio(ratio, -tension, 0.78);
            });
            break;
        case 4:
            appendSampledAutomation(path, from, to, 32, [=](double ratio) {
                return smoothStepRatio(curvedAutomationRatio(ratio, tension, 0.52));
            });
            break;
        case 5:
        case 6:
        case 7:
            appendSampledAutomation(path, from, to, 40, [=](double ratio) {
                const double curved = curvedAutomationRatio(ratio, tension, point.shape == 7 ? 1.08 : 0.84);
                return point.shape == 6 ? 1.0 - smoothStepRatio(1.0 - curved) : smoothStepRatio(curved);
            });
            break;
        default: {
            const double midX = (from.x() + to.x()) * 0.5;
            const double curve = point.shape == 0 ? 0.22 : 0.34;
            path.cubicTo(midX,
                         from.y() - tension * height * curve,
                         midX,
                         to.y() + tension * height * curve,
                         to.x(),
                         to.y());
            break;
        }
    }
}

QString numberText(std::size_t value) {
    return QString::number(static_cast<qulonglong>(value));
}

QString numberText(std::uint16_t value) {
    return QString::number(static_cast<unsigned int>(value));
}

QString maybeTempoText(const std::optional<double>& value) {
    return value ? QStringLiteral("%1 BPM").arg(QString::number(*value, 'f', 1)) : QStringLiteral("-");
}

QString secondsText(const std::optional<double>& value) {
    if (!value) {
        return QStringLiteral("-");
    }
    const auto totalSeconds = static_cast<qint64>(*value + 0.5);
    const auto hours = totalSeconds / 3600;
    const auto minutes = (totalSeconds % 3600) / 60;
    if (hours <= 0) {
        return QStringLiteral("%1m").arg(minutes);
    }
    return QStringLiteral("%1h %2m").arg(hours).arg(minutes, 2, 10, QLatin1Char('0'));
}

QString bytesText(std::uintmax_t bytes) {
    static const char* suffixes[] = {"B", "KB", "MB", "GB"};
    double value = static_cast<double>(bytes);
    int suffix = 0;
    while (value >= 1024.0 && suffix < 3) {
        value /= 1024.0;
        ++suffix;
    }
    return suffix == 0 ? QStringLiteral("%1 B").arg(static_cast<qulonglong>(bytes))
                       : QStringLiteral("%1 %2").arg(QString::number(value, 'f', value >= 100.0 ? 0 : 1), QLatin1String(suffixes[suffix]));
}

QTableWidgetItem* tableItem(const QString& value) {
    auto* item = new QTableWidgetItem(value);
    item->setFlags(item->flags() & ~Qt::ItemIsEditable);
    return item;
}

void configureAssetTable(QTableWidget* table, const QStringList& headers) {
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->setAlternatingRowColors(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->setVisible(false);
    table->horizontalHeader()->setStretchLastSection(true);
    installContinuousRowHighlighting(table);
    table->setSortingEnabled(true);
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





// -=-=- browser view helpers (row selection, elided text, progress bars) -=-=-

int selectedBrowserRow(const QStackedWidget* stack, const QListView* content, const QTableView* table) {
    if (stack && stack->currentWidget() == content && content && content->currentIndex().isValid()) {
        return content->currentIndex().row();
    }
    if (table && table->currentIndex().isValid()) {
        return table->currentIndex().row();
    }
    return content && content->currentIndex().isValid() ? content->currentIndex().row() : -1;
}

void selectBrowserRow(QAbstractItemView* content, QAbstractItemView* table, const QAbstractItemModel* model, int row) {
    if (!model || row < 0) {
        return;
    }
    const auto index = model->index(row, 0);
    if (!index.isValid()) {
        return;
    }
    if (content) {
        content->setCurrentIndex(index);
    }
    if (table) {
        table->setCurrentIndex(index);
    }
}

void setTableCell(QTableWidget* table, int row, int column, const QString& value) {
    table->setItem(row, column, tableItem(value));
}

std::string notesJson(const flp::PlaylistPattern& pattern) {
    QJsonArray notes;
    for (const auto& note : pattern.notes) {
        QJsonObject object;
        object.insert(QStringLiteral("start_tick"), static_cast<qint64>(note.start_tick));
        object.insert(QStringLiteral("duration_ticks"), static_cast<qint64>(note.duration_ticks));
        object.insert(QStringLiteral("pitch"), static_cast<int>(note.pitch));
        object.insert(QStringLiteral("channel"), static_cast<int>(note.channel));
        object.insert(QStringLiteral("velocity"), static_cast<int>(note.velocity));
        notes.append(object);
    }
    return QJsonDocument(notes).toJson(QJsonDocument::Compact).toStdString();
}

catalog::MidiPatternRecord midiRecordFromPlaylistPattern(const flp::PlaylistPattern& source, const catalog::MidiPatternRecord* catalogRecord, const flp::PlaylistPreview* preview) {
    auto record = catalogRecord ? *catalogRecord : catalog::MidiPatternRecord{};
    record.pattern_id = source.id;
    if (record.pattern_name.empty()) {
        record.pattern_name = source.name.empty() ? "Pattern " + std::to_string(source.id) : source.name;
    }
    record.note_count = source.notes.size();
    record.duration_ticks = source.duration_ticks;
    record.ppq = preview && preview->ppq != 0 ? preview->ppq : record.ppq;
    record.tempo_bpm = preview && preview->tempo_bpm ? preview->tempo_bpm : record.tempo_bpm;
    record.pitch_min = source.pitch_min;
    record.pitch_max = source.pitch_max;
    record.notes_json = notesJson(source);
    if (record.duration_beats <= 0.0 && record.ppq > 0) {
        record.duration_beats = static_cast<double>(record.duration_ticks) / static_cast<double>(record.ppq);
    }
    if (record.channel_count == 0) {
        QSet<std::uint16_t> channels;
        for (const auto& note : source.notes) {
            channels.insert(note.channel);
        }
        record.channel_count = static_cast<std::size_t>(channels.size());
    }
    return record;
}

}





// -=-=- PlaylistPreviewCanvas: playlist timeline with tracks, clips, ruler, and zoom -=-=-

PlaylistPreviewCanvas::PlaylistPreviewCanvas(QWidget* parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setBackgroundRole(QPalette::Base);
    setAutoFillBackground(true);
    setMouseTracking(true);
    viewport()->setMouseTracking(true);
    horizontalScrollBar()->setSingleStep(80);
    verticalScrollBar()->setSingleStep(std::max(12, rowStride() / 4));
}

void PlaylistPreviewCanvas::setPreview(flp::PlaylistPreview preview) {
    preview_ = std::move(preview);
    clip_diffs_.clear();
    clip_diff_kinds_.clear();
    comparison_mode_ = false;
    arrangement_index_ = 0;
    hover_clip_ = nullptr;
    drag_clip_ = nullptr;
    invalidateWaveformTiles();
    rebuildPatternIndex();
    rebuildRenderIndex();
    updateScrollBars();
    prefetchVisibleWaveforms();
    viewport()->update();
}

void PlaylistPreviewCanvas::setComparison(const catalog::ProjectComparison& comparison, int arrangementDiffIndex) {
    if (arrangementDiffIndex < 0 || arrangementDiffIndex >= static_cast<int>(comparison.diff.arrangements.size())) {
        clearPreview();
        return;
    }
    const auto& diff = comparison.diff.arrangements[static_cast<std::size_t>(arrangementDiffIndex)];
    auto preview = comparison.after.preview;
    preview.arrangements.clear();
    const bool hasAfterArrangement = diff.after_index >= 0
        && diff.after_index < static_cast<int>(comparison.after.preview.arrangements.size());
    if (hasAfterArrangement) {
        preview.arrangements.push_back(comparison.after.preview.arrangements[static_cast<std::size_t>(diff.after_index)]);
    } else if (diff.before_index >= 0 && diff.before_index < static_cast<int>(comparison.before.preview.arrangements.size())) {
        preview.arrangements.push_back(comparison.before.preview.arrangements[static_cast<std::size_t>(diff.before_index)]);
    }

    // removed clips still need a filled old-position shape in focus mode
    if (hasAfterArrangement && !preview.arrangements.empty()) {
        auto& arrangement = preview.arrangements.front();
        const flp::PlaylistArrangement* beforeArrangement = nullptr;
        if (diff.before_index >= 0 && diff.before_index < static_cast<int>(comparison.before.preview.arrangements.size())) {
            beforeArrangement = &comparison.before.preview.arrangements[static_cast<std::size_t>(diff.before_index)];
        }
        if (beforeArrangement && arrangement.tracks.size() < beforeArrangement->tracks.size()) {
            const auto originalSize = arrangement.tracks.size();
            arrangement.tracks.resize(beforeArrangement->tracks.size());
            for (std::size_t index = originalSize; index < arrangement.tracks.size(); ++index) {
                arrangement.tracks[index] = beforeArrangement->tracks[index];
                arrangement.tracks[index].clips.clear();
            }
        }
        for (const auto& clipDiff : diff.clips) {
            if (clipDiff.kind != catalog::ProjectChangeKind::Removed || !clipDiff.before) {
                continue;
            }
            const auto& clip = *clipDiff.before;
            if (clip.track_index < 0 || clip.track_index >= static_cast<int>(arrangement.tracks.size())) {
                continue;
            }
            auto& clips = arrangement.tracks[static_cast<std::size_t>(clip.track_index)].clips;
            clips.insert(clips.begin(), clip);
            arrangement.clips.push_back(clip);
            arrangement.duration_ticks = std::max(arrangement.duration_ticks, clip.position_ticks + clip.length_ticks);
        }
        for (auto& track : arrangement.tracks) {
            std::stable_sort(track.clips.begin(), track.clips.end(), [](const auto& left, const auto& right) {
                return left.position_ticks < right.position_ticks;
            });
        }
    }

    setPreview(std::move(preview));
    clip_diffs_ = diff.clips;
    comparison_mode_ = true;
    for (const auto& clipDiff : clip_diffs_) {
        const auto* clip = clipDiff.after ? &*clipDiff.after
                                         : (clipDiff.before ? &*clipDiff.before : nullptr);
        if (clip) {
            clip_diff_kinds_[clipVisualKey(*clip)] = clipDiff.kind;
        }
    }
    updateScrollBars();
    viewport()->update();
}

void PlaylistPreviewCanvas::clearPreview() {
    invalidateWaveformTiles();
    preview_.reset();
    clip_diffs_.clear();
    clip_diff_kinds_.clear();
    comparison_mode_ = false;
    patterns_.clear();
    channels_.clear();
    pattern_render_indexes_.clear();
    render_indexes_.clear();
    arrangement_index_ = 0;
    hover_clip_ = nullptr;
    drag_clip_ = nullptr;
    updateScrollBars();
    viewport()->update();
}

void PlaylistPreviewCanvas::setArrangementIndex(int index) {
    if (preview_ && !preview_->arrangements.empty()) {
        arrangement_index_ = std::clamp(index, 0, static_cast<int>(preview_->arrangements.size()) - 1);
    } else {
        arrangement_index_ = std::max(0, index);
    }
    hover_clip_ = nullptr;
    drag_clip_ = nullptr;
    rebuildRenderIndexForArrangement(arrangement_index_);
    updateScrollBars();
    prefetchVisibleWaveforms();
    viewport()->update();
}

void PlaylistPreviewCanvas::zoomIn() {
    setHorizontalZoom(pixels_per_tick_ * 1.35, viewport()->width() / 2);
}

void PlaylistPreviewCanvas::zoomOut() {
    setHorizontalZoom(pixels_per_tick_ / 1.35, viewport()->width() / 2);
}

void PlaylistPreviewCanvas::fitToWidth() {
    const auto* current = arrangement();
    if (!current || current->duration_ticks == 0) {
        return;
    }
    const auto width = std::max(200, viewport()->width() - kTrackHeaderWidth - 24);
    pixels_per_tick_ = std::clamp(static_cast<double>(width) / static_cast<double>(current->duration_ticks), kMinHorizontalZoom, kMaxHorizontalZoom);
    updateScrollBars();
    prefetchVisibleWaveforms();
    viewport()->update();
}

void PlaylistPreviewCanvas::setEmptyMessage(const QString& message) {
    empty_message_ = message;
    viewport()->update();
}

void PlaylistPreviewCanvas::setPreviewController(NativePreviewController* controller) {
    if (preview_controller_ == controller) {
        return;
    }
    if (preview_controller_) {
        disconnect(preview_controller_, nullptr, this, nullptr);
    }
    preview_controller_ = controller;
    if (preview_controller_) {
        connect(preview_controller_, &NativePreviewController::sampleWaveformChanged, this, [this](const QString& id) {
            updateWaveformClipRegions(id);
        });
    }
    prefetchVisibleWaveforms();
}

void PlaylistPreviewCanvas::refreshTheme() {
    invalidateWaveformTiles();
    viewport()->update();
}

void PlaylistPreviewCanvas::paintEvent(QPaintEvent* event) {
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, false);
    const QRect exposedRect = event->rect();
    painter.fillRect(exposedRect, themeMix(ThemeRole::Background, ThemeRole::Surface, 0.45));

    const auto* current = arrangement();
    if (!current) {
        painter.setPen(theme(ThemeRole::TextSecondary));
        const auto message = preview_ ? QStringLiteral("This project has no playlist arrangement.")
                                      : empty_message_.isEmpty() ? QStringLiteral("Select a project in the Catalog to preview its playlist.")
                                                                 : empty_message_;
        painter.drawText(viewport()->rect().adjusted(24, 0, -24, 0), Qt::AlignCenter | Qt::TextWordWrap, message);
        return;
    }

    const auto hscroll = horizontalScrollBar()->value();
    const auto vscroll = verticalScrollBar()->value();

    const QRect timelineRect(kTrackHeaderWidth,
                             kRulerHeight,
                             std::max(0, viewport()->width() - kTrackHeaderWidth),
                             std::max(0, viewport()->height() - kRulerHeight));
    const QRect headerRect(0, kRulerHeight, kTrackHeaderWidth, timelineRect.height());
    const QRect exposedTracks = exposedRect.intersected(QRect(0, kRulerHeight, viewport()->width(), timelineRect.height()));
    const int stride = rowStride();
    const int firstTrack = exposedTracks.isEmpty() ? 0 : std::max(0, (exposedTracks.top() - kRulerHeight + vscroll) / stride);
    const int lastTrack = exposedTracks.isEmpty()
                              ? 0
                              : std::min<int>(current->tracks.size(), (exposedTracks.bottom() - kRulerHeight + vscroll) / stride + 1);
    if (timelineRect.intersects(exposedRect)) {
        drawGrid(painter, timelineRect, hscroll, vscroll);
        painter.save();
        painter.setClipRect(timelineRect.adjusted(0, 0, 0, 1));
        for (int index = firstTrack; index < lastTrack; ++index) {
            const int y = kRulerHeight + index * stride - vscroll;
            drawTrack(painter, current->tracks[static_cast<std::size_t>(index)], index, y, hscroll, exposedRect);
        }
        painter.restore();
        drawMarkers(painter, timelineRect, hscroll);
    }
    if (exposedRect.top() < kRulerHeight) {
        drawRuler(painter, QRect(0, 0, viewport()->width(), kRulerHeight), hscroll);
    }
    if (headerRect.intersects(exposedRect)) {
        painter.fillRect(headerRect, themeMix(ThemeRole::PlaylistTrackHeader, ThemeRole::Background, 0.12));
        painter.save();
        painter.setClipRect(headerRect);
        for (int index = firstTrack; index < lastTrack; ++index) {
            const int y = kRulerHeight + index * stride - vscroll;
            drawTrackHeader(painter, *current, index, y);
        }
        painter.restore();
    }
}

void PlaylistPreviewCanvas::resizeEvent(QResizeEvent*) {
    updateScrollBars();
    prefetchVisibleWaveforms();
}

void PlaylistPreviewCanvas::scrollContentsBy(int dx, int dy) {
    // override: default QAbstractScrollArea blit breaks with our layered header/ruler - repaint instead
    const QRect timelineRect(kTrackHeaderWidth,
                             kRulerHeight,
                             std::max(0, viewport()->width() - kTrackHeaderWidth),
                             std::max(0, viewport()->height() - kRulerHeight));
    viewport()->scroll(dx, dy, timelineRect);
    if (dx != 0) {
        viewport()->scroll(dx, 0, QRect(kTrackHeaderWidth, 0, timelineRect.width(), kRulerHeight));
        viewport()->update(QRect(0, 0, kTrackHeaderWidth, kRulerHeight));
    }
    if (dy != 0) {
        viewport()->scroll(0, dy, QRect(0, kRulerHeight, kTrackHeaderWidth, timelineRect.height()));
    }
    prefetchVisibleWaveforms();
}

void PlaylistPreviewCanvas::wheelEvent(QWheelEvent* event) {
    const auto delta = event->angleDelta().y();
    if (delta == 0) {
        QAbstractScrollArea::wheelEvent(event);
        return;
    }
    const double factor = delta > 0 ? 1.12 : 1.0 / 1.12;
    if ((event->modifiers() & Qt::ControlModifier) && (event->modifiers() & Qt::ShiftModifier)) {
        setVerticalZoom(vertical_scale_ * factor, static_cast<int>(event->position().y()));
        event->accept();
        return;
    }
    if (event->modifiers() & Qt::ControlModifier) {
        setHorizontalZoom(pixels_per_tick_ * factor, static_cast<int>(event->position().x()));
        event->accept();
        return;
    }
    if (event->modifiers() & Qt::AltModifier) {
        setVerticalZoom(vertical_scale_ * factor, static_cast<int>(event->position().y()));
        event->accept();
        return;
    }
    QAbstractScrollArea::wheelEvent(event);
}

void PlaylistPreviewCanvas::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        drag_start_position_ = event->pos();
        drag_clip_ = clipAt(event->pos());
    } else {
        drag_clip_ = nullptr;
    }
    QAbstractScrollArea::mousePressEvent(event);
}

void PlaylistPreviewCanvas::mouseMoveEvent(QMouseEvent* event) {
    const auto* hoverClip = clipAt(event->pos());
    if (hover_clip_ != hoverClip) {
        const auto* previous = hover_clip_;
        hover_clip_ = hoverClip;
        if (previous) {
            viewport()->update(clipUpdateRect(*previous));
        }
        if (hover_clip_) {
            viewport()->update(clipUpdateRect(*hover_clip_));
        }
    }
    if (!(event->buttons() & Qt::LeftButton) || !drag_clip_) {
        QAbstractScrollArea::mouseMoveEvent(event);
        return;
    }
    if ((event->pos() - drag_start_position_).manhattanLength() < QApplication::startDragDistance()) {
        QAbstractScrollArea::mouseMoveEvent(event);
        return;
    }
    const auto* clip = drag_clip_;
    drag_clip_ = nullptr;
    const bool renderAudioSlice = (event->modifiers() & Qt::ShiftModifier) != 0;
    startClipDrag(*clip, renderAudioSlice);
    event->accept();
}

void PlaylistPreviewCanvas::leaveEvent(QEvent* event) {
    if (hover_clip_) {
        const auto* previous = hover_clip_;
        hover_clip_ = nullptr;
        viewport()->update(clipUpdateRect(*previous));
    }
    QAbstractScrollArea::leaveEvent(event);
}

void PlaylistPreviewCanvas::contextMenuEvent(QContextMenuEvent* event) {
    const auto* clip = clipAt(event->pos());
    if (!clip || !preview_) {
        QAbstractScrollArea::contextMenuEvent(event);
        return;
    }

    QMenu menu(this);
    QAction* saveAction = nullptr;
    if (clip->kind == flp::PlaylistClipKind::Audio) {
        saveAction = menu.addAction(QStringLiteral("Save sample as..."));
        const auto sourcePath = text(clip->resolved_sample_path.empty() ? clip->sample_path : clip->resolved_sample_path);
        saveAction->setEnabled(QFileInfo::exists(sourcePath));
    } else if (clip->kind == flp::PlaylistClipKind::Pattern && pattern(clip->source_id)) {
        saveAction = menu.addAction(QStringLiteral("Save MIDI as..."));
    }
    if (!saveAction) {
        QAbstractScrollArea::contextMenuEvent(event);
        return;
    }
    if (menu.exec(event->globalPos()) == saveAction) {
        saveClipAs(*clip);
    }
    event->accept();
}

const flp::PlaylistArrangement* PlaylistPreviewCanvas::arrangement() const {
    if (!preview_ || preview_->arrangements.empty()) {
        return nullptr;
    }
    const auto index = std::clamp(arrangement_index_, 0, static_cast<int>(preview_->arrangements.size()) - 1);
    return &preview_->arrangements[static_cast<std::size_t>(index)];
}

const flp::PlaylistPattern* PlaylistPreviewCanvas::pattern(std::uint32_t id) const {
    const auto found = patterns_.find(id);
    if (found == patterns_.end()) {
        return nullptr;
    }
    return found->second;
}

const flp::PlaylistChannel* PlaylistPreviewCanvas::channel(std::uint32_t id) const {
    const auto found = channels_.find(id);
    if (found == channels_.end()) {
        return nullptr;
    }
    return found->second;
}

const flp::PlaylistClip* PlaylistPreviewCanvas::clipAt(const QPoint& position) const {
    const auto* current = arrangement();
    if (!current || position.x() < kTrackHeaderWidth || position.y() < kRulerHeight) {
        return nullptr;
    }
    const int stride = rowStride();
    const int trackIndex = (position.y() - kRulerHeight + verticalScrollBar()->value()) / stride;
    if (trackIndex < 0 || trackIndex >= static_cast<int>(current->tracks.size())) {
        return nullptr;
    }
    const auto& track = current->tracks[static_cast<std::size_t>(trackIndex)];
    const int rowY = kRulerHeight + trackIndex * stride - verticalScrollBar()->value();
    const int hscroll = horizontalScrollBar()->value();
    std::size_t firstClip = 0;
    std::size_t lastClip = track.clips.size();
    const auto* index = renderIndexForTrack(trackIndex);
    if (index && index->clip_start_ticks.size() == track.clips.size() && index->prefix_end_ticks.size() == track.clips.size()) {
        const auto tick = xToTick(position.x(), hscroll);
        const auto first = std::lower_bound(index->prefix_end_ticks.begin(), index->prefix_end_ticks.end(), tick);
        if (first == index->prefix_end_ticks.end()) {
            return nullptr;
        }
        firstClip = static_cast<std::size_t>(std::distance(index->prefix_end_ticks.begin(), first));
        const auto last = std::upper_bound(index->clip_start_ticks.begin() + static_cast<std::ptrdiff_t>(firstClip),
                                           index->clip_start_ticks.end(),
                                           tick);
        lastClip = static_cast<std::size_t>(std::distance(index->clip_start_ticks.begin(), last));
    }
    for (std::size_t offset = lastClip; offset > firstClip; --offset) {
        const auto& clip = track.clips[offset - 1];
        const auto clipLeft = static_cast<int>(std::llround(static_cast<double>(clip.position_ticks) * pixels_per_tick_));
        const auto clipRight = static_cast<int>(std::llround(static_cast<double>(clip.position_ticks + clip.length_ticks) * pixels_per_tick_));
        const QRectF rect = playlistClipRect(rowY, trackHeight(), clipLeft, clipRight, hscroll);
        if (rect.contains(position)) {
            return &clip;
        }
    }
    return nullptr;
}

void PlaylistPreviewCanvas::startClipDrag(const flp::PlaylistClip& clip, bool renderAudioSlice) {
    if (!preview_) {
        return;
    }
    if (clip.kind == flp::PlaylistClipKind::Audio) {
        const auto path = text(clip.resolved_sample_path.empty() ? clip.sample_path : clip.resolved_sample_path);
        startPlaylistAudioClipDrag(this, *preview_, clip, path, renderAudioSlice, Qt::CopyAction);
        return;
    }
    if (clip.kind == flp::PlaylistClipKind::Pattern) {
        if (const auto* source = pattern(clip.source_id)) {
            startPlaylistPatternDrag(this, *preview_, *source, Qt::CopyAction);
        }
    }
}

void PlaylistPreviewCanvas::saveClipAs(const flp::PlaylistClip& clip) {
    if (!preview_) {
        return;
    }
    if (clip.kind == flp::PlaylistClipKind::Audio) {
        const auto sourcePath = text(clip.resolved_sample_path.empty() ? clip.sample_path : clip.resolved_sample_path);
        if (sourcePath.isEmpty()) {
            return;
        }
        const QFileInfo info(sourcePath);
        const auto fileName = info.fileName().isEmpty() ? QStringLiteral("sample.wav") : info.fileName();
        const auto outputPath = saveFileName(this,
                                             QStringLiteral("Save sample as"),
                                             QDir(previewDirectory(preview_)).filePath(fileName),
                                             QStringLiteral("All files (*.*)"),
                                             info.suffix());
        if (!outputPath.isEmpty() && !savePlaylistSampleAs(sourcePath, outputPath)) {
            showSaveFailure(this, QStringLiteral("sample"));
        }
        return;
    }
    if (clip.kind == flp::PlaylistClipKind::Pattern) {
        const auto* source = pattern(clip.source_id);
        if (!source) {
            return;
        }
        const auto name = safeFilePart(text(source->name.empty() ? clip.name : source->name), QStringLiteral("pattern"));
        const auto outputPath = saveFileName(this,
                                             QStringLiteral("Save MIDI as"),
                                             QDir(previewDirectory(preview_)).filePath(name + QStringLiteral(".mid")),
                                             QStringLiteral("MIDI files (*.mid)"),
                                             QStringLiteral("mid"));
        if (!outputPath.isEmpty() && !savePlaylistPatternAs(*preview_, *source, outputPath)) {
            showSaveFailure(this, QStringLiteral("MIDI file"));
        }
    }
}

void PlaylistPreviewCanvas::rebuildPatternIndex() {
    patterns_.clear();
    channels_.clear();
    pattern_render_indexes_.clear();
    if (!preview_) {
        return;
    }
    for (const auto& item : preview_->patterns) {
        patterns_.emplace(item.id, &item);
    }
    for (const auto& item : preview_->channels) {
        channels_.emplace(item.id, &item);
    }
}

void PlaylistPreviewCanvas::rebuildRenderIndex() {
    render_indexes_.clear();
    if (!preview_) {
        return;
    }

    render_indexes_.resize(preview_->arrangements.size());
    rebuildRenderIndexForArrangement(arrangement_index_);
}

void PlaylistPreviewCanvas::rebuildRenderIndexForArrangement(int index) {
    if (!preview_ || index < 0 || index >= static_cast<int>(preview_->arrangements.size())) {
        return;
    }
    if (render_indexes_.size() != preview_->arrangements.size()) {
        render_indexes_.resize(preview_->arrangements.size());
    }
    const auto& arrangement = preview_->arrangements[static_cast<std::size_t>(index)];
    PlaylistArrangementRenderIndex arrangementIndex;
    arrangementIndex.tracks.reserve(arrangement.tracks.size());
    for (const auto& track : arrangement.tracks) {
        PlaylistTrackRenderIndex trackIndex;
        trackIndex.clip_start_ticks.reserve(track.clips.size());
        trackIndex.clip_end_ticks.reserve(track.clips.size());
        trackIndex.prefix_end_ticks.reserve(track.clips.size());
        trackIndex.clip_start_set.reserve(track.clips.size());
        trackIndex.clip_end_set.reserve(track.clips.size());

        std::uint32_t prefixEnd = 0;
        // lazy per arrangement, avoids big double-click stalls
        for (const auto& clip : track.clips) {
            const auto start = clip.position_ticks;
            const auto end = clip.position_ticks + clip.length_ticks;
            prefixEnd = std::max(prefixEnd, end);
            trackIndex.clip_start_ticks.push_back(start);
            trackIndex.clip_end_ticks.push_back(end);
            trackIndex.prefix_end_ticks.push_back(prefixEnd);
            trackIndex.clip_start_set.insert(static_cast<std::uint64_t>(start));
            trackIndex.clip_end_set.insert(static_cast<std::uint64_t>(end));
        }

        arrangementIndex.tracks.push_back(std::move(trackIndex));
    }
    render_indexes_[static_cast<std::size_t>(index)] = std::move(arrangementIndex);
}

const PlaylistPreviewCanvas::PlaylistTrackRenderIndex* PlaylistPreviewCanvas::renderIndexForTrack(int trackIndex) const {
    if (!preview_ || arrangement_index_ < 0 || arrangement_index_ >= static_cast<int>(render_indexes_.size())) {
        return nullptr;
    }
    const auto& arrangementIndex = render_indexes_[static_cast<std::size_t>(arrangement_index_)];
    if (trackIndex < 0 || trackIndex >= static_cast<int>(arrangementIndex.tracks.size())) {
        return nullptr;
    }
    return &arrangementIndex.tracks[static_cast<std::size_t>(trackIndex)];
}

const PlaylistPreviewCanvas::PlaylistPatternRenderIndex* PlaylistPreviewCanvas::renderIndexForPattern(std::uint32_t patternId) const {
    if (const auto found = pattern_render_indexes_.find(patternId); found != pattern_render_indexes_.end()) {
        return &found->second;
    }
    const auto pattern = patterns_.find(patternId);
    if (pattern == patterns_.end() || !pattern->second) {
        return nullptr;
    }
    const auto& item = *pattern->second;
    auto& renderIndex = pattern_render_indexes_[patternId];
    const auto pitchMin = item.pitch_min.value_or(36);
    const auto pitchMax = std::max<std::uint16_t>(pitchMin + 1, item.pitch_max.value_or(84));
    const auto duration = std::max<std::uint32_t>(1, item.duration_ticks);
    renderIndex.notes.reserve(item.notes.size());
    for (const auto& note : item.notes) {
        renderIndex.notes.push_back(PlaylistPatternRenderNote{
            std::clamp(static_cast<double>(note.start_tick) / static_cast<double>(duration), 0.0, 0.9999),
            static_cast<double>(std::max<std::uint32_t>(1, note.duration_ticks)) / static_cast<double>(duration),
            std::clamp(static_cast<double>(note.pitch - pitchMin) / static_cast<double>(pitchMax - pitchMin), 0.0, 1.0),
        });
    }
    return &renderIndex;
}

void PlaylistPreviewCanvas::updateScrollBars() {
    const auto* current = arrangement();
    if (!current) {
        horizontalScrollBar()->setRange(0, 0);
        verticalScrollBar()->setRange(0, 0);
        return;
    }
    std::uint64_t durationTicks = current->duration_ticks;
    int lastUsedTrack = -1;
    for (const auto& clip : current->clips) {
        lastUsedTrack = std::max(lastUsedTrack, clip.track_index);
    }
    int trackCount = std::min<int>(static_cast<int>(current->tracks.size()), std::max(lastUsedTrack + 6, 12));
    for (const auto& diff : clip_diffs_) {
        for (const auto* clip : {diff.before ? &*diff.before : nullptr, diff.after ? &*diff.after : nullptr}) {
            if (!clip) {
                continue;
            }
            durationTicks = std::max(durationTicks, static_cast<std::uint64_t>(clip->position_ticks) + clip->length_ticks);
            trackCount = std::max(trackCount, clip->track_index + 1);
        }
    }
    const auto timelineWidth = std::max(kMinTimelineWidth, static_cast<int>(std::ceil(static_cast<double>(durationTicks) * pixels_per_tick_)) + 200);
    const auto contentWidth = kTrackHeaderWidth + timelineWidth;
    const auto contentHeight = kRulerHeight + trackCount * rowStride();
    horizontalScrollBar()->setRange(0, std::max(0, contentWidth - viewport()->width()));
    horizontalScrollBar()->setPageStep(std::max(1, viewport()->width()));
    verticalScrollBar()->setRange(0, std::max(0, contentHeight - viewport()->height()));
    verticalScrollBar()->setPageStep(std::max(1, viewport()->height()));
    verticalScrollBar()->setSingleStep(std::max(12, rowStride() / 4));
}

int PlaylistPreviewCanvas::trackHeight() const {
    return std::max(24, static_cast<int>(std::llround(kBaseTrackHeight * vertical_scale_)));
}

int PlaylistPreviewCanvas::rowStride() const {
    return trackHeight() + kTrackGap;
}

int PlaylistPreviewCanvas::tickToX(std::uint32_t tick, int hscroll) const {
    return kTrackHeaderWidth + static_cast<int>(std::llround(static_cast<double>(tick) * pixels_per_tick_)) - hscroll;
}

std::uint32_t PlaylistPreviewCanvas::xToTick(int x, int hscroll) const {
    const auto timelineX = std::max(0.0, static_cast<double>(x + hscroll - kTrackHeaderWidth));
    return static_cast<std::uint32_t>(std::llround(timelineX / std::max(kMinHorizontalZoom, pixels_per_tick_)));
}

void PlaylistPreviewCanvas::setHorizontalZoom(double pixelsPerTick, int anchorX) {
    // anchor tick -> re-scroll so the point under the cursor stays visually fixed while zooming
    const auto anchorTick = xToTick(anchorX < 0 ? viewport()->width() / 2 : anchorX, horizontalScrollBar()->value());
    pixels_per_tick_ = std::clamp(pixelsPerTick, kMinHorizontalZoom, kMaxHorizontalZoom);
    updateScrollBars();
    const auto anchor = anchorX < 0 ? viewport()->width() / 2 : anchorX;
    const int newScroll = kTrackHeaderWidth + static_cast<int>(std::llround(static_cast<double>(anchorTick) * pixels_per_tick_)) - anchor;
    horizontalScrollBar()->setValue(std::clamp(newScroll, horizontalScrollBar()->minimum(), horizontalScrollBar()->maximum()));
    prefetchVisibleWaveforms();
    viewport()->update();
}

void PlaylistPreviewCanvas::setVerticalZoom(double scale, int anchorY) {
    const int anchor = anchorY < 0 ? viewport()->height() / 2 : anchorY;
    const double before = static_cast<double>(verticalScrollBar()->value() + std::max(0, anchor - kRulerHeight)) / static_cast<double>(rowStride());
    vertical_scale_ = std::clamp(scale, kMinVerticalZoom, kMaxVerticalZoom);
    updateScrollBars();
    const int newScroll = static_cast<int>(std::llround(before * rowStride())) - std::max(0, anchor - kRulerHeight);
    verticalScrollBar()->setValue(std::clamp(newScroll, verticalScrollBar()->minimum(), verticalScrollBar()->maximum()));
    prefetchVisibleWaveforms();
    viewport()->update();
}

void PlaylistPreviewCanvas::prefetchVisibleWaveforms() {
    if (!preview_controller_) {
        return;
    }
    const auto* current = arrangement();
    if (!current) {
        return;
    }
    const int hscroll = horizontalScrollBar()->value();
    const int vscroll = verticalScrollBar()->value();
    const int firstTrack = std::max(0, vscroll / rowStride());
    const int visibleRows = viewport()->height() / rowStride() + 3;
    const int lastTrack = std::min<int>(current->tracks.size(), firstTrack + visibleRows);
    const int visibleLeft = hscroll - kTrackHeaderWidth;
    const int visibleRight = visibleLeft + std::max(0, viewport()->width() - kTrackHeaderWidth) + 180;
    QSet<QString> requested_paths;
    int requested = 0;
    // Dense zoomed-out projects should not fill the waveform queue
    const int requestLimit = pixels_per_tick_ < 0.045 ? 24 : pixels_per_tick_ < 0.12 ? 48 : 96;
    for (int index = firstTrack; index < lastTrack; ++index) {
        const auto& track = current->tracks[static_cast<std::size_t>(index)];
        const auto* trackIndex = renderIndexForTrack(index);
        std::size_t firstClip = 0;
        std::size_t lastClip = track.clips.size();
        if (trackIndex && trackIndex->clip_start_ticks.size() == track.clips.size() && trackIndex->prefix_end_ticks.size() == track.clips.size()) {
            const double pixelsPerTick = std::max(kMinHorizontalZoom, pixels_per_tick_);
            const auto visibleStartTick = static_cast<std::uint32_t>(std::max(0.0, std::floor((static_cast<double>(visibleLeft) - 2.0) / pixelsPerTick)));
            const auto visibleEndTick = static_cast<std::uint32_t>(std::min<double>(std::numeric_limits<std::uint32_t>::max(),
                                                                                   std::ceil((static_cast<double>(visibleRight) + 2.0) / pixelsPerTick)));
            const auto first = std::lower_bound(trackIndex->prefix_end_ticks.begin(), trackIndex->prefix_end_ticks.end(), visibleStartTick);
            if (first == trackIndex->prefix_end_ticks.end()) {
                continue;
            }
            firstClip = static_cast<std::size_t>(std::distance(trackIndex->prefix_end_ticks.begin(), first));
            const auto last = std::upper_bound(trackIndex->clip_start_ticks.begin() + static_cast<std::ptrdiff_t>(firstClip),
                                               trackIndex->clip_start_ticks.end(),
                                               visibleEndTick);
            lastClip = static_cast<std::size_t>(std::distance(trackIndex->clip_start_ticks.begin(), last));
        }
        for (std::size_t clipIndex = firstClip; clipIndex < lastClip; ++clipIndex) {
            const auto& clip = track.clips[clipIndex];
            if (clip.kind != flp::PlaylistClipKind::Audio || (clip.resolved_sample_path.empty() && clip.sample_path.empty())) {
                continue;
            }
            const auto left = static_cast<int>(std::llround(static_cast<double>(clip.position_ticks) * pixels_per_tick_));
            const auto right = static_cast<int>(std::llround(static_cast<double>(clip.position_ticks + clip.length_ticks) * pixels_per_tick_));
            if (right < visibleLeft || left > visibleRight) {
                continue;
            }
            const auto path = text(clip.resolved_sample_path.empty() ? clip.sample_path : clip.resolved_sample_path);
            if (requested_paths.contains(path)) {
                continue;
            }
            requested_paths.insert(path);
            if (preview_controller_->requestSampleWaveform(QStringLiteral("sample:%1").arg(path), path)
                && ++requested >= requestLimit) {
                return;
            }
        }
    }
}

QRect PlaylistPreviewCanvas::clipUpdateRect(const flp::PlaylistClip& clip) const {
    const auto* current = arrangement();
    if (!current || clip.track_index < 0 || clip.track_index >= static_cast<int>(current->tracks.size())) {
        return {};
    }
    const int hscroll = horizontalScrollBar()->value();
    const int vscroll = verticalScrollBar()->value();
    const int rowY = kRulerHeight + clip.track_index * rowStride() - vscroll;
    const int clipLeft = static_cast<int>(std::llround(static_cast<double>(clip.position_ticks) * pixels_per_tick_));
    const int clipRight = static_cast<int>(std::llround(static_cast<double>(clip.position_ticks + clip.length_ticks) * pixels_per_tick_));
    return playlistClipRect(rowY, trackHeight(), clipLeft, clipRight, hscroll).toAlignedRect().adjusted(-5, -5, 5, 5).intersected(viewport()->rect());
}

void PlaylistPreviewCanvas::updateWaveformClipRegions(const QString& waveformId) {
    const auto* current = arrangement();
    if (!current || !waveformId.startsWith(QStringLiteral("sample:"))) {
        return;
    }
    invalidateWaveformTiles(waveformId);
    const auto samplePath = waveformId.mid(7);
    if (samplePath.isEmpty()) {
        return;
    }

    const int hscroll = horizontalScrollBar()->value();
    const int vscroll = verticalScrollBar()->value();
    const int firstTrack = std::max(0, vscroll / rowStride());
    const int visibleRows = viewport()->height() / rowStride() + 3;
    const int lastTrack = std::min<int>(current->tracks.size(), firstTrack + visibleRows);
    const int visibleLeft = hscroll - kTrackHeaderWidth;
    const int visibleRight = visibleLeft + std::max(0, viewport()->width() - kTrackHeaderWidth) + 180;

    for (int trackNumber = firstTrack; trackNumber < lastTrack; ++trackNumber) {
        const auto& track = current->tracks[static_cast<std::size_t>(trackNumber)];
        const auto* trackIndex = renderIndexForTrack(trackNumber);
        std::size_t firstClip = 0;
        std::size_t lastClip = track.clips.size();
        if (trackIndex && trackIndex->clip_start_ticks.size() == track.clips.size() && trackIndex->prefix_end_ticks.size() == track.clips.size()) {
            const double pixelsPerTick = std::max(kMinHorizontalZoom, pixels_per_tick_);
            const auto visibleStartTick = static_cast<std::uint32_t>(std::max(0.0, std::floor((static_cast<double>(visibleLeft) - 2.0) / pixelsPerTick)));
            const auto visibleEndTick = static_cast<std::uint32_t>(std::min<double>(std::numeric_limits<std::uint32_t>::max(),
                                                                                   std::ceil((static_cast<double>(visibleRight) + 2.0) / pixelsPerTick)));
            const auto first = std::lower_bound(trackIndex->prefix_end_ticks.begin(), trackIndex->prefix_end_ticks.end(), visibleStartTick);
            if (first == trackIndex->prefix_end_ticks.end()) {
                continue;
            }
            firstClip = static_cast<std::size_t>(std::distance(trackIndex->prefix_end_ticks.begin(), first));
            const auto last = std::upper_bound(trackIndex->clip_start_ticks.begin() + static_cast<std::ptrdiff_t>(firstClip),
                                               trackIndex->clip_start_ticks.end(),
                                               visibleEndTick);
            lastClip = static_cast<std::size_t>(std::distance(trackIndex->clip_start_ticks.begin(), last));
        }

        for (std::size_t clipIndex = firstClip; clipIndex < lastClip; ++clipIndex) {
            const auto& clip = track.clips[clipIndex];
            if (clip.kind != flp::PlaylistClipKind::Audio) {
                continue;
            }
            const auto path = text(clip.resolved_sample_path.empty() ? clip.sample_path : clip.resolved_sample_path);
            if (path == samplePath) {
                viewport()->update(clipUpdateRect(clip));
            }
        }
    }
}





// -=-=- paint methods: ruler, grid, markers, track headers, clips -=-=-

void PlaylistPreviewCanvas::drawRuler(QPainter& painter, const QRect& rect, int hscroll) const {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    const QColor rulerFill = themeMix(ThemeRole::PlaylistTrackHeader, ThemeRole::Background, 0.12);
    painter.fillRect(rect, rulerFill);
    const auto* current = arrangement();

    // Corner: tempo first, meter as a quieter suffix
    if (preview_) {
        const double bpm = preview_->tempo_bpm.value_or(0.0);
        const auto tempo = bpm <= 0.0 ? QStringLiteral("? BPM")
                                      : QStringLiteral("%1 BPM").arg(std::abs(bpm - std::round(bpm)) < 0.05 ? QString::number(std::lround(bpm))
                                                                                                          : QString::number(bpm, 'f', 1));
        auto meter = current ? rulerSignatureLabel(*preview_, *current, xToTick(kTrackHeaderWidth, hscroll)) : QString();
        if (meter.isEmpty()) {
            meter = QStringLiteral("%1/%2").arg(static_cast<int>(preview_->time_sig_numerator)).arg(static_cast<int>(preview_->time_sig_denominator));
        }
        QFont tempoFont = painter.font();
        tempoFont.setWeight(QFont::DemiBold);
        painter.setFont(tempoFont);
        painter.setPen(theme(ThemeRole::TextPrimary));
        const QRect cornerText(12, 0, kTrackHeaderWidth - 20, rect.height());
        painter.drawText(cornerText, Qt::AlignVCenter | Qt::AlignLeft, tempo);
        const int tempoWidth = painter.fontMetrics().horizontalAdvance(tempo);
        painter.setFont(QFont(painter.font().family(), painter.font().pointSize()));
        painter.setPen(theme(ThemeRole::TextMuted));
        painter.drawText(cornerText.adjusted(tempoWidth + 8, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, meter);
    }
    painter.setPen(playlistGridLineColor(190));
    painter.drawLine(kTrackHeaderWidth - 1, 0, kTrackHeaderWidth - 1, rect.bottom());

    if (!current || !preview_) {
        painter.setPen(playlistGridLineColor(190));
        painter.drawLine(0, rect.bottom(), rect.right(), rect.bottom());
        painter.restore();
        return;
    }
    const int ppq = std::max<int>(1, preview_->ppq);
    const int defaultBarTicks = signatureBarTicks(ppq, preview_->time_sig_numerator, preview_->time_sig_denominator);
    const double ticksPerPixel = 1.0 / pixels_per_tick_;
    int labelStep = 1;
    while (labelStep * defaultBarTicks * pixels_per_tick_ < 46.0) {
        labelStep *= 2;
    }
    const bool everyBarTick = defaultBarTicks * pixels_per_tick_ >= 6.0;
    const auto firstTick = std::max(0, static_cast<int>(hscroll * ticksPerPixel));
    const auto lastTick = firstTick + static_cast<int>((rect.width() - kTrackHeaderWidth) * ticksPerPixel) + defaultBarTicks * labelStep * 2;
    const auto segments = signatureSegments(*preview_, *current, static_cast<std::uint32_t>(std::max(lastTick, static_cast<int>(current->duration_ticks))));

    painter.setClipRect(QRect(kTrackHeaderWidth, 0, rect.width() - kTrackHeaderWidth, rect.height()));
    // With markers, flags take the top band and bar numbers drop below them
    const bool markerBand = std::any_of(current->time_markers.begin(), current->time_markers.end(), [](const flp::PlaylistTimeMarker& marker) {
        return !openingSignatureMarker(marker);
    });
    const QRect numberBand = markerBand ? QRect(0, 15, 0, rect.height() - 16) : QRect(0, 0, 0, rect.height() - 4);
    QFont barFont = painter.font();
    barFont.setPointSizeF(std::max(7.0, barFont.pointSizeF() - 0.5));
    painter.setFont(barFont);
    const QColor minorTick = playlistGridLineColor(200);
    const QColor majorTick = mixColor(theme(ThemeRole::TextMuted), rulerFill, 0.25);
    for (const auto& segment : segments) {
        const int barTicks = signatureBarTicks(ppq, segment.numerator, segment.denominator);
        const int firstBar = std::max(0, (firstTick - static_cast<int>(segment.start)) / barTicks - 1);
        const int maxBar = std::max(firstBar, (static_cast<int>(std::min<std::uint32_t>(segment.end, static_cast<std::uint32_t>(std::max(lastTick, 0)))) - static_cast<int>(segment.start)) / barTicks + 1);
        for (int bar = firstBar; bar <= maxBar; ++bar) {
            const auto tick = static_cast<std::uint32_t>(segment.start + static_cast<std::uint32_t>(bar * barTicks));
            if (tick >= segment.end) {
                break;
            }
            const int x = tickToX(tick, hscroll);
            if (x < kTrackHeaderWidth - 60 || x > rect.right() + 4) {
                continue;
            }
            const int barNumber = segment.start_bar + bar;
            const bool major = barNumber % labelStep == 0;
            if (major) {
                painter.setPen(majorTick);
                painter.drawLine(x, rect.bottom() - 11, x, rect.bottom());
                painter.setPen(theme(ThemeRole::TextSecondary));
                painter.drawText(QRect(x + 4, numberBand.top(), 60, numberBand.height()), Qt::AlignLeft | Qt::AlignVCenter, QString::number(barNumber + 1));
            } else if (everyBarTick) {
                painter.setPen(minorTick);
                painter.drawLine(x, rect.bottom() - 4, x, rect.bottom());
            }
        }
    }

    // Markers sit on the ruler as small flags
    painter.setRenderHint(QPainter::Antialiasing, true);
    for (const auto& marker : current->time_markers) {
        if (openingSignatureMarker(marker)) {
            continue;
        }
        const int x = tickToX(marker.position_ticks, hscroll);
        if (x < kTrackHeaderWidth - 120 || x > rect.right() + 120) {
            continue;
        }
        const auto label = marker.signature ? signatureLabelFor(*preview_, marker)
                                            : (marker.name.empty() ? QStringLiteral("Marker") : text(marker.name));
        const QColor markerColor = marker.signature ? theme(ThemeRole::TextSecondary) : theme(ThemeRole::AccentBlue);
        const int width = std::min(160, painter.fontMetrics().horizontalAdvance(label) + 12);
        const QRectF flag(x, 3, width, 13);
        QColor flagFill = markerColor;
        flagFill.setAlpha(marker.signature ? 46 : 70);
        painter.fillPath(roundedCornersPath(flag, 0.0, 3.0, 3.0, 0.0), flagFill);
        painter.setPen(QPen(markerColor, 1.0));
        painter.drawLine(QPointF(x + 0.5, 3), QPointF(x + 0.5, rect.bottom()));
        painter.setPen(theme(ThemeRole::TextPrimary));
        painter.drawText(flag.adjusted(5, 0, -3, 0), Qt::AlignVCenter | Qt::AlignLeft, elided(painter.fontMetrics(), label, width - 8));
    }
    painter.setClipping(false);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(playlistGridLineColor(190));
    painter.drawLine(0, rect.bottom(), rect.right(), rect.bottom());
    painter.restore();
}

void PlaylistPreviewCanvas::drawGrid(QPainter& painter, const QRect& rect, int hscroll, int vscroll) const {
    const auto* current = arrangement();
    if (!current) {
        return;
    }
    painter.fillRect(rect, playlistGridBandColor(false));
    const int ppq = std::max<int>(1, preview_ ? preview_->ppq : 96);
    const int defaultBarTicks = signatureBarTicks(ppq, preview_ ? preview_->time_sig_numerator : 4, preview_ ? preview_->time_sig_denominator : 4);
    const int visibleLeftTick = std::max(0, static_cast<int>(hscroll / std::max(kMinHorizontalZoom, pixels_per_tick_)) - defaultBarTicks);
    const int visibleRightTick = visibleLeftTick + static_cast<int>(rect.width() / std::max(kMinHorizontalZoom, pixels_per_tick_)) + defaultBarTicks * 2;
    const auto segments = signatureSegments(*preview_, *current, static_cast<std::uint32_t>(std::max(visibleRightTick, static_cast<int>(current->duration_ticks))));
    for (const auto& segment : segments) {
        const int barTicks = signatureBarTicks(ppq, segment.numerator, segment.denominator);
        const int firstBar = std::max(0, (visibleLeftTick - static_cast<int>(segment.start)) / barTicks);
        const int maxBar = std::max(firstBar + 1, (static_cast<int>(std::min<std::uint32_t>(segment.end, static_cast<std::uint32_t>(std::max(visibleRightTick, 0)))) - static_cast<int>(segment.start)) / barTicks + 2);
        for (int bar = firstBar; bar <= maxBar; ++bar) {
            const auto barTick = static_cast<std::uint32_t>(segment.start + static_cast<std::uint32_t>(bar * barTicks));
            if (barTick >= segment.end) {
                break;
            }
            const auto nextTick = std::min<std::uint32_t>(segment.end, barTick + static_cast<std::uint32_t>(barTicks));
            const int left = std::max(rect.left(), tickToX(barTick, hscroll));
            const int right = std::min(rect.right() + 1, tickToX(nextTick, hscroll));
            if (right <= left) {
                continue;
            }
            const bool shaded = ((segment.start_bar + bar) / 4) % 2 == 1;
            painter.fillRect(QRect(left, rect.top(), right - left, rect.height()), playlistGridBandColor(shaded));
        }
    }

    const int stride = rowStride();
    const int firstTrack = std::max(0, vscroll / stride);
    const int visibleRows = rect.height() / stride + 3;
    const int lastTrack = std::min<int>(current->tracks.size(), firstTrack + visibleRows);
    const QPen rowSeparator(playlistGridLineColor(105), 1.0);
    for (int index = firstTrack; index < lastTrack; ++index) {
        const int y = kRulerHeight + index * stride - vscroll;
        painter.setPen(rowSeparator);
        painter.drawLine(rect.left(), y + trackHeight(), rect.right(), y + trackHeight());
    }
    const QColor barLine = playlistGridLineColor(170);
    const QColor beatLine = playlistGridLineColor(72);
    const QColor snapLine = playlistGridLineColor(30);
    for (const auto& segment : segments) {
        const int beatTicks = signatureBeatTicks(ppq, segment.denominator);
        const int barTicks = signatureBarTicks(ppq, segment.numerator, segment.denominator);
        const int firstBar = std::max(0, (visibleLeftTick - static_cast<int>(segment.start)) / barTicks);
        const int maxBar = std::max(firstBar + 1, (static_cast<int>(std::min<std::uint32_t>(segment.end, static_cast<std::uint32_t>(std::max(visibleRightTick, 0)))) - static_cast<int>(segment.start)) / barTicks + 2);
        for (int bar = firstBar; bar <= maxBar; ++bar) {
            const auto barTick = static_cast<std::uint32_t>(segment.start + static_cast<std::uint32_t>(bar * barTicks));
            if (barTick >= segment.end) {
                break;
            }
            const int barX = tickToX(barTick, hscroll);
            if (barX >= rect.left() && barX <= rect.right()) {
                painter.setPen(QPen(barLine, 1.0));
                painter.drawLine(barX, rect.top(), barX, rect.bottom());
            }
            if (pixels_per_tick_ * beatTicks > 9.0) {
                painter.setPen(QPen(beatLine, 1.0));
                for (int beat = 1; beat < segment.numerator; ++beat) {
                    const auto beatTick = static_cast<std::uint32_t>(barTick + static_cast<std::uint32_t>(beat * beatTicks));
                    if (beatTick >= segment.end) {
                        break;
                    }
                    const int beatX = tickToX(beatTick, hscroll);
                    if (beatX >= rect.left() && beatX <= rect.right()) {
                        painter.drawLine(beatX, rect.top(), beatX, rect.bottom());
                    }
                }
            }
            const int snapTicks = std::max(1, beatTicks / 4);
            if (pixels_per_tick_ * snapTicks > 9.0) {
                painter.setPen(QPen(snapLine, 1.0));
                for (int snap = 1; snap < segment.numerator * 4; ++snap) {
                    if (snap % 4 == 0) {
                        continue;
                    }
                    const auto snapTick = static_cast<std::uint32_t>(barTick + static_cast<std::uint32_t>(snap * snapTicks));
                    if (snapTick >= segment.end) {
                        break;
                    }
                    const int snapX = tickToX(snapTick, hscroll);
                    if (snapX >= rect.left() && snapX <= rect.right()) {
                        painter.drawLine(snapX, rect.top(), snapX, rect.bottom());
                    }
                }
            }
        }
    }
}

void PlaylistPreviewCanvas::drawMarkers(QPainter& painter, const QRect& rect, int hscroll) const {
    const auto* current = arrangement();
    if (!current) {
        return;
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
    for (const auto& marker : current->time_markers) {
        const int x = tickToX(marker.position_ticks, hscroll);
        if (openingSignatureMarker(marker) || x < rect.left() || x > rect.right()) {
            continue;
        }
        const QColor color = marker.signature ? mixColor(theme(ThemeRole::AccentBlue), theme(ThemeRole::TextSecondary), 0.28) : theme(ThemeRole::AccentBlue);
        painter.setPen(QPen(QColor(color.red(), color.green(), color.blue(), marker.signature ? 96 : 128), marker.signature ? 1.2 : 1.0));
        painter.drawLine(x, rect.top(), x, rect.bottom());
    }
}

void PlaylistPreviewCanvas::drawTrackHeader(QPainter& painter, const flp::PlaylistArrangement& arrangement, int trackIndex, int rowY) const {
    if (trackIndex < 0 || trackIndex >= static_cast<int>(arrangement.tracks.size())) {
        return;
    }
    const auto& track = arrangement.tracks[static_cast<std::size_t>(trackIndex)];
    const int height = trackHeight();
    const QRect row(0, rowY, kTrackHeaderWidth, height);
    const bool hasContent = !track.clips.empty();
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.fillRect(row, themeMix(ThemeRole::PlaylistTrackHeader, ThemeRole::Background, 0.12));
    // Color stripe identifies the track the way FL Studio's track color does
    if (hasPlaylistTrackColor(track)) {
        QColor stripe = normalizedContentColor(playlistTrackColor(track));
        if (!track.enabled) {
            stripe = mixColor(stripe, theme(ThemeRole::TextMuted), 0.6);
        }
        painter.fillRect(QRect(0, rowY + 1, 3, height - 1), stripe);
    }

    QFont numberFont = painter.font();
    numberFont.setPointSizeF(std::max(6.5, numberFont.pointSizeF() - 1.0));
    painter.setFont(numberFont);
    painter.setPen(hasContent ? theme(ThemeRole::TextSecondary) : theme(ThemeRole::TextMuted));
    painter.drawText(QRect(6, rowY, 26, height), Qt::AlignRight | Qt::AlignVCenter, QString::number(track.index + 1));

    // Default "Track N" names repeat the number; unnamed tracks borrow their dominant clip name instead
    auto title = playlistTrackTitle(track);
    bool derived = false;
    if (isDefaultPlaylistTrackName(title)) {
        const auto dominant = dominantClipName(track);
        derived = true;
        title = dominant.isEmpty() ? title : dominant;
    }
    if (!title.isEmpty()) {
        QFont nameFont = painter.font();
        nameFont.setPointSizeF(nameFont.pointSizeF() + (derived ? 0.5 : 1.0));
        painter.setFont(nameFont);
        const bool placeholder = isDefaultPlaylistTrackName(title);
        painter.setPen(!track.enabled || placeholder ? theme(ThemeRole::TextMuted) : derived ? theme(ThemeRole::TextSecondary) : theme(ThemeRole::TextPrimary));
        const QRect nameRect(40, rowY, kTrackHeaderWidth - 40 - 22, height);
        painter.drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter, elided(painter.fontMetrics(), title, nameRect.width()));
    }
    // Track LED, as in FL: lit when the track plays, a ring when muted
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (track.enabled) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(theme(ThemeRole::Accent));
    } else {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(theme(ThemeRole::TextMuted), 1.2));
    }
    painter.drawEllipse(QPointF(kTrackHeaderWidth - 13.0, rowY + height * 0.5), 3.5, 3.5);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(playlistGridLineColor(105));
    painter.drawLine(0, rowY + height, kTrackHeaderWidth, rowY + height);
    painter.setPen(playlistGridLineColor(190));
    painter.drawLine(row.right(), row.top(), row.right(), row.bottom() + 1);
    painter.restore();
}

void PlaylistPreviewCanvas::drawTrack(QPainter& painter, const flp::PlaylistTrack& track, int trackIndex, int rowY, int hscroll, const QRect& exposedRect) const {
    const int height = trackHeight();
    const QRect body(kTrackHeaderWidth, rowY, viewport()->width() - kTrackHeaderWidth, height);
    const QRect exposedBody = body.intersected(exposedRect).adjusted(-3, 0, 3, 0);
    if (exposedBody.isEmpty()) {
        return;
    }

    const int visibleLeft = hscroll + exposedBody.left() - kTrackHeaderWidth;
    const int visibleRight = hscroll + exposedBody.right() - kTrackHeaderWidth;
    const auto* index = renderIndexForTrack(trackIndex);
    std::size_t firstClip = 0;
    std::size_t lastClip = track.clips.size();
    if (index && index->clip_start_ticks.size() == track.clips.size() && index->prefix_end_ticks.size() == track.clips.size()) {
        const double pixelsPerTick = std::max(kMinHorizontalZoom, pixels_per_tick_);
        const auto visibleStartTick = static_cast<std::uint32_t>(std::max(0.0, std::floor((static_cast<double>(visibleLeft) - 2.0) / pixelsPerTick)));
        const auto visibleEndTick = static_cast<std::uint32_t>(std::min<double>(std::numeric_limits<std::uint32_t>::max(),
                                                                               std::ceil((static_cast<double>(visibleRight) + 2.0) / pixelsPerTick)));
        const auto first = std::lower_bound(index->prefix_end_ticks.begin(), index->prefix_end_ticks.end(), visibleStartTick);
        if (first == index->prefix_end_ticks.end()) {
            painter.setPen(QPen(playlistGridLineColor(105), 1.0));
            painter.drawLine(kTrackHeaderWidth, rowY + height, viewport()->width(), rowY + height);
            return;
        }
        firstClip = static_cast<std::size_t>(std::distance(index->prefix_end_ticks.begin(), first));
        const auto last = std::upper_bound(index->clip_start_ticks.begin() + static_cast<std::ptrdiff_t>(firstClip),
                                           index->clip_start_ticks.end(),
                                           visibleEndTick);
        lastClip = static_cast<std::size_t>(std::distance(index->clip_start_ticks.begin(), last));
    }

    painter.save();
    if (!track.enabled) {
        painter.setOpacity(0.45);
    }
    for (std::size_t clipIndex = firstClip; clipIndex < lastClip; ++clipIndex) {
        const auto& clip = track.clips[clipIndex];
        const auto clipLeft = static_cast<int>(std::llround(static_cast<double>(clip.position_ticks) * pixels_per_tick_));
        const auto clipRight = static_cast<int>(std::llround(static_cast<double>(clip.position_ticks + clip.length_ticks) * pixels_per_tick_));
        if (clipRight < visibleLeft || clipLeft > visibleRight) {
            continue;
        }
        const QRectF rect = playlistClipRect(rowY, height, clipLeft, clipRight, hscroll);
        const auto clipStart = static_cast<qulonglong>(clip.position_ticks);
        const auto clipEnd = clipStart + static_cast<qulonglong>(clip.length_ticks);
        const bool connectsLeft = index ? index->clip_end_set.contains(static_cast<std::uint64_t>(clipStart)) : false;
        const bool connectsRight = index ? index->clip_start_set.contains(static_cast<std::uint64_t>(clipEnd)) : false;
        drawClip(painter, clip, rect, connectsLeft, connectsRight);
    }
    painter.restore();

    painter.setPen(QPen(playlistGridLineColor(105), 1.0));
    painter.drawLine(kTrackHeaderWidth, rowY + height, viewport()->width(), rowY + height);
}

void PlaylistPreviewCanvas::drawClip(QPainter& painter, const flp::PlaylistClip& clip, const QRectF& rect, bool connectsLeft, bool connectsRight) const {
    if (rect.right() < kTrackHeaderWidth || rect.left() > viewport()->width()) {
        return;
    }
    QColor color = clipColor(clip);
    if (comparison_mode_) {
        const auto diff = clip_diff_kinds_.find(clipVisualKey(clip));
        color = diff == clip_diff_kinds_.end() ? neutralDiffClipColor() : diffColor(diff->second);
    }
    const auto palette = contentPalette(color, playlistGridBandColor(false), clip.muted);
    const bool smallMode = rect.height() < kCompactClipHeight;
    const double headerHeight = smallMode ? rect.height() : std::min(15.0, rect.height());
    const qreal radius = smallMode ? 2.0 : 3.0;
    // Abutting clips share a square seam so continuous material reads as one block
    const qreal leftRadius = connectsLeft ? 0.0 : radius;
    const qreal rightRadius = connectsRight ? 0.0 : radius;
    const QRectF box = rect.adjusted(0.5, 0.5, -0.5, -0.5);
    const auto outline = roundedCornersPath(box, leftRadius, rightRadius, rightRadius, leftRadius);

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillPath(outline, smallMode ? palette.header : palette.body);
    if (!smallMode) {
        painter.save();
        painter.setClipPath(outline);
        painter.fillRect(QRectF(box.left(), box.top(), box.width(), headerHeight), palette.header);
        painter.restore();
    }

    if (rect.width() >= 2.0 && rect.height() > 5.0) {
        const QRectF interior = smallMode
                                    ? rect.adjusted(1.0, 1.0, -1.0, -1.0)
                                    : (clip.kind == flp::PlaylistClipKind::Automation
                                           ? QRectF(rect.left(), rect.top() + headerHeight, rect.width(), std::max(0.0, rect.height() - headerHeight))
                                           : QRectF(rect.left(), rect.top() + headerHeight + 2.0, rect.width(), std::max(0.0, rect.height() - headerHeight - 4.0)));
        const QColor tone = smallMode ? palette.headerContent : palette.content;
        painter.save();
        painter.setClipPath(outline);
        if (clip.kind == flp::PlaylistClipKind::Pattern) {
            drawPatternInterior(painter, clip, interior, tone);
        } else if (clip.kind == flp::PlaylistClipKind::Audio) {
            drawAudioInterior(painter, clip, interior, tone);
        } else if (clip.kind == flp::PlaylistClipKind::Automation) {
            drawAutomationInterior(painter, clip, interior, tone, hover_clip_ == &clip);
        }
        painter.restore();
    }

    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(palette.border, 1.0));
    painter.drawPath(outline);

    if (rect.width() > 24.0) {
        const auto label = text(clip.name).isEmpty() ? kindLabel(clip.kind) : text(clip.name);
        QFont labelFont = painter.font();
        labelFont.setWeight(QFont::DemiBold);
        labelFont.setPointSizeF(std::max(7.0, labelFont.pointSizeF() - 0.5));
        painter.setFont(labelFont);
        painter.setPen(palette.headerText);
        const QRectF labelRect(rect.left() + 5.0, rect.top(), std::max(0.0, rect.width() - 10.0), smallMode ? std::min(rect.height(), 15.0) : headerHeight);
        painter.drawText(labelRect, Qt::AlignVCenter | Qt::AlignLeft, elided(painter.fontMetrics(), label, static_cast<int>(labelRect.width())));
    }
    painter.restore();
}

void PlaylistPreviewCanvas::drawPatternInterior(QPainter& painter,
                                                const flp::PlaylistClip& clip,
                                                const QRectF& rect,
                                                const QColor& tone) const {
    const auto* source = pattern(clip.source_id);
    if (!source || source->notes.empty() || rect.width() < 8.0 || rect.height() < 4.0) {
        return;
    }
    const auto* renderIndex = renderIndexForPattern(clip.source_id);
    if (!renderIndex || renderIndex->notes.empty()) {
        return;
    }
    const QColor noteFill = tone;
    // kMaxDrawnNotesPerClip stops paint freeze on dense patterns - fallback to heatmap instead
    if (rect.width() < 92.0 || renderIndex->notes.size() > static_cast<std::size_t>(kMaxDrawnNotesPerClip)) {
        const int columns = std::clamp(static_cast<int>(std::ceil(rect.width())), 12, 640);
        const int lanes = std::clamp(static_cast<int>(std::ceil(rect.height() / 2.0)), 5, 28);
        const auto densityKey = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(columns)) << 32)
                                | static_cast<std::uint32_t>(lanes);
        auto densityIt = renderIndex->density_cache.find(densityKey);
        if (densityIt == renderIndex->density_cache.end()) {
            // 64 cap - every zoom level generates a new density grid, don't leak memory infinitely
            if (renderIndex->density_cache.size() > 64) {
                renderIndex->density_cache.clear();
            }
            std::vector<int> density(static_cast<std::size_t>(columns * lanes), 0);
            const auto maxProcessed = static_cast<std::size_t>(30000);
            const auto stride = std::max<std::size_t>(1, renderIndex->notes.size() / maxProcessed);
            for (std::size_t index = 0; index < renderIndex->notes.size(); index += stride) {
                const auto& note = renderIndex->notes[index];
                const int column = std::clamp(static_cast<int>(std::floor(note.start_ratio * static_cast<double>(columns))), 0, columns - 1);
                const int lane = std::clamp(lanes - 1 - static_cast<int>(std::floor(std::clamp(note.pitch_ratio, 0.0, 0.9999) * static_cast<double>(lanes))), 0, lanes - 1);
                ++density[static_cast<std::size_t>(lane * columns + column)];
            }
            densityIt = renderIndex->density_cache.emplace(densityKey, std::move(density)).first;
        }
        const auto& density = densityIt->second;

        painter.setPen(Qt::NoPen);
        const double cellW = rect.width() / static_cast<double>(columns);
        const double cellH = rect.height() / static_cast<double>(lanes);
        for (int lane = 0; lane < lanes; ++lane) {
            for (int column = 0; column < columns; ++column) {
                const int count = density[static_cast<std::size_t>(lane * columns + column)];
                if (count <= 0) {
                    continue;
                }
                const int alpha = std::clamp(110 + count * 28, 140, 235);
                painter.setBrush(QColor(noteFill.red(), noteFill.green(), noteFill.blue(), alpha));
                const double x = rect.left() + static_cast<double>(column) * cellW;
                const double y = rect.top() + static_cast<double>(lane) * cellH + std::max(0.0, (cellH - 2.0) * 0.5);
                painter.drawRect(QRectF(x, y, std::max(1.0, cellW * 0.74), std::max(1.4, std::min(3.0, cellH))));
            }
        }
        return;
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(noteFill);
    for (const auto& note : renderIndex->notes) {
        const double x = rect.left() + rect.width() * note.start_ratio;
        const double w = std::max(1.8, rect.width() * note.width_ratio);
        const double y = rect.bottom() - note.pitch_ratio * rect.height();
        painter.drawRect(QRectF(x, y - 1.0, w, 2.0));
    }
}

void PlaylistPreviewCanvas::invalidateWaveformTiles(const QString& waveformId) const {
    if (waveformId.isEmpty()) {
        waveform_tile_cache_.clear();
        waveform_tile_cache_bytes_ = 0;
        return;
    }
    const QString prefix = waveformId + QLatin1Char('|');
    for (auto it = waveform_tile_cache_.begin(); it != waveform_tile_cache_.end();) {
        if (it.key().startsWith(prefix)) {
            waveform_tile_cache_bytes_ -= it->bytes;
            it = waveform_tile_cache_.erase(it);
        } else {
            ++it;
        }
    }
}

const QPixmap* PlaylistPreviewCanvas::cachedWaveformTile(const SampleWaveform& waveform,
                                                         const QString& waveformId,
                                                         const flp::PlaylistClip& clip,
                                                         const flp::PlaylistChannel* clipChannel,
                                                         const QRectF& rect,
                                                         const QRectF& visibleRect,
                                                         double deviceScale,
                                                         const QColor& tint) const {
    constexpr int kMaxTileHeight = 512;
    constexpr int kMaxTileEntries = 1024;
    constexpr qint64 kMaxTileBytes = 64ll * 1024 * 1024;
    if (visibleRect.width() <= 0.0) {
        return nullptr;
    }
    // tile covers only the visible portion — 1 device pixel per column, full resolution at any zoom
    const int tileWidth = std::max(1, static_cast<int>(std::lround(visibleRect.width() * deviceScale)));
    const int tileHeight = static_cast<int>(std::lround(std::min(static_cast<double>(kMaxTileHeight), rect.height() * deviceScale)));
    if (tileHeight < 2) {
        return nullptr;
    }
    const double sampleDurationMs = std::isfinite(waveform.duration_ms) && waveform.duration_ms > 0.001
                                        ? static_cast<double>(waveform.duration_ms)
                                        : 0.0;
    const auto [clipSourceBeginRatio, clipSourceEndRatio] = flp::playlist_audio_clip_source_range(clip, clipChannel, sampleDurationMs);
    const bool reverse = clipChannel && clipChannel->reverse;
    const double clipGain = std::clamp(std::isfinite(clip.gain) ? static_cast<double>(clip.gain) : 1.0, 0.0, 8.0);
    // map visible portion to source-space range
    const double clipSourceSpan = std::max(0.0001, clipSourceEndRatio - clipSourceBeginRatio);
    const double visBeginRatio = std::clamp((visibleRect.left() - rect.left()) / std::max(0.0001, rect.width()), 0.0, 1.0);
    const double visEndRatio = std::clamp((visibleRect.right() - rect.left()) / std::max(0.0001, rect.width()), 0.0, 1.0);
    const double visSourceBegin = reverse ? clipSourceBeginRatio + (1.0 - visEndRatio) * clipSourceSpan
                                          : clipSourceBeginRatio + visBeginRatio * clipSourceSpan;
    const double visSourceEnd = reverse ? clipSourceBeginRatio + (1.0 - visBeginRatio) * clipSourceSpan
                                        : clipSourceBeginRatio + visEndRatio * clipSourceSpan;
    const QString key = waveformId + QLatin1Char('|') + QString::number(tileWidth) + QLatin1Char('x') + QString::number(tileHeight)
                        + QLatin1Char('|') + QString::number(static_cast<int>(std::lround(clipGain * 64.0)))
                        + QLatin1Char('|') + QLatin1Char(clip.muted ? 'm' : 'a') + QLatin1Char(reverse ? 'r' : 'f')
                        + QLatin1Char('|') + QString::number(tint.rgba(), 16)
                        + QLatin1Char('|') + QString::number(static_cast<qint64>(std::llround(visSourceBegin * 100000.0)))
                        + QLatin1Char(':') + QString::number(static_cast<qint64>(std::llround(visSourceEnd * 100000.0)));
    ++waveform_tile_use_counter_;
    if (auto it = waveform_tile_cache_.find(key); it != waveform_tile_cache_.end()) {
        it->last_used = waveform_tile_use_counter_;
        return &it->pixmap;
    }

    const double peakCount = static_cast<double>(waveform.peaks.size());
    const double sourceBegin = std::clamp(visSourceBegin, 0.0, 1.0) * peakCount;
    const double sourceEnd = std::max(sourceBegin + 0.0001, std::clamp(visSourceEnd, 0.0, 1.0) * peakCount);
    auto columnsData = resampleWaveformColumns(waveform, tileWidth, sourceBegin, sourceEnd);
    if (reverse) {
        std::reverse(columnsData.begin(), columnsData.end());
    }
    double minBrightness = 1.0;
    double maxBrightness = 0.0;
    for (const auto& columnData : columnsData) {
        if (columnData.peak > 0.0002 || columnData.rms > 0.0002) {
            minBrightness = std::min(minBrightness, static_cast<double>(columnData.brightness));
            maxBrightness = std::max(maxBrightness, static_cast<double>(columnData.brightness));
        }
    }
    const double brightnessRange = std::max(0.0001, maxBrightness - minBrightness);
    const double normalizer = std::max(0.0001, static_cast<double>(waveform.display_normalizer));

    QImage image(tileWidth, tileHeight, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter tilePainter(&image);
    tilePainter.setRenderHint(QPainter::Antialiasing, true);
    tilePainter.setPen(Qt::NoPen);
    const double center = static_cast<double>(tileHeight) * 0.5;
    const int peakAlpha = clip.muted ? 66 : 120;
    const int coreAlpha = clip.muted ? 124 : 220;

    // smooth filled paths instead of jagged 1px rectangles — FL-style waveform
    QPainterPath peakPath;
    QPainterPath corePath;
    bool peakStarted = false;
    bool coreStarted = false;
    for (int column = 0; column < tileWidth; ++column) {
        const auto& columnData = columnsData[static_cast<std::size_t>(column)];
        const double peakHalf = std::max(0.6, displayWaveformAmplitude(columnData.peak * clipGain, normalizer) * tileHeight * 0.46);
        const double coreHalf = std::clamp(displayWaveformAmplitude(columnData.rms * clipGain, normalizer) * tileHeight * 0.46, 0.4, peakHalf);
        if (!peakStarted) {
            peakPath.moveTo(column, center - peakHalf);
            corePath.moveTo(column, center - coreHalf);
            peakStarted = true;
            coreStarted = true;
        } else {
            peakPath.lineTo(column, center - peakHalf);
            corePath.lineTo(column, center - coreHalf);
        }
    }
    // mirror back along bottom for filled envelope
    for (int column = tileWidth - 1; column >= 0; --column) {
        const auto& columnData = columnsData[static_cast<std::size_t>(column)];
        const double peakHalf = std::max(0.6, displayWaveformAmplitude(columnData.peak * clipGain, normalizer) * tileHeight * 0.46);
        const double coreHalf = std::clamp(displayWaveformAmplitude(columnData.rms * clipGain, normalizer) * tileHeight * 0.46, 0.4, peakHalf);
        peakPath.lineTo(column, center + peakHalf);
        corePath.lineTo(column, center + coreHalf);
    }
    peakPath.closeSubpath();
    corePath.closeSubpath();

    // single color from average brightness — smooth, consistent, FL-like
    const double avgBrightness = waveform.average_brightness;
    Q_UNUSED(avgBrightness);
    QColor peakColor = tint;
    peakColor.setAlpha(peakAlpha);
    tilePainter.fillPath(peakPath, peakColor);
    QColor coreColor = peakColor.lighter(116);
    coreColor.setAlpha(coreAlpha);
    tilePainter.fillPath(corePath, coreColor);
    tilePainter.end();

    while ((waveform_tile_cache_.size() >= kMaxTileEntries || waveform_tile_cache_bytes_ > kMaxTileBytes) && !waveform_tile_cache_.isEmpty()) {
        auto victim = waveform_tile_cache_.begin();
        for (auto it = waveform_tile_cache_.begin(); it != waveform_tile_cache_.end(); ++it) {
            if (it->last_used < victim->last_used) {
                victim = it;
            }
        }
        waveform_tile_cache_bytes_ -= victim->bytes;
        waveform_tile_cache_.erase(victim);
    }
    const qint64 tileBytes = static_cast<qint64>(tileWidth) * tileHeight * 4;
    const auto inserted = waveform_tile_cache_.insert(key, WaveformTileEntry{QPixmap::fromImage(std::move(image)), waveform_tile_use_counter_, tileBytes});
    waveform_tile_cache_bytes_ += tileBytes;
    return &inserted->pixmap;
}

void PlaylistPreviewCanvas::drawAudioInterior(QPainter& painter,
                                              const flp::PlaylistClip& clip,
                                              const QRectF& rect,
                                              const QColor& tone) const {
    const auto path = text(clip.resolved_sample_path.empty() ? clip.sample_path : clip.resolved_sample_path);
    const auto waveformId = QStringLiteral("sample:%1").arg(path);
    const SampleWaveform* waveform = preview_controller_ ? preview_controller_->sampleWaveformDetail(waveformId) : nullptr;
    const auto baseColor = tone;
    const QColor waveBase = baseColor;
    const QColor waveFill(waveBase.red(), waveBase.green(), waveBase.blue(), clip.muted ? 116 : 188);
    const QColor waveLine(std::min(255, waveFill.red() + 14), std::min(255, waveFill.green() + 14), std::min(255, waveFill.blue() + 12), clip.muted ? 122 : 188);
    if (waveform && !waveform->isEmpty()) {
        const QRectF viewportRect(kTrackHeaderWidth,
                                  0.0,
                                  std::max(0, viewport()->width() - kTrackHeaderWidth),
                                  viewport()->height());
        const QRectF visibleRect = rect.intersected(viewportRect);
        if (visibleRect.width() < 0.8 || visibleRect.height() < 2.0 || rect.width() <= 0.0) {
            return;
        }
        const double deviceScale = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
        if (const QPixmap* tile = cachedWaveformTile(*waveform, waveformId, clip, channel(clip.source_id), rect, visibleRect, deviceScale, tone)) {
            // 1:1 blit — tile is already at device resolution for the visible portion
            painter.save();
            painter.setClipRect(visibleRect.adjusted(-0.5, -0.5, 0.5, 0.5));
            painter.drawPixmap(QRectF(visibleRect.left(), rect.top(), visibleRect.width(), rect.height()),
                               *tile, QRectF(0, 0, tile->width(), tile->height()));
            painter.restore();
            return;
        }
        // fallback: direct draw matching tile rendering (smooth paths + AA)
        const int columns = std::max(2, static_cast<int>(std::lround(visibleRect.width() * deviceScale)));
        const auto* clipChannel = channel(clip.source_id);
        const double sampleDurationMs = std::isfinite(waveform->duration_ms) && waveform->duration_ms > 0.001
                                            ? static_cast<double>(waveform->duration_ms)
                                            : 0.0;
        const auto [clipSourceBegin, clipSourceEnd] = flp::playlist_audio_clip_source_range(clip, clipChannel, sampleDurationMs);
        const double clipSourceSpan = std::max(0.0001, clipSourceEnd - clipSourceBegin);
        const double visBeginRatio = std::clamp((visibleRect.left() - rect.left()) / std::max(0.0001, rect.width()), 0.0, 1.0);
        const double visEndRatio = std::clamp((visibleRect.right() - rect.left()) / std::max(0.0001, rect.width()), 0.0, 1.0);
        const bool reverse = clipChannel && clipChannel->reverse;
        const double visSourceBegin = reverse ? clipSourceBegin + (1.0 - visEndRatio) * clipSourceSpan
                                              : clipSourceBegin + visBeginRatio * clipSourceSpan;
        const double visSourceEnd = reverse ? clipSourceBegin + (1.0 - visBeginRatio) * clipSourceSpan
                                            : clipSourceBegin + visEndRatio * clipSourceSpan;
        const double peakCount = static_cast<double>(waveform->peaks.size());
        const double sourceBegin = std::clamp(visSourceBegin, 0.0, 1.0) * peakCount;
        const double sourceEnd = std::max(sourceBegin + 0.0001, std::clamp(visSourceEnd, 0.0, 1.0) * peakCount);
        auto columnsData = resampleWaveformColumns(*waveform, columns, sourceBegin, sourceEnd);
        if (reverse) {
            std::reverse(columnsData.begin(), columnsData.end());
        }
        const double normalizer = std::max(0.0001, static_cast<double>(waveform->display_normalizer));
        const double clipGain = std::clamp(std::isfinite(clip.gain) ? static_cast<double>(clip.gain) : 1.0, 0.0, 8.0);
        const double center = rect.center().y();
        const double columnStep = visibleRect.width() / static_cast<double>(std::max(1, columns));
        const int peakAlpha = clip.muted ? 112 : 202;
        const int coreAlpha = clip.muted ? 124 : 220;
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setClipRect(visibleRect.adjusted(-1, -1, 1, 1));

        // smooth filled paths — same approach as tile rendering
        QPainterPath peakPath;
        QPainterPath corePath;
        for (int column = 0; column < columns; ++column) {
            const auto& columnData = columnsData[static_cast<std::size_t>(column)];
            const double peakHalf = displayWaveformAmplitude(columnData.peak * clipGain, normalizer) * rect.height() * 0.46;
            const double coreHalf = std::clamp(displayWaveformAmplitude(columnData.rms * clipGain, normalizer) * rect.height() * 0.46, 0.4, peakHalf);
            const double x = visibleRect.left() + static_cast<double>(column) * columnStep;
            if (column == 0) {
                peakPath.moveTo(x, center - peakHalf);
                corePath.moveTo(x, center - coreHalf);
            } else {
                peakPath.lineTo(x, center - peakHalf);
                corePath.lineTo(x, center - coreHalf);
            }
        }
        for (int column = columns - 1; column >= 0; --column) {
            const auto& columnData = columnsData[static_cast<std::size_t>(column)];
            const double peakHalf = displayWaveformAmplitude(columnData.peak * clipGain, normalizer) * rect.height() * 0.46;
            const double coreHalf = std::clamp(displayWaveformAmplitude(columnData.rms * clipGain, normalizer) * rect.height() * 0.46, 0.4, peakHalf);
            const double x = visibleRect.left() + static_cast<double>(column) * columnStep;
            peakPath.lineTo(x, center + peakHalf);
            corePath.lineTo(x, center + coreHalf);
        }
        peakPath.closeSubpath();
        corePath.closeSubpath();

        QColor peakColor = tone;
        peakColor.setAlpha(peakAlpha);
        painter.fillPath(peakPath, peakColor);
        QColor coreColor = peakColor.lighter(116);
        coreColor.setAlpha(coreAlpha);
        painter.fillPath(corePath, coreColor);
        painter.restore();
        return;
    }
    if (preview_controller_ && preview_controller_->isSampleWaveformPending(waveformId)) {
        drawSyntheticWaveform(painter, clip, rect, waveLine, 112);
        return;
    }
    drawSyntheticWaveform(painter, clip, rect, waveLine, 84);
}

void PlaylistPreviewCanvas::drawAutomationInterior(QPainter& painter,
                                                   const flp::PlaylistClip& clip,
                                                   const QRectF& rect,
                                                   const QColor& tone,
                                                   bool showPoints) const {
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QColor clipTone = tone;
    QColor areaColor = clipTone;
    areaColor.setAlpha(46);
    QColor curveColor = clipTone;
    const auto* points = &clip.automation_points;
    if (points->empty()) {
        if (const auto* source = channel(clip.source_id); source) {
            points = &source->automation_points;
        }
    }
    QPainterPath path;
    if (points->size() >= 2) {
        const double maxPosition = std::max(points->back().position, 0.0001);
        for (std::size_t index = 0; index < points->size(); ++index) {
            const auto& point = (*points)[index];
            const double x = rect.left() + rect.width() * std::clamp(point.position / maxPosition, 0.0, 1.0);
            const double y = rect.bottom() - rect.height() * std::clamp(point.value, 0.0, 1.0);
            if (index == 0) {
                path.moveTo(x, y);
            } else {
                const auto& previous = (*points)[index - 1];
                const double px = rect.left() + rect.width() * std::clamp(previous.position / maxPosition, 0.0, 1.0);
                const double py = rect.bottom() - rect.height() * std::clamp(previous.value, 0.0, 1.0);
                appendAutomationSegment(path, QPointF(px, py), QPointF(x, y), previous, rect.height());
            }
        }
        QPainterPath area = path;
        area.lineTo(rect.right(), rect.bottom());
        area.lineTo(rect.left(), rect.bottom());
        area.closeSubpath();
        painter.fillPath(area, areaColor);
        painter.setPen(QPen(curveColor, rect.height() < 18.0 ? 1.0 : 1.35));
        painter.drawPath(path);
        painter.setPen(Qt::NoPen);
        if (showPoints && rect.height() > 14.0) {
            const double radius = rect.height() > 30.0 ? 2.8 : 2.0;
            painter.setBrush(themeMix(ThemeRole::TableBase, ThemeRole::SelectionText, 0.18));
            painter.setPen(QPen(curveColor, 1.0));
            for (const auto& point : *points) {
                const double x = rect.left() + rect.width() * std::clamp(point.position / maxPosition, 0.0, 1.0);
                const double y = rect.bottom() - rect.height() * std::clamp(point.value, 0.0, 1.0);
                painter.drawEllipse(QPointF(x, y), radius, radius);
            }
        }
    } else {
        path.moveTo(rect.left(), rect.bottom() - rect.height() * 0.25);
        path.cubicTo(rect.left() + rect.width() * 0.28, rect.top(), rect.left() + rect.width() * 0.58, rect.bottom(), rect.right(), rect.top() + rect.height() * 0.36);
        QPainterPath area = path;
        area.lineTo(rect.right(), rect.bottom());
        area.lineTo(rect.left(), rect.bottom());
        area.closeSubpath();
        painter.fillPath(area, areaColor);
        painter.setPen(QPen(curveColor, rect.height() < 18.0 ? 1.0 : 1.35));
        painter.drawPath(path);
    }
    painter.setRenderHint(QPainter::Antialiasing, false);
}





// -=-=- MixerPreviewCanvas: horizontal strip of mixer tracks (routing wires, fx slots) -=-=-

MixerPreviewCanvas::MixerPreviewCanvas(QWidget* parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setAutoFillBackground(false);
    // full custom paint, skip bg erase on fast scroll
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent, true);
    viewport()->setAttribute(Qt::WA_NoSystemBackground, true);
    horizontalScrollBar()->setSingleStep(kMixerStripWidth / 2);
    horizontalScrollBar()->setPageStep(kMixerStripWidth * 5);
}

void MixerPreviewCanvas::setMixer(const flp::PlaylistPreview& preview) {
    mixer_ = preview.mixer;
    track_diff_kinds_.clear();
    mixer_source_path_ = preview.path;
    mixer_fl_version_ = preview.fl_version;
    mixer_fl_build_ = preview.fl_build;
    mixer_header_channel_count_ = preview.header_channel_count;
    mixer_ppq_ = preview.ppq == 0 ? 96 : preview.ppq;
    invalidateTrackCache();
    if (mixer_ && !mixer_->tracks.empty()) {
        selected_track_ = std::clamp(selected_track_, 0, static_cast<int>(mixer_->tracks.size()) - 1);
    } else {
        selected_track_ = 0;
    }
    updateScrollBars();
    viewport()->update();
}

void MixerPreviewCanvas::setComparison(const catalog::ProjectComparison& comparison) {
    auto merged = comparison.after.preview;
    for (const auto& diff : comparison.diff.mixer_tracks) {
        if (diff.kind != catalog::ProjectChangeKind::Removed || diff.before_index < 0) {
            continue;
        }
        const auto found = std::find_if(comparison.before.preview.mixer.tracks.begin(),
                                        comparison.before.preview.mixer.tracks.end(),
                                        [&diff](const flp::MixerTrack& track) { return track.index == diff.before_index; });
        if (found != comparison.before.preview.mixer.tracks.end()) {
            merged.mixer.tracks.push_back(*found);
        }
    }
    std::stable_sort(merged.mixer.tracks.begin(), merged.mixer.tracks.end(), [](const auto& left, const auto& right) {
        return left.index < right.index;
    });
    setMixer(merged);
    for (const auto& diff : comparison.diff.mixer_tracks) {
        const auto index = diff.after_index >= 0 ? diff.after_index : diff.before_index;
        if (index >= 0) {
            track_diff_kinds_[index] = diff.kind;
        }
    }
    invalidateTrackCache();
    viewport()->update();
}

void MixerPreviewCanvas::setEmptyMessage(const QString& message) {
    empty_message_ = message;
    viewport()->update();
}

void ChannelRackCanvas::setEmptyMessage(const QString& message) {
    empty_message_ = message;
    viewport()->update();
}

void MixerPreviewCanvas::clearMixer() {
    mixer_.reset();
    track_diff_kinds_.clear();
    mixer_source_path_.clear();
    mixer_fl_version_.clear();
    mixer_fl_build_.reset();
    mixer_header_channel_count_ = 0;
    mixer_ppq_ = 96;
    selected_track_ = 0;
    drag_track_ = -1;
    drag_effect_slot_ = -1;
    invalidateTrackCache();
    updateScrollBars();
    viewport()->update();
}

void MixerPreviewCanvas::refreshTheme() {
    invalidateTrackCache();
    viewport()->update();
}

const flp::MixerTrack* MixerPreviewCanvas::selectedTrack() const {
    if (!mixer_ || mixer_->tracks.empty()) {
        return nullptr;
    }
    const int index = std::clamp(selected_track_, 0, static_cast<int>(mixer_->tracks.size()) - 1);
    return &mixer_->tracks[static_cast<std::size_t>(index)];
}

int MixerPreviewCanvas::trackPositionForInsert(int insertIndex) const {
    if (!mixer_) {
        return -1;
    }
    for (std::size_t position = 0; position < mixer_->tracks.size(); ++position) {
        if (mixer_->tracks[position].index == insertIndex) {
            return static_cast<int>(position);
        }
    }
    return -1;
}

bool MixerPreviewCanvas::selectTrackByInsert(int insertIndex) {
    const int position = trackPositionForInsert(insertIndex);
    if (position < 0) {
        return false;
    }

    const bool changed = selected_track_ != position;
    selected_track_ = position;
    if (changed) {
        invalidateTrackCache();
    }
    const int rackWidth = std::min(kMixerRackWidth, std::max(0, viewport()->width() / 2));
    const int trackWidth = std::max(0, viewport()->width() - rackWidth);
    const int stride = kMixerStripWidth + kMixerStripGap;
    const int trackCenter = position * stride + kMixerStripWidth / 2;
    horizontalScrollBar()->setValue(std::clamp(trackCenter - trackWidth / 2,
                                               horizontalScrollBar()->minimum(),
                                               horizontalScrollBar()->maximum()));
    viewport()->update();
    return true;
}

int MixerPreviewCanvas::trackAt(const QPoint& position) const {
    if (!mixer_ || mixer_->tracks.empty()) {
        return -1;
    }
    const int rackWidth = std::min(kMixerRackWidth, std::max(0, viewport()->width() / 2));
    const int trackWidth = std::max(0, viewport()->width() - rackWidth);
    if (position.x() < 0 || position.x() >= trackWidth) {
        return -1;
    }
    const int x = position.x() + horizontalScrollBar()->value();
    const int stride = kMixerStripWidth + kMixerStripGap;
    const int index = x / stride;
    if (index < 0 || index >= static_cast<int>(mixer_->tracks.size())) {
        return -1;
    }
    return index;
}

const flp::MixerEffectSlot* MixerPreviewCanvas::effectAt(const QPoint& position) const {
    const auto* track = selectedTrack();
    if (!track) {
        return nullptr;
    }
    const int rackWidth = std::min(kMixerRackWidth, std::max(0, viewport()->width() / 2));
    const int trackWidth = std::max(0, viewport()->width() - rackWidth);
    if (position.x() < trackWidth || position.x() >= trackWidth + rackWidth) {
        return nullptr;
    }
    for (int slot = 0; slot < 10; ++slot) {
        const QRect slotRect(trackWidth + 13, kMixerSlotTop + slot * kMixerSlotHeight, rackWidth - 26, kMixerSlotHeight - 3);
        if (!slotRect.contains(position)) {
            continue;
        }
        const auto found = std::find_if(track->effects.begin(), track->effects.end(), [slot](const flp::MixerEffectSlot& effect) {
            return effect.index == slot;
        });
        return found == track->effects.end() ? nullptr : &*found;
    }
    return nullptr;
}

flp::PlaylistPreview MixerPreviewCanvas::exportPreview() const {
    flp::PlaylistPreview preview;
    preview.path = mixer_source_path_;
    preview.fl_version = mixer_fl_version_;
    preview.fl_build = mixer_fl_build_;
    preview.header_channel_count = mixer_header_channel_count_;
    preview.ppq = mixer_ppq_;
    if (mixer_) {
        preview.mixer = *mixer_;
    }
    return preview;
}

void MixerPreviewCanvas::saveTrackStateAs(const flp::MixerTrack& track) {
    const auto preview = exportPreview();
    const auto outputPath = saveFileName(this,
                                         QStringLiteral("Save mixer track state as"),
                                         QDir(previewDirectory(std::optional<flp::PlaylistPreview>(preview)))
                                             .filePath(safeFilePart(mixerTrackTitle(track), QStringLiteral("mixer_track")) + QStringLiteral(".fst")),
                                         QStringLiteral("FL Studio state files (*.fst)"),
                                         QStringLiteral("fst"));
    if (!outputPath.isEmpty() && !saveMixerTrackStateAs(preview, track, outputPath)) {
        showSaveFailure(this, QStringLiteral("mixer track state"));
    }
}

void MixerPreviewCanvas::saveEffectStateAs(const flp::MixerEffectSlot& effect) {
    const auto preview = exportPreview();
    const auto outputPath = saveFileName(this,
                                         QStringLiteral("Save plugin state as"),
                                         QDir(previewDirectory(std::optional<flp::PlaylistPreview>(preview)))
                                             .filePath(safeFilePart(mixerEffectLabel(effect), QStringLiteral("plugin_state")) + QStringLiteral(".fst")),
                                         QStringLiteral("FL Studio state files (*.fst)"),
                                         QStringLiteral("fst"));
    if (!outputPath.isEmpty() && !saveMixerEffectStateAs(preview, effect, outputPath)) {
        showSaveFailure(this, QStringLiteral("plugin state"));
    }
}

void MixerPreviewCanvas::updateScrollBars() {
    const int rackWidth = std::min(kMixerRackWidth, std::max(0, viewport()->width() / 2));
    const int trackWidth = std::max(0, viewport()->width() - rackWidth);
    const int totalWidth = mixer_ ? static_cast<int>(mixer_->tracks.size()) * (kMixerStripWidth + kMixerStripGap) : 0;
    horizontalScrollBar()->setPageStep(trackWidth);
    horizontalScrollBar()->setRange(0, std::max(0, totalWidth - trackWidth));
}

void MixerPreviewCanvas::invalidateTrackCache() {
    track_cache_.clear();
    track_cache_size_ = {};
    track_cache_dpr_ = 0.0;
    track_cache_selected_ = -1;
}

void MixerPreviewCanvas::drawCachedTrack(QPainter& painter, int index, const QRect& rect, bool selected) const {
    if (!mixer_ || index < 0 || index >= static_cast<int>(mixer_->tracks.size())) {
        return;
    }

    const QSize cacheSize(std::max(1, rect.width()), std::max(1, rect.height()));
    const qreal dpr = viewport()->devicePixelRatioF();
    if (track_cache_size_ != cacheSize || !qFuzzyCompare(track_cache_dpr_, dpr) || track_cache_selected_ != selected_track_) {
        // scroll hot path, cache styled strips
        track_cache_.clear();
        track_cache_size_ = cacheSize;
        track_cache_dpr_ = dpr;
        track_cache_selected_ = selected_track_;
    }

    if (index >= static_cast<int>(track_cache_.size())) {
        track_cache_.resize(static_cast<std::size_t>(index + 1));
    }
    auto& cached = track_cache_[static_cast<std::size_t>(index)];
    if (cached.isNull()) {
        const QSize physicalSize(std::max(1, static_cast<int>(std::ceil(cacheSize.width() * dpr))),
                                 std::max(1, static_cast<int>(std::ceil(cacheSize.height() * dpr))));
        QPixmap pixmap(physicalSize);
        pixmap.setDevicePixelRatio(dpr);
        pixmap.fill(Qt::transparent);

        QPainter cachePainter(&pixmap);
        cachePainter.setFont(painter.font());
        drawTrack(cachePainter, mixer_->tracks[static_cast<std::size_t>(index)], QRect(QPoint(), cacheSize), selected);
        cachePainter.end();
        cached = std::move(pixmap);
    }

    painter.drawPixmap(rect.topLeft(), cached);
}

void MixerPreviewCanvas::drawRoutingWires(QPainter& painter, const QRect& trackArea, const QRect& clipArea, int, int, int hscroll) const {
    if (!mixer_ || selected_track_ < 0 || selected_track_ >= static_cast<int>(mixer_->tracks.size())) {
        return;
    }

    struct Connection {
        int source = 0;
        int destination = 0;
        flp::MixerRoute route;
    };

    std::vector<Connection> connections;
    const auto& selected = mixer_->tracks[static_cast<std::size_t>(selected_track_)];
    for (const auto& route : selected.routes) {
        const int destinationPosition = trackPositionForInsert(route.destination_index);
        if (route.active && destinationPosition >= 0) {
            connections.push_back(Connection{selected_track_, destinationPosition, route});
        }
    }
    if (connections.empty()) {
        return;
    }

    const int stride = kMixerStripWidth + kMixerStripGap;
    auto centerX = [&](int index) {
        return static_cast<double>(index * stride - hscroll + kMixerStripWidth / 2);
    };
    // Farther destinations hang deeper, so the visible ends fan out instead of crossing
    std::sort(connections.begin(), connections.end(), [](const Connection& left, const Connection& right) {
        return std::abs(left.destination - left.source) < std::abs(right.destination - right.source);
    });
    const double controlY = static_cast<double>(trackArea.bottom() - kMixerRouteFromBottom);
    const double bottomLane = static_cast<double>(trackArea.bottom() + kMixerCableBelowBottom);
    const int count = static_cast<int>(connections.size());

    painter.save();
    painter.setClipRect(clipArea.intersected(trackArea).adjusted(0, 0, 0, -1));
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setBrush(Qt::NoBrush);
    const QPen casing(themeAlpha(ThemeRole::Background, 210), 4.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    const QPen core(theme(ThemeRole::Success), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    for (int rank = 0; rank < count; ++rank) {
        const auto& connection = connections[static_cast<std::size_t>(rank)];
        const double x1 = centerX(connection.source);
        const double x2 = centerX(connection.destination);
        if (std::abs(x2 - x1) < 2.0) {
            continue;
        }
        const QPointF start(x1, controlY + 5.0);
        const QPointF end(x2, controlY + kMixerSendKnobRadius);
        const double lane = bottomLane + std::min(rank, 4) * 6.0;
        // Controls straight below both ends make the cable hang; its lowest point lands on the lane
        const double handle = (lane - 0.125 * (start.y() + end.y())) / 0.75;
        QPainterPath path(start);
        path.cubicTo(QPointF(x1, handle), QPointF(x2, handle), end);
        painter.setPen(casing);
        painter.drawPath(path);
        painter.setPen(core);
        painter.drawPath(path);
    }
    painter.restore();
}

void MixerPreviewCanvas::drawTrack(QPainter& painter, const flp::MixerTrack& track, const QRect& rect, bool selected) const {
    // save/restore per strip + explicit NoBrush - missing either causes color bleed into adjacent strips
    painter.save();
    const bool customColor = hasMixerColor(track);
    const auto tones = contentPalette(mixerColor(track), theme(ThemeRole::TableBase), !track.enabled);
    // Strips wear their insert color like FL: a tinted body under a stronger header
    const QColor base = theme(ThemeRole::TableBase);
    QColor body = customColor ? mixColor(base, tones.header, 0.20) : base;
    QColor header = customColor ? mixColor(base, tones.header, 0.48) : mixColor(base, theme(ThemeRole::TextPrimary), 0.07);
    if (selected) {
        body = mixColor(body, theme(ThemeRole::TextPrimary), 0.07);
        header = mixColor(header, theme(ThemeRole::TextPrimary), 0.06);
    }
    painter.fillRect(rect, body);
    painter.fillRect(QRect(rect.left(), rect.top(), rect.width(), kMixerHeaderHeight), header);
    if (selected) {
        painter.fillRect(QRect(rect.left(), rect.top(), rect.width(), 2), theme(ThemeRole::Accent));
    }
    painter.setOpacity(track.enabled ? 1.0 : 0.6);

    auto baseFont = painter.font();
    auto smallFont = baseFont;
    smallFont.setPointSizeF(std::max(7.0, baseFont.pointSizeF() - 1.0));
    const bool lightHeader = header.lightnessF() > 0.62;
    QColor headerText = lightHeader ? QColor(18, 24, 28) : QColor(244, 247, 249);
    QColor headerMuted = headerText;
    headerMuted.setAlphaF(0.6);
    painter.setFont(smallFont);
    painter.setPen(headerMuted);
    painter.drawText(QRect(rect.left() + 6, rect.top() + 3, rect.width() - 12, 13), Qt::AlignLeft | Qt::AlignVCenter,
                     track.index == 0 ? QStringLiteral("M") : QString::number(track.index));
    auto nameFont = baseFont;
    nameFont.setWeight(selected ? QFont::DemiBold : QFont::Medium);
    painter.setFont(nameFont);
    painter.setPen(headerText);
    const QRect titleRect(rect.left() + 6, rect.top() + 14, rect.width() - 10, 16);
    painter.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter, elided(painter.fontMetrics(), track.index == 0 ? QStringLiteral("Master") : mixerTrackTitle(track), titleRect.width()));

    // Power LED and pan knob
    const double controlY = rect.top() + kMixerHeaderHeight + 21.0;
    painter.save();
    painter.setOpacity(1.0);
    drawMixerLed(painter, QPointF(rect.left() + 13.0, controlY), track.enabled, theme(ThemeRole::Success));
    painter.restore();
    const double pan = std::clamp(bipolarRatio(track.pan), -1.0, 1.0);
    drawMixerDotKnob(painter, QPointF(rect.right() - 21.0, controlY), 13.5, 0.5 + pan * 0.5, theme(ThemeRole::TextPrimary));

    // Bottom up, as in FL: route control, send plug, FX slots, polarity/swap with width, latency and record
    const double routeY = rect.bottom() - kMixerRouteFromBottom;
    const double plugY = routeY - 26.0;
    constexpr int kSlotRows = 4;
    constexpr int kSlotHeight = 13;
    const int slotsBottom = static_cast<int>(plugY) - 14;
    const int slotsTop = slotsBottom - kSlotRows * kSlotHeight;
    const double knobRowY = slotsTop - 22.0;
    const double statusY = knobRowY - 26.0;
    const int dbY = rect.top() + kMixerHeaderHeight + 40;
    const int faderTop = dbY + 24;
    const int faderBottom = std::max(faderTop + 60, static_cast<int>(statusY) - 16);

    painter.setFont(smallFont);
    painter.setPen(theme(ThemeRole::TextPrimary));
    painter.drawText(QRect(rect.left() + 4, dbY, rect.width() - 8, 16), Qt::AlignCenter, faderText(track.volume));

    // Fader: meter slot, tick ladders either side of the fader slot, the cap's groove marks the level
    const QRectF meter(rect.left() + 10.0, faderTop, 4.0, faderBottom - faderTop);
    drawRecessedSlot(painter, meter, body);
    const double slotX = rect.center().x() + 6.0;
    const QRectF slot(slotX - 3.5, faderTop, 7.0, faderBottom - faderTop);
    painter.setRenderHint(QPainter::Antialiasing, false);
    drawFaderLadder(painter, QRectF(slot.left() - 12.0, faderTop + 2.0, 9.0, slot.height() - 4.0), body);
    drawFaderLadder(painter, QRectF(slot.right() + 3.0, faderTop + 2.0, 9.0, slot.height() - 4.0), body);
    // The cap travels inside the slot, so its groove never leaves the ladder
    constexpr double kCapHeight = 30.0;
    const double gripOffset = kCapHeight * 0.40 + (kCapHeight * 0.60) / 2.0;
    const double travelTop = slot.top() + gripOffset - 4.0;
    const double travelBottom = slot.bottom() - (kCapHeight - gripOffset) + 4.0;
    const auto travelY = [&](double ratio) {
        return travelBottom - std::clamp(ratio, 0.0, 1.0) * (travelBottom - travelTop);
    };
    const double unityY = std::round(travelY(12800.0 / 16000.0));
    painter.fillRect(QRectF(slot.left() - 12.0, unityY, slot.width() + 24.0, 1.0), theme(ThemeRole::TextSecondary));
    drawRecessedSlot(painter, slot, body);
    const double levelY = travelY(track.volume / 16000.0);
    drawFaderHandle(painter, QRectF(slotX - 12.0, levelY - gripOffset, 24.0, kCapHeight), track.index == 0);

    // Latency clock and disk-record dot
    painter.setRenderHint(QPainter::Antialiasing, true);
    const bool latency = track.latency_samples && *track.latency_samples > 0;
    drawMixerIcon(painter, app_icons::Icon::Latency, QPointF(rect.left() + 18.0, statusY), 13.0, latency, theme(ThemeRole::Warning));
    const QPointF recordCenter(rect.right() - 18.0, statusY);
    if (track.disk_record_armed.value_or(false)) {
        drawGlow(painter, recordCenter, 10.0, theme(ThemeRole::Error));
        painter.setPen(Qt::NoPen);
        painter.setBrush(theme(ThemeRole::Error).lighter(115));
        painter.drawEllipse(recordCenter, 3.6, 3.6);
    } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(mixerIdleGlyph());
        painter.drawEllipse(recordCenter, 2.6, 2.6);
    }

    // Polarity and swap L/R beside the stereo separation knob
    drawMixerArrowsGlyph(painter, QPointF(rect.left() + 14.0, knobRowY - 7.0), true, track.polarity_reversed, theme(ThemeRole::Warning));
    drawMixerArrowsGlyph(painter, QPointF(rect.left() + 14.0, knobRowY + 8.0), false, track.swap_left_right, theme(ThemeRole::AccentBlue));
    const double separation = std::clamp(track.stereo_separation / 64.0, -1.0, 1.0);
    drawMixerArcKnob(painter, QPointF(rect.right() - 21.0, knobRowY), 10.5, 0.5 - separation * 0.5, true, theme(ThemeRole::TextSecondary));

    // FX slots: fixed rows like FL's, three names and an overflow line when crowded
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setFont(smallFont);
    const QColor slotFill = mixColor(body, QColor(0, 0, 0), body.lightnessF() > 0.55 ? 0.08 : 0.30);
    const int effectCount = static_cast<int>(track.effects.size());
    const int namedRows = effectCount > kSlotRows ? kSlotRows - 1 : effectCount;
    for (int row = 0; row < kSlotRows; ++row) {
        const QRect slotRow(rect.left() + 4, slotsTop + row * kSlotHeight, rect.width() - 8, kSlotHeight - 1);
        painter.fillRect(slotRow, slotFill);
        if (row < namedRows) {
            const auto& effect = track.effects[static_cast<std::size_t>(row)];
            painter.setPen(effect.enabled ? theme(ThemeRole::TextPrimary) : theme(ThemeRole::TextMuted));
            painter.drawText(slotRow.adjusted(5, 0, -3, 0), Qt::AlignLeft | Qt::AlignVCenter,
                             elided(painter.fontMetrics(), mixerEffectLabel(effect), slotRow.width() - 8));
        } else if (row == kSlotRows - 1 && effectCount > kSlotRows) {
            painter.setPen(theme(ThemeRole::TextMuted));
            painter.drawText(slotRow.adjusted(5, 0, -3, 0), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("+%1 more").arg(effectCount - namedRows));
        }
    }

    // As in FL: the selected insert shows its output arrow, each destination a send knob
    painter.setRenderHint(QPainter::Antialiasing, true);
    const flp::MixerRoute* routeFromSelected = nullptr;
    if (mixer_ && !selected && selected_track_ >= 0 && selected_track_ < static_cast<int>(mixer_->tracks.size())) {
        const auto& source = mixer_->tracks[static_cast<std::size_t>(selected_track_)];
        const auto found = std::find_if(source.routes.begin(), source.routes.end(), [&track](const flp::MixerRoute& route) {
            return route.active && route.destination_index == track.index;
        });
        if (found != source.routes.end()) {
            routeFromSelected = &*found;
        }
    }
    const bool hasOutput = std::any_of(track.routes.begin(), track.routes.end(), [](const flp::MixerRoute& route) {
        return route.active;
    });

    // Sidechain plug: lit at both ends of a sidechain from the selected insert
    const bool sidechainLit = selected ? std::any_of(track.routes.begin(), track.routes.end(), [](const flp::MixerRoute& route) {
        return route.active && route.sidechain;
    })
                                       : routeFromSelected && routeFromSelected->sidechain;
    drawMixerIcon(painter, app_icons::Icon::Sidechain, QPointF(rect.center().x(), plugY), 14.0, sidechainLit, theme(ThemeRole::Warning));

    const QPointF routeCenter(rect.center().x(), routeY);
    const QColor routeColor = theme(ThemeRole::Success);
    if (routeFromSelected) {
        const double level = routeFromSelected->level_known || routeFromSelected->level > 0
                                 ? std::clamp(static_cast<double>(routeFromSelected->level) / 12800.0, 0.0, 1.0)
                                 : 1.0;
        drawGlow(painter, routeCenter, kMixerSendKnobRadius + 7.0, routeColor, 0.6);
        drawMixerArcKnob(painter, routeCenter, kMixerSendKnobRadius - 1.5, level, false, routeColor);
    } else {
        const bool lit = selected && hasOutput;
        if (lit) {
            drawGlow(painter, routeCenter, 11.0, routeColor);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(lit ? routeColor.lighter(118) : mixerIdleGlyph());
        QPolygonF arrow;
        if (selected) {
            arrow << QPointF(routeCenter.x() - 5.0, routeCenter.y() - 3.0) << QPointF(routeCenter.x() + 5.0, routeCenter.y() - 3.0) << QPointF(routeCenter.x(), routeCenter.y() + 4.0);
        } else {
            arrow << QPointF(routeCenter.x() - 5.0, routeCenter.y() + 3.0) << QPointF(routeCenter.x() + 5.0, routeCenter.y() + 3.0) << QPointF(routeCenter.x(), routeCenter.y() - 4.0);
        }
        painter.drawPolygon(arrow);
    }
    painter.setRenderHint(QPainter::Antialiasing, false);

    painter.setOpacity(1.0);

    // Strip separator
    painter.fillRect(QRect(rect.right(), rect.top(), 1, rect.height()), theme(ThemeRole::Border));

    if (const auto diff = track_diff_kinds_.find(track.index); diff != track_diff_kinds_.end()) {
        const auto color = diffColor(diff->second);
        painter.fillRect(QRect(rect.left(), rect.top(), rect.width(), 3), color);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(color, 2.0, diff->second == catalog::ProjectChangeKind::Removed ? Qt::DashLine : Qt::SolidLine));
        painter.drawRect(rect.adjusted(1, 1, -2, -2));
        const QRect badge(rect.right() - 19, rect.top() + 6, 14, 14);
        painter.fillRect(badge, color);
        painter.setPen(QColor(10, 16, 20));
        painter.drawText(badge, Qt::AlignCenter, diffTag(diff->second));
    }
    painter.restore();
}

void MixerPreviewCanvas::drawEffectsRack(QPainter& painter, const QRect& rect) const {
    painter.save();
    painter.fillRect(rect, theme(ThemeRole::PlaylistTrackHeader));
    painter.fillRect(QRect(rect.left(), rect.top(), 1, rect.height()), theme(ThemeRole::Border));
    const auto* track = selectedTrack();
    const auto tones = contentPalette(track ? mixerColor(*track) : theme(ThemeRole::BorderStrong), theme(ThemeRole::TableBase), track && !track->enabled);
    painter.fillRect(QRect(rect.left() + 1, rect.top(), rect.width() - 1, 3), track && hasMixerColor(*track) ? tones.header : theme(ThemeRole::Accent));

    auto baseFont = painter.font();
    auto titleFont = baseFont;
    titleFont.setWeight(QFont::DemiBold);
    titleFont.setPointSizeF(baseFont.pointSizeF() + 2.0);
    painter.setFont(titleFont);
    painter.setPen(theme(ThemeRole::TextPrimary));
    const QRect titleRect(rect.left() + 14, rect.top() + 10, rect.width() - 28, 22);
    if (!track) {
        painter.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Mixer"));
        painter.setFont(baseFont);
        painter.setPen(theme(ThemeRole::TextSecondary));
        painter.drawText(rect.adjusted(14, 44, -14, -14), Qt::AlignTop | Qt::TextWordWrap, QStringLiteral("Load a project to inspect mixer inserts."));
        painter.restore();
        return;
    }
    const QString title = track->index == 0 ? QStringLiteral("Master") : QStringLiteral("%1  %2").arg(track->index).arg(mixerTrackTitle(*track));
    painter.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter, elided(painter.fontMetrics(), title, titleRect.width()));

    auto smallFont = baseFont;
    smallFont.setPointSizeF(std::max(7.0, baseFont.pointSizeF() - 0.5));
    painter.setFont(smallFont);
    painter.setPen(theme(ThemeRole::TextMuted));
    painter.drawText(QRect(rect.left() + 14, rect.top() + 34, rect.width() - 28, 16), Qt::AlignLeft | Qt::AlignVCenter,
                     QStringLiteral("In %1  \u00b7  Out %2  \u00b7  Latency %3").arg(mixerPortText(track->input), mixerPortText(track->output), latencyText(*track)));

    // State chips: filled when on, outlined when off
    struct Chip {
        QString label;
        bool on;
        QColor color;
    };
    const std::array<Chip, 5> chips{{
        {track->enabled ? QStringLiteral("On") : QStringLiteral("Muted"), track->enabled, theme(ThemeRole::Accent)},
        {QStringLiteral("FX"), track->effects_enabled, theme(ThemeRole::Accent)},
        {QStringLiteral("Polarity"), track->polarity_reversed, theme(ThemeRole::Warning)},
        {QStringLiteral("Swap L/R"), track->swap_left_right, theme(ThemeRole::Warning)},
        {QStringLiteral("Rec"), track->disk_record_armed.value_or(false), theme(ThemeRole::Error)},
    }};
    int chipX = rect.left() + 14;
    painter.setRenderHint(QPainter::Antialiasing, true);
    for (const auto& chip : chips) {
        const int width = painter.fontMetrics().horizontalAdvance(chip.label) + 14;
        const QRectF box(chipX + 0.5, rect.top() + 62.5, width - 1.0, 19.0);
        if (chip.on) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(mixColor(theme(ThemeRole::PlaylistTrackHeader), chip.color, 0.20));
            painter.drawRoundedRect(box, 3.0, 3.0);
        }
        painter.setPen(chip.on ? theme(ThemeRole::TextPrimary) : theme(ThemeRole::TextMuted));
        painter.drawText(box, Qt::AlignCenter, chip.label);
        chipX += width + 5;
    }

    // Stereo width as a centered bar with its value
    const QRect widthRow(rect.left() + 14, rect.top() + 94, rect.width() - 28, 18);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(theme(ThemeRole::TextSecondary));
    painter.drawText(widthRow, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Stereo width"));
    const QRect widthTrack(widthRow.left() + 96, widthRow.center().y() - 1, widthRow.width() - 96 - 46, 3);
    painter.fillRect(widthTrack, mixColor(theme(ThemeRole::TableBase), theme(ThemeRole::TextPrimary), 0.12));
    const double separation = std::clamp(track->stereo_separation / 64.0, -1.0, 1.0);
    const int widthCenter = widthTrack.center().x();
    const int widthEnd = widthCenter - static_cast<int>(std::lround(separation * widthTrack.width() * 0.5));
    painter.fillRect(QRect(std::min(widthCenter, widthEnd), widthTrack.top(), std::max(1, std::abs(widthEnd - widthCenter)), widthTrack.height()), theme(ThemeRole::TextSecondary));
    painter.fillRect(QRect(widthCenter, widthTrack.top() - 2, 1, widthTrack.height() + 4), theme(ThemeRole::TextMuted));
    painter.drawText(QRect(widthTrack.right() + 6, widthRow.top(), 40, widthRow.height()), Qt::AlignRight | Qt::AlignVCenter,
                     QStringLiteral("%1%").arg(static_cast<int>(std::lround(-separation * 100.0))));

    // Slots: loaded slots get a quiet card, empty slots stay a single line
    for (int slot = 0; slot < 10; ++slot) {
        const QRect slotRect(rect.left() + 13, kMixerSlotTop + slot * kMixerSlotHeight, rect.width() - 26, kMixerSlotHeight - 3);
        const auto found = std::find_if(track->effects.begin(), track->effects.end(), [slot](const flp::MixerEffectSlot& effect) {
            return effect.index == slot;
        });
        const bool loaded = found != track->effects.end();
        const auto* state = mixerSlotState(*track, slot);
        const bool slotEnabled = loaded ? found->enabled : (state ? state->enabled : true);
        const int mixLevel = loaded ? found->mix_level : (state ? state->mix_level : 12800);
        painter.setRenderHint(QPainter::Antialiasing, true);
        if (loaded) {
            painter.setPen(QPen(theme(ThemeRole::Border), 1.0));
            painter.setBrush(theme(ThemeRole::Glass));
            painter.drawRoundedRect(QRectF(slotRect).adjusted(0.5, 0.5, -0.5, -0.5), 3.0, 3.0);
        } else {
            painter.setPen(QPen(mixColor(theme(ThemeRole::Border), theme(ThemeRole::PlaylistTrackHeader), 0.3), 1.0));
            painter.drawLine(QPointF(slotRect.left() + 26, slotRect.bottom() + 1.5), QPointF(slotRect.right(), slotRect.bottom() + 1.5));
        }
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(theme(ThemeRole::TextMuted));
        painter.drawText(QRect(slotRect.left() + 4, slotRect.top(), 18, slotRect.height()), Qt::AlignRight | Qt::AlignVCenter, QString::number(slot + 1));
        if (!loaded) {
            continue;
        }
        painter.setRenderHint(QPainter::Antialiasing, true);
        if (slotEnabled) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(theme(ThemeRole::Accent));
        } else {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(theme(ThemeRole::TextMuted), 1.2));
        }
        painter.drawEllipse(QPointF(slotRect.left() + 32.0, slotRect.center().y() + 0.5), 3.0, 3.0);
        painter.setRenderHint(QPainter::Antialiasing, false);
        const QRect valueRect(slotRect.right() - 52, slotRect.top(), 44, slotRect.height());
        const QRect labelRect(slotRect.left() + 42, slotRect.top(), valueRect.left() - slotRect.left() - 46, slotRect.height());
        painter.setFont(baseFont);
        painter.setPen(slotEnabled ? theme(ThemeRole::TextPrimary) : theme(ThemeRole::TextMuted));
        painter.drawText(labelRect, Qt::AlignLeft | Qt::AlignVCenter, elided(painter.fontMetrics(), mixerEffectLabel(*found), labelRect.width()));
        painter.setFont(smallFont);
        painter.setPen(theme(ThemeRole::TextMuted));
        painter.drawText(valueRect, Qt::AlignRight | Qt::AlignVCenter, percentText(mixLevel));
    }

    const int routesTop = kMixerSlotTop + 10 * kMixerSlotHeight + 12;
    QStringList routeLabels;
    int sidechains = 0;
    for (const auto& route : track->routes) {
        if (route.active) {
            routeLabels << routeLabel(route, route.destination_index);
            if (route.sidechain) {
                ++sidechains;
            }
        }
    }
    painter.setFont(smallFont);
    painter.setPen(theme(ThemeRole::TextMuted));
    painter.drawText(QRect(rect.left() + 14, routesTop, rect.width() - 28, 16), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Routing"));
    painter.setFont(baseFont);
    painter.setPen(sidechains > 0 ? theme(ThemeRole::Warning) : theme(ThemeRole::TextSecondary));
    painter.drawText(QRect(rect.left() + 14, routesTop + 18, rect.width() - 28, 58), Qt::AlignTop | Qt::TextWordWrap,
                     routeLabels.empty() ? QStringLiteral("None") : routeLabels.join(QStringLiteral(", ")));
    painter.restore();
}





// -=-=- paint methods: mixer track strips, routing wires, effects rack -=-=-

void MixerPreviewCanvas::paintEvent(QPaintEvent* event) {
    QPainter painter(viewport());
    const QRect exposed = event ? event->rect() : viewport()->rect();
    painter.fillRect(exposed, themeMix(ThemeRole::Background, ThemeRole::Surface, 0.08));
    if (!mixer_ || mixer_->tracks.empty()) {
        painter.setPen(theme(ThemeRole::TextSecondary));
        painter.drawText(viewport()->rect().adjusted(24, 0, -24, 0), Qt::AlignCenter | Qt::TextWordWrap,
                         empty_message_.isEmpty() ? QStringLiteral("Select a project in the Catalog to inspect its mixer.") : empty_message_);
        return;
    }

    const int rackWidth = std::min(kMixerRackWidth, std::max(0, viewport()->width() / 2));
    const int trackWidth = std::max(0, viewport()->width() - rackWidth);
    const QRect trackArea(0, 0, trackWidth, viewport()->height());
    const QRect exposedTrackArea = exposed.intersected(trackArea);
    if (!exposedTrackArea.isEmpty()) {
        painter.fillRect(exposedTrackArea, theme(ThemeRole::Background));

        const int hscroll = horizontalScrollBar()->value();
        const int stride = kMixerStripWidth + kMixerStripGap;
        const int first = std::max(0, (hscroll + exposedTrackArea.left()) / stride);
        const int last = std::min<int>(mixer_->tracks.size(), (hscroll + exposedTrackArea.right()) / stride + 2);
        for (int index = first; index < last; ++index) {
            const int x = index * stride - hscroll;
            const QRect rect(x, 0, kMixerStripWidth, viewport()->height());
            drawCachedTrack(painter, index, rect.adjusted(0, 0, -1, 0), index == selected_track_);
        }
        drawRoutingWires(painter, trackArea, exposedTrackArea, first, last, hscroll);
    }

    const QRect splitRect(trackWidth - 1, 0, 3, viewport()->height());
    if (exposed.intersects(splitRect)) {
        painter.fillRect(QRect(trackWidth, 0, 1, viewport()->height()), theme(ThemeRole::Border));
    }
    const QRect rackRect(trackWidth, 0, rackWidth, viewport()->height());
    if (exposed.intersects(rackRect)) {
        drawEffectsRack(painter, rackRect);
    }
}

void MixerPreviewCanvas::resizeEvent(QResizeEvent*) {
    invalidateTrackCache();
    updateScrollBars();
}

void MixerPreviewCanvas::scrollContentsBy(int, int) {
    if (!mixer_) {
        viewport()->update();
        return;
    }
    const int rackWidth = std::min(kMixerRackWidth, std::max(0, viewport()->width() / 2));
    const int trackWidth = std::max(0, viewport()->width() - rackWidth);
    const QRect trackArea(0, 0, trackWidth, viewport()->height());
    if (!trackArea.isEmpty()) {
        // cached strips repaint clean, avoids stale scroll pixels
        viewport()->update(trackArea);
    } else {
        viewport()->update();
    }
}

void MixerPreviewCanvas::mousePressEvent(QMouseEvent* event) {
    drag_start_position_ = event->position().toPoint();
    drag_track_ = -1;
    drag_effect_slot_ = -1;

    if (event->button() == Qt::LeftButton) {
        if (const auto* effect = effectAt(event->position().toPoint())) {
            drag_effect_slot_ = effect->index;
            return;
        }
    }

    const int index = trackAt(event->position().toPoint());
    if (event->button() == Qt::LeftButton) {
        drag_track_ = index;
    }
    if (index >= 0 && index != selected_track_) {
        selected_track_ = index;
        invalidateTrackCache();
        viewport()->update();
    }
}

void MixerPreviewCanvas::mouseMoveEvent(QMouseEvent* event) {
    if ((event->buttons() & Qt::LeftButton) && drag_effect_slot_ >= 0 && mixer_) {
        if ((event->position().toPoint() - drag_start_position_).manhattanLength() < QApplication::startDragDistance()) {
            return;
        }
        const auto* track = selectedTrack();
        if (track) {
            const auto found = std::find_if(track->effects.begin(), track->effects.end(), [this](const flp::MixerEffectSlot& effect) {
                return effect.index == drag_effect_slot_;
            });
            if (found != track->effects.end()) {
                const auto effect = *found;
                drag_effect_slot_ = -1;
                startMixerEffectStateDrag(this, exportPreview(), effect, Qt::CopyAction);
                return;
            }
        }
        drag_effect_slot_ = -1;
        return;
    }
    if (!(event->buttons() & Qt::LeftButton) || drag_track_ < 0 || !mixer_ || drag_track_ >= static_cast<int>(mixer_->tracks.size())) {
        return;
    }
    if ((event->position().toPoint() - drag_start_position_).manhattanLength() < QApplication::startDragDistance()) {
        return;
    }
    const auto track = mixer_->tracks[static_cast<std::size_t>(drag_track_)];
    drag_track_ = -1;
    startMixerTrackStateDrag(this, exportPreview(), track, Qt::CopyAction);
}

void MixerPreviewCanvas::contextMenuEvent(QContextMenuEvent* event) {
    if (!mixer_ || mixer_->tracks.empty()) {
        QAbstractScrollArea::contextMenuEvent(event);
        return;
    }

    if (const auto* effect = effectAt(event->pos())) {
        QMenu menu(this);
        auto* saveAction = menu.addAction(QStringLiteral("Save plugin state as..."));
        saveAction->setEnabled(!effect->preset_events.empty());
        if (menu.exec(event->globalPos()) == saveAction) {
            saveEffectStateAs(*effect);
        }
        event->accept();
        return;
    }

    const int index = trackAt(event->pos());
    if (index < 0 || index >= static_cast<int>(mixer_->tracks.size())) {
        QAbstractScrollArea::contextMenuEvent(event);
        return;
    }
    const bool changed = selected_track_ != index;
    selected_track_ = index;
    if (changed) {
        invalidateTrackCache();
    }
    viewport()->update();

    QMenu menu(this);
    auto* saveAction = menu.addAction(QStringLiteral("Save mixer track state as..."));
    if (menu.exec(event->globalPos()) == saveAction) {
        saveTrackStateAs(mixer_->tracks[static_cast<std::size_t>(index)]);
    }
    event->accept();
}





// -=-=- ChannelRackCanvas: step sequencer grid/mini piano roll per channel -=-=-

ChannelRackCanvas::ChannelRackCanvas(QWidget* parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setAutoFillBackground(false);
    horizontalScrollBar()->setSingleStep((kRackStepWidth + kRackStepGap) * 2);
    horizontalScrollBar()->setPageStep((kRackStepWidth + kRackStepGap) * 16);
    verticalScrollBar()->setSingleStep(kRackRowHeight);
}

void ChannelRackCanvas::setPreview(const flp::PlaylistPreview& preview) {
    preview_ = preview;
    pattern_diffs_.clear();
    channel_diff_kinds_.clear();
    pattern_index_ = std::clamp(pattern_index_, 0, std::max(0, static_cast<int>(preview.patterns.size()) - 1));
    drag_channel_index_ = -1;
    updateScrollBars();
    viewport()->update();
}

void ChannelRackCanvas::setComparison(const catalog::ProjectComparison& comparison) {
    auto merged = comparison.after.preview;
    for (const auto& diff : comparison.diff.patterns) {
        if (diff.kind != catalog::ProjectChangeKind::Removed || !diff.before_id) {
            continue;
        }
        const auto found = std::find_if(comparison.before.preview.patterns.begin(),
                                        comparison.before.preview.patterns.end(),
                                        [&diff](const flp::PlaylistPattern& pattern) { return pattern.id == *diff.before_id; });
        if (found != comparison.before.preview.patterns.end()) {
            merged.patterns.push_back(*found);
        }
    }
    for (const auto& diff : comparison.diff.channels) {
        if (diff.kind != catalog::ProjectChangeKind::Removed || !diff.before_id) {
            continue;
        }
        const auto found = std::find_if(comparison.before.preview.channels.begin(),
                                        comparison.before.preview.channels.end(),
                                        [&diff](const flp::PlaylistChannel& channel) { return channel.id == *diff.before_id; });
        if (found != comparison.before.preview.channels.end()) {
            merged.channels.push_back(*found);
        }
    }
    setPreview(merged);
    pattern_diffs_ = comparison.diff.patterns;
    for (const auto& diff : comparison.diff.channels) {
        const auto id = diff.after_id ? diff.after_id : diff.before_id;
        if (id) {
            channel_diff_kinds_[*id] = diff.kind;
        }
    }
    updateScrollBars();
    viewport()->update();
}

void ChannelRackCanvas::clearPreview() {
    preview_.reset();
    pattern_diffs_.clear();
    channel_diff_kinds_.clear();
    pattern_index_ = 0;
    filter_group_.clear();
    drag_channel_index_ = -1;
    drag_export_kind_ = 0;
    updateScrollBars();
    viewport()->update();
}

void ChannelRackCanvas::setPatternIndex(int index) {
    pattern_index_ = std::max(0, index);
    updateScrollBars();
    viewport()->update();
}

void ChannelRackCanvas::setFilterGroup(const QString& group) {
    filter_group_ = group;
    updateScrollBars();
    viewport()->update();
}

const flp::PlaylistPattern* ChannelRackCanvas::selectedPattern() const {
    if (!preview_ || preview_->patterns.empty()) {
        return nullptr;
    }
    if (automationFilterActive()) {
        return nullptr;
    }
    const int index = std::clamp(pattern_index_, 0, static_cast<int>(preview_->patterns.size()) - 1);
    return &preview_->patterns[static_cast<std::size_t>(index)];
}

const catalog::PatternDiff* ChannelRackCanvas::selectedPatternDiff() const {
    const auto* pattern = selectedPattern();
    if (!pattern) {
        return nullptr;
    }
    const auto found = std::find_if(pattern_diffs_.begin(), pattern_diffs_.end(), [pattern](const catalog::PatternDiff& diff) {
        return (diff.after_id && *diff.after_id == pattern->id) || (diff.before_id && *diff.before_id == pattern->id);
    });
    return found == pattern_diffs_.end() ? nullptr : &*found;
}

std::vector<int> ChannelRackCanvas::visibleChannelIndexes() const {
    std::vector<int> indexes;
    if (!preview_) {
        return indexes;
    }
    indexes.reserve(preview_->channels.size());
    for (int index = 0; index < static_cast<int>(preview_->channels.size()); ++index) {
        const auto& channel = preview_->channels[static_cast<std::size_t>(index)];
        if (filter_group_.isEmpty()) {
            indexes.push_back(index);
            continue;
        }
        if (automationFilterActive()) {
            if (isAutomationChannel(channel) || isAutomationFilterName(text(channel.group_name))) {
                indexes.push_back(index);
            }
            continue;
        }
        if (text(channel.group_name) == filter_group_) {
            indexes.push_back(index);
        }
    }
    return indexes;
}

const flp::PlaylistChannel* ChannelRackCanvas::channelAt(const QPoint& position) const {
    if (!preview_ || position.y() < 0) {
        return nullptr;
    }
    const auto indexes = visibleChannelIndexes();
    const int row = (position.y() + verticalScrollBar()->value()) / kRackRowHeight;
    if (row < 0 || row >= static_cast<int>(indexes.size())) {
        return nullptr;
    }
    const int channelIndex = indexes[static_cast<std::size_t>(row)];
    if (channelIndex < 0 || channelIndex >= static_cast<int>(preview_->channels.size())) {
        return nullptr;
    }
    return &preview_->channels[static_cast<std::size_t>(channelIndex)];
}

bool ChannelRackCanvas::automationFilterActive() const {
    return isAutomationFilterName(filter_group_);
}

bool ChannelRackCanvas::channelHasNotes(const flp::PlaylistChannel& channel) const {
    const auto* pattern = selectedPattern();
    if (!pattern) {
        return false;
    }
    return std::any_of(pattern->notes.begin(), pattern->notes.end(), [&channel](const flp::Note& note) {
        return note.channel == channel.id;
    });
}

std::vector<const flp::PlaylistClip*> ChannelRackCanvas::automationClipsFor(const flp::PlaylistChannel& channel) const {
    std::vector<const flp::PlaylistClip*> clips;
    if (!preview_) {
        return clips;
    }
    for (const auto& arrangement : preview_->arrangements) {
        const flp::PlaylistClip* bestClip = nullptr;
        for (const auto& clip : arrangement.clips) {
            if (clip.kind == flp::PlaylistClipKind::Automation && clip.source_id == channel.id) {
                if (!bestClip || clip.length_ticks > bestClip->length_ticks) {
                    bestClip = &clip;
                }
            }
        }
        if (bestClip) {
            clips.push_back(bestClip);
            break;
        }
    }
    return clips;
}

int ChannelRackCanvas::gridWidth() const {
    if (automationFilterActive() && preview_) {
        std::uint32_t maxEnd = 0;
        for (const auto& arrangement : preview_->arrangements) {
            for (const auto& clip : arrangement.clips) {
                if (clip.kind == flp::PlaylistClipKind::Automation) {
                    maxEnd = std::max(maxEnd, std::max<std::uint32_t>(1, clip.length_ticks));
                }
            }
            if (maxEnd > 0) {
                break;
            }
        }
        const int ppq = std::max<int>(1, preview_->ppq);
        const double pxPerTick = static_cast<double>(kRackStepWidth + kRackStepGap) / static_cast<double>(rackStepTicks(ppq));
        return std::max(900, static_cast<int>(std::ceil(std::max<std::uint32_t>(maxEnd, ppq * 4) * pxPerTick)) + 48);
    }
    const auto* pattern = selectedPattern();
    const int ppq = preview_ ? std::max<int>(1, preview_->ppq) : 96;
    const int steps = rackStepCount(pattern, ppq);
    return std::max(900, rackStepsWidth(steps) + 36);
}

void ChannelRackCanvas::updateScrollBars() {
    const auto rows = static_cast<int>(visibleChannelIndexes().size());
    const int gridViewportWidth = std::max(0, viewport()->width() - kRackFixedWidth);
    horizontalScrollBar()->setRange(0, std::max(0, gridWidth() - gridViewportWidth));
    horizontalScrollBar()->setPageStep(std::max(1, gridViewportWidth));
    verticalScrollBar()->setRange(0, std::max(0, rows * kRackRowHeight - viewport()->height()));
    verticalScrollBar()->setPageStep(std::max(1, viewport()->height()));
}

void ChannelRackCanvas::resizeEvent(QResizeEvent*) {
    updateScrollBars();
}

void ChannelRackCanvas::scrollContentsBy(int, int) {
    viewport()->update();
}





// -=-=- paint methods: channel rows, step buttons, piano roll preview, automation curves -=-=-

void ChannelRackCanvas::paintEvent(QPaintEvent*) {
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, false);
    const auto colors = rackPalette();
    painter.fillRect(viewport()->rect(), colors.viewport);

    if (!preview_) {
        painter.setPen(theme(ThemeRole::TextSecondary));
        painter.drawText(viewport()->rect().adjusted(24, 0, -24, 0), Qt::AlignCenter | Qt::TextWordWrap,
                         empty_message_.isEmpty() ? QStringLiteral("Select a project in the Catalog to inspect its channel rack.") : empty_message_);
        return;
    }

    const auto indexes = visibleChannelIndexes();
    if (indexes.empty()) {
        painter.setPen(theme(ThemeRole::TextSecondary));
        painter.drawText(viewport()->rect(), Qt::AlignCenter, QStringLiteral("No channels in this filter group."));
        return;
    }

    const int vscroll = verticalScrollBar()->value();
    const int hscroll = horizontalScrollBar()->value();
    const int first = std::max(0, vscroll / kRackRowHeight);
    const int last = std::min<int>(indexes.size(), (vscroll + viewport()->height()) / kRackRowHeight + 2);

    // Rows end where the channels end; below them is plain page background
    const int trackAreaBottom = static_cast<int>(indexes.size()) * kRackRowHeight - vscroll;
    const int rowsBottom = std::clamp(trackAreaBottom, 0, viewport()->height());
    if (rowsBottom < viewport()->height()) {
        painter.fillRect(QRect(0, rowsBottom, viewport()->width(), viewport()->height() - rowsBottom),
                         themeMix(ThemeRole::Background, ThemeRole::Surface, 0.45));
    }
    painter.setPen(colors.divider);
    painter.drawLine(kRackFixedWidth - 1, 0, kRackFixedWidth - 1, rowsBottom);

    for (int row = first; row < last; ++row) {
        const int y = row * kRackRowHeight - vscroll;
        const int channelIndex = indexes[static_cast<std::size_t>(row)];
        drawChannelRow(painter, preview_->channels[static_cast<std::size_t>(channelIndex)], QRect(0, y, viewport()->width(), kRackRowHeight), hscroll);
    }

    if (trackAreaBottom > 0 && trackAreaBottom < viewport()->height()) {
        painter.setPen(QPen(colors.divider, 1.0));
        painter.drawLine(0, trackAreaBottom, viewport()->width(), trackAreaBottom);
    }
}

void ChannelRackCanvas::drawChannelRow(QPainter& painter, const flp::PlaylistChannel& channel, const QRect& rowRect, int hscroll) const {
    painter.save();
    const auto baseFont = rackBaseFont();
    painter.setFont(baseFont);

    const auto colors = rackPalette();
    const auto layout = rackRowLayout(rowRect, hscroll);
    const QColor rackAccent = rackDisplayColor(channelColor(channel), channel.enabled);
    const bool automation = isAutomationChannel(channel);
    const auto* pattern = selectedPattern();
    const int ppq = preview_ ? std::max<int>(1, preview_->ppq) : 96;
    const int stepTicks = rackStepTicks(ppq);
    const int steps = rackStepCount(pattern, ppq);
    auto rowKind = catalog::ProjectChangeKind::Unchanged;
    if (const auto channelDiff = channel_diff_kinds_.find(channel.id); channelDiff != channel_diff_kinds_.end()) {
        rowKind = channelDiff->second;
    }
    if (const auto* patternDiff = selectedPatternDiff()) {
        for (const auto& noteDiff : patternDiff->notes) {
            const bool affectsRow = (noteDiff.before && noteDiff.before->channel == channel.id)
                || (noteDiff.after && noteDiff.after->channel == channel.id);
            if (affectsRow && diffPriority(noteDiff.kind) > diffPriority(rowKind)) {
                rowKind = noteDiff.kind;
            }
        }
    }

    painter.fillRect(rowRect, rackRowFill(channel.enabled));
    const auto tones = contentPalette(channelColor(channel), theme(ThemeRole::TableBase), !channel.enabled);
    painter.fillRect(QRect(0, rowRect.top() + 1, 3, rowRect.height() - 1), tones.header);
    painter.setRenderHint(QPainter::Antialiasing, true);
    drawRackLed(painter, layout.ledCenter, channel.enabled);
    drawRackKnobs(painter, layout, channel, automation);
    drawRackRouteBadge(painter, layout, channel, rackAccent, automation, baseFont);
    drawRackNamePlate(painter, layout, channel, rackAccent, automation, baseFont);
    painter.setRenderHint(QPainter::Antialiasing, false);
    drawRackMeta(painter, layout, channel, rackAccent, baseFont);

    painter.save();
    painter.setClipRect(layout.gridClip);
    painter.fillRect(layout.gridFill, rackRowFill(channel.enabled));

    const auto notePreview = rackNotePreview(channel, pattern, stepTicks, automation);
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (automation && automationFilterActive()) {
        const auto clips = automationClipsFor(channel);
        drawRackAutomationPreview(painter, channel, clips, layout, stepTicks, gridWidth());
    } else if (notePreview.usePianoRoll) {
        drawRackPianoRollPreview(painter, notePreview, layout, rowRect, steps, stepTicks, channel.enabled, colors, tones.content);
    } else {
        drawRackStepGrid(painter, notePreview, layout, rowRect, steps, stepTicks, tones.header, channel.enabled);
    }
    painter.restore();
    painter.setPen(theme(ThemeRole::Border));
    painter.drawLine(rowRect.left(), rowRect.bottom(), rowRect.right(), rowRect.bottom());

    if (rowKind != catalog::ProjectChangeKind::Unchanged) {
        const auto color = diffColor(rowKind);
        painter.fillRect(rowRect, QColor(color.red(), color.green(), color.blue(), 34));
    }
    painter.restore();
}

void ChannelRackCanvas::mousePressEvent(QMouseEvent* event) {
    drag_start_position_ = event->position().toPoint();
    drag_channel_index_ = -1;
    drag_export_kind_ = 0;
    if (event->button() != Qt::LeftButton || !preview_) {
        return;
    }
    const auto* channel = channelAt(event->position().toPoint());
    if (!channel) {
        return;
    }
    drag_channel_index_ = static_cast<int>(channel->id);
    const int x = event->position().toPoint().x();
    drag_export_kind_ = x >= kRackFixedWidth ? 1 : 2;
}

void ChannelRackCanvas::mouseMoveEvent(QMouseEvent* event) {
    if (!(event->buttons() & Qt::LeftButton) || drag_channel_index_ < 0 || !preview_) {
        return;
    }
    if ((event->position().toPoint() - drag_start_position_).manhattanLength() < QApplication::startDragDistance()) {
        return;
    }
    const auto found = std::find_if(preview_->channels.begin(), preview_->channels.end(), [this](const flp::PlaylistChannel& channel) {
        return static_cast<int>(channel.id) == drag_channel_index_;
    });
    if (found == preview_->channels.end()) {
        drag_channel_index_ = -1;
        return;
    }
    const auto channel = *found;
    const auto* pattern = selectedPattern();
    const bool gridDrag = drag_export_kind_ == 1;
    const bool stateDrag = drag_export_kind_ == 2;
    drag_channel_index_ = -1;
    drag_export_kind_ = 0;
    if (gridDrag) {
        if (pattern && channelHasNotes(channel)) {
            startPlaylistPatternChannelDrag(this, *preview_, *pattern, static_cast<std::uint16_t>(channel.id), Qt::CopyAction);
        }
        return;
    }
    if (stateDrag && !channel.preset_events.empty()) {
        startChannelStateDrag(this, *preview_, channel, Qt::CopyAction);
    }
}

void ChannelRackCanvas::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !preview_) {
        QAbstractScrollArea::mouseDoubleClickEvent(event);
        return;
    }

    const QPoint position = event->position().toPoint();
    const auto indexes = visibleChannelIndexes();
    const int row = (position.y() + verticalScrollBar()->value()) / kRackRowHeight;
    if (row < 0 || row >= static_cast<int>(indexes.size())) {
        QAbstractScrollArea::mouseDoubleClickEvent(event);
        return;
    }

    const int y = row * kRackRowHeight - verticalScrollBar()->value();
    const QRect routeRect = rackRouteRect(y);
    if (!routeRect.contains(position)) {
        QAbstractScrollArea::mouseDoubleClickEvent(event);
        return;
    }

    const auto& channel = preview_->channels[static_cast<std::size_t>(indexes[static_cast<std::size_t>(row)])];
    if (!isAutomationChannel(channel) && channel.mixer_track && *channel.mixer_track > 0) {
        emit mixerTrackRequested(static_cast<int>(*channel.mixer_track));
        event->accept();
        return;
    }

    QAbstractScrollArea::mouseDoubleClickEvent(event);
}

void ChannelRackCanvas::saveChannelMidiAs(const flp::PlaylistChannel& channel) {
    if (!preview_) {
        return;
    }
    const auto* pattern = selectedPattern();
    if (!pattern) {
        return;
    }
    const auto base = safeFilePart(QStringLiteral("%1_%2").arg(text(pattern->name), channelTitle(channel)), QStringLiteral("channel_midi"));
    const auto outputPath = saveFileName(this,
                                         QStringLiteral("Save track MIDI as"),
                                         QDir(previewDirectory(preview_)).filePath(base + QStringLiteral(".mid")),
                                         QStringLiteral("MIDI files (*.mid)"),
                                         QStringLiteral("mid"));
    if (!outputPath.isEmpty() && !savePlaylistPatternChannelAs(*preview_, *pattern, static_cast<std::uint16_t>(channel.id), outputPath)) {
        showSaveFailure(this, QStringLiteral("track MIDI"));
    }
}

void ChannelRackCanvas::savePatternMidiAs() {
    if (!preview_) {
        return;
    }
    const auto* pattern = selectedPattern();
    if (!pattern) {
        return;
    }
    const auto base = safeFilePart(text(pattern->name), QStringLiteral("pattern"));
    const auto outputPath = saveFileName(this,
                                         QStringLiteral("Save pattern MIDI as"),
                                         QDir(previewDirectory(preview_)).filePath(base + QStringLiteral(".mid")),
                                         QStringLiteral("MIDI files (*.mid)"),
                                         QStringLiteral("mid"));
    if (!outputPath.isEmpty() && !savePlaylistPatternAs(*preview_, *pattern, outputPath)) {
        showSaveFailure(this, QStringLiteral("pattern MIDI"));
    }
}

void ChannelRackCanvas::saveRackStateAs(const flp::PlaylistChannel& channel) {
    if (!preview_) {
        return;
    }
    const bool automation = isAutomationChannel(channel);
    const auto base = safeFilePart(channelTitle(channel), automation ? QStringLiteral("automation_state") : QStringLiteral("channel_state"));
    const auto outputPath = saveFileName(this,
                                         automation ? QStringLiteral("Save automation state as") : QStringLiteral("Save channel state as"),
                                         QDir(previewDirectory(preview_)).filePath(base + QStringLiteral(".fst")),
                                         QStringLiteral("FL Studio state files (*.fst)"),
                                         QStringLiteral("fst"));
    if (!outputPath.isEmpty() && !saveChannelStateAs(*preview_, channel, outputPath)) {
        showSaveFailure(this, automation ? QStringLiteral("automation state") : QStringLiteral("channel state"));
    }
}

void ChannelRackCanvas::contextMenuEvent(QContextMenuEvent* event) {
    if (!preview_) {
        QAbstractScrollArea::contextMenuEvent(event);
        return;
    }
    const auto* channel = channelAt(event->pos());
    if (!channel) {
        QAbstractScrollArea::contextMenuEvent(event);
        return;
    }
    QMenu menu(this);
    auto* saveTrackMidi = menu.addAction(QStringLiteral("Save track MIDI as..."));
    saveTrackMidi->setEnabled(channelHasNotes(*channel));
    auto* savePatternMidi = menu.addAction(QStringLiteral("Save pattern MIDI as..."));
    savePatternMidi->setEnabled(selectedPattern() && selectedPattern()->note_count > 0);
    menu.addSeparator();
    auto* saveState = menu.addAction(isAutomationChannel(*channel) ? QStringLiteral("Save automation state as...") : QStringLiteral("Save channel state as..."));
    saveState->setEnabled(!channel->preset_events.empty());
    const auto selected = menu.exec(event->globalPos());
    if (selected == saveTrackMidi) {
        saveChannelMidiAs(*channel);
    } else if (selected == savePatternMidi) {
        savePatternMidiAs();
    } else if (selected == saveState) {
        saveRackStateAs(*channel);
    }
    event->accept();
}





// -=-=- PlaylistPreviewView: assembles tabs, canvases, player panels, and metadata tables -=-=-

PlaylistPreviewView::PlaylistPreviewView(QWidget* parent) : QWidget(parent) {
    buildUi();
}

void PlaylistPreviewView::setPreviewController(NativePreviewController* controller) {
    if (preview_controller_ && preview_controller_ != controller) {
        disconnect(preview_controller_, nullptr, this, nullptr);
    }
    preview_controller_ = controller;
    if (canvas_) {
        canvas_->setPreviewController(controller);
    }
    if (midi_delegate_) {
        midi_delegate_->setPreviewController(controller);
    }
    if (sample_delegate_) {
        sample_delegate_->setPreviewController(controller);
    }
    if (midi_player_roll_) {
        ui::setMidiPlayerRollController(midi_player_roll_, controller);
    }
    if (sample_player_waveform_) {
        ui::setSamplePlayerWaveformController(sample_player_waveform_, controller);
    }
    if (controller) {
        connect(controller, &NativePreviewController::playbackChanged, this, &PlaylistPreviewView::repaintProjectPreviewId, Qt::UniqueConnection);
        connect(controller, &NativePreviewController::progressChanged, this, &PlaylistPreviewView::repaintProjectPreviewProgress, Qt::UniqueConnection);
        connect(controller, &NativePreviewController::sampleWaveformChanged, this, &PlaylistPreviewView::repaintProjectSamplePreviewId, Qt::UniqueConnection);
        connect(controller, &NativePreviewController::playbackChanged, this, &PlaylistPreviewView::repaintProjectPlayers, Qt::UniqueConnection);
        connect(controller, &NativePreviewController::progressChanged, this, &PlaylistPreviewView::repaintProjectPlayers, Qt::UniqueConnection);
    }
    updateProjectPlayerTransports();
}

void PlaylistPreviewView::applyProjectPreview(flp::PlaylistPreview preview) {
    preview_ = std::move(preview);
    const auto& activePreview = *preview_;
    arrangement_combo_->blockSignals(true);
    arrangement_combo_->clear();
    for (std::size_t index = 0; index < activePreview.arrangements.size(); ++index) {
        const auto& arrangement = activePreview.arrangements[index];
        arrangement_combo_->addItem(text(arrangement.name), static_cast<int>(index));
    }
    arrangement_combo_->setEnabled(arrangement_combo_->count() > 1);
    arrangement_combo_->blockSignals(false);
    canvas_->setPreview(activePreview);
    channel_rack_preview_loaded_ = false;
    mixer_preview_loaded_ = false;
    if (channel_rack_canvas_) {
        channel_rack_canvas_->clearPreview();
    }
    if (mixer_canvas_) {
        mixer_canvas_->clearMixer();
    }
    const bool channelRackActive = tabs_ && channel_rack_canvas_ && tabs_->currentWidget() == channel_rack_canvas_->parentWidget();
    if (channelRackActive) {
        rebuildChannelRackControls();
        ensureChannelRackPreview();
    }
    if (tabs_ && mixer_canvas_ && tabs_->currentWidget() == mixer_canvas_) {
        ensureMixerPreview();
    }
}

void PlaylistPreviewView::setPreview(const QString& groupKey, const flp::PlaylistPreview& preview) {
    preview_error_.clear();
    const bool groupChanged = group_key_ != groupKey;
    group_key_ = groupKey;
    if (groupChanged) {
        selected_project_path_.clear();
        selected_project_entry_.reset();
    }
    if (selected_project_path_.isEmpty()) {
        selected_project_path_ = previewPathText(preview);
    }
    selected_project_entry_.reset();
    applyProjectPreview(preview);
    ensureSelectedProjectPath();
    populateVersionSelector();
    updateHeader();
    updateSummary();
    populateProjectTables();
    if (isVersionControlActive()) {
        applyVersionControlState();
    }
}

void PlaylistPreviewView::ensureSelectedProjectPath() {
    if (!detail_) {
        selected_project_path_.clear();
        return;
    }
    if (projectRecordByPath(selected_project_path_)) {
        return;
    }
    selected_project_path_ = text(detail_->representative.path);
}

void PlaylistPreviewView::populateVersionSelector() {
    if (!version_combo_) {
        return;
    }
    const QSignalBlocker blocker(version_combo_);
    version_combo_->clear();
    if (!detail_) {
        version_combo_->setEnabled(false);
        version_combo_->setToolTip(QStringLiteral("No project selected"));
        if (project_title_stack_ && title_label_) {
            project_title_stack_->setCurrentWidget(title_label_);
        }
        return;
    }

    ensureSelectedProjectPath();
    const auto files = sortedProjectFiles(*detail_);
    int selectedIndex = -1;
    for (int index = 0; index < static_cast<int>(files.size()); ++index) {
        const auto& file = *files[static_cast<std::size_t>(index)];
        version_combo_->addItem(projectVersionLabel(file, index, static_cast<int>(files.size())), text(file.path));
        version_combo_->setItemData(index, projectVersionToolTip(file, index, static_cast<int>(files.size())), Qt::ToolTipRole);
        if (selectedIndex < 0 && sameProjectPath(text(file.path), selected_project_path_)) {
            selectedIndex = index;
        }
    }
    selectedIndex = std::max(selectedIndex, 0);
    if (!files.empty()) {
        version_combo_->setCurrentIndex(selectedIndex);
        version_combo_->setToolTip(projectVersionToolTip(*files[static_cast<std::size_t>(selectedIndex)], selectedIndex, static_cast<int>(files.size())));
    }
    version_combo_->setEnabled(files.size() > 1);
    if (project_title_stack_) {
        project_title_stack_->setCurrentWidget(version_combo_);
    }
}

const catalog::ProjectRecord* PlaylistPreviewView::projectRecordByPath(const QString& path) const {
    if (!detail_ || path.isEmpty()) {
        return nullptr;
    }
    for (const auto& file : detail_->files) {
        if (sameProjectPath(text(file.path), path)) {
            return &file;
        }
    }
    return sameProjectPath(text(detail_->representative.path), path) ? &detail_->representative : nullptr;
}

const catalog::ProjectRecord* PlaylistPreviewView::selectedProjectRecord() const {
    if (!detail_) {
        return nullptr;
    }
    if (const auto* selected = projectRecordByPath(selected_project_path_)) {
        return selected;
    }
    return &detail_->representative;
}

bool PlaylistPreviewView::selectedProjectIsRepresentative() const {
    return detail_ && sameProjectPath(selected_project_path_, text(detail_->representative.path));
}

void PlaylistPreviewView::selectProjectVersion(const QString& path) {
    const auto* project = projectRecordByPath(path);
    if (!project) {
        return;
    }
    const bool alreadyActive = preview_ && sameProjectPath(previewPathText(*preview_), text(project->path));
    if (alreadyActive && sameProjectPath(selected_project_path_, text(project->path))) {
        populateVersionSelector();
        return;
    }

    const auto previousPath = selected_project_path_;
    try {
        flp::ParseOptions parseOptions;
        parseOptions.include_plugin_details = true;
        const auto metadata = flp::parse_file(std::filesystem::path(text(project->path).toStdWString()), parseOptions);
        auto preview = flp::extract_playlist_preview(metadata);
        catalog::BuildEntryOptions buildOptions;
        buildOptions.include_midi_note_json = true;
        selected_project_entry_ = catalog::build_entry(metadata, buildOptions);
        selected_project_path_ = text(project->path);
        applyProjectPreview(std::move(preview));
        populateVersionSelector();
        updateHeader();
        updateSummary();
        populateProjectTables();
        if (isVersionControlActive()) {
            applyVersionControlState();
        }
    } catch (const std::exception& error) {
        selected_project_path_ = previousPath;
        selected_project_entry_.reset();
        populateVersionSelector();
        updateHeader();
        summary_label_->setText(QStringLiteral("Could not load selected version: %1").arg(QString::fromLocal8Bit(error.what())));
    }
}

void PlaylistPreviewView::setProjectDetail(const QString& groupKey, const catalog::GroupDetail& detail) {
    const bool groupChanged = group_key_ != groupKey;
    group_key_ = groupKey;
    if (groupChanged) {
        selected_project_path_.clear();
        selected_project_entry_.reset();
    }
    detail_ = detail;
    ensureSelectedProjectPath();
    populateVersionSelector();
    updateHeader();
    populateProjectTables();
    updateSummary();
    if (isVersionControlActive()) {
        applyVersionControlState();
    }
}

void PlaylistPreviewView::setProjectDetailLoading(const QString& groupKey) {
    if (group_key_ != groupKey) {
        detail_.reset();
        selected_project_path_.clear();
        selected_project_entry_.reset();
        populateVersionSelector();
        populateProjectTables();
    }
    group_key_ = groupKey;
    updateHeader();
    if (!preview_) {
        summary_label_->setText(QStringLiteral("Loading project details..."));
    }
}

void PlaylistPreviewView::setProjectDetailError(const QString& groupKey, const QString& message) {
    if (!groupKey.isEmpty() && group_key_ != groupKey) {
        return;
    }
    summary_label_->setText(message);
}

void PlaylistPreviewView::setLoading(const QString& groupKey) {
    preview_error_.clear();
    canvas_->setEmptyMessage(QStringLiteral("Loading project..."));
    if (mixer_canvas_) {
        mixer_canvas_->setEmptyMessage(QStringLiteral("Loading project..."));
    }
    if (channel_rack_canvas_) {
        channel_rack_canvas_->setEmptyMessage(QStringLiteral("Loading project..."));
    }
    selected_project_path_.clear();
    selected_project_entry_.reset();
    if (group_key_ != groupKey) {
        preview_.reset();
        detail_.reset();
        populateVersionSelector();
        arrangement_combo_->clear();
        arrangement_combo_->setEnabled(false);
        canvas_->clearPreview();
        if (channel_rack_canvas_) {
            channel_rack_canvas_->clearPreview();
        }
        if (mixer_canvas_) {
            mixer_canvas_->clearMixer();
        }
        channel_rack_preview_loaded_ = false;
        mixer_preview_loaded_ = false;
        if (version_control_view_) {
            version_control_view_->clear();
        }
        rebuildChannelRackControls();
        populateProjectTables();
    }
    group_key_ = groupKey;
    updateHeader();
    summary_label_->setText(QStringLiteral("Loading playlist preview..."));
}

void PlaylistPreviewView::setError(const QString& message) {
    preview_error_ = message;
    updateHeader();
    updateSummary();
    canvas_->setEmptyMessage(message);
    if (mixer_canvas_) {
        mixer_canvas_->setEmptyMessage(message);
    }
    if (channel_rack_canvas_) {
        channel_rack_canvas_->setEmptyMessage(message);
    }
}

void PlaylistPreviewView::refreshTheme() {
    updateHeader();
    updateSummary();
    if (canvas_) {
        canvas_->refreshTheme();
    }
    if (channel_rack_canvas_) {
        channel_rack_canvas_->update();
    }
    if (mixer_canvas_) {
        mixer_canvas_->refreshTheme();
    }
    if (version_control_view_) {
        version_control_view_->refreshTheme();
    }
}

void PlaylistPreviewView::clear() {
    preview_error_.clear();
    canvas_->setEmptyMessage({});
    if (mixer_canvas_) {
        mixer_canvas_->setEmptyMessage({});
    }
    if (channel_rack_canvas_) {
        channel_rack_canvas_->setEmptyMessage({});
    }
    if (versions_button_) {
        versions_button_->setChecked(false);
    }
    group_key_.clear();
    selected_project_path_.clear();
    preview_.reset();
    detail_.reset();
    selected_project_entry_.reset();
    populateVersionSelector();
    arrangement_combo_->clear();
    arrangement_combo_->setEnabled(false);
    canvas_->clearPreview();
    if (channel_rack_canvas_) {
        channel_rack_canvas_->clearPreview();
    }
    if (mixer_canvas_) {
        mixer_canvas_->clearMixer();
    }
    if (version_control_view_) {
        version_control_view_->clear();
    }
    channel_rack_preview_loaded_ = false;
    mixer_preview_loaded_ = false;
    rebuildChannelRackControls();
    updateHeader();
    populateProjectTables();
    summary_label_->setText(QStringLiteral("Select a project in the Catalog page, then refresh this view."));
}

void PlaylistPreviewView::showDefaultProjectTab() {
    if (tabs_ && tabs_->count() > 0) {
        tabs_->setCurrentIndex(0);
    }
    if (versions_button_) {
        versions_button_->setChecked(false);
    }
}

void PlaylistPreviewView::showVersionControl(const QString& groupKey) {
    if (groupKey.isEmpty() || !version_control_view_) {
        return;
    }
    if (group_key_ != groupKey) {
        group_key_ = groupKey;
        version_control_view_->clear();
        updateHeader();
    }
    if (versions_button_) {
        versions_button_->setChecked(true);
    }
    if (version_control_view_->selectedGroupKey() != groupKey) {
        version_control_view_->showFamily(groupKey);
    }
}

void PlaylistPreviewView::refreshVersionControl() {
    if (version_control_view_ && !group_key_.isEmpty()) {
        version_control_view_->showFamily(group_key_);
    }
}

void PlaylistPreviewView::focusVersionControl() {
    if (version_control_view_) {
        version_control_view_->focusSearch();
    }
}

bool PlaylistPreviewView::isVersionControlActive() const {
    return version_control_view_ && version_control_view_->isVisible();
}

QString PlaylistPreviewView::versionControlGroupKey() const {
    return version_control_view_ ? version_control_view_->selectedGroupKey() : QString();
}

void PlaylistPreviewView::setVersionControlHistory(const QString& groupKey, const catalog::ProjectHistory& history) {
    if (version_control_view_) {
        version_control_view_->setHistory(groupKey, history);
    }
}

void PlaylistPreviewView::setVersionControlComparison(const QString& groupKey, const catalog::ProjectComparison& comparison) {
    if (version_control_view_) {
        version_control_view_->setComparison(groupKey, comparison);
    }
}

void PlaylistPreviewView::setVersionControlHistoryLoading(const QString& groupKey) {
    if (version_control_view_) {
        version_control_view_->setHistoryLoading(groupKey);
    }
}

void PlaylistPreviewView::setVersionControlComparisonLoading(const QString& groupKey) {
    if (version_control_view_) {
        version_control_view_->setComparisonLoading(groupKey);
    }
}

void PlaylistPreviewView::setVersionControlError(const QString& groupKey, const QString& message) {
    if (version_control_view_) {
        version_control_view_->setError(groupKey, message);
    }
}

void PlaylistPreviewView::populateVersionArrangementControls(const catalog::ProjectComparison& comparison, int mode) {
    if (!arrangement_combo_) {
        return;
    }
    const QSignalBlocker blocker(arrangement_combo_);
    arrangement_combo_->clear();
    int selectedIndex = 0;
    if (mode == 0) {
        for (std::size_t index = 0; index < comparison.diff.arrangements.size(); ++index) {
            const auto& arrangement = comparison.diff.arrangements[index];
            const auto name = text(!arrangement.after_name.empty() ? arrangement.after_name : arrangement.before_name);
            arrangement_combo_->addItem(name.isEmpty() ? QStringLiteral("Arrangement %1").arg(index + 1) : name,
                                        static_cast<int>(index));
            if (arrangement.kind != catalog::ProjectChangeKind::Unchanged && selectedIndex == 0) {
                selectedIndex = arrangement_combo_->count() - 1;
            }
        }
    } else {
        const auto& arrangements = mode == 2 ? comparison.before.preview.arrangements : comparison.after.preview.arrangements;
        for (std::size_t index = 0; index < arrangements.size(); ++index) {
            const auto name = text(arrangements[index].name);
            arrangement_combo_->addItem(name.isEmpty() ? QStringLiteral("Arrangement %1").arg(index + 1) : name,
                                        static_cast<int>(index));
        }
    }
    arrangement_combo_->setCurrentIndex(arrangement_combo_->count() > 0 ? selectedIndex : -1);
    arrangement_combo_->setEnabled(arrangement_combo_->count() > 1);
}

void PlaylistPreviewView::applyVersionControlState() {
    if (!isVersionControlActive() || !version_control_view_) {
        return;
    }
    const auto* comparison = version_control_view_->comparison();
    if (!comparison) {
        if (tabs_ && changes_tab_index_ >= 0) {
            tabs_->setTabVisible(changes_tab_index_, false);
        }
        return;
    }

    const int mode = version_control_view_->displayMode();
    populateVersionArrangementControls(*comparison, mode);
    const auto& selectedPreview = mode == 2 ? comparison->before.preview : comparison->after.preview;
    if (mode == 0) {
        if (arrangement_combo_->currentIndex() >= 0) {
            canvas_->setComparison(*comparison, arrangement_combo_->currentData().toInt());
        }
        channel_rack_canvas_->setComparison(*comparison);
        mixer_canvas_->setComparison(*comparison);
        summary_label_->setText(QStringLiteral("Comparing saved versions A and B"));
    } else {
        canvas_->setPreview(selectedPreview);
        canvas_->setArrangementIndex(std::max(0, arrangement_combo_->currentData().toInt()));
        channel_rack_canvas_->setPreview(selectedPreview);
        mixer_canvas_->setMixer(selectedPreview);
        summary_label_->setText(mode == 2 ? QStringLiteral("Viewing saved version A")
                                         : QStringLiteral("Viewing saved version B"));
    }
    canvas_->fitToWidth();
    rebuildChannelRackControlsFor(&selectedPreview);
    channel_rack_canvas_->setPatternIndex(channel_rack_pattern_combo_->currentIndex());
    channel_rack_canvas_->setFilterGroup(channel_rack_filter_combo_->currentData().toString());
    channel_rack_preview_loaded_ = true;
    mixer_preview_loaded_ = true;
    if (path_label_) {
        path_label_->setText(text((mode == 2 ? comparison->before : comparison->after).project.path));
        path_label_->setToolTip(path_label_->text());
    }
    if (tabs_ && changes_tab_index_ >= 0) {
        tabs_->setTabVisible(changes_tab_index_, true);
    }
}

void PlaylistPreviewView::restoreCurrentProjectVisuals() {
    if (!preview_) {
        return;
    }
    {
        const QSignalBlocker blocker(arrangement_combo_);
        arrangement_combo_->clear();
        for (std::size_t index = 0; index < preview_->arrangements.size(); ++index) {
            const auto name = text(preview_->arrangements[index].name);
            arrangement_combo_->addItem(name.isEmpty() ? QStringLiteral("Arrangement %1").arg(index + 1) : name,
                                        static_cast<int>(index));
        }
        arrangement_combo_->setCurrentIndex(arrangement_combo_->count() > 0 ? 0 : -1);
        arrangement_combo_->setEnabled(arrangement_combo_->count() > 1);
    }
    canvas_->setPreview(*preview_);
    channel_rack_canvas_->setPreview(*preview_);
    mixer_canvas_->setMixer(*preview_);
    rebuildChannelRackControls();
    channel_rack_preview_loaded_ = true;
    mixer_preview_loaded_ = true;
    updateHeader();
    updateSummary();
}

void PlaylistPreviewView::buildUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto* header = new ui::GlassSurfaceFrame(app_theme::GlassSurfaceKind::Header, this);
    session_atlas::ui::applyProjectHeaderRole(header);
    auto* headerLayout = new QGridLayout(header);
    headerLayout->setContentsMargins(12, 8, 12, 8);
    headerLayout->setHorizontalSpacing(10);
    headerLayout->setVerticalSpacing(5);

    project_title_stack_ = new QStackedWidget(header);
    project_title_stack_->setObjectName(QStringLiteral("ProjectTitleStack"));
    project_title_stack_->setFixedHeight(30);
    project_title_stack_->setMinimumWidth(260);
    project_title_stack_->setMaximumWidth(640);
    project_title_stack_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

    title_label_ = new QLabel(QStringLiteral("Project View"), project_title_stack_);
    title_label_->setObjectName(QStringLiteral("ProjectTitleLabel"));
    auto titleFont = title_label_->font();
    titleFont.setBold(true);
    titleFont.setPointSize(titleFont.pointSize() + 1);
    title_label_->setFont(titleFont);
    title_label_->setFixedHeight(30);
    title_label_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    title_label_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    project_title_stack_->addWidget(title_label_);

    version_combo_ = new CenteredComboBox(project_title_stack_);
    version_combo_->setObjectName(QStringLiteral("ProjectVersionCombo"));
    version_combo_->setFont(titleFont);
    version_combo_->setEnabled(false);
    version_combo_->setFixedHeight(26);
    version_combo_->setMinimumWidth(260);
    version_combo_->setMaximumWidth(640);
    version_combo_->setMinimumContentsLength(26);
    version_combo_->setMaxVisibleItems(8);
    version_combo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    version_combo_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    version_combo_->setToolTip(QStringLiteral("Select a project version"));
    project_title_stack_->addWidget(version_combo_);
    headerLayout->addWidget(project_title_stack_, 0, 0, 1, 1, Qt::AlignLeft | Qt::AlignVCenter);

    metrics_label_ = new QLabel(header);
    metrics_label_->setObjectName(QStringLiteral("ProjectMetricsLabel"));
    metrics_label_->setTextFormat(Qt::RichText);
    metrics_label_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    metrics_label_->setWordWrap(false);
    metrics_label_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    headerLayout->addWidget(metrics_label_, 1, 0);

    auto* headerActions = new QWidget(header);
    headerActions->setObjectName(QStringLiteral("ProjectHeaderActions"));
    auto* headerActionsLayout = new QHBoxLayout(headerActions);
    headerActionsLayout->setContentsMargins(0, 0, 0, 0);
    headerActionsLayout->setSpacing(8);

    refresh_button_ = new QPushButton(QStringLiteral("Refresh"), headerActions);
    refresh_button_->setObjectName(QStringLiteral("ProjectActionButton"));
    refresh_button_->setToolTip(QStringLiteral("Reload project details, playlist, and mixer"));
    refresh_button_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    headerActionsLayout->addWidget(refresh_button_);

    versions_button_ = new QPushButton(QStringLiteral("Version Control"), headerActions);
    versions_button_->setObjectName(QStringLiteral("ProjectActionButton"));
    versions_button_->setCheckable(true);
    versions_button_->setToolTip(QStringLiteral("Browse, compare, or open saved project versions"));
    versions_button_->setEnabled(false);
    versions_button_->setVisible(false);
    headerActionsLayout->addWidget(versions_button_);

    health_chip_ = session_atlas::ui::makeStatusChip(QStringLiteral("No project"), session_atlas::ui::StatusTone::Neutral, headerActions);
    headerActionsLayout->addWidget(health_chip_);
    headerLayout->addWidget(headerActions, 1, 1, 1, 2, Qt::AlignRight | Qt::AlignVCenter);

    path_label_ = new QLabel(QStringLiteral("Select a project to inspect playlist, MIDI, samples, and plugins."), header);
    path_label_->setObjectName(QStringLiteral("ProjectPathLabel"));
    path_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    path_label_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    headerLayout->addWidget(path_label_, 2, 0, 1, 3);

    headerLayout->setColumnStretch(0, 1);
    layout->addWidget(header);

    version_control_view_ = new ProjectHistoryView(this, true);
    version_control_view_->setVisible(false);
    layout->addWidget(version_control_view_);

    auto* page_surface = session_atlas::ui::makePageSurface(this);
    auto* page_surface_layout = new QVBoxLayout(page_surface);
    page_surface_layout->setContentsMargins(8, 8, 8, 8);
    page_surface_layout->setSpacing(0);

    tabs_ = new QTabWidget(page_surface);
    tabs_->setObjectName(QStringLiteral("ProjectTabs"));
    tabs_->setFocusPolicy(Qt::NoFocus);
    tabs_->tabBar()->setFocusPolicy(Qt::NoFocus);

    // shared chrome, keeps every project tab on the same styling path
    const auto makeProjectToolbar = [](QWidget* parent) {
        auto* toolbar = new ui::GlassSurfaceFrame(app_theme::GlassSurfaceKind::Toolbar, parent);
        toolbar->setObjectName(QStringLiteral("ProjectPageToolbar"));
        session_atlas::ui::setUiRole(toolbar, "toolbarRole", QStringLiteral("project"));
        toolbar->setProperty("glassSquareCorners", app_theme::GlassSquareTopLeft);
        return toolbar;
    };
    const auto addToolbarHint = [](QHBoxLayout* layout, QWidget* parent, const QString& text) {
        auto* hint = new QLabel(text, parent);
        hint->setObjectName(QStringLiteral("ProjectToolbarHint"));
        layout->addWidget(hint, 0, Qt::AlignVCenter);
    };

    auto* playlistPage = new QWidget(tabs_);
    auto* playlistLayout = new QVBoxLayout(playlistPage);
    playlistLayout->setContentsMargins(0, 0, 0, 0);
    playlistLayout->setSpacing(4);

    auto* playlistToolbar = makeProjectToolbar(playlistPage);
    auto* playlistToolbarLayout = new QHBoxLayout(playlistToolbar);
    playlistToolbarLayout->setContentsMargins(7, 5, 7, 5);
    playlistToolbarLayout->setSpacing(6);
    summary_label_ = new QLabel(QStringLiteral("Select a project in the Catalog page, then refresh this view."), playlistToolbar);
    summary_label_->setObjectName(QStringLiteral("ProjectSummaryLabel"));
    summary_label_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    playlistToolbarLayout->addWidget(summary_label_, 1);
    arrangement_combo_ = new QComboBox(playlistToolbar);
    arrangement_combo_->setObjectName(QStringLiteral("ArrangementCombo"));
    arrangement_combo_->setEnabled(false);
    arrangement_combo_->setMinimumWidth(240);
    arrangement_combo_->setMaximumWidth(520);
    arrangement_combo_->setMinimumContentsLength(24);
    arrangement_combo_->setFixedHeight(24);
    arrangement_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    arrangement_combo_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    addToolbarHint(playlistToolbarLayout, playlistToolbar, QStringLiteral("Arrangement"));
    playlistToolbarLayout->addWidget(arrangement_combo_, 0, Qt::AlignVCenter);
    playlistLayout->addWidget(playlistToolbar);
    canvas_ = new PlaylistPreviewCanvas(playlistPage);
    canvas_->setPreviewController(preview_controller_);
    playlistLayout->addWidget(canvas_, 1);
    tabs_->addTab(playlistPage, QStringLiteral("Playlist"));

    auto* rackPage = new QWidget(tabs_);
    auto* rackLayout = new QVBoxLayout(rackPage);
    rackLayout->setContentsMargins(0, 0, 0, 0);
    rackLayout->setSpacing(4);
    auto* rackToolbar = makeProjectToolbar(rackPage);
    auto* rackToolbarLayout = new QHBoxLayout(rackToolbar);
    rackToolbarLayout->setContentsMargins(7, 5, 7, 5);
    rackToolbarLayout->setSpacing(6);
    auto* rackTitle = new QLabel(QStringLiteral("Channel rack"), rackToolbar);
    rackTitle->setObjectName(QStringLiteral("ProjectSummaryLabel"));
    rackToolbarLayout->addWidget(rackTitle, 1);
    channel_rack_filter_combo_ = new QComboBox(rackToolbar);
    channel_rack_filter_combo_->setObjectName(QStringLiteral("BrowserViewCombo"));
    channel_rack_filter_combo_->setMinimumWidth(138);
    channel_rack_filter_combo_->setMaximumWidth(190);
    channel_rack_filter_combo_->setFixedHeight(24);
    channel_rack_filter_combo_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    addToolbarHint(rackToolbarLayout, rackToolbar, QStringLiteral("Filter"));
    rackToolbarLayout->addWidget(channel_rack_filter_combo_, 0, Qt::AlignVCenter);
    channel_rack_pattern_combo_ = new QComboBox(rackToolbar);
    channel_rack_pattern_combo_->setObjectName(QStringLiteral("PatternCombo"));
    channel_rack_pattern_combo_->setMinimumWidth(220);
    channel_rack_pattern_combo_->setMaximumWidth(520);
    channel_rack_pattern_combo_->setMinimumContentsLength(20);
    channel_rack_pattern_combo_->setFixedHeight(24);
    channel_rack_pattern_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    channel_rack_pattern_combo_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    addToolbarHint(rackToolbarLayout, rackToolbar, QStringLiteral("Pattern"));
    rackToolbarLayout->addWidget(channel_rack_pattern_combo_, 0, Qt::AlignVCenter);
    rackLayout->addWidget(rackToolbar);
    channel_rack_canvas_ = new ChannelRackCanvas(rackPage);
    rackLayout->addWidget(channel_rack_canvas_, 1);
    tabs_->addTab(rackPage, QStringLiteral("Channel Rack"));

    mixer_canvas_ = new MixerPreviewCanvas(tabs_);
    tabs_->addTab(mixer_canvas_, QStringLiteral("Mixer"));
    connect(channel_rack_canvas_, &ChannelRackCanvas::mixerTrackRequested, this, [this](int insertIndex) {
        ensureMixerPreview();
        if (mixer_canvas_ && mixer_canvas_->selectTrackByInsert(insertIndex) && tabs_) {
            tabs_->setCurrentWidget(mixer_canvas_);
        }
    });

    auto* overviewPage = new QWidget(tabs_);
    auto* overviewLayout = new QVBoxLayout(overviewPage);
    overviewLayout->setContentsMargins(8, 8, 8, 8);
    overviewLayout->setSpacing(8);
    auto* overviewGrid = new QGridLayout;
    overviewGrid->setHorizontalSpacing(8);
    overviewGrid->setVerticalSpacing(8);
    const auto makeOverviewCard = [overviewPage](const QString& title, QLabel** valueLabel) {
        auto* card = new QFrame(overviewPage);
        session_atlas::ui::applyMetricCardRole(card);
        auto* cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(12, 10, 12, 10);
        cardLayout->setSpacing(5);
        auto* titleLabel = new QLabel(title, card);
        titleLabel->setObjectName(session_atlas::ui::metricCardTitleName());
        cardLayout->addWidget(titleLabel);
        *valueLabel = new QLabel(QStringLiteral("No project loaded."), card);
        (*valueLabel)->setObjectName(QStringLiteral("ProjectOverviewValue"));
        (*valueLabel)->setTextFormat(Qt::RichText);
        (*valueLabel)->setTextInteractionFlags(Qt::TextSelectableByMouse);
        (*valueLabel)->setWordWrap(true);
        (*valueLabel)->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        cardLayout->addWidget(*valueLabel, 1);
        return card;
    };
    overviewGrid->addWidget(makeOverviewCard(QStringLiteral("Representative file"), &overview_file_label_), 0, 0);
    overviewGrid->addWidget(makeOverviewCard(QStringLiteral("Session"), &overview_session_label_), 0, 1);
    overviewGrid->addWidget(makeOverviewCard(QStringLiteral("Content"), &overview_content_label_), 1, 0);
    overviewGrid->addWidget(makeOverviewCard(QStringLiteral("Timeline"), &overview_dates_label_), 1, 1);
    overviewLayout->addLayout(overviewGrid);

    auto* notesCard = new QFrame(overviewPage);
    session_atlas::ui::applyMetricCardRole(notesCard);
    auto* notesLayout = new QVBoxLayout(notesCard);
    notesLayout->setContentsMargins(12, 10, 12, 10);
    notesLayout->setSpacing(5);
    auto* notesTitle = new QLabel(QStringLiteral("NOTES AND METADATA"), notesCard);
    notesTitle->setObjectName(session_atlas::ui::metricCardTitleName());
    notesLayout->addWidget(notesTitle);
    notes_label_ = new QLabel(QStringLiteral("No project loaded."), notesCard);
    notes_label_->setObjectName(QStringLiteral("ProjectOverviewNotes"));
    notes_label_->setTextFormat(Qt::RichText);
    notes_label_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    notes_label_->setWordWrap(true);
    notes_label_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    notesLayout->addWidget(notes_label_);
    // keep notes pinned, stretch eats slack
    notesLayout->addStretch(1);
    overviewLayout->addWidget(notesCard, 1);
    tabs_->addTab(overviewPage, QStringLiteral("Overview"));

    const auto makeBrowserModeToolbar = [&makeProjectToolbar, &addToolbarHint](QWidget* parent, QComboBox** combo) {
        auto* toolbar = makeProjectToolbar(parent);
        auto* toolbarLayout = new QHBoxLayout(toolbar);
        toolbarLayout->setContentsMargins(7, 5, 7, 5);
        toolbarLayout->setSpacing(6);
        toolbarLayout->addStretch(1);
        addToolbarHint(toolbarLayout, toolbar, QStringLiteral("View"));
        *combo = new QComboBox(toolbar);
        (*combo)->setObjectName(QStringLiteral("BrowserViewCombo"));
        (*combo)->addItem(QStringLiteral("Visual browser"));
        (*combo)->addItem(QStringLiteral("List browser"));
        (*combo)->setMinimumWidth(138);
        (*combo)->setMaximumWidth(170);
        (*combo)->setFixedHeight(24);
        (*combo)->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        toolbarLayout->addWidget(*combo, 0, Qt::AlignVCenter);
        return toolbar;
    };

    const bool dragEnabled = !session_atlas::demo::enabled;

    auto* midiPage = new QWidget(tabs_);
    auto* midiLayout = new QVBoxLayout(midiPage);
    midiLayout->setContentsMargins(0, 0, 0, 0);
    midiLayout->setSpacing(4);
    midiLayout->addWidget(makeBrowserModeToolbar(midiPage, &midi_view_combo_));
    midi_stack_ = new QStackedWidget(midiPage);
    midi_content_view_ = new DragMidiPatternListView(midi_stack_);
    static_cast<DragMidiPatternListView*>(midi_content_view_)->setMidiPatternModel(&project_midi_model_);
    midi_content_view_->setModel(&project_midi_model_);
    midi_content_view_->setViewMode(QListView::IconMode);
    midi_content_view_->setFlow(QListView::LeftToRight);
    midi_content_view_->setWrapping(true);
    midi_content_view_->setResizeMode(QListView::Adjust);
    midi_content_view_->setLayoutMode(QListView::SinglePass);
    midi_content_view_->setMovement(QListView::Static);
    midi_content_view_->setSelectionMode(QAbstractItemView::SingleSelection);
    midi_content_view_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    midi_content_view_->setDragEnabled(dragEnabled);
    midi_content_view_->setDragDropMode(dragEnabled ? QAbstractItemView::DragOnly : QAbstractItemView::NoDragDrop);
    midi_content_view_->setUniformItemSizes(true);
    static_cast<DragMidiPatternListView*>(midi_content_view_)->setResponsiveGridSize(QSize(330, 220));
    midi_content_view_->setSpacing(8);
    midi_delegate_ = new MidiPatternCardDelegate(&project_midi_model_, midi_content_view_);
    midi_delegate_->setPreviewController(preview_controller_);
    midi_content_view_->setItemDelegate(midi_delegate_);
    midi_stack_->addWidget(midi_content_view_);

    midi_table_ = new DragMidiPatternTableView(midi_stack_);
    static_cast<DragMidiPatternTableView*>(midi_table_)->setMidiPatternModel(&project_midi_model_);
    midi_table_->setModel(&project_midi_model_);
    midi_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    midi_table_->setSelectionMode(QAbstractItemView::SingleSelection);
    midi_table_->setDragEnabled(dragEnabled);
    midi_table_->setDragDropMode(dragEnabled ? QAbstractItemView::DragOnly : QAbstractItemView::NoDragDrop);
    midi_table_->setAlternatingRowColors(true);
    installContinuousRowHighlighting(midi_table_);
    midi_table_->setSortingEnabled(true);
    midi_table_->horizontalHeader()->setStretchLastSection(true);
    midi_table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::ProjectColumn, QHeaderView::Interactive);
    midi_table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::PatternColumn, QHeaderView::Interactive);
    midi_table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::KeyColumn, QHeaderView::Interactive);
    midi_table_->horizontalHeader()->setSectionResizeMode(MidiPatternTableModel::NotesColumn, QHeaderView::Interactive);
    midi_stack_->addWidget(midi_table_);
    auto* midiSplitter = new QSplitter(Qt::Horizontal, midiPage);
    midiSplitter->setChildrenCollapsible(false);
    midiSplitter->setOpaqueResize(false);
    midiSplitter->addWidget(midi_stack_);
    midi_player_panel_ = new ui::BrowserPlayerPanel(QStringLiteral("MIDI pattern"),
                                                    QStringLiteral("No MIDI pattern selected"),
                                                    QStringLiteral("Choose a pattern to preview notes"),
                                                    midiSplitter);
    midi_player_panel_->setMinimumWidth(390);
    midi_player_roll_ = ui::makeMidiPlayerRoll(midi_player_panel_);
    ui::setMidiPlayerRollController(midi_player_roll_, preview_controller_);
    ui::setMidiPlayerRollSeekHandler(midi_player_roll_, [this](double ratio) {
        playProjectMidiRow(selectedProjectMidiRow(), ratio);
    });
    midi_player_panel_->setVisualizer(midi_player_roll_);
    midiSplitter->addWidget(midi_player_panel_);
    midiSplitter->setStretchFactor(0, 4);
    midiSplitter->setStretchFactor(1, 2);
    midiSplitter->setSizes({980, 520});
    midiLayout->addWidget(midiSplitter, 1);
    midi_tab_index_ = tabs_->addTab(midiPage, QStringLiteral("MIDI"));

    auto* samplesPage = new QWidget(tabs_);
    auto* samplesLayout = new QVBoxLayout(samplesPage);
    samplesLayout->setContentsMargins(0, 0, 0, 0);
    samplesLayout->setSpacing(4);
    samplesLayout->addWidget(makeBrowserModeToolbar(samplesPage, &samples_view_combo_));
    samples_stack_ = new QStackedWidget(samplesPage);
    samples_content_view_ = new DragSampleListView(samples_stack_);
    static_cast<DragSampleListView*>(samples_content_view_)->setSampleModel(&project_sample_model_);
    samples_content_view_->setModel(&project_sample_model_);
    samples_content_view_->setViewMode(QListView::IconMode);
    samples_content_view_->setFlow(QListView::LeftToRight);
    samples_content_view_->setWrapping(true);
    samples_content_view_->setResizeMode(QListView::Adjust);
    samples_content_view_->setLayoutMode(QListView::SinglePass);
    samples_content_view_->setMovement(QListView::Static);
    samples_content_view_->setSelectionMode(QAbstractItemView::SingleSelection);
    samples_content_view_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    samples_content_view_->setDragEnabled(dragEnabled);
    samples_content_view_->setDragDropMode(dragEnabled ? QAbstractItemView::DragOnly : QAbstractItemView::NoDragDrop);
    samples_content_view_->setUniformItemSizes(true);
    static_cast<DragSampleListView*>(samples_content_view_)->setResponsiveGridSize(QSize(330, 190));
    samples_content_view_->setSpacing(8);
    sample_delegate_ = new SampleCardDelegate(&project_sample_model_, samples_content_view_);
    sample_delegate_->setPreviewController(preview_controller_);
    samples_content_view_->setItemDelegate(sample_delegate_);
    samples_stack_->addWidget(samples_content_view_);

    samples_table_ = new DragSampleTableView(samples_stack_);
    static_cast<DragSampleTableView*>(samples_table_)->setSampleModel(&project_sample_model_);
    samples_table_->setModel(&project_sample_model_);
    samples_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    samples_table_->setSelectionMode(QAbstractItemView::SingleSelection);
    samples_table_->setDragEnabled(dragEnabled);
    samples_table_->setDragDropMode(dragEnabled ? QAbstractItemView::DragOnly : QAbstractItemView::NoDragDrop);
    samples_table_->setAlternatingRowColors(true);
    installContinuousRowHighlighting(samples_table_);
    samples_table_->setSortingEnabled(true);
    samples_table_->horizontalHeader()->setStretchLastSection(true);
    samples_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::SampleColumn, QHeaderView::Interactive);
    samples_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::StatusColumn, QHeaderView::Interactive);
    samples_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::ReferencesColumn, QHeaderView::Interactive);
    samples_table_->horizontalHeader()->setSectionResizeMode(SampleTableModel::ResolvedColumn, QHeaderView::Interactive);
    samples_stack_->addWidget(samples_table_);
    auto* samplesSplitter = new QSplitter(Qt::Horizontal, samplesPage);
    samplesSplitter->setChildrenCollapsible(false);
    samplesSplitter->setOpaqueResize(false);
    samplesSplitter->addWidget(samples_stack_);
    sample_player_panel_ = new ui::BrowserPlayerPanel(QStringLiteral("sample"),
                                                      QStringLiteral("No sample selected"),
                                                      QStringLiteral("Length --:--"),
                                                      samplesSplitter);
    sample_player_panel_->setMinimumWidth(420);
    sample_player_waveform_ = ui::makeSamplePlayerWaveform(sample_player_panel_);
    ui::setSamplePlayerWaveformController(sample_player_waveform_, preview_controller_);
    ui::setSamplePlayerWaveformSeekHandler(sample_player_waveform_, [this](double ratio) {
        playProjectSampleRow(selectedProjectSampleRow(), ratio);
    });
    sample_player_panel_->setVisualizer(sample_player_waveform_);
    samplesSplitter->addWidget(sample_player_panel_);
    samplesSplitter->setStretchFactor(0, 4);
    samplesSplitter->setStretchFactor(1, 2);
    samplesSplitter->setSizes({980, 520});
    samplesLayout->addWidget(samplesSplitter, 1);
    samples_tab_index_ = tabs_->addTab(samplesPage, QStringLiteral("Samples"));

    plugins_table_ = new QTableWidget(tabs_);
    configureAssetTable(plugins_table_, {QStringLiteral("Plugin"), QStringLiteral("Vendor"), QStringLiteral("Path")});
    tabs_->addTab(plugins_table_, QStringLiteral("Plugins"));

    files_table_ = new QTableWidget(tabs_);
    configureAssetTable(files_table_, {QStringLiteral("Version"), QStringLiteral("File"), QStringLiteral("Modified"), QStringLiteral("FL"), QStringLiteral("Tempo"), QStringLiteral("Size"), QStringLiteral("Path")});
    tabs_->addTab(files_table_, QStringLiteral("Files"));

    health_table_ = new QTableWidget(tabs_);
    configureAssetTable(health_table_, {QStringLiteral("Kind"), QStringLiteral("Label"), QStringLiteral("Status"), QStringLiteral("Path"), QStringLiteral("Reason")});
    tabs_->addTab(health_table_, QStringLiteral("Health"));
    setPrimaryColumn(health_table_, 3);

    changes_tab_index_ = tabs_->addTab(version_control_view_->changesPage(), QStringLiteral("Changes"));
    tabs_->setTabVisible(changes_tab_index_, false);
    connect(version_control_view_, &ProjectHistoryView::historyRequested, this, &PlaylistPreviewView::versionHistoryRequested);
    connect(version_control_view_, &ProjectHistoryView::comparisonRequested, this, &PlaylistPreviewView::versionComparisonRequested);
    connect(version_control_view_, &ProjectHistoryView::openFileRequested, this, &PlaylistPreviewView::versionOpenFileRequested);
    connect(version_control_view_, &ProjectHistoryView::revealFileRequested, this, &PlaylistPreviewView::versionRevealFileRequested);
    connect(version_control_view_, &ProjectHistoryView::visualStateChanged, this, &PlaylistPreviewView::applyVersionControlState);

    page_surface_layout->addWidget(tabs_, 1);
    layout->addWidget(page_surface, 1);

    connect(refresh_button_, &QPushButton::clicked, this, [this]() {
        if (isVersionControlActive()) {
            refreshVersionControl();
        } else {
            emit refreshRequested();
        }
    });
    connect(versions_button_, &QPushButton::toggled, this, [this](bool visible) {
        if (!version_control_view_) {
            return;
        }
        version_control_view_->setVisible(visible);
        if (tabs_ && changes_tab_index_ >= 0) {
            tabs_->setTabVisible(changes_tab_index_, visible && version_control_view_->comparison());
            if (!visible && tabs_->currentIndex() == changes_tab_index_) {
                tabs_->setCurrentIndex(0);
            }
        }
        if (visible && !group_key_.isEmpty()) {
            version_control_view_->showFamily(group_key_);
        } else if (!visible) {
            restoreCurrentProjectVisuals();
        }
    });
    connect(version_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (!version_combo_ || index < 0) {
            return;
        }
        selectProjectVersion(version_combo_->itemData(index).toString());
    });
    connect(files_table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (!files_table_ || row < 0 || row >= files_table_->rowCount()) {
            return;
        }
        if (auto* pathItem = files_table_->item(row, 6)) {
            selectProjectVersion(pathItem->text());
        }
    });
    connect(tabs_, &QTabWidget::currentChanged, this, [this](int) {
        if (!tabs_) {
            return;
        }
        if (channel_rack_canvas_ && tabs_->currentWidget() == channel_rack_canvas_->parentWidget()) {
            ensureChannelRackPreview();
        } else if (mixer_canvas_ && tabs_->currentWidget() == mixer_canvas_) {
            ensureMixerPreview();
        }
    });
    connect(arrangement_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (!canvas_ || index < 0) {
            return;
        }
        if (isVersionControlActive() && version_control_view_ && version_control_view_->comparison()
            && version_control_view_->displayMode() == 0) {
            canvas_->setComparison(*version_control_view_->comparison(), arrangement_combo_->currentData().toInt());
            canvas_->fitToWidth();
        } else {
            canvas_->setArrangementIndex(arrangement_combo_->currentData().isValid()
                                             ? arrangement_combo_->currentData().toInt()
                                             : index);
        }
    });
    connect(channel_rack_pattern_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (channel_rack_canvas_) {
            channel_rack_canvas_->setPatternIndex(index);
        }
    });
    connect(channel_rack_filter_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (!channel_rack_canvas_ || !channel_rack_filter_combo_) {
            return;
        }
        const auto group = channel_rack_filter_combo_->itemData(index).toString();
        channel_rack_canvas_->setFilterGroup(group);
        if (channel_rack_pattern_combo_) {
            const bool hasPatterns = preview_ && !preview_->patterns.empty();
            channel_rack_pattern_combo_->setEnabled(hasPatterns && !isAutomationFilterName(group));
            channel_rack_pattern_combo_->setToolTip(isAutomationFilterName(group) ? QStringLiteral("Patterns are ignored for automation lanes") : QString());
        }
    });

    const auto setBrowserMode = [this](int index) {
        index = index == 0 ? 0 : 1;
        if (midi_view_combo_ && midi_view_combo_->currentIndex() != index) {
            const QSignalBlocker blocker(midi_view_combo_);
            midi_view_combo_->setCurrentIndex(index);
        }
        if (samples_view_combo_ && samples_view_combo_->currentIndex() != index) {
            const QSignalBlocker blocker(samples_view_combo_);
            samples_view_combo_->setCurrentIndex(index);
        }
        if (midi_stack_) {
            midi_stack_->setCurrentIndex(index);
        }
        if (samples_stack_) {
            samples_stack_->setCurrentIndex(index);
        }
        last_project_midi_preview_row_ = -1;
        last_project_sample_preview_row_ = -1;
        updateProjectPlayerVisibility();
        updateProjectMidiPlayer();
        updateProjectSamplePlayer();
        if (preview_controller_) {
            repaintProjectPreviewId(preview_controller_->activeId());
        }
        project_waveform_prefetch_timer_.start();
    };
    connect(midi_view_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, setBrowserMode);
    connect(samples_view_combo_, qOverload<int>(&QComboBox::currentIndexChanged), this, setBrowserMode);
    connect(tabs_, &QTabWidget::currentChanged, this, [this, midiPage, samplesPage](int index) {
        if (tabs_ && (tabs_->widget(index) == midiPage || tabs_->widget(index) == samplesPage)) {
            project_waveform_prefetch_timer_.start();
        }
    });
    connect(sample_delegate_, &SampleCardDelegate::previewClicked, this, [this](int row, double startRatio) {
        playProjectSampleRow(row, startRatio);
    });
    connect(sample_delegate_, &SampleCardDelegate::detailsClicked, this, [this](int row) {
        if (samples_content_view_) {
            samples_content_view_->setCurrentIndex(project_sample_model_.index(row, 0));
        }
        if (const auto* item = project_sample_model_.rowAt(row)) {
            SampleDetailDialog dialog(*item, this);
            dialog.exec();
        }
    });
    connect(midi_delegate_, &MidiPatternCardDelegate::previewClicked, this, [this](int row, double startRatio) {
        playProjectMidiRow(row, startRatio);
    });
    connect(midi_delegate_, &MidiPatternCardDelegate::detailsClicked, this, [this](int row) {
        if (midi_content_view_) {
            midi_content_view_->setCurrentIndex(project_midi_model_.index(row, 0));
        }
        if (const auto* item = project_midi_model_.rowAt(row)) {
            MidiPatternDetailDialog dialog(*item, this);
            dialog.exec();
        }
    });
    const auto requestSimilarSamples = [this]() {
        if (const auto* row = project_sample_model_.rowAt(selectedProjectSampleRow()); row && !row->sample_key.empty()) {
            emit similarSamplesRequested(text(row->sample_key), QFileInfo(text(row->sample_path)).fileName());
        }
    };
    connect(static_cast<DragSampleListView*>(samples_content_view_), &DragSampleListView::findSimilarRequested, this, requestSimilarSamples);
    connect(static_cast<DragSampleTableView*>(samples_table_), &DragSampleTableView::findSimilarRequested, this, requestSimilarSamples);
    connect(samples_content_view_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() {
        project_waveform_prefetch_timer_.start();
    });
    const auto syncMidiSelection = [this](QAbstractItemView* other, const QModelIndex& current) {
        if (other && current.isValid() && other->currentIndex() != current) {
            other->setCurrentIndex(current);
        }
        updateProjectMidiPlayer();
    };
    connect(midi_content_view_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this, syncMidiSelection](const QModelIndex& current) {
        syncMidiSelection(midi_table_, current);
    });
    connect(midi_table_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this, syncMidiSelection](const QModelIndex& current) {
        syncMidiSelection(midi_content_view_, current);
    });
    const auto syncSampleSelection = [this](QAbstractItemView* other, const QModelIndex& current) {
        if (other && current.isValid() && other->currentIndex() != current) {
            other->setCurrentIndex(current);
        }
        updateProjectSamplePlayer();
    };
    connect(samples_content_view_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this, syncSampleSelection](const QModelIndex& current) {
        syncSampleSelection(samples_table_, current);
    });
    connect(samples_table_->selectionModel(), &QItemSelectionModel::currentChanged, this, [this, syncSampleSelection](const QModelIndex& current) {
        syncSampleSelection(samples_content_view_, current);
    });
    connect(midi_player_panel_->previousButton(), &QToolButton::clicked, this, [this]() {
        playProjectMidiRow(project_midi_player_history_.stepRow(selectedProjectMidiRow(), project_midi_model_.rowCount(), -1, midi_player_panel_->shuffleEnabled()));
    });
    connect(midi_player_panel_->playButton(), &QToolButton::clicked, this, [this]() { toggleSelectedPreview(); });
    connect(midi_player_panel_->stopButton(), &QToolButton::clicked, this, [this]() {
        project_player_stop_requested_ = true;
        if (preview_controller_) {
            preview_controller_->stop();
        }
    });
    connect(midi_player_panel_->nextButton(), &QToolButton::clicked, this, [this]() {
        playProjectMidiRow(project_midi_player_history_.stepRow(selectedProjectMidiRow(), project_midi_model_.rowCount(), 1, midi_player_panel_->shuffleEnabled()));
    });
    connect(sample_player_panel_->previousButton(), &QToolButton::clicked, this, [this]() {
        playProjectSampleRow(project_sample_player_history_.stepRow(selectedProjectSampleRow(), project_sample_model_.rowCount(), -1, sample_player_panel_->shuffleEnabled()));
    });
    connect(sample_player_panel_->playButton(), &QToolButton::clicked, this, [this]() { toggleSelectedPreview(); });
    connect(sample_player_panel_->stopButton(), &QToolButton::clicked, this, [this]() {
        project_player_stop_requested_ = true;
        if (preview_controller_) {
            preview_controller_->stop();
        }
    });
    connect(sample_player_panel_->nextButton(), &QToolButton::clicked, this, [this]() {
        playProjectSampleRow(project_sample_player_history_.stepRow(selectedProjectSampleRow(), project_sample_model_.rowCount(), 1, sample_player_panel_->shuffleEnabled()));
    });
    project_waveform_prefetch_timer_.setSingleShot(true);
    project_waveform_prefetch_timer_.setInterval(90);
    connect(&project_waveform_prefetch_timer_, &QTimer::timeout, this, &PlaylistPreviewView::prefetchProjectSampleWaveforms);
    updateHeader();
    rebuildChannelRackControls();
    populateProjectTables();
    updateProjectPlayerVisibility();
}

void PlaylistPreviewView::updateSummary() {
    if (!preview_) {
        summary_label_->setText(preview_error_.isEmpty() ? QStringLiteral("No playlist preview loaded.")
                                                         : QStringLiteral("Couldn't load the playlist preview."));
        return;
    }
    std::size_t clips = 0;
    std::size_t nonemptyTracks = 0;
    std::size_t mixerEffects = 0;
    for (const auto& arrangement : preview_->arrangements) {
        clips += arrangement.clips.size();
        nonemptyTracks += static_cast<std::size_t>(std::count_if(arrangement.tracks.begin(), arrangement.tracks.end(), [](const flp::PlaylistTrack& track) {
            return !track.clips.empty();
        }));
    }
    for (const auto& track : preview_->mixer.tracks) {
        mixerEffects += track.effects.size();
    }
    using session_atlas::ui::countText;
    summary_label_->setText(QStringList{
        countText(preview_->arrangements.size(), QStringLiteral("arrangement"), QStringLiteral("arrangements")),
        countText(nonemptyTracks, QStringLiteral("populated track"), QStringLiteral("populated tracks")),
        countText(clips, QStringLiteral("clip"), QStringLiteral("clips")),
        countText(preview_->patterns.size(), QStringLiteral("pattern"), QStringLiteral("patterns")),
        countText(preview_->channels.size(), QStringLiteral("channel"), QStringLiteral("channels")),
        countText(preview_->mixer.tracks.size(), QStringLiteral("mixer track"), QStringLiteral("mixer tracks")),
        countText(mixerEffects, QStringLiteral("effect"), QStringLiteral("effects")),
    }.join(QStringLiteral("  |  ")));
}

void PlaylistPreviewView::updateHeader() {
    if (!title_label_ || !path_label_ || !metrics_label_) {
        return;
    }
    const auto setOverview = [](QLabel* label, const QString& value) {
        if (label) {
            label->setText(value);
        }
    };

    if (!detail_) {
        if (versions_button_) {
            versions_button_->setEnabled(false);
            versions_button_->setVisible(false);
        }
        if (version_combo_) {
            const QSignalBlocker blocker(version_combo_);
            version_combo_->clear();
            version_combo_->setEnabled(false);
        }
        if (project_title_stack_ && title_label_) {
            project_title_stack_->setCurrentWidget(title_label_);
        }
        title_label_->setText(group_key_.isEmpty() ? QStringLiteral("Project View") : QStringLiteral("Loading project..."));
        path_label_->setText(group_key_.isEmpty()
                                 ? QStringLiteral("Select a project to inspect playlist, MIDI, samples, and plugins.")
                                 : QStringLiteral("Loading project context..."));
        path_label_->setToolTip(path_label_->text());
        metrics_label_->setText(group_key_.isEmpty() ? QString() : htmlSpan(QStringLiteral("Loading project metadata"), ThemeRole::TextSecondary));
        if (health_chip_) {
            health_chip_->setText(group_key_.isEmpty() ? QStringLiteral("No project") : QStringLiteral("Loading"));
            session_atlas::ui::setStatusTone(health_chip_, session_atlas::ui::StatusTone::Neutral);
        }
        if (notes_label_) {
            notes_label_->setText(QStringLiteral("No project loaded."));
        }
        for (auto* label : {overview_file_label_, overview_session_label_, overview_content_label_, overview_dates_label_}) {
            setOverview(label, QStringLiteral("No project loaded."));
        }
        return;
    }

    ensureSelectedProjectPath();
    populateVersionSelector();
    const auto& project = *selectedProjectRecord();
    if (versions_button_) {
        const bool hasVersions = detail_->files.size() > 1;
        versions_button_->setEnabled(hasVersions);
        versions_button_->setVisible(hasVersions);
    }
    title_label_->setText(text(!project.file_name.empty()
                                   ? project.file_name
                                   : (project.group_name.empty() ? detail_->group_key : project.group_name)));
    path_label_->setText(text(project.path));
    path_label_->setToolTip(text(project.path));
    auto missingRefs = detail_->health.missing_sample_count + detail_->health.missing_plugin_path_count;
    auto unverifiedRefs = detail_->health.unresolved_sample_count + detail_->health.unresolved_plugin_path_count;
    auto deferredRefs = detail_->health.deferred_sample_count + detail_->health.deferred_plugin_path_count;
    // The Health tab lists live item statuses; keep the chip in agreement with it
    if (!detail_->health_items.empty()) {
        const auto countStatus = [this](const char* status) {
            return static_cast<std::size_t>(std::count_if(detail_->health_items.begin(), detail_->health_items.end(), [status](const auto& item) {
                return item.status == status;
            }));
        };
        missingRefs = countStatus("missing");
        unverifiedRefs = countStatus("unresolved");
        deferredRefs = countStatus("deferred");
    }
    if (health_chip_) {
        if (missingRefs > 0) {
            health_chip_->setText(QStringLiteral("%1 missing").arg(static_cast<qulonglong>(missingRefs)));
            session_atlas::ui::setStatusTone(health_chip_, session_atlas::ui::StatusTone::Error);
        } else if (unverifiedRefs > 0) {
            health_chip_->setText(QStringLiteral("%1 unverified").arg(static_cast<qulonglong>(unverifiedRefs)));
            session_atlas::ui::setStatusTone(health_chip_, session_atlas::ui::StatusTone::Warning);
        } else if (deferredRefs > 0) {
            health_chip_->setText(QStringLiteral("Health check needed"));
            session_atlas::ui::setStatusTone(health_chip_, session_atlas::ui::StatusTone::Neutral);
        } else {
            health_chip_->setText(QStringLiteral("Health OK"));
            session_atlas::ui::setStatusTone(health_chip_, session_atlas::ui::StatusTone::Success);
        }
        health_chip_->setToolTip({});
        if (!preview_error_.isEmpty()) {
            health_chip_->setText(QFileInfo::exists(text(project.path)) ? QStringLiteral("Load failed") : QStringLiteral("File missing"));
            session_atlas::ui::setStatusTone(health_chip_, session_atlas::ui::StatusTone::Error);
            health_chip_->setToolTip(preview_error_);
        }
    }
    const auto metricLabel = [](const QString& label) {
        return htmlSpan(label, ThemeRole::TextSecondary);
    };
    const auto metricValue = [](const QString& value) {
        return htmlSpan(value, ThemeRole::TextPrimary);
    };
    const std::size_t midiCount = selected_project_entry_
        ? selected_project_entry_->midi_patterns.size()
        : (preview_ ? preview_->patterns.size() : detail_->midi_patterns.size());
    const std::size_t sampleCount = selected_project_entry_
        ? selected_project_entry_->samples.size()
        : (selectedProjectIsRepresentative() ? detail_->samples.size() : project.sample_count);
    const std::size_t pluginCount = selected_project_entry_
        ? selected_project_entry_->plugins.size()
        : (selectedProjectIsRepresentative() ? detail_->plugins.size() : project.plugin_count);
    metrics_label_->setText(QStringLiteral(
                                "%1 %2&nbsp;&nbsp; "
                                "%3 %4&nbsp;&nbsp; "
                                "%5 %6&nbsp;&nbsp; "
                                "%7 %8&nbsp;&nbsp; "
                                "%9 %10&nbsp;&nbsp; "
                                "%11 %12")
                                .arg(metricLabel(QStringLiteral("Tempo")))
                                .arg(metricValue(maybeTempoText(project.tempo_bpm)))
                                .arg(metricLabel(QStringLiteral("Time")))
                                .arg(metricValue(secondsText(project.time_spent_seconds)))
                                .arg(metricLabel(QStringLiteral("FL")))
                                .arg(metricValue(text(project.fl_version).isEmpty() ? QStringLiteral("-") : text(project.fl_version)))
                                .arg(metricLabel(QStringLiteral("MIDI")))
                                .arg(metricValue(numberText(midiCount)))
                                .arg(metricLabel(QStringLiteral("Samples")))
                                .arg(metricValue(numberText(sampleCount)))
                                .arg(metricLabel(QStringLiteral("Plugins")))
                                .arg(metricValue(numberText(pluginCount))));

    const auto escaped = [](const QString& value) {
        return value.isEmpty() ? QStringLiteral("-") : value.toHtmlEscaped();
    };
    const auto line = [&escaped](const QString& label, const QString& value) {
        return QStringLiteral("<b>%1</b>&nbsp; %2").arg(label.toHtmlEscaped(), escaped(value));
    };
    setOverview(overview_file_label_,
                QStringList{
                    line(QStringLiteral("File"), text(project.file_name)),
                    line(QStringLiteral("Path"), text(project.path)),
                    line(QStringLiteral("FL version"), text(project.fl_version)),
                    line(QStringLiteral("Versions"), numberText(detail_->files.size())),
                }.join(QStringLiteral("<br>")));
    setOverview(overview_session_label_,
                QStringList{
                    line(QStringLiteral("Tempo"), maybeTempoText(project.tempo_bpm)),
                    line(QStringLiteral("Key"), text(project.key_signature)),
                    line(QStringLiteral("Time signature"), text(project.time_signature_summary)),
                    line(QStringLiteral("PPQ"), numberText(project.ppq)),
                }.join(QStringLiteral("<br>")));
    setOverview(overview_content_label_,
                QStringList{
                    line(QStringLiteral("Channels"), numberText(project.channel_count)),
                    line(QStringLiteral("MIDI patterns"), numberText(midiCount)),
                    line(QStringLiteral("Samples"), numberText(sampleCount)),
                    line(QStringLiteral("Plugins"), numberText(pluginCount)),
                    line(QStringLiteral("Events"), numberText(project.event_count)),
                }.join(QStringLiteral("<br>")));
    setOverview(overview_dates_label_,
                QStringList{
                    line(QStringLiteral("Created"), text(project.created_on)),
                    line(QStringLiteral("Modified"), text(project.modified)),
                    line(QStringLiteral("Parsed"), text(project.parsed_at)),
                    line(QStringLiteral("Tracked time"), secondsText(project.time_spent_seconds)),
                }.join(QStringLiteral("<br>")));

    QStringList notes;
    if (!project.title.empty()) {
        notes << line(QStringLiteral("Title"), text(project.title));
    }
    if (!project.artists.empty()) {
        notes << line(QStringLiteral("Artists"), text(project.artists));
    }
    if (!project.genre.empty()) {
        notes << line(QStringLiteral("Genre"), text(project.genre));
    }
    if (!detail_->user_state.tags.empty()) {
        notes << line(QStringLiteral("Tags"), text(detail_->user_state.tags));
    }
    if (!project.comments.empty()) {
        notes << QStringLiteral("<b>Project comments</b><br>%1").arg(text(project.comments).toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
    }
    if (!detail_->user_state.notes.empty()) {
        notes << QStringLiteral("<b>Catalog notes</b><br>%1").arg(text(detail_->user_state.notes).toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
    }
    setOverview(notes_label_, notes.isEmpty() ? QStringLiteral("No project notes or metadata saved.") : notes.join(QStringLiteral("<br><br>")));
}

void PlaylistPreviewView::ensureChannelRackPreview() {
    if (!preview_ || !channel_rack_canvas_ || channel_rack_preview_loaded_) {
        return;
    }
    rebuildChannelRackControlsFor(&*preview_);
    channel_rack_canvas_->setPreview(*preview_);
    channel_rack_preview_loaded_ = true;
    if (channel_rack_pattern_combo_) {
        channel_rack_canvas_->setPatternIndex(channel_rack_pattern_combo_->currentIndex());
    }
    if (channel_rack_filter_combo_) {
        channel_rack_canvas_->setFilterGroup(channel_rack_filter_combo_->currentData().toString());
    }
}

void PlaylistPreviewView::ensureMixerPreview() {
    if (!preview_ || !mixer_canvas_ || mixer_preview_loaded_) {
        return;
    }
    mixer_canvas_->setMixer(*preview_);
    mixer_preview_loaded_ = true;
}

void PlaylistPreviewView::rebuildChannelRackControls() {
    rebuildChannelRackControlsFor(preview_ ? &*preview_ : nullptr);
}

void PlaylistPreviewView::rebuildChannelRackControlsFor(const flp::PlaylistPreview* preview) {
    if (!channel_rack_pattern_combo_ || !channel_rack_filter_combo_) {
        return;
    }

    {
        const QSignalBlocker blocker(channel_rack_pattern_combo_);
        channel_rack_pattern_combo_->clear();
        const int initialPatternIndex = firstPatternWithNotes(preview);
        if (preview && !preview->patterns.empty()) {
            for (const auto& pattern : preview->patterns) {
                QString label = text(pattern.name);
                if (label.isEmpty()) {
                    label = QStringLiteral("Pattern %1").arg(pattern.id);
                }
                channel_rack_pattern_combo_->addItem(label);
            }
            channel_rack_pattern_combo_->setCurrentIndex(initialPatternIndex);
            channel_rack_pattern_combo_->setEnabled(true);
            channel_rack_pattern_combo_->setToolTip(QString());
        } else {
            channel_rack_pattern_combo_->addItem(QStringLiteral("No patterns"));
            channel_rack_pattern_combo_->setEnabled(false);
            channel_rack_pattern_combo_->setToolTip(QString());
        }
    }

    {
        const QSignalBlocker blocker(channel_rack_filter_combo_);
        channel_rack_filter_combo_->clear();
        channel_rack_filter_combo_->addItem(QStringLiteral("All"), QString());
        QStringList groups;
        if (preview) {
            bool hasAutomationChannels = false;
            for (const auto& channel : preview->channels) {
                hasAutomationChannels = hasAutomationChannels || isAutomationChannel(channel);
                const auto group = text(channel.group_name);
                if (!group.isEmpty() && !groups.contains(group, Qt::CaseInsensitive)) {
                    groups.push_back(group);
                }
            }
            if (hasAutomationChannels && !groups.contains(QStringLiteral("Automation"), Qt::CaseInsensitive)) {
                groups.push_back(QStringLiteral("Automation"));
            }
        }
        groups.sort(Qt::CaseInsensitive);
        for (const auto& group : groups) {
            channel_rack_filter_combo_->addItem(group, group);
        }
        channel_rack_filter_combo_->setCurrentIndex(0);
        channel_rack_filter_combo_->setEnabled(channel_rack_filter_combo_->count() > 1);
    }

    if (channel_rack_canvas_) {
        channel_rack_canvas_->setPatternIndex(firstPatternWithNotes(preview));
        channel_rack_canvas_->setFilterGroup({});
    }
}

void PlaylistPreviewView::populateProjectTables() {
    if (!files_table_ || !midi_table_ || !samples_table_ || !plugins_table_ || !health_table_) {
        return;
    }

    files_table_->setSortingEnabled(false);
    plugins_table_->setSortingEnabled(false);
    health_table_->setSortingEnabled(false);
    files_table_->setRowCount(0);
    last_project_midi_preview_row_ = -1;
    last_project_sample_preview_row_ = -1;
    project_midi_player_history_.clear();
    project_sample_player_history_.clear();
    project_midi_model_.setRows({});
    project_sample_model_.setRows({});
    plugins_table_->setRowCount(0);
    health_table_->setRowCount(0);
    if (!detail_) {
        updateProjectMidiPlayer();
        updateProjectSamplePlayer();
        files_table_->setSortingEnabled(true);
        plugins_table_->setSortingEnabled(true);
        health_table_->setSortingEnabled(true);
        return;
    }

    ensureSelectedProjectPath();
    const auto& project = *selectedProjectRecord();
    const bool selectedRepresentative = selectedProjectIsRepresentative();
    const auto* selectedEntry = selected_project_entry_
        && sameProjectPath(text(selected_project_entry_->project.path), text(project.path))
            ? &*selected_project_entry_
            : nullptr;

    const auto files = sortedProjectFiles(*detail_);
    files_table_->setRowCount(static_cast<int>(files.size()));
    for (int row = 0; row < static_cast<int>(files.size()); ++row) {
        const auto& file = *files[static_cast<std::size_t>(row)];
        const bool isSelected = sameProjectPath(text(file.path), selected_project_path_);
        const auto tooltip = projectVersionToolTip(file, row, static_cast<int>(files.size()));
        const auto path = text(file.path);
        const auto role = isSelected ? QStringLiteral("Selected")
                                     : (row == 0 ? QStringLiteral("Latest") : QStringLiteral("Older %1").arg(row));
        const auto setFileCell = [&](int column, const QString& value) {
            auto* item = tableItem(value);
            item->setToolTip(tooltip);
            item->setData(Qt::UserRole, path);
            if (isSelected) {
                auto font = item->font();
                font.setBold(true);
                item->setFont(font);
                item->setData(Qt::ForegroundRole, theme(ThemeRole::TextPrimary));
                item->setData(Qt::BackgroundRole, themeAlpha(ThemeRole::Accent, 32));
            }
            files_table_->setItem(row, column, item);
        };
        setFileCell(0, role);
        setFileCell(1, text(file.file_name));
        setFileCell(2, compactProjectDateText(file));
        setFileCell(3, text(file.fl_version));
        setFileCell(4, maybeTempoText(file.tempo_bpm));
        setFileCell(5, bytesText(file.size));
        setFileCell(6, path);
    }

    std::vector<catalog::MidiPatternRow> midiRows;
    const auto addMidiRow = [&](const catalog::MidiPatternRecord& pattern, int row) {
        const flp::PlaylistPattern* playlistPattern = nullptr;
        if (preview_) {
            const auto found = std::find_if(preview_->patterns.begin(), preview_->patterns.end(), [&pattern](const flp::PlaylistPattern& item) {
                return item.id == pattern.pattern_id;
            });
            if (found != preview_->patterns.end()) {
                playlistPattern = &*found;
            }
        }
        catalog::MidiPatternRow item;
        item.id = -static_cast<std::int64_t>(detail_->representative_project_id * 1000000LL + static_cast<long long>(pattern.pattern_id) + 1LL);
        item.project_id = selectedRepresentative ? detail_->representative_project_id : 0;
        item.pattern = playlistPattern ? midiRecordFromPlaylistPattern(*playlistPattern, &pattern, preview_ ? &*preview_ : nullptr) : pattern;
        item.group_key = detail_->group_key;
        item.group_name = project.group_name;
        item.file_name = project.file_name;
        item.path = project.path;
        item.modified = project.modified;
        item.fl_version = project.fl_version;
        midiRows.push_back(std::move(item));
    };
    if (selectedEntry) {
        midiRows.reserve(selectedEntry->midi_patterns.size());
        for (int row = 0; row < static_cast<int>(selectedEntry->midi_patterns.size()); ++row) {
            addMidiRow(selectedEntry->midi_patterns[static_cast<std::size_t>(row)], row);
        }
    } else if (selectedRepresentative) {
        midiRows.reserve(detail_->midi_patterns.size());
        for (int row = 0; row < static_cast<int>(detail_->midi_patterns.size()); ++row) {
            addMidiRow(detail_->midi_patterns[static_cast<std::size_t>(row)], row);
        }
    }
    if (midiRows.empty() && preview_) {
        midiRows.reserve(preview_->patterns.size());
        for (int row = 0; row < static_cast<int>(preview_->patterns.size()); ++row) {
            const auto& pattern = preview_->patterns[static_cast<std::size_t>(row)];
            catalog::MidiPatternRow item;
            item.id = -static_cast<std::int64_t>(detail_->representative_project_id * 1000000LL + static_cast<long long>(pattern.id) + 1LL);
            item.project_id = selectedRepresentative ? detail_->representative_project_id : 0;
            item.pattern = midiRecordFromPlaylistPattern(pattern, nullptr, &*preview_);
            item.group_key = detail_->group_key;
            item.group_name = project.group_name;
            item.file_name = project.file_name;
            item.path = project.path;
            item.modified = project.modified;
            item.fl_version = project.fl_version;
            midiRows.push_back(std::move(item));
        }
    }
    project_midi_model_.setRows(std::move(midiRows));

    auto healthStatusForSample = [this](const std::string& samplePath) {
        for (const auto& item : detail_->health_items) {
            if (item.kind == "sample" && item.path == samplePath) {
                return QStringList{text(item.status), text(item.resolved_path)};
            }
        }
        return QStringList{QStringLiteral("unchecked"), QString()};
    };
    std::vector<catalog::SampleRow> sampleRows;
    const auto addSampleRow = [&](const catalog::SampleRecord& sample, const QStringList& status) {
        catalog::SampleRow item;
        item.sample_key = sample.sample_path;
        item.sample_path = sample.sample_path;
        item.tempo_min_bpm = sample.tempo_min_bpm;
        item.tempo_max_bpm = sample.tempo_max_bpm;
        item.reference_count = 1;
        item.project_files = 1;
        item.project_families = 1;
        item.latest_modified = project.modified;
        item.resolved_path = status.value(1).toStdString();
        const auto state = status.value(0);
        item.found_count = state == QStringLiteral("found") ? 1 : 0;
        item.missing_count = state == QStringLiteral("missing") ? 1 : 0;
        item.unresolved_count = state == QStringLiteral("unresolved") ? 1 : 0;
        sampleRows.push_back(std::move(item));
    };
    if (selectedEntry) {
        sampleRows.reserve(selectedEntry->samples.size());
        for (const auto& sample : selectedEntry->samples) {
            addSampleRow(sample, {QStringLiteral("unchecked"), QString()});
        }
    } else if (selectedRepresentative) {
        sampleRows.reserve(detail_->samples.size());
        for (const auto& sample : detail_->samples) {
            addSampleRow(sample, healthStatusForSample(sample.sample_path));
        }
    } else if (preview_) {
        std::unordered_map<std::string, std::size_t> sampleIndex;
        const auto addPreviewSample = [&](const std::string& samplePath, const std::string& resolvedPath) {
            if (samplePath.empty()) {
                return;
            }
            if (const auto found = sampleIndex.find(samplePath); found != sampleIndex.end()) {
                auto& row = sampleRows[found->second];
                ++row.reference_count;
                if (row.resolved_path.empty() && !resolvedPath.empty()) {
                    row.resolved_path = resolvedPath;
                }
                return;
            }
            sampleIndex.emplace(samplePath, sampleRows.size());
            catalog::SampleRecord sample;
            sample.sample_path = samplePath;
            addSampleRow(sample, {QStringLiteral("unchecked"), text(resolvedPath)});
        };
        for (const auto& channel : preview_->channels) {
            addPreviewSample(channel.sample_path, {});
        }
        for (const auto& arrangement : preview_->arrangements) {
            for (const auto& clip : arrangement.clips) {
                addPreviewSample(clip.sample_path, clip.resolved_sample_path);
            }
            for (const auto& track : arrangement.tracks) {
                for (const auto& clip : track.clips) {
                    addPreviewSample(clip.sample_path, clip.resolved_sample_path);
                }
            }
        }
    }
    project_sample_model_.setRows(std::move(sampleRows));
    project_waveform_prefetch_timer_.start();

    std::vector<catalog::PluginRecord> pluginRows;
    if (selectedEntry) {
        pluginRows = selectedEntry->plugins;
    } else if (selectedRepresentative) {
        pluginRows = detail_->plugins;
    }
    if (pluginRows.empty() && preview_) {
        std::unordered_set<std::string> seenPlugins;
        for (const auto& track : preview_->mixer.tracks) {
            for (const auto& effect : track.effects) {
                catalog::PluginRecord plugin;
                plugin.plugin_name = !effect.display_name.empty() ? effect.display_name : (!effect.name.empty() ? effect.name : effect.internal_name);
                plugin.plugin_path = effect.plugin_path;
                plugin.vendor = effect.vendor;
                if (plugin.plugin_name.empty() && plugin.plugin_path.empty() && plugin.vendor.empty()) {
                    continue;
                }
                const auto key = plugin.plugin_name + "\n" + plugin.plugin_path + "\n" + plugin.vendor;
                if (seenPlugins.insert(key).second) {
                    pluginRows.push_back(std::move(plugin));
                }
            }
        }
    }

    plugins_table_->setRowCount(static_cast<int>(pluginRows.size()));
    for (int row = 0; row < static_cast<int>(pluginRows.size()); ++row) {
        const auto& plugin = pluginRows[static_cast<std::size_t>(row)];
        setTableCell(plugins_table_, row, 0, text(plugin.plugin_name));
        setTableCell(plugins_table_, row, 1, text(plugin.vendor));
        setTableCell(plugins_table_, row, 2, text(plugin.plugin_path));
    }

    if (selectedRepresentative) {
        health_table_->setRowCount(static_cast<int>(detail_->health_items.size()));
        for (int row = 0; row < static_cast<int>(detail_->health_items.size()); ++row) {
            const auto& item = detail_->health_items[static_cast<std::size_t>(row)];
            setTableCell(health_table_, row, 0, text(item.kind));
            setTableCell(health_table_, row, 1, text(item.label));
            setTableCell(health_table_, row, 2, text(item.status));
            setTableCell(health_table_, row, 3, item.resolved_path.empty() ? text(item.path) : text(item.resolved_path));
            setTableCell(health_table_, row, 4, text(item.reason));
        }
    } else {
        health_table_->setRowCount(1);
        setTableCell(health_table_, 0, 0, QStringLiteral("version"));
        setTableCell(health_table_, 0, 1, QStringLiteral("Selected file"));
        setTableCell(health_table_, 0, 2, QStringLiteral("not checked"));
        setTableCell(health_table_, 0, 3, text(project.path));
        setTableCell(health_table_, 0, 4, QStringLiteral("Health rows are indexed for the latest representative version."));
    }
    files_table_->setSortingEnabled(true);
    files_table_->sortItems(2, Qt::DescendingOrder);
    for (int row = 0; row < files_table_->rowCount(); ++row) {
        if (auto* pathItem = files_table_->item(row, 6); pathItem && sameProjectPath(pathItem->text(), selected_project_path_)) {
            files_table_->selectRow(row);
            break;
        }
    }
    plugins_table_->setSortingEnabled(true);
    health_table_->setSortingEnabled(true);
    updateProjectMidiPlayer();
    updateProjectSamplePlayer();
}

void PlaylistPreviewView::prefetchProjectSampleWaveforms() {
    if (!preview_controller_ || !samples_content_view_ || !samples_stack_ || samples_stack_->currentWidget() != samples_content_view_) {
        return;
    }
    const auto range = visibleGridRows(samples_content_view_, project_sample_model_.rowCount(), 240);
    if (range.last < range.first) {
        return;
    }

    int requested = 0;
    for (int row = range.first; row <= range.last; ++row) {
        const auto* item = project_sample_model_.rowAt(row);
        if (!item) {
            continue;
        }
        const auto path = !item->resolved_path.empty() ? text(item->resolved_path) : text(item->sample_path);
        if (path.isEmpty()) {
            continue;
        }
        if (preview_controller_->requestSampleWaveform(QStringLiteral("sample:%1").arg(path), path)
            && ++requested >= 48) {
            break;
        }
    }
}

void PlaylistPreviewView::repaintProjectPreviewId(const QString& previewId) {
    if (!last_project_preview_id_.isEmpty() && last_project_preview_id_ != previewId) {
        repaintProjectMidiPreviewRow(last_project_midi_preview_row_);
        repaintProjectSamplePreviewRow(last_project_sample_preview_row_);
        last_project_midi_preview_row_ = -1;
        last_project_sample_preview_row_ = -1;
    }
    if (!previewId.isEmpty()) {
        repaintProjectMidiPreviewId(previewId);
        repaintProjectSamplePreviewId(previewId);
    }
    last_project_preview_id_ = previewId;
}

void PlaylistPreviewView::repaintProjectPreviewProgress(const QString& previewId, double) {
    repaintProjectPreviewId(previewId);
}

void PlaylistPreviewView::repaintProjectMidiPreviewId(const QString& previewId) {
    if (!previewId.startsWith(QStringLiteral("midi:"))) {
        return;
    }
    if (last_project_midi_preview_row_ < 0) {
        last_project_midi_preview_row_ = findVisibleProjectMidiPreviewRow(previewId);
    }
    repaintProjectMidiPreviewRow(last_project_midi_preview_row_);
}

void PlaylistPreviewView::repaintProjectSamplePreviewId(const QString& previewId) {
    if (!previewId.startsWith(QStringLiteral("sample:"))) {
        return;
    }
    if (preview_controller_) {
        if (const auto* waveform = preview_controller_->sampleWaveformDetail(previewId); waveform && waveform->duration_ms > 0.0f) {
            project_sample_model_.setDurationMs(previewId.mid(QStringLiteral("sample:").size()), waveform->duration_ms);
        }
    }
    if (sample_player_waveform_ && ui::samplePlayerWaveformPreviewId(sample_player_waveform_) == previewId) {
        updateProjectPlayerTransports();
    }
    if (last_project_sample_preview_row_ < 0) {
        last_project_sample_preview_row_ = findVisibleProjectSamplePreviewRow(previewId);
    }
    repaintProjectSamplePreviewRow(last_project_sample_preview_row_);
}

void PlaylistPreviewView::repaintProjectMidiPreviewRow(int row) {
    if (!midi_content_view_ || !midi_content_view_->viewport() || row < 0) {
        return;
    }
    const auto rect = midi_content_view_->visualRect(project_midi_model_.index(row, 0));
    if (rect.isValid()) {
        midi_content_view_->viewport()->update(rect.adjusted(-4, -4, 4, 4));
    } else {
        // batched icon layout can lag one tick
        midi_content_view_->viewport()->update();
    }
}

void PlaylistPreviewView::repaintProjectSamplePreviewRow(int row) {
    if (!samples_content_view_ || !samples_content_view_->viewport() || row < 0) {
        return;
    }
    const auto rect = samples_content_view_->visualRect(project_sample_model_.index(row, 0));
    if (rect.isValid()) {
        samples_content_view_->viewport()->update(rect.adjusted(-4, -4, 4, 4));
    } else {
        // batched icon layout can lag one tick
        samples_content_view_->viewport()->update();
    }
}

int PlaylistPreviewView::selectedProjectMidiRow() const {
    return selectedBrowserRow(midi_stack_, midi_content_view_, midi_table_);
}

int PlaylistPreviewView::selectedProjectSampleRow() const {
    return selectedBrowserRow(samples_stack_, samples_content_view_, samples_table_);
}

bool PlaylistPreviewView::toggleSelectedPreview() {
    if (!tabs_ || !preview_controller_) {
        return false;
    }
    if (tabs_->currentIndex() == midi_tab_index_ && selectedProjectMidiRow() >= 0) {
        if (midi_player_roll_ && preview_controller_->isPlaying(ui::midiPlayerRollPreviewId(midi_player_roll_))) {
            project_player_stop_requested_ = true;
            preview_controller_->stop();
        } else {
            playProjectMidiRow(selectedProjectMidiRow());
        }
        return true;
    }
    if (tabs_->currentIndex() == samples_tab_index_ && selectedProjectSampleRow() >= 0) {
        if (sample_player_waveform_ && preview_controller_->isPlaying(ui::samplePlayerWaveformPreviewId(sample_player_waveform_))) {
            project_player_stop_requested_ = true;
            preview_controller_->stop();
        } else {
            playProjectSampleRow(selectedProjectSampleRow());
        }
        return true;
    }
    return false;
}

void PlaylistPreviewView::updateProjectMidiPlayer() {
    const auto* row = project_midi_model_.rowAt(selectedProjectMidiRow());
    const auto previewId = row ? QStringLiteral("midi:%1").arg(row->id) : QString();
    if (midi_player_panel_) {
        midi_player_panel_->setTitle(!row ? QStringLiteral("No MIDI pattern selected")
                                         : !row->pattern.pattern_name.empty() ? text(row->pattern.pattern_name)
                                                                              : text(row->group_name));
    }
    if (midi_player_roll_) {
        ui::setMidiPlayerRollPattern(midi_player_roll_, previewId, row);
    }
    updateProjectPlayerTransports();
}

void PlaylistPreviewView::updateProjectSamplePlayer() {
    const auto* row = project_sample_model_.rowAt(selectedProjectSampleRow());
    const auto path = row ? text(row->resolved_path.empty() ? row->sample_path : row->resolved_path) : QString();
    const auto previewId = path.isEmpty() ? QString() : QStringLiteral("sample:%1").arg(path);
    if (sample_player_panel_) {
        sample_player_panel_->setTitle(row ? session_atlas::ui::fileNameHint(path.isEmpty() ? text(row->sample_path) : path)
                                           : QStringLiteral("No sample selected"));
    }
    if (sample_player_waveform_) {
        ui::setSamplePlayerWaveformSample(sample_player_waveform_, previewId, path);
    }
    if (preview_controller_ && !previewId.isEmpty()) {
        preview_controller_->requestSampleWaveform(previewId, path, true);
        if (const auto* waveform = preview_controller_->sampleWaveformDetail(previewId); waveform && waveform->duration_ms > 0.0f) {
            project_sample_model_.setDurationMs(path, waveform->duration_ms);
        }
    }
    updateProjectPlayerTransports();
}

void PlaylistPreviewView::updateProjectPlayerTransports() {
    const auto* midi = project_midi_model_.rowAt(selectedProjectMidiRow());
    const auto midiId = midi_player_roll_ ? ui::midiPlayerRollPreviewId(midi_player_roll_) : QString();
    const bool midiValid = midi && !midiId.isEmpty();
    const double midiDuration = midiValid ? ui::midiPlayerDurationMs(*midi) : 0.0;
    const bool midiActive = midiValid && preview_controller_ && preview_controller_->isPlaying(midiId);
    if (midi_player_panel_) {
        if (!midiValid) {
            midi_player_panel_->setMeta(QStringLiteral("Choose a pattern to preview notes"));
        } else {
            QStringList details;
            if (!midi->pattern.key_signature.empty() && midi->pattern.key_signature != "Unknown") {
                details.push_back(QStringLiteral("Key %1").arg(text(midi->pattern.key_signature)));
            }
            if (midi->pattern.tempo_bpm) {
                details.push_back(QStringLiteral("Tempo %1 BPM").arg(*midi->pattern.tempo_bpm, 0, 'f', 1));
            }
            details.push_back(session_atlas::ui::countText(midi->pattern.note_count, QStringLiteral("note"), QStringLiteral("notes")));
            details.push_back(session_atlas::ui::countText(midi->pattern.channel_count, QStringLiteral("channel"), QStringLiteral("channels")));
            midi_player_panel_->setMeta(details.join(QStringLiteral(" | ")));
        }
        const double elapsed = midiActive ? midiDuration * std::clamp(preview_controller_->progress(), 0.0, 1.0) : 0.0;
        midi_player_panel_->setTime(QStringLiteral("%1 / %2").arg(ui::browserPlayerClockText(elapsed), ui::browserPlayerClockText(midiDuration)));
        midi_player_panel_->setTransportState(midiValid,
                                              midiActive,
                                              preview_controller_ && !preview_controller_->activeId().isEmpty(),
                                              project_midi_model_.rowCount() > 1);
    }
    if (midi_player_roll_) {
        midi_player_roll_->update();
    }

    const auto* sample = project_sample_model_.rowAt(selectedProjectSampleRow());
    const auto sampleId = sample_player_waveform_ ? ui::samplePlayerWaveformPreviewId(sample_player_waveform_) : QString();
    const bool sampleValid = sample && !sampleId.isEmpty();
    const auto* waveform = sampleValid && preview_controller_ ? preview_controller_->sampleWaveformDetail(sampleId) : nullptr;
    const double sampleDuration = waveform && waveform->duration_ms > 0.0f ? waveform->duration_ms
                                                                           : sampleValid && sample->duration_ms ? *sample->duration_ms : 0.0;
    const bool sampleActive = sampleValid && preview_controller_ && preview_controller_->isPlaying(sampleId);
    if (sample_player_panel_) {
        if (!sampleValid) {
            sample_player_panel_->setMeta(QStringLiteral("Length --:--"));
        } else {
            sample_player_panel_->setMeta(QStringLiteral("%1 refs | Length %2")
                                              .arg(static_cast<qulonglong>(sample->reference_count))
                                              .arg(ui::browserPlayerClockText(sampleDuration)));
        }
        const double elapsed = sampleActive ? sampleDuration * std::clamp(preview_controller_->progress(), 0.0, 1.0) : 0.0;
        sample_player_panel_->setTime(QStringLiteral("%1 / %2").arg(ui::browserPlayerClockText(elapsed), ui::browserPlayerClockText(sampleDuration)));
        sample_player_panel_->setTransportState(sampleValid,
                                                sampleActive,
                                                preview_controller_ && !preview_controller_->activeId().isEmpty(),
                                                project_sample_model_.rowCount() > 1);
    }
    if (sample_player_waveform_) {
        sample_player_waveform_->update();
    }
}

void PlaylistPreviewView::updateProjectPlayerVisibility() {
    if (midi_player_panel_) {
        midi_player_panel_->setVisible(midi_stack_ && midi_stack_->currentWidget() == midi_table_);
    }
    if (sample_player_panel_) {
        sample_player_panel_->setVisible(samples_stack_ && samples_stack_->currentWidget() == samples_table_);
    }
}

void PlaylistPreviewView::playProjectMidiRow(int row, double startRatio) {
    const auto* item = project_midi_model_.rowAt(row);
    if (!item || !preview_controller_) {
        return;
    }
    selectBrowserRow(midi_content_view_, midi_table_, &project_midi_model_, row);
    project_player_stop_requested_ = false;
    project_midi_player_history_.remember(row);
    preview_controller_->playMidiPattern(QStringLiteral("midi:%1").arg(item->id), *item, startRatio);
    updateProjectMidiPlayer();
}

void PlaylistPreviewView::playProjectSampleRow(int row, double startRatio) {
    const auto* item = project_sample_model_.rowAt(row);
    if (!item || !preview_controller_) {
        return;
    }
    const auto path = text(item->resolved_path.empty() ? item->sample_path : item->resolved_path);
    if (path.isEmpty()) {
        return;
    }
    selectBrowserRow(samples_content_view_, samples_table_, &project_sample_model_, row);
    project_player_stop_requested_ = false;
    project_sample_player_history_.remember(row);
    preview_controller_->playSample(QStringLiteral("sample:%1").arg(path), path, startRatio);
    updateProjectSamplePlayer();
}

void PlaylistPreviewView::repaintProjectPlayers() {
    if (!preview_controller_) {
        return;
    }
    const auto activeId = preview_controller_->activeId();
    const auto previousId = project_player_last_active_id_;
    const auto previousProgress = project_player_last_progress_;
    if (!activeId.isEmpty()) {
        project_player_last_active_id_ = activeId;
        project_player_last_progress_ = preview_controller_->progress();
    }
    updateProjectPlayerTransports();

    const auto midiId = midi_player_roll_ ? ui::midiPlayerRollPreviewId(midi_player_roll_) : QString();
    const auto sampleId = sample_player_waveform_ ? ui::samplePlayerWaveformPreviewId(sample_player_waveform_) : QString();
    const bool ended = activeId.isEmpty() && previousProgress >= 0.995 && !project_player_stop_requested_;
    if (ended && previousId == midiId && midi_player_panel_) {
        if (midi_player_panel_->repeatEnabled()) {
            QTimer::singleShot(0, this, [this]() { playProjectMidiRow(selectedProjectMidiRow()); });
        } else if (midi_player_panel_->shuffleEnabled()) {
            QTimer::singleShot(0, this, [this]() {
                playProjectMidiRow(project_midi_player_history_.stepRow(selectedProjectMidiRow(), project_midi_model_.rowCount(), 1, true));
            });
        }
    } else if (ended && previousId == sampleId && sample_player_panel_) {
        if (sample_player_panel_->repeatEnabled()) {
            QTimer::singleShot(0, this, [this]() { playProjectSampleRow(selectedProjectSampleRow()); });
        } else if (sample_player_panel_->shuffleEnabled()) {
            QTimer::singleShot(0, this, [this]() {
                playProjectSampleRow(project_sample_player_history_.stepRow(selectedProjectSampleRow(), project_sample_model_.rowCount(), 1, true));
            });
        }
    }
    if (activeId.isEmpty()) {
        project_player_stop_requested_ = false;
        project_player_last_progress_ = 0.0;
    }
}

int PlaylistPreviewView::findVisibleProjectMidiPreviewRow(const QString& previewId) const {
    if (previewId.isEmpty()) {
        return -1;
    }

    const int rowCount = project_midi_model_.rowCount();
    for (int row = 0; row < rowCount; ++row) {
        if (projectMidiPreviewRowMatches(row, previewId)) {
            return row;
        }
    }
    return -1;
}

int PlaylistPreviewView::findVisibleProjectSamplePreviewRow(const QString& previewId) const {
    if (previewId.isEmpty()) {
        return -1;
    }

    const int rowCount = project_sample_model_.rowCount();
    for (int row = 0; row < rowCount; ++row) {
        if (projectSamplePreviewRowMatches(row, previewId)) {
            return row;
        }
    }
    return -1;
}

bool PlaylistPreviewView::projectMidiPreviewRowMatches(int row, const QString& previewId) const {
    const auto* item = project_midi_model_.rowAt(row);
    return item && QStringLiteral("midi:%1").arg(item->id) == previewId;
}

bool PlaylistPreviewView::projectSamplePreviewRowMatches(int row, const QString& previewId) const {
    return row >= 0 && projectSamplePreviewIdForRow(row) == previewId;
}

QString PlaylistPreviewView::projectSamplePreviewIdForRow(int row) const {
    const auto* item = project_sample_model_.rowAt(row);
    if (!item) {
        return {};
    }
    const auto path = !item->resolved_path.empty() ? text(item->resolved_path) : text(item->sample_path);
    return path.isEmpty() ? QString() : QStringLiteral("sample:%1").arg(path);
}
