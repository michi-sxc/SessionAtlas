#include "app_icons.h"

#include "app_theme.h"

#include <QHash>
#include <QIconEngine>
#include <QImage>
#include <QPainter>
#include <QPaintDevice>
#include <QPixmap>
#include <QSvgRenderer>

#include <algorithm>
#include <cmath>
#include <memory>

namespace app_icons {

namespace {

QString resourceName(Icon icon) {
    switch (icon) {
    case Icon::Catalog: return QStringLiteral("catalog");
    case Icon::Project: return QStringLiteral("project");
    case Icon::Samples: return QStringLiteral("samples");
    case Icon::Midi: return QStringLiteral("midi");
    case Icon::Analytics: return QStringLiteral("analytics");
    case Icon::Health: return QStringLiteral("health");
    case Icon::ScanErrors: return QStringLiteral("scan-errors");
    case Icon::Search: return QStringLiteral("search");
    case Icon::Refresh: return QStringLiteral("refresh");
    case Icon::Clear: return QStringLiteral("clear");
    case Icon::Reveal: return QStringLiteral("reveal");
    case Icon::Similar: return QStringLiteral("similar");
    case Icon::Export: return QStringLiteral("export");
    case Icon::Details: return QStringLiteral("details");
    case Icon::Open: return QStringLiteral("open");
    case Icon::Play: return QStringLiteral("play");
    case Icon::Stop: return QStringLiteral("stop");
    case Icon::Previous: return QStringLiteral("previous");
    case Icon::Next: return QStringLiteral("next");
    case Icon::Shuffle: return QStringLiteral("shuffle");
    case Icon::Repeat: return QStringLiteral("repeat");
    case Icon::Latency: return QStringLiteral("latency");
    case Icon::Sidechain: return QStringLiteral("sidechain");
    }
    return QStringLiteral("details");
}

QSvgRenderer& renderer(Icon icon) {
    static QHash<int, std::shared_ptr<QSvgRenderer>> renderers;
    auto& slot = renderers[static_cast<int>(icon)];
    if (!slot) {
        slot = std::make_shared<QSvgRenderer>(QStringLiteral(":/icons/%1.svg").arg(resourceName(icon)));
    }
    return *slot;
}

// The SVGs are drawn in black at device resolution, then recolored in one pass
QPixmap tintedPixmap(Icon icon, const QSize& size, qreal scale, const QColor& color) {
    const QSize pixels(std::max(1, qRound(size.width() * scale)), std::max(1, qRound(size.height() * scale)));
    const QString key = QStringLiteral("%1|%2x%3|%4").arg(static_cast<int>(icon)).arg(pixels.width()).arg(pixels.height()).arg(color.rgb());
    static QHash<QString, QPixmap> cache;
    if (const auto found = cache.constFind(key); found != cache.constEnd()) {
        return *found;
    }
    QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        renderer(icon).render(&painter, QRectF(QPointF(0, 0), QSizeF(pixels)));
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(image.rect(), QColor(color.red(), color.green(), color.blue()));
    }
    QPixmap pixmap = QPixmap::fromImage(std::move(image));
    pixmap.setDevicePixelRatio(scale);
    if (cache.size() > 600) {
        cache.clear();
    }
    cache.insert(key, pixmap);
    return pixmap;
}

QColor tintFor(QIcon::Mode mode) {
    switch (mode) {
    case QIcon::Active:
    case QIcon::Selected:
        return app_theme::color(app_theme::ColorRole::TextPrimary);
    case QIcon::Disabled:
        return app_theme::color(app_theme::ColorRole::TextMuted);
    case QIcon::Normal:
        break;
    }
    return app_theme::color(app_theme::ColorRole::TextSecondary);
}

class TintedIconEngine final : public QIconEngine {
public:
    explicit TintedIconEngine(Icon icon) : icon_(icon) {}

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode, QIcon::State) override {
        app_icons::paint(*painter, icon_, rect, tintFor(mode));
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1.0);
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State, qreal scale) override {
        return tintedPixmap(icon_, size, scale, tintFor(mode));
    }

    QIconEngine* clone() const override {
        return new TintedIconEngine(icon_);
    }

    QString key() const override {
        return QStringLiteral("SessionAtlasTintedIcon");
    }

private:
    Icon icon_;
};

}  // namespace

void paint(QPainter& painter, Icon icon, const QRectF& box, const QColor& color) {
    // A whole-pixel square keeps 2px strokes on the device grid
    const double side = std::max(1.0, std::floor(std::min(box.width(), box.height())));
    const QPointF topLeft(std::round(box.center().x() - side / 2.0), std::round(box.center().y() - side / 2.0));
    const qreal scale = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
    const auto pixmap = tintedPixmap(icon, QSize(static_cast<int>(side), static_cast<int>(side)), scale, color);
    painter.save();
    painter.setOpacity(painter.opacity() * color.alphaF());
    painter.drawPixmap(topLeft, pixmap);
    painter.restore();
}

QIcon icon(Icon value) {
    return QIcon(new TintedIconEngine(value));
}

}  // namespace app_icons
