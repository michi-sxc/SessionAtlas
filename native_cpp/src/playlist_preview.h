#pragma once

#include "flp_types.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace session_atlas::flp {

enum class PlaylistClipKind {
    Pattern,
    Audio,
    Automation,
    Channel,
    Unknown,
};

struct PlaylistAutomationPoint {
    double position = 0.0;
    double value = 0.0;
    float tension = 0.0f;
    std::uint8_t shape = 0;
    std::uint8_t mode = 0;
};

struct RawFlpEvent {
    std::uint8_t id = 0;
    std::vector<std::uint8_t> raw;
};

struct PlaylistChannel {
    std::uint32_t id = 0;
    int type = -1;
    std::string name;
    std::string sample_path;
    bool enabled = true;
    bool locked = false;
    int volume = 10000;
    int pan = 0;
    std::optional<std::int32_t> mixer_track;
    int swing = 0;
    std::optional<std::int32_t> group;
    std::string group_name;
    std::optional<int> automation_min;
    std::optional<int> automation_max;
    std::optional<std::uint32_t> color;
    std::uint32_t fx_flags = 0;
    std::uint32_t sampler_flags = 0;
    int preamp = 0;
    int fade_in = 0;
    int fade_out = 0;
    bool remove_dc = false;
    bool normalize = false;
    bool reverse_polarity = false;
    bool reverse = false;
    bool fade_stereo = false;
    bool swap_stereo = false;
    int declick_mode = 0;
    int crossfade = 0;
    int trim = 0;
    int stretch_time = 0;
    int stretch_pitch = 0;
    int stretch_multiplier_raw = 0;
    int stretch_mode = 0;
    int playback_start_offset = 0;
    std::uint16_t sample_start_a = 0;
    std::uint16_t sample_start_b = 0;
    std::uint16_t sample_length_a = 0;
    std::uint16_t sample_length_b = 0;
    std::vector<PlaylistAutomationPoint> automation_points;
    std::vector<RawFlpEvent> preset_events;
};

struct PlaylistPattern {
    std::uint32_t id = 0;
    std::string name;
    std::uint32_t duration_ticks = 0;
    std::size_t note_count = 0;
    std::optional<std::uint32_t> color;
    std::optional<std::uint16_t> pitch_min;
    std::optional<std::uint16_t> pitch_max;
    std::vector<Note> notes;
};

struct PlaylistClip {
    PlaylistClipKind kind = PlaylistClipKind::Unknown;
    std::uint32_t position_ticks = 0;
    std::uint32_t length_ticks = 0;
    std::uint32_t source_id = 0;
    std::uint16_t item_index = 0;
    std::uint16_t pattern_base = 0;
    int track_index = 0;
    std::uint16_t track_rvidx = 0;
    std::uint16_t group = 0;
    std::uint16_t flags = 0;
    bool muted = false;
    float start_offset = 0.0f;
    float end_offset = 0.0f;
    float gain = 1.0f;
    std::string name;
    std::string sample_path;
    std::string resolved_sample_path;
    int channel_type = -1;
    std::optional<std::uint32_t> color;
    std::vector<PlaylistAutomationPoint> automation_points;
};

struct PlaylistTrack {
    int index = 0;
    std::uint32_t iid = 0;
    std::string name;
    std::uint32_t color = 0;
    bool enabled = true;
    float height = 1.0f;
    std::vector<PlaylistClip> clips;
};

struct PlaylistTimeMarker {
    std::uint32_t position_ticks = 0;
    std::string name;
    bool signature = false;
    std::uint8_t numerator = 0;
    std::uint8_t denominator = 0;
};

struct MixerRoute {
    int destination_index = 0;
    int level = 0;
    bool level_known = false;
    bool active = true;
    bool sidechain = false;
};

struct MixerEffectSlot {
    int index = 0;
    std::string internal_name;
    std::string display_name;
    std::string name;
    std::string plugin_path;
    std::string vendor;
    std::string fourcc;
    std::optional<std::uint32_t> color;
    std::optional<std::uint32_t> wrapper_flags;
    bool enabled = true;
    bool smart_disable = false;
    int mix_level = 12800;
    std::vector<RawFlpEvent> preset_events;
};

struct MixerSlotState {
    int index = 0;
    bool enabled = true;
    int mix_level = 12800;
};

struct MixerTrack {
    int index = 0;
    std::string name;
    std::optional<std::uint32_t> color;
    std::optional<std::int32_t> input;
    std::optional<std::int32_t> output;
    std::optional<std::int32_t> icon;
    std::optional<std::uint32_t> flags_raw;
    bool enabled = true;
    bool effects_enabled = true;
    bool solo = false;
    bool locked = false;
    bool polarity_reversed = false;
    bool swap_left_right = false;
    bool separator_shown = false;
    bool audio_track = false;
    std::optional<std::int32_t> latency_samples;
    std::optional<bool> disk_record_armed;
    int volume = 12800;
    int pan = 0;
    int stereo_separation = 0;
    std::vector<MixerSlotState> slot_states;
    std::vector<MixerEffectSlot> effects;
    std::vector<MixerRoute> routes;
    std::vector<RawFlpEvent> preset_events;
    std::vector<std::uint8_t> mixer_params_raw;
};

struct MixerPreview {
    bool has_apdc = false;
    bool apdc = false;
    std::vector<MixerTrack> tracks;
    std::vector<RawFlpEvent> preset_prefix_events;
};

struct PlaylistArrangement {
    std::uint32_t id = 0;
    std::string name;
    std::vector<PlaylistTimeMarker> time_markers;
    std::vector<PlaylistTrack> tracks;
    std::vector<PlaylistClip> clips;
    std::uint32_t duration_ticks = 0;
};

struct PlaylistPreview {
    std::filesystem::path path;
    std::string fl_version;
    std::optional<std::uint32_t> fl_build;
    std::uint16_t header_channel_count = 0;
    std::optional<double> tempo_bpm;
    std::uint16_t ppq = 0;
    std::uint8_t time_sig_numerator = 4;
    std::uint8_t time_sig_denominator = 4;
    std::vector<PlaylistChannel> channels;
    std::vector<PlaylistPattern> patterns;
    MixerPreview mixer;
    std::vector<PlaylistArrangement> arrangements;
    std::vector<std::string> warnings;
};

struct PlaylistPreviewParseOptions {
    bool include_plugin_details = false;
};

const char* playlist_clip_kind_name(PlaylistClipKind kind) noexcept;
std::pair<double, double> playlist_audio_clip_source_range(const PlaylistClip& clip, const PlaylistChannel* channel = nullptr, double sample_duration_ms = 0.0) noexcept;
std::vector<SampleUsageInfo> extract_catalog_sample_usages(const Metadata& metadata);
PlaylistPreview extract_playlist_preview(const Metadata& metadata);
PlaylistPreview parse_playlist_preview_file(const std::filesystem::path& path, const PlaylistPreviewParseOptions& options = {});
std::string playlist_preview_to_json(const PlaylistPreview& preview, bool include_notes = false);

}  // namespace session_atlas::flp
