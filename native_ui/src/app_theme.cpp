#include "app_theme.h"

#include <QAbstractItemModel>
#include <QApplication>
#include <QAbstractItemView>
#include <QAbstractAnimation>
#include <QBasicTimer>
#include <QBoxLayout>
#include <QComboBox>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEasingCurve>
#include <QElapsedTimer>
#include <QEvent>
#include <QFont>
#include <QFrame>
#include <QGraphicsBlurEffect>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QGuiApplication>
#include <QIcon>
#include <QLabel>
#include <QLayout>
#include <QListView>
#include <QMetaObject>
#include <QMenu>
#include <QMouseEvent>
#include <QMoveEvent>
#include <QPushButton>
#include <QModelIndex>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QParallelAnimationGroup>
#include <QPaintEvent>
#include <QPixmap>
#include <QPolygonF>
#include <QPointer>
#include <QProxyStyle>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollBar>
#include <QShowEvent>
#include <QSizePolicy>
#include <QString>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleOptionMenuItem>
#include <QStyleOptionViewItem>
#include <QStyleOptionSlider>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTimerEvent>
#include <QVariant>
#include <QWidget>

#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <dwmapi.h>
#include <windows.h>
#endif

namespace app_theme {

namespace {

Theme active_theme = Theme::FLStudio;

// Deep slate with FL's green: surfaces step by value, text by a clear three-level ladder
QColor flStudioColor(ColorRole role) {
    switch (role) {
    case ColorRole::Background:
        return QColor(0x1d, 0x24, 0x29);
    case ColorRole::BackgroundRaised:
        return QColor(0x27, 0x30, 0x36);
    case ColorRole::Surface:
        return QColor(0x22, 0x2a, 0x30);
    case ColorRole::SurfaceRaised:
        return QColor(0x2a, 0x34, 0x3b);
    case ColorRole::Glass:
        return QColor(0x2f, 0x3a, 0x42);
    case ColorRole::GlassHover:
        return QColor(0x37, 0x44, 0x4d);
    case ColorRole::Border:
        return QColor(0x14, 0x1a, 0x1e);
    case ColorRole::BorderStrong:
        return QColor(0x45, 0x52, 0x5b);
    case ColorRole::Accent:
        return QColor(146, 215, 86);
    case ColorRole::AccentMuted:
        return QColor(78, 118, 84);
    case ColorRole::AccentBlue:
        return QColor(122, 172, 196);
    case ColorRole::AccentViolet:
        return QColor(164, 140, 192);
    case ColorRole::Success:
        return QColor(146, 215, 86);
    case ColorRole::Warning:
        return QColor(232, 160, 64);
    case ColorRole::Error:
        return QColor(226, 102, 86);
    case ColorRole::TextPrimary:
        return QColor(0xe4, 0xea, 0xec);
    case ColorRole::TextSecondary:
        return QColor(0xa6, 0xb3, 0xb9);
    case ColorRole::TextMuted:
        return QColor(0x74, 0x83, 0x8b);
    case ColorRole::TableBase:
        return QColor(0x24, 0x2d, 0x33);
    case ColorRole::TableAlternate:
        return QColor(0x27, 0x30, 0x36);
    case ColorRole::TableHover:
        return QColor(0x2e, 0x39, 0x40);
    case ColorRole::PlaylistTrackHeader:
        return QColor(0x29, 0x32, 0x39);
    case ColorRole::Selection:
        return QColor(0x33, 0x4d, 0x58);
    case ColorRole::SelectionText:
        return QColor(247, 252, 250);
    }
    return QColor(0xe4, 0xea, 0xec);
}

QColor whiteColor(ColorRole role) {
    switch (role) {
    case ColorRole::Background:
        return QColor(244, 247, 246);
    case ColorRole::BackgroundRaised:
        return QColor(255, 255, 255);
    case ColorRole::Surface:
        return QColor(232, 238, 237);
    case ColorRole::SurfaceRaised:
        return QColor(250, 252, 252);
    case ColorRole::Glass:
        return QColor(222, 232, 230);
    case ColorRole::GlassHover:
        return QColor(210, 224, 222);
    case ColorRole::Border:
        return QColor(188, 202, 202);
    case ColorRole::BorderStrong:
        return QColor(139, 158, 159);
    case ColorRole::Accent:
        return QColor(94, 151, 56);
    case ColorRole::AccentMuted:
        return QColor(136, 174, 121);
    case ColorRole::AccentBlue:
        return QColor(73, 126, 154);
    case ColorRole::AccentViolet:
        return QColor(132, 111, 151);
    case ColorRole::Success:
        return QColor(70, 151, 51);
    case ColorRole::Warning:
        return QColor(184, 117, 38);
    case ColorRole::Error:
        return QColor(190, 72, 62);
    case ColorRole::TextPrimary:
        return QColor(29, 42, 45);
    case ColorRole::TextSecondary:
        return QColor(79, 98, 101);
    case ColorRole::TextMuted:
        return QColor(122, 139, 142);
    case ColorRole::TableBase:
        return QColor(255, 255, 255);
    case ColorRole::TableAlternate:
        return QColor(238, 244, 243);
    case ColorRole::TableHover:
        return QColor(222, 234, 232);
    case ColorRole::PlaylistTrackHeader:
        return QColor(222, 234, 232);
    case ColorRole::Selection:
        return QColor(199, 222, 219);
    case ColorRole::SelectionText:
        return QColor(18, 33, 36);
    }
    return QColor(29, 42, 45);
}

QColor graphiteColor(ColorRole role) {
    switch (role) {
    case ColorRole::Background:
        return QColor(14, 15, 17);
    case ColorRole::BackgroundRaised:
        return QColor(18, 20, 22);
    case ColorRole::Surface:
        return QColor(21, 24, 27);
    case ColorRole::SurfaceRaised:
        return QColor(25, 29, 33);
    case ColorRole::Glass:
        return QColor(30, 34, 38);
    case ColorRole::GlassHover:
        return QColor(36, 41, 46);
    case ColorRole::Border:
        return QColor(48, 56, 64);
    case ColorRole::BorderStrong:
        return QColor(72, 84, 96);
    case ColorRole::Accent:
        return QColor(76, 195, 176);
    case ColorRole::AccentMuted:
        return QColor(48, 119, 112);
    case ColorRole::AccentBlue:
        return QColor(134, 169, 217);
    case ColorRole::AccentViolet:
        return QColor(181, 157, 216);
    case ColorRole::Success:
        return QColor(109, 203, 133);
    case ColorRole::Warning:
        return QColor(217, 167, 83);
    case ColorRole::Error:
        return QColor(225, 103, 103);
    case ColorRole::TextPrimary:
        return QColor(232, 236, 240);
    case ColorRole::TextSecondary:
        return QColor(166, 176, 187);
    case ColorRole::TextMuted:
        return QColor(106, 117, 128);
    case ColorRole::TableBase:
        return QColor(17, 19, 21);
    case ColorRole::TableAlternate:
        return QColor(22, 25, 28);
    case ColorRole::TableHover:
        return QColor(30, 35, 40);
    case ColorRole::PlaylistTrackHeader:
        return QColor(21, 24, 27);
    case ColorRole::Selection:
        return QColor(45, 108, 101);
    case ColorRole::SelectionText:
        return QColor(248, 250, 252);
    }
    return QColor(232, 236, 240);
}

QColor umberColor(ColorRole role) {
    switch (role) {
    case ColorRole::Background:
        return QColor(22, 20, 17);
    case ColorRole::BackgroundRaised:
        return QColor(27, 25, 21);
    case ColorRole::Surface:
        return QColor(31, 29, 24);
    case ColorRole::SurfaceRaised:
        return QColor(37, 34, 28);
    case ColorRole::Glass:
        return QColor(44, 40, 33);
    case ColorRole::GlassHover:
        return QColor(54, 49, 39);
    case ColorRole::Border:
        return QColor(76, 68, 55);
    case ColorRole::BorderStrong:
        return QColor(104, 91, 69);
    case ColorRole::Accent:
        return QColor(143, 169, 132);
    case ColorRole::AccentMuted:
        return QColor(91, 117, 84);
    case ColorRole::AccentBlue:
        return QColor(143, 162, 174);
    case ColorRole::AccentViolet:
        return QColor(174, 146, 150);
    case ColorRole::Success:
        return QColor(134, 184, 112);
    case ColorRole::Warning:
        return QColor(212, 174, 95);
    case ColorRole::Error:
        return QColor(211, 111, 102);
    case ColorRole::TextPrimary:
        return QColor(235, 229, 218);
    case ColorRole::TextSecondary:
        return QColor(184, 174, 159);
    case ColorRole::TextMuted:
        return QColor(129, 119, 103);
    case ColorRole::TableBase:
        return QColor(24, 22, 18);
    case ColorRole::TableAlternate:
        return QColor(31, 29, 24);
    case ColorRole::TableHover:
        return QColor(44, 39, 31);
    case ColorRole::PlaylistTrackHeader:
        return QColor(31, 29, 24);
    case ColorRole::Selection:
        return QColor(84, 103, 72);
    case ColorRole::SelectionText:
        return QColor(248, 244, 235);
    }
    return QColor(235, 229, 218);
}

struct ThemeSeed {
    QColor background;
    QColor surface;
    QColor glass;
    QColor border;
    QColor accent;
    QColor accentBlue;
    QColor accentViolet;
    QColor success;
    QColor warning;
    QColor error;
    QColor text;
};

QColor seededColor(const ThemeSeed& seed, ColorRole role) {
    const bool light = seed.background.lightnessF() >= 0.58;
    switch (role) {
    case ColorRole::Background:
        return seed.background;
    case ColorRole::BackgroundRaised:
        return light ? mix(seed.background, Qt::white, 0.46)
                     : mix(seed.background, seed.surface, 0.48);
    case ColorRole::Surface:
        return seed.surface;
    case ColorRole::SurfaceRaised:
        return light ? mix(seed.surface, Qt::white, 0.58)
                     : mix(seed.surface, seed.text, 0.08);
    case ColorRole::Glass:
        return seed.glass;
    case ColorRole::GlassHover:
        return light ? mix(seed.glass, seed.accent, 0.10)
                     : mix(seed.glass, seed.text, 0.11);
    case ColorRole::Border:
        return seed.border;
    case ColorRole::BorderStrong:
        return light ? mix(seed.border, seed.text, 0.24)
                     : mix(seed.border, seed.text, 0.28);
    case ColorRole::Accent:
        return seed.accent;
    case ColorRole::AccentMuted:
        return mix(seed.accent, seed.background, 0.42);
    case ColorRole::AccentBlue:
        return seed.accentBlue;
    case ColorRole::AccentViolet:
        return seed.accentViolet;
    case ColorRole::Success:
        return seed.success;
    case ColorRole::Warning:
        return seed.warning;
    case ColorRole::Error:
        return seed.error;
    case ColorRole::TextPrimary:
        return seed.text;
    case ColorRole::TextSecondary:
        return mix(seed.text, seed.background, light ? 0.24 : 0.28);
    case ColorRole::TextMuted:
        return mix(seed.text, seed.background, light ? 0.48 : 0.52);
    case ColorRole::TableBase:
        return light ? mix(seed.background, Qt::white, 0.56)
                     : mix(seed.background, seed.surface, 0.34);
    case ColorRole::TableAlternate:
        return mix(seed.background, seed.surface, light ? 0.48 : 0.66);
    case ColorRole::TableHover:
        return mix(seed.surface, seed.glass, 0.56);
    case ColorRole::PlaylistTrackHeader:
        return mix(seed.background, seed.surface, 0.66);
    case ColorRole::Selection:
        return mix(seed.glass, seed.accent, 0.24);
    case ColorRole::SelectionText:
        return light ? seed.text : mix(seed.text, Qt::white, 0.06);
    }
    return seed.text;
}

QColor seededThemeColor(Theme theme, ColorRole role) {
    static const ThemeSeed midnight{
        QColor(7, 13, 24), QColor(14, 27, 43), QColor(24, 47, 69), QColor(40, 70, 94),
        QColor(88, 214, 255), QColor(103, 165, 255), QColor(167, 128, 255),
        QColor(104, 211, 145), QColor(244, 187, 85), QColor(239, 103, 121), QColor(231, 241, 251)};
    static const ThemeSeed nord{
        QColor(36, 42, 54), QColor(46, 55, 70), QColor(59, 72, 89), QColor(76, 89, 108),
        QColor(136, 192, 208), QColor(129, 161, 193), QColor(180, 142, 173),
        QColor(163, 190, 140), QColor(235, 203, 139), QColor(191, 97, 106), QColor(236, 239, 244)};
    static const ThemeSeed forest{
        QColor(10, 24, 20), QColor(18, 42, 34), QColor(27, 58, 47), QColor(43, 82, 66),
        QColor(105, 219, 150), QColor(92, 181, 181), QColor(168, 139, 184),
        QColor(129, 213, 143), QColor(231, 184, 91), QColor(224, 100, 92), QColor(228, 241, 233)};
    static const ThemeSeed rose{
        QColor(28, 13, 20), QColor(52, 24, 36), QColor(73, 35, 51), QColor(103, 51, 69),
        QColor(245, 126, 166), QColor(119, 174, 224), QColor(199, 131, 221),
        QColor(126, 205, 145), QColor(239, 183, 91), QColor(244, 107, 121), QColor(247, 231, 237)};
    static const ThemeSeed violet{
        QColor(18, 13, 31), QColor(34, 25, 54), QColor(52, 39, 76), QColor(77, 60, 106),
        QColor(179, 136, 255), QColor(110, 174, 255), QColor(229, 132, 230),
        QColor(126, 211, 153), QColor(240, 184, 91), QColor(235, 103, 126), QColor(239, 233, 249)};
    static const ThemeSeed ocean{
        QColor(5, 22, 29), QColor(10, 42, 54), QColor(17, 62, 76), QColor(28, 88, 102),
        QColor(72, 218, 202), QColor(72, 167, 235), QColor(145, 132, 221),
        QColor(104, 211, 151), QColor(239, 184, 82), QColor(232, 101, 105), QColor(225, 241, 243)};
    static const ThemeSeed sunset{
        QColor(30, 17, 15), QColor(55, 31, 26), QColor(78, 45, 37), QColor(109, 65, 50),
        QColor(245, 150, 81), QColor(103, 171, 222), QColor(221, 113, 159),
        QColor(128, 203, 124), QColor(248, 188, 75), QColor(235, 93, 83), QColor(246, 232, 222)};
    static const ThemeSeed slate{
        QColor(20, 25, 31), QColor(31, 39, 48), QColor(44, 55, 67), QColor(63, 77, 92),
        QColor(126, 199, 191), QColor(116, 159, 210), QColor(168, 142, 199),
        QColor(120, 196, 139), QColor(222, 175, 91), QColor(218, 99, 103), QColor(229, 235, 240)};
    static const ThemeSeed paper{
        QColor(244, 241, 234), QColor(232, 226, 215), QColor(221, 215, 204), QColor(180, 169, 151),
        QColor(79, 137, 92), QColor(72, 121, 158), QColor(139, 105, 153),
        QColor(74, 148, 91), QColor(180, 119, 42), QColor(186, 72, 64), QColor(43, 47, 44)};
    static const ThemeSeed pearl{
        QColor(242, 246, 248), QColor(226, 234, 238), QColor(214, 225, 231), QColor(169, 185, 194),
        QColor(51, 139, 148), QColor(55, 112, 170), QColor(126, 97, 157),
        QColor(61, 145, 85), QColor(180, 119, 38), QColor(190, 68, 72), QColor(35, 48, 55)};
    static const ThemeSeed sage{
        QColor(239, 245, 237), QColor(221, 233, 218), QColor(207, 224, 204), QColor(158, 181, 155),
        QColor(75, 139, 87), QColor(73, 126, 150), QColor(130, 104, 146),
        QColor(67, 148, 82), QColor(177, 124, 44), QColor(183, 75, 67), QColor(39, 53, 42)};
    static const ThemeSeed sky{
        QColor(238, 246, 252), QColor(219, 235, 246), QColor(203, 225, 240), QColor(151, 182, 202),
        QColor(48, 145, 179), QColor(57, 112, 184), QColor(125, 100, 169),
        QColor(61, 151, 101), QColor(185, 126, 38), QColor(192, 73, 76), QColor(34, 49, 62)};
    static const ThemeSeed lavender{
        QColor(246, 241, 250), QColor(231, 222, 241), QColor(220, 208, 234), QColor(181, 160, 199),
        QColor(139, 91, 178), QColor(74, 126, 183), QColor(177, 87, 167),
        QColor(72, 149, 92), QColor(183, 123, 43), QColor(192, 71, 82), QColor(51, 40, 59)};
    static const ThemeSeed blush{
        QColor(251, 242, 244), QColor(241, 222, 227), QColor(233, 207, 215), QColor(202, 158, 172),
        QColor(185, 86, 122), QColor(72, 126, 176), QColor(157, 95, 165),
        QColor(72, 147, 88), QColor(183, 121, 41), QColor(192, 66, 78), QColor(59, 39, 46)};
    static const ThemeSeed sand{
        QColor(248, 243, 229), QColor(236, 226, 202), QColor(226, 213, 185), QColor(190, 171, 132),
        QColor(154, 113, 50), QColor(66, 126, 157), QColor(145, 100, 145),
        QColor(77, 145, 82), QColor(184, 116, 34), QColor(187, 74, 62), QColor(54, 47, 35)};
    static const ThemeSeed mint{
        QColor(238, 249, 245), QColor(217, 239, 231), QColor(200, 230, 220), QColor(146, 190, 175),
        QColor(43, 147, 117), QColor(61, 127, 173), QColor(132, 99, 161),
        QColor(58, 151, 91), QColor(181, 122, 40), QColor(190, 70, 74), QColor(32, 54, 47)};

    switch (theme) {
    case Theme::Midnight:
        return seededColor(midnight, role);
    case Theme::Nord:
        return seededColor(nord, role);
    case Theme::Forest:
        return seededColor(forest, role);
    case Theme::Rose:
        return seededColor(rose, role);
    case Theme::Violet:
        return seededColor(violet, role);
    case Theme::Ocean:
        return seededColor(ocean, role);
    case Theme::Sunset:
        return seededColor(sunset, role);
    case Theme::Slate:
        return seededColor(slate, role);
    case Theme::Paper:
        return seededColor(paper, role);
    case Theme::Pearl:
        return seededColor(pearl, role);
    case Theme::Sage:
        return seededColor(sage, role);
    case Theme::Sky:
        return seededColor(sky, role);
    case Theme::Lavender:
        return seededColor(lavender, role);
    case Theme::Blush:
        return seededColor(blush, role);
    case Theme::Sand:
        return seededColor(sand, role);
    case Theme::Mint:
    default:
        return seededColor(mint, role);
    }
}

QString css(const QColor& value) {
    return value.name(QColor::HexRgb);
}

QPainterPath glassPath(const QRectF& rect, qreal radius, int squareCorners) {
    const qreal r = std::clamp(radius, 0.0, std::min(rect.width(), rect.height()) * 0.5);
    const bool roundTopLeft = !(squareCorners & GlassSquareTopLeft);
    const bool roundTopRight = !(squareCorners & GlassSquareTopRight);
    const bool roundBottomRight = !(squareCorners & GlassSquareBottomRight);
    const bool roundBottomLeft = !(squareCorners & GlassSquareBottomLeft);
    const qreal left = rect.left();
    const qreal right = rect.right();
    const qreal top = rect.top();
    const qreal bottom = rect.bottom();

    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    path.moveTo(left + (roundTopLeft ? r : 0.0), top);
    path.lineTo(right - (roundTopRight ? r : 0.0), top);
    if (roundTopRight) {
        path.quadTo(right, top, right, top + r);
    }
    path.lineTo(right, bottom - (roundBottomRight ? r : 0.0));
    if (roundBottomRight) {
        path.quadTo(right, bottom, right - r, bottom);
    }
    path.lineTo(left + (roundBottomLeft ? r : 0.0), bottom);
    if (roundBottomLeft) {
        path.quadTo(left, bottom, left, bottom - r);
    }
    path.lineTo(left, top + (roundTopLeft ? r : 0.0));
    if (roundTopLeft) {
        path.quadTo(left, top, left + r, top);
    }
    path.closeSubpath();
    return path;
}

double aeroAmount(double amount) {
    return std::clamp(amount * aero::strength, 0.0, 1.0);
}

int aeroAlpha(int alpha) {
    return std::clamp(static_cast<int>(alpha * aero::strength), 0, 255);
}

QColor aeroGradientStop(const QColor& flat, const QColor& fullStrengthStop) {
    // strength should flatten stops, not just soften accent mixes
    return mix(flat, fullStrengthStop, std::clamp(aero::strength, 0.0, 1.0));
}

constexpr const char* kComboPopupViewProperty = "saComboPopupView";
constexpr const char* kComboPopupDelegateProperty = "saComboPopupDelegate";
constexpr const char* kComboPopupWatchedProperty = "saComboPopupWatched";
constexpr const char* kComboPopupInstalledProperty = "saComboPopupInstalled";
constexpr const char* kComboPopupInstallQueuedProperty = "saComboPopupInstallQueued";
constexpr const char* kComboPopupAnimationName = "saComboPopupOpenAnimation";
constexpr const char* kComboPopupBackdropProperty = "saComboPopupBackdrop";
constexpr const char* kLiquidGlassBackdropProperty = "saLiquidGlassBackdrop";
constexpr const char* kLiquidGlassWatchedProperty = "saLiquidGlassWatched";
constexpr const char* kLiquidGlassAnimationName = "saLiquidGlassOpenAnimation";
constexpr const char* kLiquidGlassAnimatedProperty = "saLiquidGlassAnimated";
constexpr const char* kLiquidGlassLastPositionProperty = "saLiquidGlassLastPosition";
constexpr const char* kLiquidGlassLastSizeProperty = "saLiquidGlassLastSize";
constexpr const char* kLiquidGlassBackdropOriginProperty = "saLiquidGlassBackdropOrigin";
constexpr const char* kLiquidGlassDraggingProperty = "saLiquidGlassDragging";
constexpr const char* kLiquidGlassStaticBackdropProperty = "saLiquidGlassStaticBackdrop";
constexpr const char* kLiquidGlassRefreshQueuedProperty = "saLiquidGlassRefreshQueued";
constexpr const char* kLiquidGlassRefreshTimerName = "saLiquidGlassRefreshTimer";
constexpr int kComboPopupRadius = 8;
constexpr int kComboPopupGap = 2;
constexpr int kComboPopupSlidePx = 6;
constexpr int kComboPopupOpenMs = 135;
constexpr int kComboPopupFramePad = 4;
constexpr int kComboPopupDefaultVisibleRows = 14;
constexpr int kComboPopupMaxVisibleRows = 18;
constexpr int kComboPopupNoScrollOverflowRows = 2;
constexpr int kLiquidGlassRefreshMs = 140;
constexpr int kGlassBlurPadPx = 32;

bool isComboPopupContainer(const QObject* object) {
    return object && object->inherits("QComboBoxPrivateContainer");
}

bool hasComboPopupAncestor(const QObject* object) {
    for (auto* parent = object ? object->parent() : nullptr; parent; parent = parent->parent()) {
        if (isComboPopupContainer(parent)) {
            return true;
        }
    }
    return false;
}

QColor faded(QColor value, int alpha) {
    value.setAlpha(std::clamp(alpha, 0, 255));
    return value;
}

QPixmap blurredPixmap(const QPixmap& shot) {
    if (shot.isNull()) {
        return {};
    }

    const QSize pxSize = shot.size();
    const int pad = kGlassBlurPadPx;
    // stretch-pad borders so the gaussian has data past the edges,
    // otherwise blur fades into transparency and edges look less blurred
    QPixmap padded(pxSize + QSize(pad * 2, pad * 2));
    padded.fill(Qt::transparent);
    {
        QPainter p(&padded);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawPixmap(QRect(QPoint(), padded.size()), shot);
        p.drawPixmap(QRect(QPoint(pad, pad), pxSize), shot);
    }

    QGraphicsScene scene;
    auto* item = scene.addPixmap(padded);
    auto* blur = new QGraphicsBlurEffect;
    blur->setBlurRadius(18.0);
    blur->setBlurHints(QGraphicsBlurEffect::QualityHint);
    item->setGraphicsEffect(blur);
    QPixmap softened(padded.size());
    softened.fill(Qt::transparent);
    QPainter painter(&softened);
    scene.render(&painter, QRectF(QPointF(), QSizeF(padded.size())), QRectF(QPointF(), QSizeF(padded.size())));
    painter.end();
    softened = softened.copy(pad, pad, pxSize.width(), pxSize.height());
    softened.setDevicePixelRatio(shot.devicePixelRatio());
    return softened;
}

QPixmap blurredScreenPatch(const QPoint& topLeft, const QSize& size) {
    if (size.isEmpty()) {
        return {};
    }
    auto* screen = QGuiApplication::screenAt(QRect(topLeft, size).center());
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (!screen) {
        return {};
    }

    return blurredPixmap(screen->grabWindow(0, topLeft.x(), topLeft.y(), size.width(), size.height()));
}

QPixmap blurredScreenWindow(QWidget* widget, QPoint* origin) {
    auto* screen = widget ? QGuiApplication::screenAt(widget->frameGeometry().center()) : nullptr;
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }
    if (!screen) {
        return {};
    }

