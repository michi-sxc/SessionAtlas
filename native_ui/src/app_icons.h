#pragma once

#include <QColor>
#include <QIcon>
#include <QRectF>

class QPainter;

// Line icons from :/icons (Lucide geometry, see assets/icons/LICENSE-lucide.txt), tinted per theme
// and rendered at the target's device pixel ratio
namespace app_icons {

enum class Icon {
    Catalog,
    Project,
    Samples,
    Midi,
    Analytics,
    Health,
    ScanErrors,
    Search,
    Refresh,
    Clear,
    Reveal,
    Similar,
    Export,
    Details,
    Open,
    Play,
    Stop,
    Previous,
    Next,
    Shuffle,
    Repeat,
    Latency,
    Sidechain,
};

void paint(QPainter& painter, Icon icon, const QRectF& box, const QColor& color);
// Normal, active and disabled tints follow the current theme at paint time
QIcon icon(Icon icon);

}  // namespace app_icons
