#pragma once

#include "catalog_types.h"
#include "midi_pattern_table_model.h"
#include "native_browser_players.h"
#include "playlist_preview.h"
#include "project_history.h"
#include "sample_table_model.h"

#include <QAbstractScrollArea>
#include <QHash>
#include <QPoint>
#include <QPixmap>
#include <QString>
#include <QTimer>
#include <QWidget>

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class QLabel;
class NativePreviewController;
struct SampleWaveform;
class QComboBox;
class QContextMenuEvent;
class QColor;
class QEvent;
class QListView;
class QPainter;
class QPushButton;
class QMouseEvent;
class QStackedWidget;
class QTabWidget;
class QTableView;
class QTableWidget;
class QWheelEvent;
class ChannelRackCanvas;
class MidiPatternCardDelegate;
class ProjectHistoryView;
class SampleCardDelegate;

class PlaylistPreviewCanvas : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit PlaylistPreviewCanvas(QWidget* parent = nullptr);

    void setPreview(session_atlas::flp::PlaylistPreview preview);
    void setComparison(const session_atlas::catalog::ProjectComparison& comparison, int arrangementDiffIndex);
    void clearPreview();
    void setArrangementIndex(int index);
    void zoomIn();
    void zoomOut();
    void fitToWidth();
    void setPreviewController(NativePreviewController* controller);
    void refreshTheme();
    // Shown while no preview is loaded (idle, loading, or failed)
    void setEmptyMessage(const QString& message);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    const session_atlas::flp::PlaylistArrangement* arrangement() const;
    const session_atlas::flp::PlaylistPattern* pattern(std::uint32_t id) const;
    const session_atlas::flp::PlaylistChannel* channel(std::uint32_t id) const;
    const session_atlas::flp::PlaylistClip* clipAt(const QPoint& position) const;
    void startClipDrag(const session_atlas::flp::PlaylistClip& clip, bool renderAudioSlice);
    void saveClipAs(const session_atlas::flp::PlaylistClip& clip);
    void rebuildPatternIndex();
    void rebuildRenderIndex();
    void rebuildRenderIndexForArrangement(int index);
    void updateScrollBars();
    int trackHeight() const;
    int rowStride() const;
    int tickToX(std::uint32_t tick, int hscroll) const;
    std::uint32_t xToTick(int x, int hscroll) const;
    void setHorizontalZoom(double pixelsPerTick, int anchorX = -1);
    void setVerticalZoom(double scale, int anchorY = -1);
    void prefetchVisibleWaveforms();
    QRect clipUpdateRect(const session_atlas::flp::PlaylistClip& clip) const;
    void updateWaveformClipRegions(const QString& waveformId);
    void drawRuler(QPainter& painter, const QRect& rect, int hscroll) const;
    void drawGrid(QPainter& painter, const QRect& rect, int hscroll, int vscroll) const;
    void drawMarkers(QPainter& painter, const QRect& rect, int hscroll) const;
    void drawTrackHeader(QPainter& painter, const session_atlas::flp::PlaylistArrangement& arrangement, int trackIndex, int rowY) const;
    void drawTrack(QPainter& painter, const session_atlas::flp::PlaylistTrack& track, int trackIndex, int rowY, int hscroll, const QRect& exposedRect) const;
    void drawClip(QPainter& painter, const session_atlas::flp::PlaylistClip& clip, const QRectF& rect, bool connectsLeft, bool connectsRight) const;
    void drawPatternInterior(QPainter& painter, const session_atlas::flp::PlaylistClip& clip, const QRectF& rect, const QColor& tone) const;
    void drawAudioInterior(QPainter& painter, const session_atlas::flp::PlaylistClip& clip, const QRectF& rect, const QColor& tone) const;
    void drawAutomationInterior(QPainter& painter, const session_atlas::flp::PlaylistClip& clip, const QRectF& rect, const QColor& tone, bool showPoints) const;
    const QPixmap* cachedWaveformTile(const SampleWaveform& waveform,
                                      const QString& waveformId,
                                      const session_atlas::flp::PlaylistClip& clip,
                                      const session_atlas::flp::PlaylistChannel* clipChannel,
                                      const QRectF& rect,
                                      const QRectF& visibleRect,
                                      double deviceScale,
                                      const QColor& tint) const;
    void invalidateWaveformTiles(const QString& waveformId = {}) const;

    struct PlaylistTrackRenderIndex {
        std::vector<std::uint32_t> clip_start_ticks;
        std::vector<std::uint32_t> clip_end_ticks;
        std::vector<std::uint32_t> prefix_end_ticks;
        std::unordered_set<std::uint64_t> clip_start_set;
        std::unordered_set<std::uint64_t> clip_end_set;
    };

    struct PlaylistArrangementRenderIndex {
        std::vector<PlaylistTrackRenderIndex> tracks;
    };

    struct PlaylistPatternRenderNote {
        double start_ratio = 0.0;
        double width_ratio = 0.0;
        double pitch_ratio = 0.0;
    };

    struct PlaylistPatternRenderIndex {
        std::vector<PlaylistPatternRenderNote> notes;
        mutable std::unordered_map<std::uint64_t, std::vector<int>> density_cache;
    };

    struct WaveformTileEntry {
        QPixmap pixmap;
        quint64 last_used = 0;
        qint64 bytes = 0;
    };

    const PlaylistTrackRenderIndex* renderIndexForTrack(int trackIndex) const;
    const PlaylistPatternRenderIndex* renderIndexForPattern(std::uint32_t patternId) const;

    std::optional<session_atlas::flp::PlaylistPreview> preview_;
    std::vector<session_atlas::catalog::PlaylistClipDiff> clip_diffs_;
    std::unordered_map<std::uint64_t, session_atlas::catalog::ProjectChangeKind> clip_diff_kinds_;
    bool comparison_mode_ = false;
    QString empty_message_;
    std::unordered_map<std::uint32_t, const session_atlas::flp::PlaylistPattern*> patterns_;
    std::unordered_map<std::uint32_t, const session_atlas::flp::PlaylistChannel*> channels_;
    mutable std::unordered_map<std::uint32_t, PlaylistPatternRenderIndex> pattern_render_indexes_;
    std::vector<PlaylistArrangementRenderIndex> render_indexes_;
    NativePreviewController* preview_controller_ = nullptr;
    QPoint drag_start_position_;
    const session_atlas::flp::PlaylistClip* drag_clip_ = nullptr;
    const session_atlas::flp::PlaylistClip* hover_clip_ = nullptr;
    int arrangement_index_ = 0;
    double pixels_per_tick_ = 0.08;
    double vertical_scale_ = 1.0;
    mutable QHash<QString, WaveformTileEntry> waveform_tile_cache_;
    mutable qint64 waveform_tile_cache_bytes_ = 0;
    mutable quint64 waveform_tile_use_counter_ = 0;
};