    const auto bounds = screen->geometry();
    if (origin) {
        *origin = bounds.topLeft();
    }
    return blurredPixmap(screen->grabWindow(0, bounds.x(), bounds.y(), bounds.width(), bounds.height()));
}

QWidget* liquidGlassSourceWindow(QWidget* widget) {
    for (auto* parent = widget ? widget->parentWidget() : nullptr; parent; parent = parent->parentWidget()) {
        auto* source = parent->window();
        if (!source
            || source == widget
            || !source->isVisible()
            || qobject_cast<QMenu*>(source)
            || isComboPopupContainer(source)) {
            continue;
        }
        return source;
    }
    return nullptr;
}

QPixmap blurredParentPatch(QWidget* widget, const QPoint& topLeft, const QSize& size) {
    if (!widget || size.isEmpty()) {
        return {};
    }
    auto* source = liquidGlassSourceWindow(widget);
    if (!source) {
        return {};
    }

    const QRect sourceRect(source->mapFromGlobal(topLeft), size);
    return blurredPixmap(source->grab(sourceRect));
}

QPixmap blurredParentWindow(QWidget* widget, QPoint* origin) {
    auto* source = liquidGlassSourceWindow(widget);
    if (!source) {
        return {};
    }
    if (origin) {
        *origin = source->mapToGlobal(QPoint(0, 0));
    }
    return blurredPixmap(source->grab());
}

void paintComboPopupSurface(QPainter& painter,
                            const QRectF& bounds,
                            const QPixmap* backdrop = nullptr,
                            const QPointF& backdropOffset = {},
                            int backdropFillAlpha = 204) {
    const auto outer = bounds.adjusted(0.5, 0.5, -0.5, -0.5);
    if (!outer.isValid()) {
        return;
    }

    const auto path = glassPath(outer, kComboPopupRadius, 0);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setClipPath(path);

    if (backdrop && !backdrop->isNull()) {
        painter.drawPixmap(outer, *backdrop, QRectF(backdropOffset, outer.size()));
    }

    const bool hasBackdrop = backdrop && !backdrop->isNull();
    const auto base = mix(color(ColorRole::TableBase), color(ColorRole::SurfaceRaised), 0.28);
    painter.fillPath(path, faded(base, hasBackdrop ? backdropFillAlpha : 248));
    painter.setClipping(false);

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(faded(mix(color(ColorRole::Border), color(ColorRole::BorderStrong), 0.24), 220), 1.0));
    painter.drawPath(path);
    const auto inner = outer.adjusted(1.25, 1.25, -1.25, -1.25);
    if (inner.isValid()) {
        painter.setPen(QPen(QColor(255, 255, 255, aeroAlpha(16)), 1.0));
        painter.drawPath(glassPath(inner, kComboPopupRadius - 1, 0));
    }
    painter.restore();
}

void applyRoundedPopupMask(QWidget* widget, int radius);

void refreshLiquidGlassBackdrop(QWidget* widget) {
    if (!widget || widget->size().isEmpty()) {
        return;
    }
    if (widget->property(kLiquidGlassStaticBackdropProperty).toBool()) {
        return;
    }
    const auto widgetTopLeft = widget->mapToGlobal(QPoint(0, 0));
    QPoint captureTopLeft = widgetTopLeft;
    QPixmap backdrop;
    if (qobject_cast<QDialog*>(widget)) {
        // full parent cache makes drag frames a cheap moving crop
        backdrop = blurredParentWindow(widget, &captureTopLeft);
    } else {
        backdrop = blurredParentPatch(widget, captureTopLeft, widget->size());
    }
    if (backdrop.isNull()) {
        backdrop = blurredScreenPatch(captureTopLeft, widget->size());
    }
    widget->setProperty(kLiquidGlassBackdropProperty,
                        QVariant::fromValue(backdrop));
    widget->setProperty(kLiquidGlassBackdropOriginProperty, captureTopLeft);
    widget->setProperty(kLiquidGlassLastPositionProperty, widgetTopLeft);
    widget->setProperty(kLiquidGlassLastSizeProperty, widget->size());
}

void prepareStaticLiquidGlassBackdrop(QWidget* widget) {
    if (!widget || liquidGlassSourceWindow(widget)) {
        return;
    }
    QPoint origin;
    const auto backdrop = blurredScreenWindow(widget, &origin);
    if (backdrop.isNull()) {
        return;
    }
    widget->setProperty(kLiquidGlassBackdropProperty, QVariant::fromValue(backdrop));
    widget->setProperty(kLiquidGlassBackdropOriginProperty, origin);
    widget->setProperty(kLiquidGlassLastPositionProperty, widget->mapToGlobal(QPoint(0, 0)));
    widget->setProperty(kLiquidGlassLastSizeProperty, widget->size());
    // parentless windows cannot safely recapture once visible
    widget->setProperty(kLiquidGlassStaticBackdropProperty, true);
}

void queueLiquidGlassBackdropRefresh(QWidget* widget) {
    if (!widget || widget->property(kLiquidGlassRefreshQueuedProperty).toBool()) {
        return;
    }
    widget->setProperty(kLiquidGlassRefreshQueuedProperty, true);
    QPointer<QWidget> guarded(widget);
    QTimer::singleShot(0, widget, [guarded]() {
        if (!guarded) {
            return;
        }
        guarded->setProperty(kLiquidGlassRefreshQueuedProperty, false);
        if (!guarded->isVisible()) {
            return;
        }
        // popup geometry settles after Show
        refreshLiquidGlassBackdrop(guarded);
        guarded->update();
    });
}

bool liquidGlassBackdropChanged(const QWidget* widget) {
    return widget
           && (widget->property(kLiquidGlassLastPositionProperty).toPoint() != widget->mapToGlobal(QPoint(0, 0))
               || widget->property(kLiquidGlassLastSizeProperty).toSize() != widget->size());
}

void ensureLiquidGlassRefreshTimer(QWidget* widget) {
    if (!widget || widget->findChild<QTimer*>(QString::fromLatin1(kLiquidGlassRefreshTimerName), Qt::FindDirectChildrenOnly)) {
        return;
    }
    auto* timer = new QTimer(widget);
    timer->setObjectName(QString::fromLatin1(kLiquidGlassRefreshTimerName));
    timer->setInterval(kLiquidGlassRefreshMs);
    timer->setSingleShot(true);
    QPointer<QWidget> guarded(widget);
    QObject::connect(timer, &QTimer::timeout, widget, [guarded]() {
        if (!guarded
            || !guarded->isVisible()
            || guarded->property(kLiquidGlassDraggingProperty).toBool()
            || !liquidGlassBackdropChanged(guarded)) {
            return;
        }
        refreshLiquidGlassBackdrop(guarded);
        guarded->update();
    });
}

void paintLiquidGlassWidget(QWidget* widget) {
    if (!widget) {
        return;
    }
    if (widget->property(kLiquidGlassBackdropProperty).value<QPixmap>().isNull()) {
        refreshLiquidGlassBackdrop(widget);
    }
    QPainter painter(widget);
    const auto backdrop = widget->property(kLiquidGlassBackdropProperty).value<QPixmap>();
    const auto backdropOrigin = widget->property(kLiquidGlassBackdropOriginProperty).toPoint();
    const auto backdropOffset = QPointF(widget->mapToGlobal(QPoint(0, 0)) - backdropOrigin);
    paintComboPopupSurface(painter,
                           QRectF(widget->rect()),
                           backdrop.isNull() ? nullptr : &backdrop,
                           backdropOffset,
                           qobject_cast<QDialog*>(widget) ? 184 : 204);
}

void prepareLiquidGlassPopup(QWidget* widget, bool roundedMask) {
    if (!widget) {
        return;
    }
    widget->setAttribute(Qt::WA_TranslucentBackground, true);
    widget->setAttribute(Qt::WA_NoSystemBackground, true);
    widget->setAttribute(Qt::WA_Hover, true);
    widget->setAutoFillBackground(false);
    widget->setMouseTracking(true);
    if (roundedMask) {
        applyRoundedPopupMask(widget, kComboPopupRadius);
    }
    if (qobject_cast<QDialog*>(widget)) {
        ensureLiquidGlassRefreshTimer(widget);
    }
    if (widget->isVisible()
        && widget->property(kLiquidGlassBackdropProperty).value<QPixmap>().isNull()) {
        refreshLiquidGlassBackdrop(widget);
    }
}

void refreshVisibleLiquidGlassWidgets() {
    for (auto* widget : QApplication::topLevelWidgets()) {
        if (!widget || !widget->isVisible() || !widget->property(kLiquidGlassWatchedProperty).toBool()) {
            continue;
        }
        refreshLiquidGlassBackdrop(widget);
        widget->update();
    }
}

void paintComboPopupContainer(QWidget* widget) {
    if (!widget) {
        return;
    }
    QPainter painter(widget);
    const auto backdrop = widget->property(kComboPopupBackdropProperty).value<QPixmap>();
    paintComboPopupSurface(painter,
                           QRectF(widget->rect()),
                           backdrop.isNull() ? nullptr : &backdrop);
}

void paintComboPopupItem(QPainter* painter, const QStyleOptionViewItem& option, const QString& rawText) {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const bool enabled = option.state & QStyle::State_Enabled;
    const bool selected = option.state & QStyle::State_Selected;
    const bool hovered = option.state & QStyle::State_MouseOver;
    const QRectF row = QRectF(option.rect).adjusted(4.0, 1.0, -4.0, -1.0);
    if (selected || hovered) {
        QPainterPath path;
        path.addRoundedRect(row, 5, 5);

        const auto base = selected ? color(ColorRole::Selection)
                                   : mix(color(ColorRole::Glass), color(ColorRole::SelectionText), 0.10);
        painter->fillPath(path, faded(base, selected ? 170 : 112));

        painter->setPen(QPen(faded(mix(color(ColorRole::Border), color(ColorRole::SelectionText), hovered ? 0.28 : 0.16), hovered ? 142 : 98), 1.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(path);
    }

    const auto textRect = row.toRect().adjusted(10, 0, -10, 0);
    const auto text = option.fontMetrics.elidedText(rawText, Qt::ElideRight, std::max(12, textRect.width()));
    const bool lightTheme = color(ColorRole::Background).lightnessF() >= 0.58;
    const auto shadow = lightTheme ? QColor(255, 255, 255, 120)
                                   : faded(color(ColorRole::Background), selected ? 130 : 110);
    painter->setPen(shadow);
    painter->drawText(textRect.translated(0, 1), Qt::AlignVCenter | Qt::AlignLeft, text);
    painter->setPen(!enabled ? color(ColorRole::TextMuted)
                             : selected ? color(ColorRole::SelectionText)
                                        : color(ColorRole::TextPrimary));
    painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, text);
    painter->restore();
}

void paintComboPopupItem(QPainter* painter, const QStyleOptionViewItem& option) {
    paintComboPopupItem(painter, option, option.text);
}

void stopComboPopupAnimations(QWidget* popup) {
    if (!popup) {
        return;
    }
    const auto animations = popup->findChildren<QAbstractAnimation*>(QString::fromLatin1(kComboPopupAnimationName),
                                                                     Qt::FindDirectChildrenOnly);
    for (auto* animation : animations) {
        animation->stop();
        animation->deleteLater();
    }
}

void animateComboPopupOpen(QWidget* popup, const QPoint& target, bool opensUp) {
    if (!popup) {
        return;
    }

    stopComboPopupAnimations(popup);
    popup->move(target + QPoint(0, opensUp ? kComboPopupSlidePx : -kComboPopupSlidePx));
    popup->setWindowOpacity(0.0);

    auto* group = new QParallelAnimationGroup(popup);
    group->setObjectName(QString::fromLatin1(kComboPopupAnimationName));

    auto* fade = new QPropertyAnimation(popup, "windowOpacity", group);
    fade->setDuration(kComboPopupOpenMs);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);

    auto* slide = new QPropertyAnimation(popup, "pos", group);
    slide->setDuration(kComboPopupOpenMs);
    slide->setStartValue(popup->pos());
    slide->setEndValue(target);
    slide->setEasingCurve(QEasingCurve::OutCubic);

    QObject::connect(group, &QParallelAnimationGroup::finished, popup, [popup, group]() {
        popup->setWindowOpacity(1.0);
        group->deleteLater();
    });
    group->start();
}

