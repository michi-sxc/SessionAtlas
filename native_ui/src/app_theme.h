#pragma once

#include <QColor>
#include <QDialog>
#include <QIcon>
#include <QList>
#include <QStyle>

class QApplication;
class QLabel;
class QPainter;
class QPointF;
class QPushButton;
class QRectF;
class QMoveEvent;
class QString;
class QVBoxLayout;
class QWidget;

namespace app_theme {

// central color and style registry - every view pulls from here so theme pass is one-stop
enum class Theme {
    FLStudio,
    White,
    Graphite,
    Umber,
    Midnight,
    Nord,
    Forest,
    Rose,
    Violet,
    Ocean,
    Sunset,
    Slate,
    Paper,
    Pearl,
    Sage,
    Sky,
    Lavender,
    Blush,
    Sand,
    Mint,
    Charcoal,
};

enum class ColorRole {
    Background,
    BackgroundRaised,
    Surface,
    SurfaceRaised,
    Glass,
    GlassHover,
    Border,
    BorderStrong,
    Accent,
    AccentMuted,
    AccentBlue,
    AccentViolet,
    Success,
    Warning,
    Error,
    TextPrimary,
    TextSecondary,
    TextMuted,
    TableBase,
    TableAlternate,
    TableHover,
    PlaylistTrackHeader,
    Selection,
    SelectionText,
};

enum class GlassSurfaceKind {
    Header,
    Toolbar,
    Group,
};

enum GlassCornerMask {
    GlassSquareTopLeft = 0x01,
    GlassSquareTopRight = 0x02,
    GlassSquareBottomLeft = 0x04,
    GlassSquareBottomRight = 0x08,
};

Theme currentTheme();
void setTheme(Theme theme);
const QList<Theme>& availableThemes();
QString themeKey(Theme theme);
QString themeLabel(Theme theme);
Theme themeFromKey(const QString& key);
QColor color(ColorRole role);
QColor accent();
QColor success();
QColor warning();
QColor error();
QColor diffAdded();
QColor diffRemoved();
QColor diffModified();
QColor diffMoved();
QColor mutedText();
QColor withAlpha(ColorRole role, int alpha);
QColor mix(const QColor& from, const QColor& to, double amount);
QString cssColor(ColorRole role);
QIcon mediaIcon(QStyle::StandardPixmap icon);
void paintGlassSurface(QPainter& painter,
                       const QRectF& bounds,
                       GlassSurfaceKind kind,
                       const QString& role,
                       const QPointF* hotSpot = nullptr,
                       double hotStrength = 0.0,
                       int squareCorners = 0);
void applyWindowChrome(QWidget& window);

struct PreviewPalette {
    QColor panelTop;
    QColor panelBottom;
    QColor panelBorder;
    QColor surface;
    QColor surfaceAlt;
    QColor gridBar;
    QColor rowWhite;
    QColor rowBlack;
    QColor rowRoot;
    QColor rowLine;
    QColor rowRootLine;
    QColor ruler;
    QColor rulerCorner;
    QColor rulerText;
    QColor keyboardWhiteTop;
    QColor keyboardWhiteBottom;
    QColor keyboardRootTop;
    QColor keyboardRootBottom;
    QColor keyboardBlack;
    QColor keyboardBorder;
    QColor keyboardText;
    QColor noteTop;
    QColor noteBottom;
    QColor noteShadow;
    QColor noteText;
    QColor waveformGrid;
    QColor waveformMidline;
    QColor playhead;
    QColor playheadGlow;
    QColor emptyText;
};

PreviewPalette previewPalette();

namespace metrics {
inline constexpr int radiusTiny = 3;
inline constexpr int radiusControl = 5;
inline constexpr int radiusPanel = 7;
inline constexpr int radiusHero = 8;
inline constexpr int spacingTight = 6;
inline constexpr int spacing = 8;
inline constexpr int spacingLoose = 12;
inline constexpr int controlHeight = 24;
}  // namespace metrics

namespace aero {
// one dial for the full aero pass; 0 renders every surface flat
inline constexpr double strength = 0.0;

inline constexpr double chromeTopGlassMix = 0.48;
inline constexpr double chromeMidGlassMix = 0.30;
inline constexpr double chromeBottomSurfaceMix = 0.82;
inline constexpr double groupTopGlassMix = 0.34;
inline constexpr double groupMidGlassMix = 0.18;
inline constexpr double groupBottomSurfaceMix = 0.72;
inline constexpr double contextVioletMix = 0.16;
inline constexpr double contextBlueMix = 0.12;
inline constexpr int chromeBloomAlpha = 38;
inline constexpr int groupBloomAlpha = 24;
inline constexpr int hoverBloomAlpha = 30;
inline constexpr int hoverSheenAlpha = 24;
inline constexpr int hoverShadowAlpha = 12;
inline constexpr double hoverBloomRadiusScale = 0.36;
inline constexpr int hoverFrameMs = 16;
inline constexpr int hoverProximityPx = 46;
inline constexpr double hoverFollowDecay = 0.0008;
inline constexpr double hoverFadeDecay = 0.006;
inline constexpr double hoverStopThreshold = 0.01;
inline constexpr int counterBloomAlpha = 20;
inline constexpr int chromeSheenAlpha = 28;
inline constexpr int chromeSheenMidAlpha = 11;
inline constexpr int groupSheenAlpha = 18;
inline constexpr int groupSheenMidAlpha = 7;
inline constexpr int chromeRimAlpha = 30;
inline constexpr int groupRimAlpha = 18;
inline constexpr double chromeBorderMix = 0.66;
inline constexpr double groupBorderMix = 0.38;

inline constexpr double raisedTopLightMix = 0.08;
inline constexpr double raisedMidGlassMix = 0.18;
inline constexpr double raisedBottomShadeMix = 0.24;
inline constexpr double raisedHoverTopLightMix = 0.10;
inline constexpr double raisedHoverBottomGlassMix = 0.28;
inline constexpr double pressedTopShadeMix = 0.30;
inline constexpr double pressedBottomGlassMix = 0.16;
inline constexpr double raisedBorderMix = 0.44;
inline constexpr double raisedBorderTopMix = 0.62;
inline constexpr double raisedBorderBottomShadeMix = 0.24;
inline constexpr double raisedHoverBorderMix = 0.76;
inline constexpr double pressedBorderAccentMix = 0.12;
inline constexpr double insetTopShadeMix = 0.34;
inline constexpr double insetBottomLiftMix = 0.30;
inline constexpr double insetHoverGlassMix = 0.22;
inline constexpr double insetFocusAccentMix = 0.18;
inline constexpr double insetBorderShadeMix = 0.16;
inline constexpr double insetBorderTopShadeMix = 0.38;
inline constexpr double insetBorderBottomLiftMix = 0.22;
inline constexpr double capGlassMix = 0.14;
inline constexpr double capBottomShadeMix = 0.18;
inline constexpr double passiveLiftMix = 0.10;
inline constexpr double passiveBottomShadeMix = 0.12;
inline constexpr double shellTopGlassMix = 0.18;
inline constexpr double shellBottomShadeMix = 0.16;
inline constexpr double shellBorderMix = 0.46;
inline constexpr double panelTopGlassMix = 0.20;
inline constexpr double panelBottomShadeMix = 0.24;
inline constexpr double headerLiftMix = 0.15;
inline constexpr double headerBottomShadeMix = 0.18;
inline constexpr double navHoverAccentMix = 0.08;
inline constexpr double navSelectionAccentMix = 0.14;
inline constexpr int navHoverFrameMs = 16;
inline constexpr double navHoverFadeDecay = 0.005;
inline constexpr int navHoverBloomAlpha = 38;
inline constexpr int navHoverSheenAlpha = 18;
inline constexpr double scrollTrackLiftMix = 0.18;
inline constexpr double scrollTopLightMix = 0.08;
inline constexpr double scrollBottomShadeMix = 0.24;
inline constexpr int scrollExtent = 15;
inline constexpr int scrollTrackWidth = 9;
inline constexpr int scrollThumbWidth = 8;
inline constexpr int scrollThumbMinLength = 36;
inline constexpr double updateSuccessMix = 0.18;
inline constexpr double updateHoverSuccessMix = 0.28;
}  // namespace aero

class LiquidGlassDialog : public QDialog {
    Q_OBJECT
public:
    explicit LiquidGlassDialog(QWidget* parent = nullptr);
    void setTitle(const QString& title);
    QVBoxLayout* contentLayout() const;
protected:
    void paintEvent(QPaintEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
private:
    void setupTitleBar();
    QWidget* titleBar_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QWidget* closeButton_ = nullptr;
    QWidget* contentWidget_ = nullptr;
    QVBoxLayout* contentLayout_ = nullptr;
    QPoint dragOffset_;
    bool dragging_ = false;
};

QString styleSheet();
void apply(QApplication& app);

}  // namespace app_theme
