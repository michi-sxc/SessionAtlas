#pragma once

#include <QFrame>
#include <QString>

#include <deque>
#include <functional>

class QEvent;
class QLabel;
class NativePreviewController;
class QToolButton;
class QVBoxLayout;
class QWidget;

namespace session_atlas::catalog {
struct MidiPatternRow;
}

namespace session_atlas::ui {

// shuffle-aware history with a cap so long sessions don't leak memory
class BrowserPlayerHistory {
public:
    void clear();
    void remember(int row);
    int stepRow(int current, int rows, int direction, bool shuffle);

private:
    std::deque<int> rows_;
    int cursor_ = -1;
};

class BrowserPlayerPanel final : public QFrame {
public:
    BrowserPlayerPanel(QString itemName, QString emptyTitle, QString emptyMeta, QWidget* parent = nullptr);

    void setVisualizer(QWidget* visualizer);
    void setTitle(const QString& title);
    void setMeta(const QString& meta);
    void setTime(const QString& time);
    void setTransportState(bool valid, bool active, bool canStop, bool canStep);
    bool shuffleEnabled() const;
    bool repeatEnabled() const;
    QToolButton* previousButton() const;
    QToolButton* playButton() const;
    QToolButton* stopButton() const;
    QToolButton* nextButton() const;

protected:
    void changeEvent(QEvent* event) override;

private:
    void refreshTransportIcons();

    QString item_name_;
    QVBoxLayout* layout_ = nullptr;
    QLabel* title_label_ = nullptr;
    QLabel* meta_label_ = nullptr;
    QLabel* time_label_ = nullptr;
    QToolButton* previous_button_ = nullptr;
    QToolButton* play_button_ = nullptr;
    QToolButton* stop_button_ = nullptr;
    QToolButton* next_button_ = nullptr;
    QToolButton* shuffle_button_ = nullptr;
    QToolButton* repeat_button_ = nullptr;
    QWidget* visualizer_ = nullptr;
    bool transport_active_ = false;
};

QString browserPlayerClockText(double durationMs);
double midiPlayerDurationMs(const catalog::MidiPatternRow& row);

QWidget* makeSamplePlayerWaveform(QWidget* parent);
void setSamplePlayerWaveformController(QWidget* waveform, NativePreviewController* controller);
void setSamplePlayerWaveformSample(QWidget* waveform, QString previewId, QString path);
void setSamplePlayerWaveformSeekHandler(QWidget* waveform, std::function<void(double)> handler);
const QString& samplePlayerWaveformPreviewId(const QWidget* waveform);

QWidget* makeMidiPlayerRoll(QWidget* parent);
void setMidiPlayerRollController(QWidget* roll, NativePreviewController* controller);
void setMidiPlayerRollPattern(QWidget* roll, const QString& previewId, const catalog::MidiPatternRow* row);
void setMidiPlayerRollSeekHandler(QWidget* roll, std::function<void(double)> handler);
const QString& midiPlayerRollPreviewId(const QWidget* roll);

}  // namespace session_atlas::ui