void stopLiquidGlassAnimations(QWidget* widget) {
    if (!widget) {
        return;
    }
    const auto animations = widget->findChildren<QAbstractAnimation*>(QString::fromLatin1(kLiquidGlassAnimationName),
                                                                      Qt::FindDirectChildrenOnly);
    for (auto* animation : animations) {
        animation->stop();
        animation->deleteLater();
    }
}

void animateLiquidGlassOpen(QWidget* widget, bool dialog) {
    if (!widget || widget->property(kLiquidGlassAnimatedProperty).toBool()) {
        return;
    }

    widget->setProperty(kLiquidGlassAnimatedProperty, true);
    stopLiquidGlassAnimations(widget);

    const QPoint target = widget->pos();
    const QPoint start = target + QPoint(0, dialog ? 8 : -kComboPopupSlidePx);
    widget->move(start);
    widget->setWindowOpacity(0.0);

    auto* group = new QParallelAnimationGroup(widget);
    group->setObjectName(QString::fromLatin1(kLiquidGlassAnimationName));

    auto* fade = new QPropertyAnimation(widget, "windowOpacity", group);
    fade->setDuration(dialog ? 160 : kComboPopupOpenMs);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    fade->setEasingCurve(QEasingCurve::OutCubic);

    auto* slide = new QPropertyAnimation(widget, "pos", group);
    slide->setDuration(dialog ? 160 : kComboPopupOpenMs);
    slide->setStartValue(start);
    slide->setEndValue(target);
    slide->setEasingCurve(QEasingCurve::OutCubic);

    QObject::connect(group, &QParallelAnimationGroup::finished, widget, [widget, group]() {
        widget->setWindowOpacity(1.0);
        group->deleteLater();
    });
    group->start();
}

class ComboPopupDelegate final : public QStyledItemDelegate {
public:
    explicit ComboPopupDelegate(QObject* parent = nullptr) : QStyledItemDelegate(parent) {}

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        auto size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(std::max(24, size.height()));
        return size;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        paintComboPopupItem(painter, option, index.data(Qt::DisplayRole).toString());
    }
};

void applyRoundedPopupMask(QWidget* widget, int radius) {
    Q_UNUSED(radius);
    if (widget) {
        // alpha edges stay smooth, QRegion masks are 1-bit and leave jagged corners
        widget->clearMask();
    }
}

void neutralizeScroller(QWidget* widget);
void prepareComboPopupContainer(QWidget* widget);

class ThemedComboPopupView final : public QListView {
public:
    explicit ThemedComboPopupView(QComboBox* owner) : QListView(owner), owner_(owner) {}

protected:
    void showEvent(QShowEvent* event) override {
        if (auto* popup = window()) {
            stopComboPopupAnimations(popup);
            popup->setWindowOpacity(0.0);
        }
        QListView::showEvent(event);
        updatePopupMetrics();
        // Qt centers current row over combo by default, force dropdown placement
        QTimer::singleShot(0, this, [this]() { positionPopupWindow(true); });
        // scrollers are created late; collapse them after Qt finishes layout
        QTimer::singleShot(kComboPopupOpenMs + 20, this, [this]() {
            if (auto* popup = window()) {
                prepareComboPopupContainer(popup);
                updatePopupMetrics();
                positionPopupWindow(false);
            }
        });
    }

    void paintEvent(QPaintEvent* event) override {
        if (!isComboPopupContainer(window())) {
            if (auto* vp = viewport()) {
                QPainter painter(vp);
                const auto backdrop = property(kComboPopupBackdropProperty).value<QPixmap>();
                paintComboPopupSurface(painter,
                                       QRectF(vp->rect()),
                                       backdrop.isNull() ? nullptr : &backdrop);
            }
        }
        QListView::paintEvent(event);
    }

    void resizeEvent(QResizeEvent* event) override {
        QListView::resizeEvent(event);
        applyRoundedPopupMask(this, kComboPopupRadius);
        if (auto* popup = window(); popup && popup != this) {
            applyRoundedPopupMask(popup, kComboPopupRadius);
        }
    }

private:
    int itemCount() const {
        return model() ? model()->rowCount(rootIndex()) : 0;
    }

    int maxVisibleRows() const {
        const int requested = owner_ ? owner_->maxVisibleItems() : kComboPopupDefaultVisibleRows;
        return std::clamp(std::max(requested, kComboPopupDefaultVisibleRows), 1, kComboPopupMaxVisibleRows);
    }

    int visibleRows() const {
        const int rows = itemCount();
        if (rows <= 0) {
            return 1;
        }
        const int maxRows = maxVisibleRows();
        // tiny overflow scrollbars are jittery, just show the rows
        return rows <= maxRows + kComboPopupNoScrollOverflowRows ? rows : maxRows;
    }

    int rowHeightForPopup(int rows) const {
        int rowHeight = std::max(24, fontMetrics().height() + 8);
        const int measuredRows = std::min(rows, itemCount());
        for (int row = 0; row < measuredRows; ++row) {
            rowHeight = std::max(rowHeight, sizeHintForRow(row));
        }
        return rowHeight;
    }

    QSize popupTargetSize() const {
        const int rows = visibleRows();
        const int rowHeight = rowHeightForPopup(rows);
        const int width = std::max(1, owner_ ? owner_->rect().width() : QWidget::width());
        const int height = std::max(rowHeight + kComboPopupFramePad * 2,
                                    rows * rowHeight + kComboPopupFramePad * 2);
        return QSize(width, height);
    }

    void updatePopupMetrics() {
        const int rows = itemCount();
        const int shownRows = visibleRows();
        const QSize target = popupTargetSize();
        setSpacing(0);
        setViewportMargins(0, 0, 0, 0);
        setVerticalScrollBarPolicy(rows > shownRows ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
        setMinimumSize(target);
        setMaximumSize(target);
        resize(target);
        if (auto* scroll = verticalScrollBar()) {
            scroll->setMinimumWidth(aero::scrollExtent);
            scroll->setMaximumWidth(aero::scrollExtent);
            scroll->setSingleStep(std::max(1, rowHeightForPopup(shownRows) / 3));
        }
        if (auto* popup = window(); popup && popup != this) {
            popup->setMinimumSize(target);
            popup->setMaximumSize(target);
            popup->resize(target);
        }
        updateGeometry();
    }

    void positionPopupWindow(bool animated) {
        if (!owner_) {
            return;
        }
        auto* popup = window();
        if (!popup) {
            return;
        }
        updatePopupMetrics();
        const auto comboRect = owner_->rect();
        QPoint target = owner_->mapToGlobal(QPoint(0, comboRect.height() + kComboPopupGap));
        const QSize popupSize = popupTargetSize();
        bool opensUp = false;
        if (auto* screen = QGuiApplication::screenAt(owner_->mapToGlobal(comboRect.center()))) {
            const auto available = screen->availableGeometry();
            const auto ownerTop = owner_->mapToGlobal(QPoint(0, 0)).y();
            if (target.y() + popupSize.height() > available.bottom() && popupSize.height() < ownerTop - available.top()) {
                target.setY(ownerTop - popupSize.height() - kComboPopupGap);
                opensUp = true;
            }
            target.setX(std::clamp(target.x(), available.left(), std::max(available.left(), available.right() - popupSize.width() + 1)));
        }
        applyRoundedPopupMask(popup, kComboPopupRadius);
        applyRoundedPopupMask(this, kComboPopupRadius);
        if (animated) {
            const auto backdrop = blurredScreenPatch(target, popupSize);
            popup->setProperty(kComboPopupBackdropProperty, QVariant::fromValue(backdrop));
            setProperty(kComboPopupBackdropProperty, QVariant::fromValue(backdrop));
            animateComboPopupOpen(popup, target, opensUp);
        } else {
            stopComboPopupAnimations(popup);
            popup->setWindowOpacity(1.0);
            popup->move(target);
        }
    }

    QPointer<QComboBox> owner_;
};

void neutralizeScroller(QWidget* widget) {
    if (!widget || widget->property("_saScrollerNeutralized").toBool()) {
        return;
    }
    if (widget->inherits("QComboBoxPrivateScroller")) {
        widget->setProperty("_saScrollerNeutralized", true);
        widget->setMinimumSize(0, 0);
        widget->setMaximumSize(0, 0);
        widget->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        widget->hide();
    }
}

void prepareComboPopupContainer(QWidget* widget) {
    if (!widget) {
        return;
    }
    const auto wantedFlags = widget->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint;
    if (!widget->isVisible() && widget->windowFlags() != wantedFlags) {
        widget->setWindowFlags(wantedFlags);
    }
    widget->setAttribute(Qt::WA_TranslucentBackground, true);
    widget->setAttribute(Qt::WA_NoSystemBackground, true);
    widget->setAttribute(Qt::WA_Hover, true);
    widget->setAutoFillBackground(false);
    widget->setMouseTracking(true);
    widget->setContentsMargins(0, 0, 0, 0);
    if (auto* layout = widget->layout()) {
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
    }
    if (auto* boxLayout = qobject_cast<QBoxLayout*>(widget->layout())) {
        boxLayout->setSpacing(0);
        for (int i = 0; i < boxLayout->count(); ++i) {
            if (auto* item = boxLayout->itemAt(i)) {
                if (auto* w = item->widget()) {
                    if (w->inherits("QComboBoxPrivateScroller")) {
                        w->setFixedSize(0, 0);
                        w->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
                        w->hide();
                        boxLayout->setStretch(i, 0);
                    } else if (qobject_cast<QAbstractItemView*>(w)) {
                        boxLayout->setStretch(i, 1);
                    }
                }
            }
        }
    }
    applyRoundedPopupMask(widget, kComboPopupRadius);
}

void prepareComboPopupView(QAbstractItemView* view) {
    if (!view) {
        return;
    }
    const bool wasComboPopup = view->property(kComboPopupViewProperty).toBool();
    view->setProperty(kComboPopupViewProperty, true);
    view->setFrameShape(QFrame::NoFrame);
    view->setAutoFillBackground(false);
    view->setAttribute(Qt::WA_TranslucentBackground, true);
    view->setAttribute(Qt::WA_NoSystemBackground, true);
    view->setMouseTracking(true);
    view->setContentsMargins(0, 0, 0, 0);
    view->setAutoScroll(false);
    if (auto* list = qobject_cast<QListView*>(view)) {
        list->setSpacing(0);
    }
    view->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    if (view->viewport()) {
        view->viewport()->setAutoFillBackground(false);
        view->viewport()->setAttribute(Qt::WA_TranslucentBackground, true);
        view->viewport()->setAttribute(Qt::WA_NoSystemBackground, true);
        view->viewport()->setAttribute(Qt::WA_Hover, true);
        view->viewport()->setMouseTracking(true);
    }
    if (auto* scroll = view->verticalScrollBar()) {
        scroll->setAttribute(Qt::WA_Hover, true);
        scroll->setMouseTracking(true);
    }
    applyRoundedPopupMask(view, kComboPopupRadius);
    auto palette = view->palette();
    palette.setColor(QPalette::Base, color(ColorRole::Surface));
    palette.setColor(QPalette::Text, color(ColorRole::TextPrimary));
    palette.setColor(QPalette::Highlight, color(ColorRole::GlassHover));
    palette.setColor(QPalette::HighlightedText, color(ColorRole::SelectionText));
    view->setPalette(palette);
    if (!view->property(kComboPopupDelegateProperty).toBool()) {
        view->setItemDelegate(new ComboPopupDelegate(view));
        view->setProperty(kComboPopupDelegateProperty, true);
    }
    if (!view->property(kComboPopupWatchedProperty).toBool()) {
        view->installEventFilter(view->style());
        view->setProperty(kComboPopupWatchedProperty, true);
    }
    if (!wasComboPopup) {
        view->style()->unpolish(view);
        view->style()->polish(view);
        if (view->viewport()) {
            view->viewport()->update();
        }
    }
}

void prepareComboBox(QComboBox* combo) {
    if (!combo) {
        return;
    }
    if (combo->maxVisibleItems() < kComboPopupDefaultVisibleRows) {
        combo->setMaxVisibleItems(kComboPopupDefaultVisibleRows);
    }
    if (!combo->property(kComboPopupInstalledProperty).toBool()) {
        auto* view = new ThemedComboPopupView(combo);
        view->setObjectName(QStringLiteral("ThemedComboPopupView"));
        view->setSelectionMode(QAbstractItemView::SingleSelection);
        view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        view->setUniformItemSizes(false);
        view->setAutoScroll(false);
        view->setSpacing(0);
        prepareComboPopupView(view);
        combo->setView(view);
        combo->setProperty(kComboPopupInstalledProperty, true);
    } else {
        prepareComboPopupView(combo->view());
        if (auto* view = combo->view()) {
            view->setAutoScroll(false);
            if (auto* list = qobject_cast<QListView*>(view)) {
                list->setSpacing(0);
            }
        }
    }
}

void scheduleComboBoxPreparation(QComboBox* combo) {
    if (!combo
        || combo->property(kComboPopupInstalledProperty).toBool()
        || combo->property(kComboPopupInstallQueuedProperty).toBool()) {
        return;
    }
    combo->setProperty(kComboPopupInstallQueuedProperty, true);
    QPointer<QComboBox> guarded(combo);
    QMetaObject::invokeMethod(combo, [guarded]() {
        if (!guarded) {
            return;
        }
        guarded->setProperty(kComboPopupInstallQueuedProperty, false);
        prepareComboBox(guarded);
    }, Qt::QueuedConnection);
}

void prepareComboPopupTree(QWidget* widget) {
    if (!widget) {
        return;
    }
    const auto views = widget->findChildren<QAbstractItemView*>();
    for (auto* view : views) {
        prepareComboPopupView(view);
    }
}

// Styling for custom popups needs some work
class AeroProxyStyle final : public QProxyStyle {
public:
    AeroProxyStyle()
        : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}

    int styleHint(StyleHint hint,
                  const QStyleOption* option = nullptr,
                  const QWidget* widget = nullptr,
                  QStyleHintReturn* returnData = nullptr) const override {
        if (hint == SH_ComboBox_Popup) {
            return 0;
        }
        return QProxyStyle::styleHint(hint, option, widget, returnData);
    }

    void polish(QWidget* widget) override {
        QProxyStyle::polish(widget);
        if (!widget) {
            return;
        }
        if (auto* combo = qobject_cast<QComboBox*>(widget)) {
            scheduleComboBoxPreparation(combo);
            return;
        }
        if (auto* menu = qobject_cast<QMenu*>(widget)) {
            menu->setWindowFlag(Qt::FramelessWindowHint, true);
            menu->setWindowFlag(Qt::NoDropShadowWindowHint, true);
            prepareLiquidGlassPopup(menu, true);
            if (!menu->property(kLiquidGlassWatchedProperty).toBool()) {
                menu->installEventFilter(this);
                menu->setProperty(kLiquidGlassWatchedProperty, true);
            }
            return;
        }
        if (auto* dialog = qobject_cast<QDialog*>(widget)) {
            if (!qobject_cast<LiquidGlassDialog*>(dialog)) {
                prepareLiquidGlassPopup(dialog, false);
                applyWindowChrome(*dialog);
            }
            if (!dialog->property(kLiquidGlassWatchedProperty).toBool()) {
                dialog->installEventFilter(this);
                dialog->setProperty(kLiquidGlassWatchedProperty, true);
            }
            return;
        }
        if (isComboPopupContainer(widget)) {
            prepareComboPopupContainer(widget);
            prepareComboPopupTree(widget);
            if (!widget->property(kComboPopupWatchedProperty).toBool()) {
                widget->installEventFilter(this);
                widget->setProperty(kComboPopupWatchedProperty, true);
            }
            return;
        }
        if (auto* view = qobject_cast<QAbstractItemView*>(widget); view && hasComboPopupAncestor(view)) {
            prepareComboPopupView(view);
        }
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event && (event->type() == QEvent::ApplicationActivate || event->type() == QEvent::ApplicationDeactivate)) {
            QTimer::singleShot(0, []() { refreshVisibleLiquidGlassWidgets(); });
        }

        const auto refreshEvent = event
            && (event->type() == QEvent::Show
                || event->type() == QEvent::Resize
                || event->type() == QEvent::Polish
                || event->type() == QEvent::WindowActivate
                || event->type() == QEvent::WindowDeactivate
                || event->type() == QEvent::ActivationChange
                || event->type() == QEvent::FocusIn
                || event->type() == QEvent::FocusOut);

