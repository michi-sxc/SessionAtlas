#pragma once

#include "catalog_types.h"

#include <QHash>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QTimer>
#include <QString>
#include <QVector>
#include <QElapsedTimer>

#include <atomic>
#include <cstdint>
#include <optional>
#include <thread>
#include <vector>

struct wavehdr_tag;
class QThread;

struct SampleWaveformLevel {
    QVector<float> peaks;
    QVector<float> rms;
    QVector<float> brightness;
    int source_bins_per_point = 1;
};

struct SampleWaveform {
    QVector<float> peaks;
    QVector<float> rms;
    QVector<float> brightness;
    QVector<SampleWaveformLevel> mip_levels;
    float display_normalizer = 1.0f;
    float average_brightness = 0.0f;
    float duration_ms = 0.0f;

    bool isEmpty() const noexcept {
        return peaks.isEmpty();
    }
};

// Media Foundation sample decode + WinMM MIDI playback + waveform worker threads
class NativePreviewController : public QObject {
    Q_OBJECT

public:
    explicit NativePreviewController(QObject* parent = nullptr);
    ~NativePreviewController() override;

    const QString& activeId() const noexcept;
    double progress() const noexcept;
    bool isPlaying(const QString& id) const noexcept;
    const QVector<float>* sampleWaveform(const QString& id) const;
    const SampleWaveform* sampleWaveformDetail(const QString& id) const;
    bool isSampleWaveformPending(const QString& id) const;
    bool isSampleWaveformFailed(const QString& id) const;
    bool requestSampleWaveform(const QString& id, const QString& path, bool prioritize = false);
    bool playSample(const QString& id, const QString& path, double startRatio = 0.0);
    void prepareMidiPattern(const QString& id, const session_atlas::catalog::MidiPatternRow& row);
    bool playMidiPattern(const QString& id, const session_atlas::catalog::MidiPatternRow& row, double startRatio = 0.0);

public slots:
    void stop();

signals:
    void playbackChanged(const QString& activeId);
    void progressChanged(const QString& activeId, double progress);
    void sampleWaveformChanged(const QString& id);
    void errorOccurred(const QString& message);

private slots:
    void tick();

private:
    enum class Mode {
        None,
        Sample,
        Midi,
    };

    struct MidiEvent {
        qint64 atMs = 0;
        unsigned int message = 0;
        bool noteOn = false;
    };

    struct MidiClip {
        QVector<unsigned int> setup_messages;
        QVector<MidiEvent> events;
        qint64 duration_ms = 0;
    };

    void resetState();
    void closeSample();
    void shutdownSampleOutput();
    void warmUpSampleOutputs();
    // Where playback really is: the device's position, or the clock if it doesn't report one
    qint64 samplePlaybackMs() const;
    void closeMidi();
    void stopMidiThread();
    void stopMidiNotes();
    void emitPlaybackError(const QString& message);
    bool initializeMediaFoundation();
    void shutdownMediaFoundation();
    bool openDecodedSample(const QString& path, double startRatio);
    bool openDecodedWavSample(const QString& path, double startRatio);
    bool openFfmpegDecodedSample(const QString& path, double startRatio);
    bool startSampleOutputBuffer(std::uint16_t formatTag,
                                 std::uint16_t channels,
                                 std::uint32_t sampleRate,
                                 std::uint16_t bitsPerSample,
                                 std::uint16_t blockAlign,
                                 std::uint32_t averageBytesPerSecond);
    bool ensureMidiOutput();
    void shutdownMidiOutput();
    void finishSampleWaveformRequest(const QString& id, SampleWaveform waveform);
    void startNextSampleWaveformRequest();
    void startWaveformThread(QThread* thread);
    bool sendMidiMessage(unsigned int message);
    std::optional<MidiClip> buildMidiClip(const session_atlas::catalog::MidiPatternRow& row, bool emitErrors = true);

    QTimer timer_;
    QElapsedTimer elapsed_;
    QString active_id_;
    Mode mode_ = Mode::None;
    double progress_ = 0.0;
    qint64 active_start_ms_ = 0;
    qint64 active_duration_ms_ = 0;
    qint64 active_play_ms_ = 0;
    void* sample_out_ = nullptr;
    // Opening a device blocks for hundreds of ms, so opened ones are kept for reuse
    struct IdleOutput {
        void* handle = nullptr;
        std::uint16_t channels = 0;
        std::uint32_t sample_rate = 0;
    };
    std::vector<IdleOutput> idle_sample_outputs_;
    wavehdr_tag* sample_header_ = nullptr;
    bool sample_header_prepared_ = false;
    bool sample_output_format_valid_ = false;
    std::uint16_t sample_output_format_tag_ = 0;
    std::uint16_t sample_output_channels_ = 0;
    std::uint32_t sample_output_sample_rate_ = 0;
    std::uint16_t sample_output_bits_per_sample_ = 0;
    std::uint16_t sample_output_block_align_ = 0;
    std::uint32_t sample_output_average_bytes_per_second_ = 0;
    std::vector<std::uint8_t> sample_pcm_;
    qint64 last_progress_emit_ms_ = -1;
    QVector<MidiEvent> midi_events_;
    qsizetype midi_event_index_ = 0;
    void* midi_out_ = nullptr;
    std::atomic_bool midi_stop_requested_{false};
    std::thread midi_thread_;
    QHash<QString, MidiClip> midi_clip_cache_;
    QHash<QString, SampleWaveform> sample_waveform_cache_;
    mutable QHash<QString, quint64> sample_waveform_last_used_;
    mutable quint64 sample_waveform_access_counter_ = 0;
    QSet<QString> pending_sample_waveforms_;
    QSet<QString> failed_sample_waveforms_;
    QVector<QPair<QString, QString>> sample_waveform_queue_;
    int sample_waveform_workers_running_ = 0;
    QVector<QThread*> waveform_threads_;
    bool media_foundation_started_ = false;
    bool com_initialized_ = false;
};