class MixerPreviewCanvas : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit MixerPreviewCanvas(QWidget* parent = nullptr);

    void setMixer(const session_atlas::flp::PlaylistPreview& preview);
    void setComparison(const session_atlas::catalog::ProjectComparison& comparison);
    void clearMixer();
    bool selectTrackByInsert(int insertIndex);
    void refreshTheme();
    void setEmptyMessage(const QString& message);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    const session_atlas::flp::MixerTrack* selectedTrack() const;
    int trackPositionForInsert(int insertIndex) const;
    int trackAt(const QPoint& position) const;
    const session_atlas::flp::MixerEffectSlot* effectAt(const QPoint& position) const;
    session_atlas::flp::PlaylistPreview exportPreview() const;
    void saveTrackStateAs(const session_atlas::flp::MixerTrack& track);
    void saveEffectStateAs(const session_atlas::flp::MixerEffectSlot& effect);
    void updateScrollBars();
    void invalidateTrackCache();
    void drawCachedTrack(QPainter& painter, int index, const QRect& rect, bool selected) const;
    void drawRoutingWires(QPainter& painter, const QRect& trackArea, const QRect& clipArea, int first, int last, int hscroll) const;
    void drawTrack(QPainter& painter, const session_atlas::flp::MixerTrack& track, const QRect& rect, bool selected) const;
    void drawEffectsRack(QPainter& painter, const QRect& rect) const;

    std::optional<session_atlas::flp::MixerPreview> mixer_;
    std::unordered_map<int, session_atlas::catalog::ProjectChangeKind> track_diff_kinds_;
    std::filesystem::path mixer_source_path_;
    std::string mixer_fl_version_;
    std::optional<std::uint32_t> mixer_fl_build_;
    std::uint16_t mixer_header_channel_count_ = 0;
    std::uint16_t mixer_ppq_ = 96;
    int selected_track_ = 0;
    QPoint drag_start_position_;
    int drag_track_ = -1;
    int drag_effect_slot_ = -1;
    mutable std::vector<QPixmap> track_cache_;
    mutable QSize track_cache_size_;
    mutable qreal track_cache_dpr_ = 0.0;
    mutable int track_cache_selected_ = -1;
    QString empty_message_;
};