        if (auto* menu = qobject_cast<QMenu*>(watched)) {
            if (refreshEvent) {
                prepareLiquidGlassPopup(menu, true);
                if (event && event->type() == QEvent::Show) {
                    refreshLiquidGlassBackdrop(menu);
                    animateLiquidGlassOpen(menu, false);
                    queueLiquidGlassBackdropRefresh(menu);
                }
            }
            if (event && event->type() == QEvent::Move) {
                queueLiquidGlassBackdropRefresh(menu);
            }
            if (event && event->type() == QEvent::Hide) {
                stopLiquidGlassAnimations(menu);
                menu->setWindowOpacity(1.0);
                menu->setProperty(kLiquidGlassAnimatedProperty, false);
            }
        } else if (auto* dialog = qobject_cast<QDialog*>(watched)) {
            if (event && event->type() == QEvent::Paint && !qobject_cast<LiquidGlassDialog*>(dialog)) {
                paintLiquidGlassWidget(dialog);
                return true;
            }
            if (refreshEvent && !qobject_cast<LiquidGlassDialog*>(dialog)) {
                prepareLiquidGlassPopup(dialog, false);
                applyWindowChrome(*dialog);
                if (event && event->type() == QEvent::Show) {
                    refreshLiquidGlassBackdrop(dialog);
                    animateLiquidGlassOpen(dialog, true);
                }
            }
            if (event && (event->type() == QEvent::Move || event->type() == QEvent::Resize)) {
                // cached source crop moves with the window, no capture on this path
                dialog->update();
                if (auto* timer = dialog->findChild<QTimer*>(QString::fromLatin1(kLiquidGlassRefreshTimerName), Qt::FindDirectChildrenOnly)) {
                    // refresh once after drag/resize settles
                    timer->start();
                }
            }
            if (event && event->type() == QEvent::Hide) {
                stopLiquidGlassAnimations(dialog);
                dialog->setWindowOpacity(1.0);
                dialog->setProperty(kLiquidGlassAnimatedProperty, false);
                if (auto* timer = dialog->findChild<QTimer*>(QString::fromLatin1(kLiquidGlassRefreshTimerName), Qt::FindDirectChildrenOnly)) {
                    timer->stop();
                }
            }
        } else if (auto* widget = qobject_cast<QWidget*>(watched); widget && isComboPopupContainer(widget)) {
            if (event && event->type() == QEvent::Paint) {
                paintComboPopupContainer(widget);
                return true;
            }
            if (event && (event->type() == QEvent::Show || event->type() == QEvent::Resize || event->type() == QEvent::Polish)) {
                prepareComboPopupContainer(widget);
                prepareComboPopupTree(widget);
            }
        } else if (auto* view = qobject_cast<QAbstractItemView*>(watched); view && view->property(kComboPopupViewProperty).toBool()) {
            if (event && (event->type() == QEvent::Show || event->type() == QEvent::Resize || event->type() == QEvent::Polish)) {
                applyRoundedPopupMask(view, kComboPopupRadius);
            }
        }
        return QProxyStyle::eventFilter(watched, event);
    }

    void drawPrimitive(PrimitiveElement element,
                       const QStyleOption* option,
                       QPainter* painter,
        const QWidget* widget) const override {
        if (element == PE_PanelMenu && widget && qobject_cast<const QMenu*>(widget)) {
            const auto backdrop = widget->property(kLiquidGlassBackdropProperty).value<QPixmap>();
            const auto backdropOrigin = widget->property(kLiquidGlassBackdropOriginProperty).toPoint();
            const auto backdropOffset = QPointF(widget->mapToGlobal(QPoint(0, 0)) - backdropOrigin);
            paintComboPopupSurface(*painter,
                                   QRectF(widget->rect()),
                                   backdrop.isNull() ? nullptr : &backdrop,
                                   backdropOffset);
            return;
        }
        if (element == PE_FrameMenu) {
            return;
        }
        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }

    void drawControl(ControlElement element,
                     const QStyleOption* option,
                     QPainter* painter,
                     const QWidget* widget) const override {
        if (element == CE_MenuItem) {
            const auto* mi = qstyleoption_cast<const QStyleOptionMenuItem*>(option);
            if (mi && widget && qobject_cast<const QMenu*>(widget)) {
                painter->save();
                painter->setRenderHint(QPainter::Antialiasing, true);
                if (mi->menuItemType == QStyleOptionMenuItem::Separator) {
                    const int y = mi->rect.center().y();
                    painter->setPen(QPen(faded(color(ColorRole::Border), 72), 1.0));
                    painter->drawLine(mi->rect.left() + 8, y, mi->rect.right() - 8, y);
                    painter->restore();
                    return;
                }
                const bool enabled = mi->state & QStyle::State_Enabled;
                const bool selected = (mi->state & QStyle::State_Selected) && enabled;
                const bool hovered = (mi->state & QStyle::State_MouseOver) && enabled;
                const QRectF row = QRectF(mi->rect).adjusted(4.0, 1.0, -4.0, -1.0);
                if (selected || hovered) {
                    QPainterPath path;
                    path.addRoundedRect(row, 5, 5);
                    const auto base = selected
                        ? color(ColorRole::Selection)
                        : mix(color(ColorRole::Glass), color(ColorRole::SelectionText), 0.10);
                    painter->fillPath(path, faded(base, selected ? 170 : 112));
                    painter->setPen(QPen(faded(mix(color(ColorRole::Border), color(ColorRole::SelectionText),
                                                    hovered ? 0.28 : 0.16),
                                                hovered ? 142 : 98), 1.0));
                    painter->setBrush(Qt::NoBrush);
                    painter->drawPath(path);
                }
                auto text = mi->text;
                QString shortcut;
                const int tabIndex = text.indexOf(QLatin1Char('\t'));
                if (tabIndex >= 0) {
                    shortcut = text.mid(tabIndex + 1);
                    text = text.left(tabIndex);
                }
                text.remove(QLatin1Char('&'));
                int checkOffset = 0;
                if (mi->menuHasCheckableItems) {
                    checkOffset = 20;
                    if (mi->checkType != QStyleOptionMenuItem::NotCheckable && mi->checked) {
                        painter->setPen(color(ColorRole::Accent));
                        QFont checkFont = painter->font();
                        checkFont.setBold(true);
                        painter->setFont(checkFont);
                        painter->drawText(QRectF(row.left() + 8, row.top(), 16, row.height()),
                                          Qt::AlignVCenter | Qt::AlignCenter,
                                          QStringLiteral("\u2713"));
                        painter->setFont(mi->font);
                    }
                }
                const auto textRect = row.toRect().adjusted(10 + checkOffset, 0, -10, 0);
                const auto labelRect = shortcut.isEmpty()
                    ? textRect
                    : textRect.adjusted(0, 0, -painter->fontMetrics().horizontalAdvance(shortcut) - 16, 0);
                const auto elidedText = painter->fontMetrics().elidedText(text, Qt::ElideRight, std::max(12, labelRect.width()));
                const auto shadow = color(ColorRole::Background).lightnessF() >= 0.58
                                        ? QColor(255, 255, 255, 120)
                                        : faded(color(ColorRole::Background), selected ? 130 : 110);
                painter->setPen(shadow);
                painter->drawText(labelRect.translated(0, 1), Qt::AlignVCenter | Qt::AlignLeft, elidedText);
                painter->setPen(!enabled ? color(ColorRole::TextMuted)
                                         : selected ? color(ColorRole::SelectionText)
                                                    : color(ColorRole::TextPrimary));
                painter->drawText(labelRect, Qt::AlignVCenter | Qt::AlignLeft, elidedText);
                if (!shortcut.isEmpty()) {
                    painter->setPen(color(ColorRole::TextMuted));
                    painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignRight, shortcut);
                }
                if (mi->menuItemType == QStyleOptionMenuItem::SubMenu) {
                    const double arrowX = row.right() - 12.0;
                    const double arrowY = row.center().y();
                    painter->setPen(Qt::NoPen);
                    painter->setBrush(enabled ? color(ColorRole::TextSecondary) : color(ColorRole::TextMuted));
                    QPolygonF arrow;
                    arrow << QPointF(arrowX - 2, arrowY - 4)
                          << QPointF(arrowX + 3, arrowY)
                          << QPointF(arrowX - 2, arrowY + 4);
                    painter->drawPolygon(arrow);
                }
                painter->restore();
                return;
            }
        }
        if (element == CE_ItemViewItem) {
            const auto* item = qstyleoption_cast<const QStyleOptionViewItem*>(option);
            const bool comboPopup = widget
                                    && (widget->property(kComboPopupViewProperty).toBool()
                                        || hasComboPopupAncestor(widget));
            if (item && comboPopup) {
                paintComboPopupItem(painter, *item);
                return;
            }
        }
        QProxyStyle::drawControl(element, option, painter, widget);
    }

    QSize sizeFromContents(ContentsType type,
                           const QStyleOption* option,
                           const QSize& contentsSize,
                           const QWidget* widget) const override {
        if (type == CT_MenuItem) {
            const auto* mi = qstyleoption_cast<const QStyleOptionMenuItem*>(option);
            if (mi) {
                if (mi->menuItemType == QStyleOptionMenuItem::Separator) {
                    return QSize(contentsSize.width(), 11);
                }
                const int textWidth = mi->fontMetrics.horizontalAdvance(mi->text.left(mi->text.indexOf(QLatin1Char('\t'))));
                const int shortcutWidth = mi->text.contains(QLatin1Char('\t'))
                    ? mi->fontMetrics.horizontalAdvance(mi->text.mid(mi->text.indexOf(QLatin1Char('\t')) + 1)) + 24
                    : 0;
                const int checkWidth = mi->menuHasCheckableItems ? 20 : 0;
                const int arrowWidth = mi->menuItemType == QStyleOptionMenuItem::SubMenu ? 18 : 0;
                const int width = 28 + checkWidth + textWidth + shortcutWidth + arrowWidth;
                return QSize(std::max(width, contentsSize.width()), std::max(30, mi->fontMetrics.height() + 12));
            }
        }
        return QProxyStyle::sizeFromContents(type, option, contentsSize, widget);
    }

    int pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const override {
        if (metric == PM_ScrollBarExtent) {
            return aero::scrollExtent;
        }
        if (metric == PM_ScrollBarSliderMin) {
            return aero::scrollThumbMinLength;
        }
        if (metric == PM_MenuHMargin || metric == PM_MenuVMargin) {
            return 5;
        }
        if (metric == PM_MenuPanelWidth) {
            return 0;
        }
        return QProxyStyle::pixelMetric(metric, option, widget);
    }

    static bool isPopupScrollBar(const QWidget* widget) {
        if (!widget) return false;
        for (auto* p = widget->parentWidget(); p; p = p->parentWidget()) {
            if (p->property(kComboPopupViewProperty).toBool() || isComboPopupContainer(p))
                return true;
        }
        return false;
    }

    QRect subControlRect(ComplexControl control,
                         const QStyleOptionComplex* option,
                         SubControl subControl,
                         const QWidget* widget) const override {
        if (control == CC_ScrollBar) {
            const auto* slider = qstyleoption_cast<const QStyleOptionSlider*>(option);
            if (!slider) {
                return {};
            }
            auto opt = *slider;
            const QRect thumb = scrollThumbRect(opt);
            switch (subControl) {
            case SC_ScrollBarSlider:
                return thumb;
            case SC_ScrollBarGroove:
                return opt.rect;
            case SC_ScrollBarSubPage:
                return scrollPageRect(opt, thumb, true);
            case SC_ScrollBarAddPage:
                return scrollPageRect(opt, thumb, false);
            case SC_ScrollBarAddLine:
            case SC_ScrollBarSubLine:
                return {};
            default:
                break;
            }
        }
        return QProxyStyle::subControlRect(control, option, subControl, widget);
    }

    SubControl hitTestComplexControl(ComplexControl control,
                                     const QStyleOptionComplex* option,
                                     const QPoint& position,
                                     const QWidget* widget) const override {
        if (control == CC_ScrollBar) {
            const auto* slider = qstyleoption_cast<const QStyleOptionSlider*>(option);
            if (!slider || !slider->rect.contains(position)) {
                return SC_None;
            }
            auto opt = *slider;
            const QRect thumb = scrollThumbRect(opt);
            if (thumb.contains(position)) {
                return SC_ScrollBarSlider;
            }
            const bool beforeThumb = slider->orientation == Qt::Vertical
                ? position.y() < thumb.top()
                : position.x() < thumb.left();
            return beforeThumb ? SC_ScrollBarSubPage : SC_ScrollBarAddPage;
        }
        return QProxyStyle::hitTestComplexControl(control, option, position, widget);
    }

    void drawComplexControl(ComplexControl control,
                            const QStyleOptionComplex* option,
                            QPainter* painter,
                            const QWidget* widget) const override {
        if (control != CC_ScrollBar) {
            QProxyStyle::drawComplexControl(control, option, painter, widget);
            return;
        }

        const auto* slider = qstyleoption_cast<const QStyleOptionSlider*>(option);
        if (!slider) {
            return;
        }
        auto opt = *slider;

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(Qt::NoPen);

        // only draw track for non-popup scrollbars
        // popup scrollbars use a floating thumb without track to avoid empty space at edges
        if (!isPopupScrollBar(widget)) {
            const QRectF track = scrollTrackRect(opt);
            auto trackColor = mix(color(ColorRole::TableBase), color(ColorRole::Surface), aeroAmount(aero::scrollTrackLiftMix));
            trackColor.setAlpha(118);
            const qreal trackRadius = std::min(track.width(), track.height()) * 0.5;
            painter->setBrush(trackColor);
            painter->drawRoundedRect(track, trackRadius, trackRadius);
        }

        const QRectF thumb = scrollThumbRect(opt);
        if (thumb.isValid()) {
            auto top = mix(color(ColorRole::BorderStrong), color(ColorRole::SelectionText), aeroAmount(aero::scrollTopLightMix));
            auto bottom = mix(color(ColorRole::BorderStrong), color(ColorRole::Border), aeroAmount(aero::scrollBottomShadeMix));
            if (slider->activeSubControls & SC_ScrollBarSlider) {
                top = mix(top, color(ColorRole::SelectionText), aeroAmount(aero::raisedHoverTopLightMix));
                bottom = mix(bottom, color(ColorRole::GlassHover), aeroAmount(aero::raisedHoverBottomGlassMix));
            }
            if ((slider->state & State_Sunken) && (slider->activeSubControls & SC_ScrollBarSlider)) {
                top = mix(bottom, color(ColorRole::Background), aeroAmount(aero::pressedTopShadeMix));
            }

            const bool vertical = slider->orientation == Qt::Vertical;
            QLinearGradient thumbGradient(thumb.topLeft(), vertical ? thumb.topRight() : thumb.bottomLeft());
            thumbGradient.setColorAt(0.0, top);
            thumbGradient.setColorAt(1.0, bottom);
            const qreal radius = (vertical ? thumb.width() : thumb.height()) * 0.5;
            painter->setBrush(thumbGradient);
            painter->drawRoundedRect(thumb, radius, radius);

            // tiny rim, keeps the pill readable on striped rows
            auto rim = color(ColorRole::SelectionText);
            rim.setAlpha(aeroAlpha(22));
            painter->setPen(QPen(rim, 1.0));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(thumb.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
        }
        painter->restore();
    }

private:
    static QRect scrollPageRect(const QStyleOptionSlider& option, const QRect& thumb, bool beforeThumb) {
        if (option.orientation == Qt::Vertical) {
            const int top = beforeThumb ? option.rect.top() : thumb.bottom() + 1;
            const int bottom = beforeThumb ? thumb.top() - 1 : option.rect.bottom();
            return QRect(option.rect.left(), top, option.rect.width(), std::max(0, bottom - top + 1));
        }
        const int left = beforeThumb ? option.rect.left() : thumb.right() + 1;
        const int right = beforeThumb ? thumb.left() - 1 : option.rect.right();
        return QRect(left, option.rect.top(), std::max(0, right - left + 1), option.rect.height());
    }

    static QRectF scrollTrackRect(const QStyleOptionSlider& option) {
        const bool vertical = option.orientation == Qt::Vertical;
        const QRect rect = option.rect;
        const int extent = vertical ? rect.width() : rect.height();
        const int track = std::min(aero::scrollTrackWidth, std::max(1, extent - 2));
        const int cross = (extent - track) / 2;
        return vertical
            ? QRectF(rect.left() + cross, rect.top() + 2, track, std::max(0, rect.height() - 4))
            : QRectF(rect.left() + 2, rect.top() + cross, std::max(0, rect.width() - 4), track);
    }

    static QRect scrollThumbRect(const QStyleOptionSlider& option) {
        const bool vertical = option.orientation == Qt::Vertical;
        const QRect rect = option.rect;
        const int extent = vertical ? rect.width() : rect.height();
        const int availableThickness = std::max(1, extent - 4);
        const int thickness = std::min(aero::scrollThumbWidth, availableThickness);
        const int cross = (extent - thickness) / 2;
        const int grooveLength = std::max(1, vertical ? rect.height() : rect.width());
        const int range = std::max(0, option.maximum - option.minimum);
        const int page = std::max(1, option.pageStep);
        const int minLength = std::min(aero::scrollThumbMinLength, grooveLength);
        const int proportional = range > 0
            ? static_cast<int>((static_cast<double>(page) / (range + page)) * grooveLength)
            : grooveLength;
        const int length = std::clamp(proportional, minLength, grooveLength);
        const int span = std::max(0, grooveLength - length);
        const int pos = span > 0
            ? sliderPositionFromValue(option.minimum, option.maximum, option.sliderPosition, span, option.upsideDown)
            : 0;

        // pageStep math mirrors Qt, does keep drag/hit regions predictable
        return vertical
            ? QRect(rect.left() + cross, rect.top() + pos, thickness, length)
            : QRect(rect.left() + pos, rect.top() + cross, length, thickness);
    }
};

#ifdef Q_OS_WIN
COLORREF colorRef(ColorRole role) {
    const auto value = color(role);
    return RGB(value.red(), value.green(), value.blue());
}
#endif

