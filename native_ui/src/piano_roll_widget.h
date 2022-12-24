#pragma once

#include <QImage>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <vector>

class NativePreviewController;

namespace session_atlas::catalog {
struct MidiPatternRow;
}

// Zoomable piano roll for one MIDI pattern. Wheel scrolls pitch, Shift+wheel scrolls time,
// Ctrl+wheel zooms time, Ctrl+Shift+wheel zooms rows, drag pans, click seeks, double-click fits.
// Clicking a channel tag in the legend focuses that channel.
class PianoRollWidget final : public QWidget {
public:
    explicit PianoRollWidget(QWidget* parent = nullptr);

    void setPreviewController(NativePreviewController* controller);
    void setPattern(const QString& previewId, const session_atlas::catalog::MidiPatternRow* row);
    void setSeekHandler(std::function<void(double)> handler);
    const QString& previewId() const;
    void fitAll();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    struct Note {
        double start = 0.0;
        double length = 1.0;
        int pitch = 60;
        int velocity = 100;
        int slot = 0;
        // Identical notes on other channels fold into one leader: copies counts them, 0 marks a folded copy
        std::uint8_t copies = 1;
        // Band within the row when different notes overlap on one pitch
        std::uint8_t layer = 0;
        std::uint8_t layers = 1;
    };

    struct Layout {
        QRectF legend;
        QRectF overview;
        QRectF ruler;
        QRectF keyboard;
        QRectF grid;
        QRectF velocityLabel;
        QRectF velocity;
    };

    Layout layout() const;
    bool showsOverview() const;
    double visibleTicks(const Layout& layout) const;
    double xForTick(const Layout& layout, double tick) const;
    double tickForX(const Layout& layout, double x) const;
    double yForPitch(const Layout& layout, int pitch) const;
    void clampView(const Layout& layout);
    void zoomTime(const Layout& layout, double factor, double anchorX);
    void zoomRows(const Layout& layout, double factor, double anchorY);
    std::pair<std::size_t, std::size_t> visibleRange(double startTick, double endTick) const;
    const Note* noteAt(const QPointF& position) const;
    QColor noteColor(const Note& note) const;
    QRectF noteRect(const Layout& layout, const Note& note) const;
    bool isGhost(const Note& note) const;
    bool isFoldedCopy(const Note& note) const;
    QStringList layerNames(const Note& note) const;
    std::vector<QRectF> legendTags(const Layout& layout) const;
    void assignLayers();

    void drawLegend(QPainter& painter, const Layout& layout) const;
    void drawOverview(QPainter& painter, const Layout& layout) const;
    void drawRuler(QPainter& painter, const Layout& layout) const;
    void drawRows(QPainter& painter, const Layout& layout) const;
    void drawNotes(QPainter& painter, const Layout& layout) const;
    void drawKeyboard(QPainter& painter, const Layout& layout) const;
    void drawVelocity(QPainter& painter, const Layout& layout) const;
    void drawPlayhead(QPainter& painter, const Layout& layout);

    NativePreviewController* controller_ = nullptr;
    std::function<void(double)> seek_handler_;
    QString preview_id_;
    bool valid_ = false;
    bool waiting_ = false;
    std::vector<Note> notes_;
    std::vector<double> prefix_end_;
    QVector<QColor> slot_colors_;
    QStringList slot_names_;
    int ppq_ = 96;
    double duration_ = 384.0;
    int pitch_min_ = 48;
    int pitch_max_ = 72;
    // Legend focus: one channel in color, the rest as ghost notes
    int focus_slot_ = -1;
    bool velocity_varies_ = false;
    bool has_stacks_ = false;

    double view_start_ = 0.0;
    double ticks_per_pixel_ = 1.0;
    double top_pitch_ = 84.0;
    double row_height_ = 10.0;
    bool fitted_ = true;

    QPoint press_position_;
    double press_view_start_ = 0.0;
    double press_top_pitch_ = 0.0;
    bool pressed_ = false;
    bool dragging_ = false;
    bool overview_drag_ = false;
    const Note* hover_note_ = nullptr;
    mutable QImage overview_cache_;
};
