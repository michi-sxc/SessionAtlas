#pragma once

#include "catalog_types.h"
#include "playlist_preview.h"

#include <QListView>
#include <QTableView>

#include <cstdint>

class SampleTableModel;
class MidiPatternTableModel;
class QContextMenuEvent;
class QEvent;
class QString;
class QWidget;
class QWheelEvent;

// save-as and drag-export helpers for playlist clips, mixer states, and MIDI patterns
bool savePlaylistSampleAs(const QString& samplePath, const QString& outputPath);
bool savePlaylistPatternAs(const session_atlas::flp::PlaylistPreview& preview,
                           const session_atlas::flp::PlaylistPattern& pattern,
                           const QString& outputPath);
bool savePlaylistPatternChannelAs(const session_atlas::flp::PlaylistPreview& preview,
                                  const session_atlas::flp::PlaylistPattern& pattern,
                                  std::uint16_t channelId,
                                  const QString& outputPath);
QString suggestedCatalogMidiFileName(const session_atlas::catalog::MidiPatternRow& row);
bool saveCatalogMidiPatternAs(const session_atlas::catalog::MidiPatternRow& row, const QString& outputPath);
bool saveMixerTrackStateAs(const session_atlas::flp::PlaylistPreview& preview,
                           const session_atlas::flp::MixerTrack& track,
                           const QString& outputPath);
bool saveMixerEffectStateAs(const session_atlas::flp::PlaylistPreview& preview,
                            const session_atlas::flp::MixerEffectSlot& effect,
                            const QString& outputPath);
bool saveChannelStateAs(const session_atlas::flp::PlaylistPreview& preview,
                        const session_atlas::flp::PlaylistChannel& channel,
                        const QString& outputPath);

void startPlaylistSampleDrag(QWidget* source, const QString& samplePath, Qt::DropActions supportedActions = Qt::CopyAction);
void startPlaylistAudioClipDrag(QWidget* source,
                                const session_atlas::flp::PlaylistPreview& preview,
                                const session_atlas::flp::PlaylistClip& clip,
                                const QString& samplePath,
                                bool renderAudibleSlice,
                                Qt::DropActions supportedActions = Qt::CopyAction);
void startPlaylistPatternDrag(QWidget* source,
                              const session_atlas::flp::PlaylistPreview& preview,
                              const session_atlas::flp::PlaylistPattern& pattern,
                              Qt::DropActions supportedActions = Qt::CopyAction);
void startPlaylistPatternChannelDrag(QWidget* source,
                                     const session_atlas::flp::PlaylistPreview& preview,
                                     const session_atlas::flp::PlaylistPattern& pattern,
                                     std::uint16_t channelId,
                                     Qt::DropActions supportedActions = Qt::CopyAction);
void startMixerTrackStateDrag(QWidget* source,
                              const session_atlas::flp::PlaylistPreview& preview,
                              const session_atlas::flp::MixerTrack& track,
                              Qt::DropActions supportedActions = Qt::CopyAction);
void startMixerEffectStateDrag(QWidget* source,
                               const session_atlas::flp::PlaylistPreview& preview,
                               const session_atlas::flp::MixerEffectSlot& effect,
                               Qt::DropActions supportedActions = Qt::CopyAction);
void startChannelStateDrag(QWidget* source,
                           const session_atlas::flp::PlaylistPreview& preview,
                           const session_atlas::flp::PlaylistChannel& channel,
                           Qt::DropActions supportedActions = Qt::CopyAction);

class ResponsiveGridListView : public QListView {
public:
    explicit ResponsiveGridListView(QWidget* parent = nullptr);
    void setResponsiveGridSize(const QSize& minimumGridSize);

protected:
    bool viewportEvent(QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    void updateResponsiveGrid();

    QSize minimum_grid_size_;
    bool grid_update_queued_ = false;
    bool updating_grid_ = false;
};

class DragSampleListView : public ResponsiveGridListView {
    Q_OBJECT

public:
    explicit DragSampleListView(QWidget* parent = nullptr);
    void setSampleModel(const SampleTableModel* model);

signals:
    void findSimilarRequested();

protected:
    void startDrag(Qt::DropActions supportedActions) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    const SampleTableModel* sample_model_ = nullptr;
};

class DragSampleTableView : public QTableView {
    Q_OBJECT

public:
    explicit DragSampleTableView(QWidget* parent = nullptr);
    void setSampleModel(const SampleTableModel* model);

signals:
    void findSimilarRequested();

protected:
    void startDrag(Qt::DropActions supportedActions) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    const SampleTableModel* sample_model_ = nullptr;
};

class DragMidiPatternListView : public ResponsiveGridListView {
    Q_OBJECT

public:
    explicit DragMidiPatternListView(QWidget* parent = nullptr);
    void setMidiPatternModel(const MidiPatternTableModel* model);

protected:
    void startDrag(Qt::DropActions supportedActions) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    const MidiPatternTableModel* midi_model_ = nullptr;
};

class DragMidiPatternTableView : public QTableView {
    Q_OBJECT

public:
    explicit DragMidiPatternTableView(QWidget* parent = nullptr);
    void setMidiPatternModel(const MidiPatternTableModel* model);

protected:
    void startDrag(Qt::DropActions supportedActions) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    const MidiPatternTableModel* midi_model_ = nullptr;
};