QPalette palette() {
    QPalette palette;
    palette.setColor(QPalette::Window, color(ColorRole::Background));
    palette.setColor(QPalette::WindowText, color(ColorRole::TextPrimary));
    palette.setColor(QPalette::Base, color(ColorRole::TableBase));
    palette.setColor(QPalette::AlternateBase, color(ColorRole::TableAlternate));
    palette.setColor(QPalette::Text, color(ColorRole::TextPrimary));
    palette.setColor(QPalette::Button, color(ColorRole::SurfaceRaised));
    palette.setColor(QPalette::ButtonText, color(ColorRole::TextPrimary));
    palette.setColor(QPalette::BrightText, color(ColorRole::SelectionText));
    palette.setColor(QPalette::Highlight, color(ColorRole::Selection));
    palette.setColor(QPalette::HighlightedText, color(ColorRole::SelectionText));
    palette.setColor(QPalette::ToolTipBase, color(ColorRole::SurfaceRaised));
    palette.setColor(QPalette::ToolTipText, color(ColorRole::TextPrimary));
    palette.setColor(QPalette::PlaceholderText, color(ColorRole::TextMuted));
    palette.setColor(QPalette::Link, color(ColorRole::AccentBlue));

    palette.setColor(QPalette::Disabled, QPalette::WindowText, color(ColorRole::TextMuted));
    palette.setColor(QPalette::Disabled, QPalette::Text, color(ColorRole::TextMuted));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, color(ColorRole::TextMuted));
    palette.setColor(QPalette::Disabled, QPalette::Highlight, color(ColorRole::Glass));
    palette.setColor(QPalette::Disabled, QPalette::HighlightedText, color(ColorRole::TextMuted));
    return palette;
}

}  // namespace

Theme currentTheme() {
    return active_theme;
}

void setTheme(Theme theme) {
    active_theme = theme;
}

const QList<Theme>& availableThemes() {
    static const QList<Theme> themes{
        Theme::FLStudio,
        Theme::White,
        Theme::Paper,
        Theme::Pearl,
        Theme::Sage,
        Theme::Sky,
        Theme::Lavender,
        Theme::Blush,
        Theme::Sand,
        Theme::Mint,
        Theme::Graphite,
        Theme::Umber,
        Theme::Midnight,
        Theme::Nord,
        Theme::Forest,
        Theme::Rose,
        Theme::Violet,
        Theme::Ocean,
        Theme::Sunset,
        Theme::Slate,
    };
    return themes;
}

QString themeKey(Theme theme) {
    switch (theme) {
    case Theme::FLStudio:
        return QStringLiteral("fl_studio");
    case Theme::White:
        return QStringLiteral("white");
    case Theme::Graphite:
        return QStringLiteral("graphite");
    case Theme::Umber:
        return QStringLiteral("umber");
    case Theme::Midnight:
        return QStringLiteral("midnight");
    case Theme::Nord:
        return QStringLiteral("nord");
    case Theme::Forest:
        return QStringLiteral("forest");
    case Theme::Rose:
        return QStringLiteral("rose");
    case Theme::Violet:
        return QStringLiteral("violet");
    case Theme::Ocean:
        return QStringLiteral("ocean");
    case Theme::Sunset:
        return QStringLiteral("sunset");
    case Theme::Slate:
        return QStringLiteral("slate");
    case Theme::Paper:
        return QStringLiteral("paper");
    case Theme::Pearl:
        return QStringLiteral("pearl");
    case Theme::Sage:
        return QStringLiteral("sage");
    case Theme::Sky:
        return QStringLiteral("sky");
    case Theme::Lavender:
        return QStringLiteral("lavender");
    case Theme::Blush:
        return QStringLiteral("blush");
    case Theme::Sand:
        return QStringLiteral("sand");
    case Theme::Mint:
        return QStringLiteral("mint");
    }
    return QStringLiteral("fl_studio");
}

QString themeLabel(Theme theme) {
    switch (theme) {
    case Theme::FLStudio:
        return QStringLiteral("FL Studio");
    case Theme::White:
        return QStringLiteral("White (if you like being blinded)");
    case Theme::Graphite:
        return QStringLiteral("Graphite");
    case Theme::Umber:
        return QStringLiteral("Umber");
    case Theme::Midnight:
        return QStringLiteral("Midnight");
    case Theme::Nord:
        return QStringLiteral("Nord");
    case Theme::Forest:
        return QStringLiteral("Forest");
    case Theme::Rose:
        return QStringLiteral("Rose");
    case Theme::Violet:
        return QStringLiteral("Violet");
    case Theme::Ocean:
        return QStringLiteral("Ocean");
    case Theme::Sunset:
        return QStringLiteral("Sunset");
    case Theme::Slate:
        return QStringLiteral("Slate");
    case Theme::Paper:
        return QStringLiteral("Paper");
    case Theme::Pearl:
        return QStringLiteral("Pearl");
    case Theme::Sage:
        return QStringLiteral("Sage");
    case Theme::Sky:
        return QStringLiteral("Sky");
    case Theme::Lavender:
        return QStringLiteral("Lavender");
    case Theme::Blush:
        return QStringLiteral("Blush");
    case Theme::Sand:
        return QStringLiteral("Sand");
    case Theme::Mint:
        return QStringLiteral("Mint");
    }
    return QStringLiteral("FL Studio");
}

Theme themeFromKey(const QString& key) {
    const auto normalized = key.trimmed().toLower();
    if (normalized == QStringLiteral("fl_studio") || normalized == QStringLiteral("flstudio") || normalized == QStringLiteral("fl")) {
        return Theme::FLStudio;
    }
    if (normalized == QStringLiteral("white") || normalized == QStringLiteral("light")) {
        return Theme::White;
    }
    if (normalized == QStringLiteral("graphite")) {
        return Theme::Graphite;
    }
    if (normalized == QStringLiteral("umber")) {
        return Theme::Umber;
    }
    if (normalized == QStringLiteral("midnight")) {
        return Theme::Midnight;
    }
    if (normalized == QStringLiteral("nord")) {
        return Theme::Nord;
    }
    if (normalized == QStringLiteral("forest")) {
        return Theme::Forest;
    }
    if (normalized == QStringLiteral("rose")) {
        return Theme::Rose;
    }
    if (normalized == QStringLiteral("violet")) {
        return Theme::Violet;
    }
    if (normalized == QStringLiteral("ocean")) {
        return Theme::Ocean;
    }
    if (normalized == QStringLiteral("sunset")) {
        return Theme::Sunset;
    }
    if (normalized == QStringLiteral("slate")) {
        return Theme::Slate;
    }
    if (normalized == QStringLiteral("paper")) {
        return Theme::Paper;
    }
    if (normalized == QStringLiteral("pearl")) {
        return Theme::Pearl;
    }
    if (normalized == QStringLiteral("sage")) {
        return Theme::Sage;
    }
    if (normalized == QStringLiteral("sky")) {
        return Theme::Sky;
    }
    if (normalized == QStringLiteral("lavender")) {
        return Theme::Lavender;
    }
    if (normalized == QStringLiteral("blush")) {
        return Theme::Blush;
    }
    if (normalized == QStringLiteral("sand")) {
        return Theme::Sand;
    }
    if (normalized == QStringLiteral("mint")) {
        return Theme::Mint;
    }
    return Theme::FLStudio;
}

QColor color(ColorRole role) {
    switch (active_theme) {
    case Theme::FLStudio:
        return flStudioColor(role);
    case Theme::White:
        return whiteColor(role);
    case Theme::Graphite:
        return graphiteColor(role);
    case Theme::Umber:
        return umberColor(role);
    case Theme::Midnight:
    case Theme::Nord:
    case Theme::Forest:
    case Theme::Rose:
    case Theme::Violet:
    case Theme::Ocean:
    case Theme::Sunset:
    case Theme::Slate:
    case Theme::Paper:
    case Theme::Pearl:
    case Theme::Sage:
    case Theme::Sky:
    case Theme::Lavender:
    case Theme::Blush:
    case Theme::Sand:
    case Theme::Mint:
        return seededThemeColor(active_theme, role);
    }
    return flStudioColor(role);
}

QColor accent() {
    return color(ColorRole::Accent);
}

QColor success() {
    return color(ColorRole::Success);
}

QColor warning() {
    return color(ColorRole::Warning);
}

QColor error() {
    return color(ColorRole::Error);
}

QColor diffAdded() {
    return success();
}

QColor diffRemoved() {
    return error();
}

QColor diffModified() {
    return mix(warning(), color(ColorRole::TextPrimary), 0.36);
}

QColor diffMoved() {
    return color(ColorRole::AccentBlue);
}

QColor mutedText() {
    return color(ColorRole::TextMuted);
}

QColor withAlpha(ColorRole role, int alpha) {
    auto result = color(role);
    result.setAlpha(std::clamp(alpha, 0, 255));
    return result;
}

QColor mix(const QColor& from, const QColor& to, double amount) {
    const auto blend = std::clamp(amount, 0.0, 1.0);
    const auto keep = 1.0 - blend;
    return QColor(static_cast<int>(from.red() * keep + to.red() * blend),
                  static_cast<int>(from.green() * keep + to.green() * blend),
                  static_cast<int>(from.blue() * keep + to.blue() * blend),
                  static_cast<int>(from.alpha() * keep + to.alpha() * blend));
}

PreviewPalette previewPalette() {
    const auto background = color(ColorRole::Background);
    const auto surface = color(ColorRole::Surface);
    const auto surfaceRaised = color(ColorRole::SurfaceRaised);
    const auto table = color(ColorRole::TableBase);
    const auto border = color(ColorRole::Border);
    const auto borderStrong = color(ColorRole::BorderStrong);
    const auto text = color(ColorRole::TextPrimary);
    const auto secondary = color(ColorRole::TextSecondary);
    const auto muted = color(ColorRole::TextMuted);
    const auto accent = color(ColorRole::Accent);
    const auto success = color(ColorRole::Success);
    const auto warning = color(ColorRole::Warning);
    const bool lightTheme = background.lightnessF() >= 0.58;

    const auto keyboardWhiteTop = lightTheme ? mix(surfaceRaised, text, 0.035)
                                             : mix(text, surfaceRaised, 0.18);
    const auto keyboardWhiteBottom = lightTheme ? mix(surface, text, 0.08)
                                                : mix(text, surface, 0.30);

    PreviewPalette palette;
    palette.panelTop = aeroGradientStop(table, mix(table, surfaceRaised, 0.34));
    palette.panelBottom = aeroGradientStop(table, mix(background, table, 0.18));
    palette.panelBorder = borderStrong;
    palette.surface = mix(table, background, 0.18);
    palette.surfaceAlt = mix(table, surface, 0.30);
    palette.gridBar = mix(border, background, 0.22);
    palette.gridBar.setAlpha(230);
    palette.rowWhite = mix(table, surface, lightTheme ? 0.36 : 0.28);
    palette.rowBlack = palette.rowWhite.darker(lightTheme ? 110 : 122);
    palette.rowRoot = palette.rowWhite.darker(lightTheme ? 104 : 108);
    palette.rowLine = mix(border, table, 0.36);
    palette.rowLine.setAlpha(165);
    palette.rowRootLine = mix(borderStrong, table, 0.16);
    palette.rowRootLine.setAlpha(215);
    palette.ruler = mix(table, surface, 0.22);
    palette.rulerCorner = mix(surface, border, 0.18);
    palette.rulerText = secondary;
    palette.rulerText.setAlpha(218);
    palette.keyboardWhiteTop = keyboardWhiteTop;
    palette.keyboardWhiteBottom = keyboardWhiteBottom;
    palette.keyboardRootTop = mix(keyboardWhiteTop, background, lightTheme ? 0.06 : 0.12);
    palette.keyboardRootBottom = mix(keyboardWhiteBottom, background, lightTheme ? 0.10 : 0.18);
    palette.keyboardBlack = lightTheme ? mix(text, background, 0.10)
                                       : mix(background, text, 0.08);
    palette.keyboardBorder = mix(border, background, 0.22);
    palette.keyboardText = lightTheme ? text : mix(background, text, 0.26);
    palette.keyboardText.setAlpha(225);
    palette.noteTop = mix(success, text, lightTheme ? 0.06 : 0.20);
    palette.noteBottom = mix(success, background, lightTheme ? 0.08 : 0.16);
    palette.noteShadow = mix(background, success, 0.05);
    palette.noteShadow.setAlpha(142);
    palette.noteText = mix(background, success, lightTheme ? 0.18 : 0.32);
    palette.noteText.setAlpha(220);
    palette.waveformGrid = text;
    palette.waveformGrid.setAlpha(lightTheme ? 34 : 18);
    palette.waveformMidline = text;
    palette.waveformMidline.setAlpha(lightTheme ? 45 : 24);
    palette.playhead = warning;
    palette.playheadGlow = warning;
    palette.playheadGlow.setAlpha(74);
    palette.emptyText = muted;
    return palette;
}

QString cssColor(ColorRole role) {
    return color(role).name(QColor::HexRgb);
}

QIcon mediaIcon(QStyle::StandardPixmap icon) {
    const auto draw = [icon](const QColor& glyph) {
        QPixmap pixmap(18, 18);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(glyph);

        switch (icon) {
        case QStyle::SP_MediaPlay:
            painter.drawPolygon(QPolygonF{QPointF(6, 4), QPointF(6, 14), QPointF(14, 9)});
            break;
        case QStyle::SP_MediaPause:
            painter.drawRoundedRect(QRectF(5, 4, 3.2, 10), 0.8, 0.8);
            painter.drawRoundedRect(QRectF(10, 4, 3.2, 10), 0.8, 0.8);
            break;
        case QStyle::SP_MediaStop:
            painter.drawRoundedRect(QRectF(5.5, 5.5, 7, 7), 0.9, 0.9);
            break;
        case QStyle::SP_MediaSkipBackward:
            painter.drawRoundedRect(QRectF(4, 5, 1.8, 8), 0.6, 0.6);
            painter.drawPolygon(QPolygonF{QPointF(7, 9), QPointF(12, 5), QPointF(12, 13)});
            painter.drawPolygon(QPolygonF{QPointF(11, 9), QPointF(16, 5), QPointF(16, 13)});
            break;
        case QStyle::SP_MediaSkipForward:
            painter.drawRoundedRect(QRectF(12.2, 5, 1.8, 8), 0.6, 0.6);
            painter.drawPolygon(QPolygonF{QPointF(11, 9), QPointF(6, 5), QPointF(6, 13)});
            painter.drawPolygon(QPolygonF{QPointF(7, 9), QPointF(2, 5), QPointF(2, 13)});
            break;
        default:
            painter.drawEllipse(QRectF(5, 5, 8, 8));
            break;
        }
        return pixmap;
    };

    QIcon themed;
    themed.addPixmap(draw(color(ColorRole::TextPrimary)), QIcon::Normal);
    themed.addPixmap(draw(color(ColorRole::TextMuted)), QIcon::Disabled);
    return themed;
}

void paintGlassSurface(QPainter& painter,
                       const QRectF& bounds,
                       GlassSurfaceKind kind,
                       const QString& role,
                       const QPointF* hotSpot,
                       double hotStrength,
                       int squareCorners) {
    if (!bounds.isValid() || (kind == GlassSurfaceKind::Group && role == QStringLiteral("summary"))) {
        return;
    }

    const auto withAlpha = [](QColor value, int alpha) {
        value.setAlpha(alpha);
        return value;
    };
    const auto isGroup = kind == GlassSurfaceKind::Group;
    const auto isContext = role == QStringLiteral("context");
    const auto isSearch = role == QStringLiteral("search");
    const auto radius = isGroup ? metrics::radiusControl : metrics::radiusPanel;
    const auto outer = bounds.adjusted(0.5, 0.5, -0.5, -0.5);
    if (!outer.isValid()) {
        return;
    }

    const auto path = glassPath(outer, radius, squareCorners);

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setClipPath(path);

    const auto flat = isGroup ? color(ColorRole::Surface)
                              : mix(color(ColorRole::SurfaceRaised), color(ColorRole::Surface), 0.35);
    auto top = aeroGradientStop(flat, mix(color(ColorRole::SurfaceRaised), color(ColorRole::Glass),
                                          isGroup ? aero::groupTopGlassMix : aero::chromeTopGlassMix));
    auto mid = aeroGradientStop(flat, mix(color(ColorRole::Surface), color(ColorRole::Glass),
                                          isGroup ? aero::groupMidGlassMix : aero::chromeMidGlassMix));
    auto bottom = aeroGradientStop(flat, mix(color(ColorRole::Background), color(ColorRole::Surface),
                                             isGroup ? aero::groupBottomSurfaceMix : aero::chromeBottomSurfaceMix));
    if (isContext) {
        top = mix(top, color(ColorRole::AccentViolet), aeroAmount(aero::contextVioletMix));
        mid = mix(mid, color(ColorRole::AccentBlue), aeroAmount(aero::contextBlueMix));
    }

    QLinearGradient body(outer.topLeft(), outer.bottomLeft());
    body.setColorAt(0.0, top);
    body.setColorAt(isGroup ? 0.42 : 0.30, mid);
    body.setColorAt(1.0, bottom);
    painter.fillPath(path, body);

    const auto bloomRole = isContext ? ColorRole::AccentViolet
                                     : (isSearch ? ColorRole::Accent : ColorRole::AccentBlue);
    QRadialGradient bloom(QPointF(outer.right() - outer.width() * 0.14,
                                  outer.top() - outer.height() * 0.30),
                          std::max(outer.width() * 0.68, outer.height() * 3.4));
    bloom.setColorAt(0.0, withAlpha(color(bloomRole), aeroAlpha(isGroup ? aero::groupBloomAlpha : aero::chromeBloomAlpha)));
    bloom.setColorAt(1.0, withAlpha(color(bloomRole), 0));
    painter.fillPath(path, bloom);

    if (hotSpot && hotStrength > 0.0) {
        const QPointF hotCenter(std::clamp(hotSpot->x(), outer.left(), outer.right()),
                                std::clamp(hotSpot->y(), outer.top(), outer.bottom()));
        const double hot = std::clamp(hotStrength, 0.0, 1.0);
        QRadialGradient hotBloom(hotCenter, std::max(outer.width(), outer.height()) * aero::hoverBloomRadiusScale);
        hotBloom.setColorAt(0.0, withAlpha(color(bloomRole), aeroAlpha(static_cast<int>(aero::hoverBloomAlpha * hot))));
        hotBloom.setColorAt(1.0, withAlpha(color(bloomRole), 0));
        painter.fillPath(path, hotBloom);

        const QPointF sheenStart(hotCenter.x() - outer.width() * 0.22, outer.top());
        const QPointF sheenEnd(hotCenter.x() + outer.width() * 0.18, outer.bottom());
        QLinearGradient hoverSheen(sheenStart, sheenEnd);
        hoverSheen.setColorAt(0.0, QColor(255, 255, 255, 0));
        hoverSheen.setColorAt(0.48, QColor(255, 255, 255, aeroAlpha(static_cast<int>(aero::hoverSheenAlpha * hot))));
        hoverSheen.setColorAt(0.58, withAlpha(color(bloomRole), aeroAlpha(static_cast<int>(aero::hoverSheenAlpha * 0.35 * hot))));
        hoverSheen.setColorAt(1.0, QColor(255, 255, 255, 0));
        painter.fillPath(path, hoverSheen);

        const QPointF counter(outer.center().x() - (hotCenter.x() - outer.center().x()) * 0.42,
                              outer.center().y() - (hotCenter.y() - outer.center().y()) * 0.42);
        QRadialGradient softDepth(counter, std::max(outer.width(), outer.height()) * 0.78);
        softDepth.setColorAt(0.0, withAlpha(color(ColorRole::Background), aeroAlpha(static_cast<int>(aero::hoverShadowAlpha * hot))));
        softDepth.setColorAt(1.0, withAlpha(color(ColorRole::Background), 0));
        painter.fillPath(path, softDepth);
    }

    if (!isGroup) {
        QRadialGradient counterBloom(QPointF(outer.left() + outer.width() * 0.10,
                                             outer.top() - outer.height() * 0.54),
                                     std::max(outer.width() * 0.54, outer.height() * 3.2));
        counterBloom.setColorAt(0.0, withAlpha(color(ColorRole::AccentViolet), aeroAlpha(aero::counterBloomAlpha)));
        counterBloom.setColorAt(1.0, withAlpha(color(ColorRole::AccentViolet), 0));
        painter.fillPath(path, counterBloom);
    }

    // top sheen only, keeps controls calm
    QLinearGradient sheen(outer.topLeft(), QPointF(outer.left(), outer.top() + outer.height() * 0.62));
    sheen.setColorAt(0.0, QColor(255, 255, 255, aeroAlpha(isGroup ? aero::groupSheenAlpha : aero::chromeSheenAlpha)));
    sheen.setColorAt(0.34, QColor(255, 255, 255, aeroAlpha(isGroup ? aero::groupSheenMidAlpha : aero::chromeSheenMidAlpha)));
    sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
    painter.fillPath(path, sheen);
    painter.setClipping(false);

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(mix(color(ColorRole::Border), color(ColorRole::BorderStrong),
                            aeroAmount(isGroup ? aero::groupBorderMix : aero::chromeBorderMix)),
                        1.0));
    painter.drawPath(path);

    const auto inner = outer.adjusted(1.25, 1.25, -1.25, -1.25);
    if (inner.isValid()) {
        painter.setPen(QPen(QColor(255, 255, 255, aeroAlpha(isGroup ? aero::groupRimAlpha : aero::chromeRimAlpha)), 1.0));
        painter.drawPath(glassPath(inner, std::max(1, radius - 1), squareCorners));
    }
    painter.restore();
}