class ChannelRackCanvas : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit ChannelRackCanvas(QWidget* parent = nullptr);

    void setPreview(const session_atlas::flp::PlaylistPreview& preview);
    void setComparison(const session_atlas::catalog::ProjectComparison& comparison);
    void clearPreview();
    void setPatternIndex(int index);
    void setFilterGroup(const QString& group);
    void setEmptyMessage(const QString& message);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

signals:
    void mixerTrackRequested(int insertIndex);

private:
    const session_atlas::flp::PlaylistPattern* selectedPattern() const;
    const session_atlas::flp::PlaylistChannel* channelAt(const QPoint& position) const;
    std::vector<int> visibleChannelIndexes() const;
    bool automationFilterActive() const;
    bool channelHasNotes(const session_atlas::flp::PlaylistChannel& channel) const;
    std::vector<const session_atlas::flp::PlaylistClip*> automationClipsFor(const session_atlas::flp::PlaylistChannel& channel) const;
    void saveChannelMidiAs(const session_atlas::flp::PlaylistChannel& channel);
    void savePatternMidiAs();
    void saveRackStateAs(const session_atlas::flp::PlaylistChannel& channel);
    void updateScrollBars();
    int gridWidth() const;
    void drawChannelRow(QPainter& painter, const session_atlas::flp::PlaylistChannel& channel, const QRect& rowRect, int hscroll) const;
    const session_atlas::catalog::PatternDiff* selectedPatternDiff() const;

    std::optional<session_atlas::flp::PlaylistPreview> preview_;
    std::vector<session_atlas::catalog::PatternDiff> pattern_diffs_;
    std::unordered_map<std::uint32_t, session_atlas::catalog::ProjectChangeKind> channel_diff_kinds_;
    int pattern_index_ = 0;
    QString filter_group_;
    QString empty_message_;
    QPoint drag_start_position_;
    int drag_channel_index_ = -1;
    int drag_export_kind_ = 0;
};

// project view with three canvases: playlist timeline, channel rack, and mixer + project metadata tables
class PlaylistPreviewView : public QWidget {
    Q_OBJECT

public:
    explicit PlaylistPreviewView(QWidget* parent = nullptr);

    void setPreviewController(NativePreviewController* controller);
    void setPreview(const QString& groupKey, const session_atlas::flp::PlaylistPreview& preview);
    void setProjectDetail(const QString& groupKey, const session_atlas::catalog::GroupDetail& detail);
    void setProjectDetailLoading(const QString& groupKey);
    void setProjectDetailError(const QString& groupKey, const QString& message);
    void setLoading(const QString& groupKey);
    void setError(const QString& message);
    void refreshTheme();
    void clear();
    bool toggleSelectedPreview();
    void showDefaultProjectTab();
    void showVersionControl(const QString& groupKey);
    void refreshVersionControl();
    void focusVersionControl();
    bool isVersionControlActive() const;
    QString versionControlGroupKey() const;
    void setVersionControlHistory(const QString& groupKey, const session_atlas::catalog::ProjectHistory& history);
    void setVersionControlComparison(const QString& groupKey, const session_atlas::catalog::ProjectComparison& comparison);
    void setVersionControlHistoryLoading(const QString& groupKey);
    void setVersionControlComparisonLoading(const QString& groupKey);
    void setVersionControlError(const QString& groupKey, const QString& message);

signals:
    void refreshRequested();
    void versionHistoryRequested(const QString& groupKey);
    void versionComparisonRequested(const QString& groupKey, std::int64_t beforeProjectId, std::int64_t afterProjectId);
    void versionOpenFileRequested(const QString& path);
    void versionRevealFileRequested(const QString& path);
    void similarSamplesRequested(const QString& sampleKey, const QString& sampleName);

private:
    void buildUi();
    void applyProjectPreview(session_atlas::flp::PlaylistPreview preview);
    void ensureSelectedProjectPath();
    void populateVersionSelector();
    void selectProjectVersion(const QString& path);
    const session_atlas::catalog::ProjectRecord* projectRecordByPath(const QString& path) const;
    const session_atlas::catalog::ProjectRecord* selectedProjectRecord() const;
    bool selectedProjectIsRepresentative() const;
    void updateSummary();
    void updateHeader();
    void ensureChannelRackPreview();
    void ensureMixerPreview();
    void rebuildChannelRackControls();
    void rebuildChannelRackControlsFor(const session_atlas::flp::PlaylistPreview* preview);
    void applyVersionControlState();
    void restoreCurrentProjectVisuals();
    void populateVersionArrangementControls(const session_atlas::catalog::ProjectComparison& comparison, int mode);
    void populateProjectTables();
    void prefetchProjectSampleWaveforms();
    void repaintProjectPreviewId(const QString& previewId);
    void repaintProjectPreviewProgress(const QString& previewId, double progress);
    void repaintProjectMidiPreviewId(const QString& previewId);
    void repaintProjectSamplePreviewId(const QString& previewId);
    void repaintProjectMidiPreviewRow(int row);
    void repaintProjectSamplePreviewRow(int row);
    int selectedProjectMidiRow() const;
    int selectedProjectSampleRow() const;
    void updateProjectMidiPlayer();
    void updateProjectSamplePlayer();
    void updateProjectPlayerTransports();
    void updateProjectPlayerVisibility();
    void playProjectMidiRow(int row, double startRatio = 0.0);
    void playProjectSampleRow(int row, double startRatio = 0.0);
    void repaintProjectPlayers();
    int findVisibleProjectMidiPreviewRow(const QString& previewId) const;
    int findVisibleProjectSamplePreviewRow(const QString& previewId) const;
    bool projectMidiPreviewRowMatches(int row, const QString& previewId) const;
    bool projectSamplePreviewRowMatches(int row, const QString& previewId) const;
    QString projectSamplePreviewIdForRow(int row) const;