QString styleSheet() {
    auto sheet = QString::fromUtf8(R"qss(
QMainWindow,
QWidget#AppRoot {
    background-color: #070B10;
}

QWidget#ContentShell,
QStackedWidget#PageStack {
    background: transparent;
}

QMenuBar {
    background: transparent;
    border: 0;
    color: #A8BBCD;
    padding: 0px 6px;
}

QMenuBar::item {
    background: transparent;
    border-radius: 5px;
    padding: 4px 10px;
}

QMenuBar::item:selected {
    background: rgba(255, 255, 255, 28);
    color: #EEF7FF;
}

QMenuBar::item:pressed {
    background: rgba(255, 255, 255, 40);
    color: #EEF7FF;
}

QPushButton#UpdateAvailableButton {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @UPDATE_TOP@,
                                stop:1 @UPDATE_BOTTOM@);
    border: 1px solid #76fc9a;
    border-radius: 5px;
    color: #76fc9a;
    font-weight: 700;
    margin: 2px 8px 2px 0;
    min-height: 23px;
    padding: 2px 10px;
}

QPushButton#UpdateAvailableButton:hover {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @UPDATE_HOVER_TOP@,
                                stop:1 @UPDATE_HOVER_BOTTOM@);
    border-color: #76fc9a;
    color: #F7FDFF;
}

QToolButton,
QPushButton {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_TOP@,
                                stop:0.42 @RAISED_MID@,
                                stop:1 @RAISED_BOTTOM@);
    border: 1px solid @RAISED_BORDER@;
    border-top-color: @RAISED_BORDER_TOP@;
    border-bottom-color: @RAISED_BORDER_BOTTOM@;
    border-radius: 5px;
    color: #EEF7FF;
    min-height: 25px;
    padding: 3px 11px;
}

QToolButton:hover,
QPushButton:hover {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_HOVER_TOP@,
                                stop:0.48 @RAISED_HOVER_MID@,
                                stop:1 @RAISED_HOVER_BOTTOM@);
    border-color: @RAISED_HOVER_BORDER@;
}

QToolButton:pressed,
QPushButton:pressed,
QPushButton:checked,
QToolButton:checked {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @PRESSED_TOP@,
                                stop:1 @PRESSED_BOTTOM@);
    border-color: @PRESSED_BORDER@;
}

QToolButton:disabled,
QPushButton:disabled {
    background: #0C141C;
    border-color: #1B2D3A;
    color: #667789;
}

QPushButton#CancelJobButton {
    min-width: 106px;
}

QLineEdit,
QTextEdit,
QPlainTextEdit,
QComboBox,
QSpinBox,
QDoubleSpinBox {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_TOP@,
                                stop:0.34 @INSET_MID@,
                                stop:1 @INSET_BOTTOM@);
    border: 1px solid @INPUT_BORDER@;
    border-radius: 4px;
    color: #EEF7FF;
    min-height: 25px;
    padding: 3px 9px;
}

QLineEdit:hover,
QTextEdit:hover,
QPlainTextEdit:hover,
QComboBox:hover,
QSpinBox:hover,
QDoubleSpinBox:hover {
    border-color: @INPUT_HOVER_BORDER@;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_HOVER_TOP@,
                                stop:1 @INSET_HOVER_BOTTOM@);
}

QComboBox:hover {
    border-color: @INPUT_HOVER_BORDER@;
}

QLineEdit:focus,
QTextEdit:focus,
QPlainTextEdit:focus,
QSpinBox:focus,
QDoubleSpinBox:focus {
    border-color: #39D8D0;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_FOCUS_TOP@,
                                stop:1 @INSET_FOCUS_BOTTOM@);
}

QPushButton#ProjectActionButton {
    min-height: 22px;
    max-height: 24px;
    padding: 2px 10px;
}

QPushButton#ProjectActionButton:checked {
    border-color: #39D8D0;
    color: #F5FEFF;
}

QLineEdit:disabled,
QTextEdit:disabled,
QPlainTextEdit:disabled,
QComboBox:disabled,
QSpinBox:disabled,
QDoubleSpinBox:disabled {
    background: #0A1118;
    border-color: #1B2D3A;
    color: #667789;
}

QComboBox:disabled {
    border-color: #1B2D3A;
    border-top-color: #1B2D3A;
    border-right-color: #1B2D3A;
    border-bottom-color: #1B2D3A;
    border-left-color: #1B2D3A;
}

QComboBox::drop-down {
    background: transparent;
    border: 0;
    width: 22px;
}

QComboBox::down-arrow {
    image: url(@CHEVRON@);
    width: 10px;
    height: 10px;
}

QComboBox QLineEdit {
    background: transparent;
    border: 0;
    border-radius: 0;
    padding: 0;
    min-height: 0;
}

QComboBox:focus,
QComboBox:on {
    border-color: #39D8D0;
    border-top-color: #39D8D0;
    border-right-color: #39D8D0;
    border-bottom-color: #39D8D0;
    border-left-color: #39D8D0;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_FOCUS_TOP@,
                                stop:1 @INSET_FOCUS_BOTTOM@);
}

QSpinBox::up-button,
QSpinBox::down-button,
QDoubleSpinBox::up-button,
QDoubleSpinBox::down-button {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @CAP_TOP@,
                                stop:1 @CAP_BOTTOM@);
    border: 0;
    border-left: 1px solid @INSET_BORDER@;
    width: 22px;
}

QSpinBox::up-button,
QDoubleSpinBox::up-button {
    border-bottom: 1px solid @INSET_BORDER@;
}

QComboBoxPrivateContainer {
    background: transparent;
    border: 0;
}

QComboBox QAbstractItemView,
QComboBoxPrivateContainer QAbstractItemView,
QAbstractItemView[saComboPopupView="true"] {
    background: transparent;
    border: 0;
    border-radius: 6px;
    color: #EEF7FF;
    outline: 0;
    padding: 0;
    selection-background-color: transparent;
    selection-color: #F7FDFF;
    show-decoration-selected: 1;
}

QComboBox QAbstractItemView::item,
QComboBoxPrivateContainer QAbstractItemView::item,
QAbstractItemView[saComboPopupView="true"]::item {
    background: transparent;
    border-radius: 4px;
    min-height: 22px;
    padding: 3px 10px;
}

QComboBox QAbstractItemView::item:selected,
QComboBoxPrivateContainer QAbstractItemView::item:selected,
QAbstractItemView[saComboPopupView="true"]::item:selected {
    background: transparent;
    color: #F7FDFF;
}
)qss");
    sheet += QString::fromUtf8(R"qss(

QCheckBox {
    spacing: 7px;
    color: #EEF7FF;
}

QCheckBox::indicator {
    width: 14px;
    height: 14px;
    border: 1px solid @INPUT_BORDER@;
    border-radius: 3px;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_TOP@,
                                stop:1 @INSET_BOTTOM@);
}

QCheckBox::indicator:hover {
    border-color: @INPUT_HOVER_BORDER@;
}

QCheckBox::indicator:checked {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @PRESSED_TOP@,
                                stop:1 @PRESSED_BOTTOM@);
    border-color: #39D8D0;
}

QListWidget#SidebarNav {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
                                stop:0 @INSET_TOP@,
                                stop:1 @INSET_BOTTOM@);
    border: 1px solid #274154;
    border-radius: 7px;
    padding: 5px;
    outline: 0;
}

QListWidget#SidebarNav::item {
    background: transparent;
    border: 0;
    min-height: 34px;
    padding: 0;
    color: #A8BBCD;
}

QListWidget#SidebarNav::item:hover {
    background: transparent;
    color: #EEF7FF;
}

QListWidget#SidebarNav::item:selected {
    background: transparent;
    border: 0;
    color: #F7FDFF;
}

QListWidget#SidebarNav::item:focus {
    outline: 0;
}

QLabel#CatalogBreadcrumb {
    background: transparent;
    border: 0;
    color: #667789;
    padding: 0 6px;
}

QFrame#MetricCard {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @PASSIVE_TOP@,
                                stop:1 @PASSIVE_BOTTOM@);
    border: 1px solid #274154;
    border-radius: 7px;
}

QLabel#MetricCardTitle {
    color: #A8BBCD;
    background: transparent;
    border: 0;
    font-size: 11px;
}

QLabel#MetricCardValue {
    color: #EEF7FF;
    background: transparent;
    border: 0;
}

QLabel#MetricCardSub {
    color: #667789;
    background: transparent;
    border: 0;
    font-size: 11px;
}

QWidget#FilterPanel,
QFrame#FilterGroup {
    background: transparent;
    border: 0;
}

QFrame#FilterGroupDivider {
    background: #274154;
    border: 0;
    margin-top: 6px;
    margin-bottom: 6px;
}

QFrame#PageHeader[aeroSurface="true"],
QFrame#ProjectHeader[aeroSurface="true"],
QWidget#FilterPanel[aeroSurface="true"],
QFrame#FilterGroup[aeroSurface="true"] {
    background: transparent;
    border: 0;
}

QLabel#FilterGroupTitle {
    background: transparent;
    border: 0;
    color: #667789;
    font-size: 10px;
    font-weight: 650;
}

QWidget#FilterGroupControls,
QFrame#FilterGroup QLabel#FilterGroupTitle {
    background: transparent;
    border: 0;
}

QPushButton[controlRole="primary"] {
    border-color: #39D8D0;
}

QPushButton[controlRole="quiet"] {
    color: #A8BBCD;
}

QLabel#SummaryChip {
    background: transparent;
    border: 0;
    color: #A8BBCD;
    padding: 0 4px;
}

QLabel#StatusChip {
    background: transparent;
    border: 0;
    color: #A8BBCD;
    padding: 0 4px;
}

QLabel#StatusChip[tone="info"] {
    color: #7DB7FF;
}

QLabel#StatusChip[tone="success"] {
    color: #76fc9a;
}

QLabel#StatusChip[tone="warning"] {
    color: #F4B95A;
}

QLabel#StatusChip[tone="error"] {
    color: #FF6B6B;
}
)qss");
    sheet += QString::fromUtf8(R"qss(

QFrame#PageHeader {
    background: transparent;
    border: 0;
}

QFrame#EmptyState {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @PASSIVE_TOP@,
                                stop:1 @PASSIVE_BOTTOM@);
    border: 1px solid #274154;
    border-radius: 7px;
}

QWidget#PageSurface,
QFrame#BrowserPlayerPanel {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @SHELL_TOP@,
                                stop:1 @SHELL_BOTTOM@);
    border: 1px solid @SHELL_BORDER@;
    border-radius: 7px;
}

QFrame#BrowserPlayerPanel QLabel {
    background: transparent;
    border: 0;
}

QLabel#BrowserPlayerTitle {
    color: #EEF7FF;
    font-size: 13px;
    font-weight: 650;
}

QLabel#BrowserPlayerMeta {
    color: #A8BBCD;
}

QLabel#BrowserPlayerClock {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_TOP@,
                                stop:1 @INSET_BOTTOM@);
    border: 1px solid #274154;
    border-radius: 4px;
    color: #A8BBCD;
    min-width: 110px;
    padding: 4px 8px;
}

QToolButton#BrowserTransportButton,
QToolButton#BrowserTransportModeButton {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_TOP@,
                                stop:1 @RAISED_BOTTOM@);
    border: 1px solid #3B5F78;
    border-radius: 5px;
    color: #EEF7FF;
    min-height: 26px;
    padding: 3px 8px;
}

QToolButton#BrowserTransportButton {
    min-width: 30px;
    max-width: 38px;
}

QToolButton#BrowserTransportButton:hover,
QToolButton#BrowserTransportModeButton:hover {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_HOVER_TOP@,
                                stop:1 @RAISED_HOVER_BOTTOM@);
    border-color: #76fc9a;
}

QToolButton#BrowserTransportModeButton:checked {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @PRESSED_TOP@,
                                stop:1 @PRESSED_BOTTOM@);
    border-color: #76fc9a;
    color: #F7FDFF;
}

QLabel#PageHeaderTitle,
QLabel#EmptyStateTitle {
    color: #EEF7FF;
    background: transparent;
    border: 0;
    font-size: 15px;
    font-weight: 600;
}

QLabel#PageHeaderSubtitle,
QLabel#EmptyStateDetail {
    color: #A8BBCD;
    background: transparent;
    border: 0;
}

QFrame#PageHeader QLabel {
    background: transparent;
    border: 0;
}

QFrame#ProjectHeader {
    background: #111E2A;
    border: 1px solid #274154;
    border-radius: 4px;
}

QWidget#ProjectHeaderActions {
    background: transparent;
    border: 0;
}

QFrame#ProjectHeader QLabel#ProjectTitleLabel,
QFrame#ProjectHeader QLabel#ProjectMetricsLabel,
QFrame#ProjectHeader QLabel#ProjectPathLabel {
    background: transparent;
    border: 0;
}

QFrame#ProjectHeader QStackedWidget#ProjectTitleStack {
    background: transparent;
    border: 0;
}

QFrame#ProjectHeader QComboBox#ProjectVersionCombo {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_TOP@,
                                stop:0.34 @INSET_MID@,
                                stop:1 @INSET_BOTTOM@);
    border: 1px solid @INSET_BORDER@;
    border-top-color: @INSET_BORDER_TOP@;
    border-bottom-color: @INSET_BORDER_BOTTOM@;
    border-color: #39D8D0;
    border-top-color: #39D8D0;
    border-right-color: #39D8D0;
    border-bottom-color: #39D8D0;
    border-left-color: #39D8D0;
    border-radius: 5px;
    color: #EEF7FF;
    font-weight: 650;
    padding: 0 4px 0 8px;
}

QFrame#ProjectHeader QComboBox#ProjectVersionCombo:hover,
QFrame#ProjectHeader QComboBox#ProjectVersionCombo:focus {
    border-color: #39D8D0;
    border-top-color: #39D8D0;
    border-right-color: #39D8D0;
    border-bottom-color: #39D8D0;
    border-left-color: #39D8D0;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_HOVER_TOP@,
                                stop:1 @INSET_HOVER_BOTTOM@);
}

QFrame#ProjectHeader QComboBox#ProjectVersionCombo:focus,
QFrame#ProjectHeader QComboBox#ProjectVersionCombo:on {
    border-color: #39D8D0;
    border-top-color: #39D8D0;
    border-right-color: #39D8D0;
    border-bottom-color: #39D8D0;
    border-left-color: #39D8D0;
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_FOCUS_TOP@,
                                stop:1 @INSET_FOCUS_BOTTOM@);
}

QFrame#ProjectHeader QComboBox#ProjectVersionCombo::drop-down {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @CAP_TOP@,
                                stop:1 @CAP_BOTTOM@);
    border: 0;
    border-left: 1px solid @INSET_BORDER@;
    width: 24px;
}

QFrame#ProjectHeader QLabel#StatusChip {
    min-height: 20px;
    padding: 0 6px;
}

QWidget#ProjectPageToolbar {
    background: transparent;
    border: 0;
    min-height: 34px;
}

QWidget#ProjectPageToolbar QComboBox {
    padding-top: 1px;
    padding-bottom: 1px;
}

QWidget#ProjectPageToolbar QComboBox#ArrangementCombo {
    padding-left: 11px;
    padding-right: 4px;
}

QLabel#ProjectToolbarHint {
    background: transparent;
    border: 0;
    color: #667789;
    font-size: 10px;
    font-weight: 650;
    padding: 0 2px 0 8px;
}