    QString group_key_;
    QString preview_error_;
    QString selected_project_path_;
    std::optional<session_atlas::flp::PlaylistPreview> preview_;
    std::optional<session_atlas::catalog::GroupDetail> detail_;
    std::optional<session_atlas::catalog::ProjectCatalogEntry> selected_project_entry_;
    MidiPatternTableModel project_midi_model_;
    SampleTableModel project_sample_model_;
    QStackedWidget* project_title_stack_ = nullptr;
    QLabel* title_label_ = nullptr;
    QComboBox* version_combo_ = nullptr;
    QLabel* path_label_ = nullptr;
    QLabel* summary_label_ = nullptr;
    QLabel* metrics_label_ = nullptr;
    QLabel* health_chip_ = nullptr;
    QLabel* overview_file_label_ = nullptr;
    QLabel* overview_session_label_ = nullptr;
    QLabel* overview_content_label_ = nullptr;
    QLabel* overview_dates_label_ = nullptr;
    QLabel* notes_label_ = nullptr;
    QPushButton* refresh_button_ = nullptr;
    QPushButton* versions_button_ = nullptr;
    QComboBox* arrangement_combo_ = nullptr;
    QComboBox* channel_rack_pattern_combo_ = nullptr;
    QComboBox* channel_rack_filter_combo_ = nullptr;
    QComboBox* midi_view_combo_ = nullptr;
    QComboBox* samples_view_combo_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    int midi_tab_index_ = -1;
    int samples_tab_index_ = -1;
    int changes_tab_index_ = -1;
    PlaylistPreviewCanvas* canvas_ = nullptr;
    ChannelRackCanvas* channel_rack_canvas_ = nullptr;
    QTableWidget* files_table_ = nullptr;
    QStackedWidget* midi_stack_ = nullptr;
    QTableView* midi_table_ = nullptr;
    QListView* midi_content_view_ = nullptr;
    MidiPatternCardDelegate* midi_delegate_ = nullptr;
    session_atlas::ui::BrowserPlayerPanel* midi_player_panel_ = nullptr;
    QWidget* midi_player_roll_ = nullptr;
    QStackedWidget* samples_stack_ = nullptr;
    QTableView* samples_table_ = nullptr;
    QListView* samples_content_view_ = nullptr;
    SampleCardDelegate* sample_delegate_ = nullptr;
    session_atlas::ui::BrowserPlayerPanel* sample_player_panel_ = nullptr;
    QWidget* sample_player_waveform_ = nullptr;
    MixerPreviewCanvas* mixer_canvas_ = nullptr;
    QTableWidget* plugins_table_ = nullptr;
    QTableWidget* health_table_ = nullptr;
    ProjectHistoryView* version_control_view_ = nullptr;
    NativePreviewController* preview_controller_ = nullptr;
    QTimer project_waveform_prefetch_timer_;
    QString last_project_preview_id_;
    int last_project_midi_preview_row_ = -1;
    int last_project_sample_preview_row_ = -1;
    session_atlas::ui::BrowserPlayerHistory project_midi_player_history_;
    session_atlas::ui::BrowserPlayerHistory project_sample_player_history_;
    QString project_player_last_active_id_;
    double project_player_last_progress_ = 0.0;
    bool project_player_stop_requested_ = false;
    bool channel_rack_preview_loaded_ = false;
    bool mixer_preview_loaded_ = false;
};