QLabel#ProjectTitleLabel {
    color: #EEF7FF;
    font-weight: 650;
}

QLabel#ProjectMetricsLabel {
    color: #A8BBCD;
}

QLabel#ProjectPathLabel {
    color: #667789;
}

QLabel#ProjectSummaryLabel {
    background: transparent;
    border: 0;
    color: #A8BBCD;
    padding: 0 6px;
}

QLabel#ProjectOverviewValue,
QLabel#ProjectOverviewNotes {
    background: transparent;
    border: 0;
    color: #A8BBCD;
    padding: 0;
}
)qss");
    sheet += QString::fromUtf8(R"qss(

QDialog#AboutDialog {
    background: transparent;
}

QFrame#AboutCard {
    background: transparent;
    border: 0;
    border-radius: 0;
}

QLabel#AboutLogo {
    background: transparent;
    border: 0;
}

QWidget#AboutText,
QWidget#AboutText QLabel {
    background: transparent;
    border: 0;
}

QLabel#AboutTitle {
    color: #F7FDFF;
    font-size: 22px;
    font-weight: 700;
}

QLabel#AboutSubtitle {
    color: #76fc9a;
    font-size: 12px;
    font-weight: 600;
}

QLabel#AboutDetail {
    color: #A8BBCD;
}

QLabel#AboutVersion {
    color: #667789;
    font-size: 11px;
}

QWidget#JobPanel {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @PASSIVE_TOP@,
                                stop:1 @PASSIVE_BOTTOM@);
    border: 1px solid #1F3545;
    border-radius: 6px;
}

QProgressBar {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_TOP@,
                                stop:1 @INSET_BOTTOM@);
    border: 1px solid #274154;
    border-radius: 5px;
    color: #A8BBCD;
    min-height: 18px;
    text-align: center;
}

QProgressBar::chunk {
    background: #39D8D0;
    border-radius: 4px;
}

QStatusBar {
    background: #070B10;
    border-top: 1px solid #203646;
    color: #A8BBCD;
}

QStatusBar QLabel {
    color: #A8BBCD;
}

QTableView,
QTableWidget,
QListView {
    background: #0A1118;
    alternate-background-color: #101B24;
    border: 1px solid @SHELL_BORDER@;
    border-radius: 6px;
    color: #EEF7FF;
    gridline-color: transparent;
    selection-background-color: #1B5E73;
    selection-color: #F7FDFF;
}

QTableView::item,
QTableWidget::item {
    border: 0;
    padding: 0 6px;
}

QAbstractItemView {
    outline: 0;
}

QAbstractItemView::item:hover {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
                                stop:0 @NAV_HOVER_START@,
                                stop:1 @NAV_HOVER_END@);
    color: #EEF7FF;
}

QAbstractItemView::item:selected,
QAbstractItemView::item:selected:active,
QAbstractItemView::item:selected:!active,
QAbstractItemView::item:checked {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0,
                                stop:0 @NAV_SELECTED_START@,
                                stop:1 @NAV_SELECTED_END@);
    color: #F7FDFF;
}

QAbstractItemView::item:focus {
    outline: 0;
}

QTableCornerButton::section {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @HEADER_TOP@,
                                stop:1 @HEADER_BOTTOM@);
    border: 0;
    border-right: 1px solid #274154;
    border-bottom: 1px solid #274154;
    border-top-left-radius: 5px;
}

QHeaderView {
    background: transparent;
    border: 0;
}

QHeaderView::section {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @HEADER_TOP@,
                                stop:1 @HEADER_BOTTOM@);
    border: 0;
    border-right: 1px solid #274154;
    border-bottom: 1px solid #274154;
    color: #EEF7FF;
    min-height: 26px;
    padding: 4px 7px;
}

QHeaderView::section:first {
    border-top-left-radius: 5px;
}

QHeaderView::section:last {
    border-right: 0;
    border-top-right-radius: 5px;
}

QHeaderView::section:hover {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_HOVER_TOP@,
                                stop:1 @RAISED_HOVER_BOTTOM@);
}

QTabWidget::pane {
    border: 1px solid #274154;
    border-radius: 6px;
    background: @PASSIVE_BOTTOM@;
    top: -1px;
}

QTabWidget#AnalyticsTabs::pane {
    border-top-left-radius: 0;
}

QTabWidget#ProjectTabs::pane {
    background: transparent;
    border: 0;
    top: 0;
}

QTabWidget#ProjectTabs,
QTabWidget#ProjectTabs > QWidget {
    background: transparent;
    border: 0;
}

QTabBar {
    outline: 0;
}

QTabBar::tab {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_TOP@,
                                stop:1 @INSET_BOTTOM@);
    border: 1px solid #274154;
    border-bottom-color: #1B2D3A;
    color: #A8BBCD;
    min-height: 26px;
    padding: 4px 14px;
}

QTabBar::tab:first {
    border-top-left-radius: 6px;
}

QTabBar::tab:last {
    border-top-right-radius: 6px;
}

QTabBar::tab:hover {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_HOVER_TOP@,
                                stop:1 @RAISED_HOVER_BOTTOM@);
    color: #EEF7FF;
}

QTabBar::tab:selected {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_TOP@,
                                stop:1 @RAISED_BOTTOM@);
    border-color: #3B5F78;
    color: #F7FDFF;
}

QTabBar::tab:focus {
    outline: 0;
}

QTabWidget#ProjectTabs QTabBar::tab {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @INSET_TOP@,
                                stop:1 @INSET_BOTTOM@);
    border: 1px solid @SHELL_BORDER@;
    border-right: 0;
    border-radius: 0;
    margin: 0;
    min-height: 27px;
    padding: 4px 13px;
}

QTabWidget#ProjectTabs QTabBar::tab:first {
    border-top-left-radius: 6px;
}

QTabWidget#ProjectTabs QTabBar::tab:last {
    border-right: 1px solid @SHELL_BORDER@;
    border-top-right-radius: 6px;
}

QTabWidget#ProjectTabs QTabBar::tab:hover {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_HOVER_TOP@,
                                stop:1 @RAISED_HOVER_BOTTOM@);
}

QTabWidget#ProjectTabs QTabBar::tab:selected {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_TOP@,
                                stop:1 @RAISED_BOTTOM@);
    border-color: @RAISED_HOVER_BORDER@;
    border-right: 1px solid @RAISED_HOVER_BORDER@;
}
)qss");
    sheet += QString::fromUtf8(R"qss(

QDialog,
QMessageBox {
    background: transparent;
    border: 0;
    color: #EEF7FF;
}

QAbstractScrollArea::corner {
    background: transparent;
    border: 0;
    border-bottom-right-radius: 5px;
}

QSplitter {
    border: 0;
    background: transparent;
}

QSplitter::handle {
    background: transparent;
    border: 0;
}

QSplitter::handle:hover {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_HOVER_TOP@,
                                stop:1 @RAISED_HOVER_BOTTOM@);
}

QSplitter::handle:horizontal {
    width: 7px;
}

QSplitter::handle:vertical {
    height: 7px;
}

QSplitter::handle:horizontal:hover,
QSplitter::handle:vertical:hover {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @RAISED_HOVER_TOP@,
                                stop:1 @RAISED_HOVER_BOTTOM@);
}
)qss");
    sheet += QString::fromUtf8(R"qss(

QTreeWidget#HistoryTimeline,
QTableWidget#HistoryChangeTable,
QWidget#HistoryDiffCanvas {
    background: #0A1118;
    alternate-background-color: #101B24;
    border: 1px solid @SHELL_BORDER@;
    border-radius: 6px;
    color: #EEF7FF;
}

QTreeWidget#HistoryTimeline::item,
QTableWidget#HistoryChangeTable::item {
    min-height: 24px;
    padding: 3px 6px;
}

QLabel#HistoryTitle {
    background: transparent;
    border: 0;
    border-right: 1px solid #274154;
    color: #EEF7FF;
    font-weight: 700;
    padding: 0 14px 0 2px;
}

QLabel#HistorySectionLabel {
    background: transparent;
    border: 0;
    color: #667789;
    font-size: 10px;
    font-weight: 650;
    padding: 0 2px 0 4px;
}

QLabel#HistoryStatus {
    background: transparent;
    border: 0;
    color: #A8BBCD;
    padding: 0 4px;
}

QFrame#FilterGroup QLabel#HistoryVersionLabel,
QWidget#HistoryCompareBar QLabel#HistoryVersionLabel {
    background: transparent;
    border: 0;
    color: #8298AB;
    font-size: 9px;
    font-weight: 700;
    min-width: 12px;
    padding: 0 2px;
}

QFrame#FilterGroup[historyRole="versions"] {
    border-color: #3B5F78;
}

QFrame#FilterGroup[historyRole="changes"] {
    background: #0D1721;
}

QToolButton#HistoryToolButton {
    min-height: 27px;
    padding: 2px 9px;
}

QWidget#HistoryCompareBar[embedded="true"] {
    min-height: 41px;
}

QWidget#HistoryVersionSlot {
    background: #0A1118;
    border: 1px solid @SHELL_BORDER@;
    border-radius: 6px;
    min-height: 31px;
}

QWidget#HistoryVersionSlot QComboBox#HistoryVersionPicker {
    background: transparent;
    border: 0;
    border-radius: 3px;
    color: #D8E8F4;
    min-height: 27px;
    padding: 0 5px 0 7px;
}

QWidget#HistoryVersionSlot QComboBox#HistoryVersionPicker:hover,
QWidget#HistoryVersionSlot QComboBox#HistoryVersionPicker:focus,
QWidget#HistoryVersionSlot QComboBox#HistoryVersionPicker:on {
    background: #0F1D29;
    border: 0;
}

QWidget#HistoryVersionSlot QComboBox#HistoryVersionPicker::drop-down {
    background: transparent;
    border: 0;
    width: 22px;
}

QToolButton#HistorySwapButton {
    background: transparent;
    border: 0;
    border-radius: 4px;
    color: #8298AB;
    font-size: 16px;
    min-height: 27px;
    max-height: 27px;
    min-width: 28px;
    max-width: 28px;
    padding: 0;
}

QToolButton#HistorySwapButton:hover {
    background: #142536;
    color: #EEF7FF;
}

QLabel#HistoryChangeSummary {
    background: transparent;
    border: 0;
    color: #91A6B8;
    font-size: 10px;
    padding: 0 4px;
}

QToolButton#HistoryOverflowButton {
    background: transparent;
    border: 0;
    border-radius: 4px;
    color: #A8BBCD;
    font-size: 16px;
    min-height: 29px;
    max-height: 29px;
    padding: 0;
}

QToolButton#HistoryOverflowButton:hover {
    background: #142536;
    color: #EEF7FF;
}

QToolButton#HistoryOverflowButton::menu-indicator {
    image: none;
    width: 0;
}

QProgressBar#HistoryLoadingProgress {
    background: transparent;
    border: 0;
    max-height: 3px;
    min-height: 3px;
}

QProgressBar#HistoryLoadingProgress::chunk {
    background: #39D8D0;
    border-radius: 1px;
}

QTabBar#HistoryWorkspaceTabs::tab {
    min-height: 24px;
    padding: 3px 14px;
}

QStackedWidget#HistoryWorkspace,
QStackedWidget#HistoryChangesStack,
QWidget#HistoryFileActions,
QWidget#HistorySummaryBar {
    background: transparent;
    border: 0;
}

QToolTip {
    background: qlineargradient(x1:0, y1:0, x2:0, y2:1,
                                stop:0 @PANEL_TOP@,
                                stop:1 @PANEL_BOTTOM@);
    border: 1px solid #3B5F78;
    border-radius: 5px;
    color: #EEF7FF;
    padding: 5px;
}
)qss");

    const auto token = [](ColorRole role) {
        return cssColor(role);
    };
    const auto mixed = [](ColorRole from, ColorRole to, double amount) {
        return css(mix(color(from), color(to), amount));
    };
    const auto aeroMixed = [](ColorRole from, ColorRole to, double amount) {
        return css(mix(color(from), color(to), aeroAmount(amount)));
    };
    const auto aeroStop = [](ColorRole flat, ColorRole from, ColorRole to, double amount) {
        return css(aeroGradientStop(color(flat), mix(color(from), color(to), amount)));
    };
    const auto disabledSurface = mixed(ColorRole::TableBase, ColorRole::Surface, 0.55);
    const auto disabledBorder = mixed(ColorRole::Border, ColorRole::Background, 0.42);
    const auto inputBase = mixed(ColorRole::TableBase, ColorRole::Surface, 0.45);
    const auto progressTrack = mixed(ColorRole::Background, ColorRole::TableBase, 0.45);
    const auto statusBorder = mixed(ColorRole::Border, ColorRole::Background, 0.28);
    const auto raisedTop = aeroMixed(ColorRole::SurfaceRaised, ColorRole::SelectionText, aero::raisedTopLightMix);
    const auto raisedMid = aeroMixed(ColorRole::SurfaceRaised, ColorRole::Glass, aero::raisedMidGlassMix);
    const auto raisedBottom = aeroMixed(ColorRole::SurfaceRaised, ColorRole::Background, aero::raisedBottomShadeMix);
    const auto raisedBorder = aeroMixed(ColorRole::Border, ColorRole::BorderStrong, aero::raisedBorderMix);
    const auto raisedBorderTop = aeroMixed(ColorRole::Border, ColorRole::BorderStrong, aero::raisedBorderTopMix);
    const auto raisedBorderBottom = aeroMixed(ColorRole::Border, ColorRole::Background, aero::raisedBorderBottomShadeMix);
    const auto raisedHoverTop = aeroMixed(ColorRole::GlassHover, ColorRole::SelectionText, aero::raisedHoverTopLightMix);
    const auto raisedHoverMid = color(ColorRole::GlassHover).name(QColor::HexRgb);
    const auto raisedHoverBottom = aeroMixed(ColorRole::GlassHover, ColorRole::Glass, aero::raisedHoverBottomGlassMix);
    const auto raisedHoverBorder = aeroMixed(ColorRole::Border, ColorRole::BorderStrong, aero::raisedHoverBorderMix);
    const auto pressedTop = aeroMixed(ColorRole::Selection, ColorRole::Background, aero::pressedTopShadeMix);
    const auto pressedBottom = aeroMixed(ColorRole::Selection, ColorRole::GlassHover, aero::pressedBottomGlassMix);
    const auto pressedBorder = aeroMixed(ColorRole::BorderStrong, ColorRole::AccentMuted, aero::pressedBorderAccentMix);
    const auto insetTop = aeroMixed(ColorRole::TableBase, ColorRole::Background, aero::insetTopShadeMix);
    const auto insetMid = token(ColorRole::TableBase);
    const auto insetBottom = aeroMixed(ColorRole::TableBase, ColorRole::Surface, aero::insetBottomLiftMix);
    const auto insetBorder = aeroMixed(ColorRole::Border, ColorRole::Background, aero::insetBorderShadeMix);
    const auto insetBorderTop = aeroMixed(ColorRole::Border, ColorRole::Background, aero::insetBorderTopShadeMix);
    const auto insetBorderBottom = aeroMixed(ColorRole::Border, ColorRole::BorderStrong, aero::insetBorderBottomLiftMix);
    const auto insetHoverTop = aeroMixed(ColorRole::TableBase, ColorRole::Background, aero::insetTopShadeMix * 0.62);
    const auto insetHoverBottom = aeroMixed(ColorRole::TableBase, ColorRole::Glass, aero::insetHoverGlassMix);
    const auto insetHoverBorder = aeroMixed(ColorRole::Border, ColorRole::BorderStrong, aero::raisedBorderMix);
    const auto insetFocusTop = aeroMixed(ColorRole::TableBase, ColorRole::Background, aero::insetTopShadeMix * 0.52);
    const auto insetFocusBottom = aeroMixed(ColorRole::TableBase, ColorRole::AccentMuted, aero::insetFocusAccentMix);
    const auto capTop = aeroMixed(ColorRole::TableBase, ColorRole::Glass, aero::capGlassMix);
    const auto capBottom = aeroMixed(ColorRole::TableBase, ColorRole::Surface, aero::capBottomShadeMix);
    const auto passiveTop = aeroMixed(ColorRole::Surface, ColorRole::SurfaceRaised, aero::passiveLiftMix);
    const auto passiveBottom = aeroMixed(ColorRole::Surface, ColorRole::Background, aero::passiveBottomShadeMix);
    const auto shellTop = aeroStop(ColorRole::Surface, ColorRole::SurfaceRaised, ColorRole::Glass, aero::shellTopGlassMix);
    const auto shellBottom = aeroStop(ColorRole::Surface, ColorRole::Surface, ColorRole::Background, aero::shellBottomShadeMix);
    const auto shellBorder = aeroMixed(ColorRole::Border, ColorRole::BorderStrong, aero::shellBorderMix);
    const auto panelTop = aeroStop(ColorRole::Surface, ColorRole::SurfaceRaised, ColorRole::Glass, aero::panelTopGlassMix);
    const auto panelMid = token(ColorRole::Surface);
    const auto panelBottom = aeroStop(ColorRole::Surface, ColorRole::Surface, ColorRole::Background, aero::panelBottomShadeMix);
    const auto headerTop = aeroStop(ColorRole::SurfaceRaised, ColorRole::SurfaceRaised, ColorRole::SelectionText, aero::headerLiftMix * 0.34);
    const auto headerBottom = aeroStop(ColorRole::SurfaceRaised, ColorRole::SurfaceRaised, ColorRole::Background, aero::headerBottomShadeMix);
    const auto navHoverStart = token(ColorRole::GlassHover);
    const auto navHoverEnd = aeroMixed(ColorRole::GlassHover, ColorRole::AccentBlue, aero::navHoverAccentMix);
    const auto navSelectedStart = token(ColorRole::Glass);
    const auto navSelectedEnd = aeroMixed(ColorRole::Glass, ColorRole::AccentMuted, aero::navSelectionAccentMix);
    const auto scrollTrack = aeroMixed(ColorRole::TableBase, ColorRole::Surface, aero::scrollTrackLiftMix);
    const auto scrollTop = aeroMixed(ColorRole::BorderStrong, ColorRole::SelectionText, aero::scrollTopLightMix);
    const auto scrollBottom = aeroMixed(ColorRole::BorderStrong, ColorRole::Border, aero::scrollBottomShadeMix);
    const auto updateTop = aeroMixed(ColorRole::Glass, ColorRole::Success, aero::updateSuccessMix);
    const auto updateBottom = aeroMixed(ColorRole::Glass, ColorRole::Background, aero::raisedBottomShadeMix);
    const auto updateHoverTop = aeroMixed(ColorRole::GlassHover, ColorRole::Success, aero::updateHoverSuccessMix);
    const auto updateHoverBottom = aeroMixed(ColorRole::GlassHover, ColorRole::Glass, aero::raisedHoverBottomGlassMix);

    sheet.replace(QStringLiteral("#070B10"), token(ColorRole::Background));
    sheet.replace(QStringLiteral("#09121A"), token(ColorRole::BackgroundRaised));
    sheet.replace(QStringLiteral("#0A1118"), token(ColorRole::TableBase));
    sheet.replace(QStringLiteral("#0D1721"), token(ColorRole::Surface));
    sheet.replace(QStringLiteral("#101B24"), token(ColorRole::TableAlternate));
    sheet.replace(QStringLiteral("#111E2A"), token(ColorRole::SurfaceRaised));
    sheet.replace(QStringLiteral("#132432"), token(ColorRole::Glass));
    sheet.replace(QStringLiteral("#183044"), token(ColorRole::GlassHover));
    sheet.replace(QStringLiteral("#172B39"), token(ColorRole::TableHover));
    sheet.replace(QStringLiteral("#274154"), token(ColorRole::Border));
    sheet.replace(QStringLiteral("#3B5F78"), token(ColorRole::BorderStrong));
    sheet.replace(QStringLiteral("#39D8D0"), token(ColorRole::Accent));
    sheet.replace(QStringLiteral("#1F6E82"), token(ColorRole::AccentMuted));
    sheet.replace(QStringLiteral("#7DB7FF"), token(ColorRole::AccentBlue));
    sheet.replace(QStringLiteral("#A78BFA"), token(ColorRole::AccentViolet));
    sheet.replace(QStringLiteral("#76fc9a"), token(ColorRole::Success));
    sheet.replace(QStringLiteral("#F4B95A"), token(ColorRole::Warning));
    sheet.replace(QStringLiteral("#FF6B6B"), token(ColorRole::Error));
    sheet.replace(QStringLiteral("#EEF7FF"), token(ColorRole::TextPrimary));
    sheet.replace(QStringLiteral("#A8BBCD"), token(ColorRole::TextSecondary));
    sheet.replace(QStringLiteral("#667789"), token(ColorRole::TextMuted));
    sheet.replace(QStringLiteral("#1B5E73"), token(ColorRole::Selection));
    sheet.replace(QStringLiteral("#F7FDFF"), token(ColorRole::SelectionText));
    sheet.replace(QStringLiteral("#0C141C"), disabledSurface);
    sheet.replace(QStringLiteral("#1B2D3A"), disabledBorder);
    sheet.replace(QStringLiteral("#0B141D"), inputBase);
    sheet.replace(QStringLiteral("#1F3545"), mixed(ColorRole::Border, ColorRole::Background, 0.16));
    sheet.replace(QStringLiteral("#071018"), progressTrack);
    sheet.replace(QStringLiteral("#203646"), statusBorder);
    const auto semantic = [&sheet](const char* name, const QString& value) {
        sheet.replace(QString::fromLatin1(name), value);
    };
    semantic("@INPUT_BORDER@", mixed(ColorRole::BorderStrong, ColorRole::Surface, 0.30));
    semantic("@INPUT_HOVER_BORDER@", mixed(ColorRole::BorderStrong, ColorRole::TextMuted, 0.35));
    const bool darkSurface = color(ColorRole::Surface).lightnessF() < 0.5;
    semantic("@CHEVRON@", darkSurface ? QStringLiteral(":/ui/chevron-down-light.svg") : QStringLiteral(":/ui/chevron-down-dark.svg"));
    semantic("@RAISED_TOP@", raisedTop);
    semantic("@RAISED_MID@", raisedMid);
    semantic("@RAISED_BOTTOM@", raisedBottom);
    semantic("@RAISED_BORDER@", raisedBorder);
    semantic("@RAISED_BORDER_TOP@", raisedBorderTop);
    semantic("@RAISED_BORDER_BOTTOM@", raisedBorderBottom);
    semantic("@RAISED_HOVER_TOP@", raisedHoverTop);
    semantic("@RAISED_HOVER_MID@", raisedHoverMid);
    semantic("@RAISED_HOVER_BOTTOM@", raisedHoverBottom);
    semantic("@RAISED_HOVER_BORDER@", raisedHoverBorder);
    semantic("@PRESSED_TOP@", pressedTop);
    semantic("@PRESSED_BOTTOM@", pressedBottom);
    semantic("@PRESSED_BORDER@", pressedBorder);
    semantic("@INSET_TOP@", insetTop);
    semantic("@INSET_MID@", insetMid);
    semantic("@INSET_BOTTOM@", insetBottom);
    semantic("@INSET_BORDER@", insetBorder);
    semantic("@INSET_BORDER_TOP@", insetBorderTop);
    semantic("@INSET_BORDER_BOTTOM@", insetBorderBottom);
    semantic("@INSET_HOVER_TOP@", insetHoverTop);
    semantic("@INSET_HOVER_BOTTOM@", insetHoverBottom);
    semantic("@INSET_HOVER_BORDER@", insetHoverBorder);
    semantic("@INSET_FOCUS_TOP@", insetFocusTop);
    semantic("@INSET_FOCUS_BOTTOM@", insetFocusBottom);
    semantic("@CAP_TOP@", capTop);
    semantic("@CAP_BOTTOM@", capBottom);
    semantic("@PASSIVE_TOP@", passiveTop);
    semantic("@PASSIVE_BOTTOM@", passiveBottom);
    semantic("@SHELL_TOP@", shellTop);
    semantic("@SHELL_BOTTOM@", shellBottom);
    semantic("@SHELL_BORDER@", shellBorder);
    semantic("@PANEL_TOP@", panelTop);
    semantic("@PANEL_MID@", panelMid);
    semantic("@PANEL_BOTTOM@", panelBottom);
    semantic("@HEADER_TOP@", headerTop);
    semantic("@HEADER_BOTTOM@", headerBottom);
    semantic("@NAV_HOVER_START@", navHoverStart);
    semantic("@NAV_HOVER_END@", navHoverEnd);
    semantic("@NAV_SELECTED_START@", navSelectedStart);
    semantic("@NAV_SELECTED_END@", navSelectedEnd);
    semantic("@SCROLL_TRACK@", scrollTrack);
    semantic("@SCROLL_TOP@", scrollTop);
    semantic("@SCROLL_BOTTOM@", scrollBottom);
    semantic("@UPDATE_TOP@", updateTop);
    semantic("@UPDATE_BOTTOM@", updateBottom);
    semantic("@UPDATE_HOVER_TOP@", updateHoverTop);
    semantic("@UPDATE_HOVER_BOTTOM@", updateHoverBottom);
    return sheet;
}

void apply(QApplication& app) {
    QApplication::setEffectEnabled(Qt::UI_AnimateCombo, false);
    QApplication::setEffectEnabled(Qt::UI_AnimateMenu, false);
    QApplication::setEffectEnabled(Qt::UI_FadeMenu, false);

    // qss thumbs get square on win, proxy paints real pills
    auto* style = new AeroProxyStyle;
    app.setStyle(style);
    app.installEventFilter(style);

    auto font = app.font();
    font.setFamily(QStringLiteral("Segoe UI"));
    font.setPointSize(9);
    app.setFont(font);

    app.setPalette(palette());
    app.setStyleSheet(styleSheet());
}

namespace {

class CloseButton : public QWidget {
public:
    explicit CloseButton(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedSize(30, 30);
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
    }
protected:
    bool event(QEvent* event) override {
        if (event->type() == QEvent::Enter || event->type() == QEvent::MouseMove) {
            hover_target_ = 1.0;
            hot_pos_ = mapFromGlobal(QCursor::pos());
            startHoverTimer();
        } else if (event->type() == QEvent::Leave) {
            hover_target_ = 0.0;
            pressed_ = false;
            startHoverTimer();
        }
        return QWidget::event(event);
    }

    void timerEvent(QTimerEvent* event) override {
        if (event->timerId() != hover_timer_.timerId()) {
            QWidget::timerEvent(event);
            return;
        }
        const qint64 elapsed = hover_clock_.isValid() ? hover_clock_.restart() : app_theme::aero::navHoverFrameMs;
        const double dt = std::clamp(elapsed / 1000.0, 0.001, 0.050);
        const double step = 1.0 - std::pow(app_theme::aero::navHoverFadeDecay, dt);
        hover_amount_ += (hover_target_ - hover_amount_) * step;
        if (std::abs(hover_amount_ - hover_target_) < 0.001) {
            hover_amount_ = hover_target_;
            hover_timer_.stop();
        }
        update();
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF buttonRect = QRectF(rect()).adjusted(2, 2, -2, -2);
        QPainterPath path;
        path.addRoundedRect(buttonRect, 6, 6);

        if (hover_amount_ > 0.001) {
            const auto scaledAlpha = [this](int alpha) {
                return std::clamp(static_cast<int>(alpha * hover_amount_ * app_theme::aero::strength), 0, 255);
            };
            auto hoverStart = app_theme::mix(app_theme::color(app_theme::ColorRole::GlassHover),
                                             app_theme::color(app_theme::ColorRole::SelectionText),
                                             0.035);
            auto hoverEnd = app_theme::mix(app_theme::color(app_theme::ColorRole::GlassHover),
                                           app_theme::color(app_theme::ColorRole::AccentBlue),
                                           app_theme::aero::navHoverAccentMix);
            hoverStart.setAlpha(scaledAlpha(pressed_ ? 112 : 92));
            hoverEnd.setAlpha(scaledAlpha(pressed_ ? 96 : 78));
            QLinearGradient fill(buttonRect.topLeft(), buttonRect.topRight());
            fill.setColorAt(0.0, hoverStart);
            fill.setColorAt(1.0, hoverEnd);
            painter.fillPath(path, fill);

            const QPointF hot = buttonRect.contains(hot_pos_) ? hot_pos_ : buttonRect.center();
            auto bloomColor = app_theme::color(app_theme::ColorRole::AccentBlue);
            bloomColor.setAlpha(scaledAlpha(app_theme::aero::navHoverBloomAlpha));
            QRadialGradient bloom(hot, buttonRect.width() * 0.72);
            bloom.setColorAt(0.0, bloomColor);
            bloom.setColorAt(1.0, QColor(bloomColor.red(), bloomColor.green(), bloomColor.blue(), 0));
            painter.fillPath(path, bloom);

            QLinearGradient sheen(QPointF(hot.x() - buttonRect.width() * 0.24, buttonRect.top()),
                                  QPointF(hot.x() + buttonRect.width() * 0.18, buttonRect.bottom()));
            sheen.setColorAt(0.0, QColor(255, 255, 255, 0));
            sheen.setColorAt(0.50, QColor(255, 255, 255, scaledAlpha(app_theme::aero::navHoverSheenAlpha)));
            sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
            painter.fillPath(path, sheen);
        }

        const auto basePen = app_theme::color(app_theme::ColorRole::TextPrimary);
        const auto penColor = app_theme::mix(basePen,
                                             app_theme::color(app_theme::ColorRole::SelectionText),
                                             hover_amount_);
        painter.setPen(QPen(penColor, 1.8));
        const int inset = pressed_ ? 10 : 9;
        painter.drawLine(inset, inset, width() - inset, height() - inset);
        painter.drawLine(width() - inset, inset, inset, height() - inset);
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            pressed_ = true;
            update();
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && pressed_) {
            pressed_ = false;
            update();
            if (rect().contains(event->position().toPoint())) {
                if (auto* dlg = qobject_cast<QDialog*>(window())) {
                    dlg->reject();
                }
            }
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

private:
    void startHoverTimer() {
        if (!hover_clock_.isValid()) {
            hover_clock_.start();
        }
        if (!hover_timer_.isActive()) {
            hover_clock_.restart();
            hover_timer_.start(app_theme::aero::navHoverFrameMs, this);
        }
    }

    QPointF hot_pos_;
    QElapsedTimer hover_clock_;
    QBasicTimer hover_timer_;
    double hover_amount_ = 0.0;
    double hover_target_ = 0.0;
    bool pressed_ = false;
};

}  // namespace

LiquidGlassDialog::LiquidGlassDialog(QWidget* parent)
    : QDialog(parent, Qt::Dialog | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint) {
    setAutoFillBackground(false);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setMinimumSize(280, 160);
    ensureLiquidGlassRefreshTimer(this);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    setupTitleBar();
    mainLayout->addWidget(titleBar_);

    contentWidget_ = new QWidget(this);
    contentWidget_->setAutoFillBackground(false);
    contentWidget_->setAttribute(Qt::WA_TranslucentBackground, true);
    contentLayout_ = new QVBoxLayout(contentWidget_);
    contentLayout_->setContentsMargins(18, 18, 18, 18);
    mainLayout->addWidget(contentWidget_, 1);
}

void LiquidGlassDialog::setupTitleBar() {
    titleBar_ = new QWidget(this);
    titleBar_->setFixedHeight(38);
    titleBar_->setAutoFillBackground(false);
    titleBar_->setAttribute(Qt::WA_TranslucentBackground, true);
    titleBar_->setStyleSheet(QStringLiteral("background: transparent; border: none;"));

    auto* hLayout = new QHBoxLayout(titleBar_);
    hLayout->setContentsMargins(14, 4, 4, 4);
    hLayout->setSpacing(8);

    titleLabel_ = new QLabel(titleBar_);
    titleLabel_->setAutoFillBackground(false);
    titleLabel_->setAttribute(Qt::WA_TranslucentBackground, true);
    QFont tf = titleLabel_->font();
    tf.setBold(true);
    titleLabel_->setFont(tf);
    titleLabel_->setStyleSheet(QStringLiteral("color: %1; background: transparent; border: none;").arg(cssColor(ColorRole::TextPrimary)));
    hLayout->addWidget(titleLabel_, 1);

    closeButton_ = new CloseButton(titleBar_);
    hLayout->addWidget(closeButton_, 0, Qt::AlignVCenter);

    titleBar_->installEventFilter(this);
}

void LiquidGlassDialog::paintEvent(QPaintEvent* event) {
    if (property(kLiquidGlassBackdropProperty).value<QPixmap>().isNull()) {
        refreshLiquidGlassBackdrop(this);
    }
    QPainter painter(this);
    const auto backdrop = property(kLiquidGlassBackdropProperty).value<QPixmap>();
    const auto origin = property(kLiquidGlassBackdropOriginProperty).toPoint();
    const auto offset = QPointF(mapToGlobal(QPoint(0, 0)) - origin);
    paintComboPopupSurface(painter,
                           QRectF(rect()),
                           backdrop.isNull() ? nullptr : &backdrop,
                           offset,
                           184);

    QDialog::paintEvent(event);
}

void LiquidGlassDialog::moveEvent(QMoveEvent* event) {
    QDialog::moveEvent(event);
    // crop tracks every frame, blur refresh waits until motion settles
    update();
    if (!property(kLiquidGlassStaticBackdropProperty).toBool()) {
        auto* timer = findChild<QTimer*>(QString::fromLatin1(kLiquidGlassRefreshTimerName), Qt::FindDirectChildrenOnly);
        if (!timer) {
            return;
        }
        timer->start();
    }
}

void LiquidGlassDialog::showEvent(QShowEvent* event) {
    setProperty(kLiquidGlassStaticBackdropProperty, false);
    prepareStaticLiquidGlassBackdrop(this);
    const auto boxes = findChildren<QDialogButtonBox*>();
    for (auto* box : boxes) {
        if (auto* close = box->button(QDialogButtonBox::Close)) {
            box->removeButton(close);
            close->deleteLater();
        }
        if (box->buttons().isEmpty()) {
            box->hide();
        }
    }
    QDialog::showEvent(event);
}

void LiquidGlassDialog::setTitle(const QString& title) {
    setWindowTitle(title);
    if (titleLabel_) {
        titleLabel_->setText(title);
    }
}

QVBoxLayout* LiquidGlassDialog::contentLayout() const {
    return contentLayout_;
}

bool LiquidGlassDialog::eventFilter(QObject* watched, QEvent* event) {
    if (watched == titleBar_) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(event);
            if (me->button() == Qt::LeftButton) {
                dragging_ = true;
                setProperty(kLiquidGlassDraggingProperty, true);
                dragOffset_ = me->globalPosition().toPoint() - frameGeometry().topLeft();
            }
        } else if (event->type() == QEvent::MouseMove && dragging_) {
            auto* me = static_cast<QMouseEvent*>(event);
            move(me->globalPosition().toPoint() - dragOffset_);
        } else if (event->type() == QEvent::MouseButtonRelease) {
            dragging_ = false;
            setProperty(kLiquidGlassDraggingProperty, false);
            if (!property(kLiquidGlassStaticBackdropProperty).toBool()) {
                QTimer::singleShot(0, this, [this]() {
                    refreshLiquidGlassBackdrop(this);
                    update();
                });
            }
        }
    }
    return QDialog::eventFilter(watched, event);
}

void applyWindowChrome(QWidget& window) {
#ifdef Q_OS_WIN
    // these DWM attrs aren't in older Windows SDKs, define locally so it builds everywhere
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_CAPTION_COLOR
#define DWMWA_CAPTION_COLOR 35
#endif
#ifndef DWMWA_TEXT_COLOR
#define DWMWA_TEXT_COLOR 36
#endif
    const auto hwnd = reinterpret_cast<HWND>(window.winId());
    if (!hwnd) {
        return;
    }

    BOOL darkMode = color(ColorRole::Background).lightnessF() >= 0.58 ? FALSE : TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

    auto caption = colorRef(ColorRole::Surface);
    auto border = colorRef(ColorRole::Border);
    auto text = colorRef(ColorRole::TextPrimary);
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
    DwmSetWindowAttribute(hwnd, DWMWA_TEXT_COLOR, &text, sizeof(text));
#else
    Q_UNUSED(window);
#endif
}

}  // namespace app_theme
