#include "playlist_preview.h"

#include "flp_parser.h"
#include "flp_utils.h"
#include "json_writer.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <unordered_map>

namespace session_atlas::flp {
namespace {

constexpr std::uint16_t kPatternBase = 20480;
constexpr std::uint32_t kTimeSignatureMarkerFlag = 134217728u;

std::optional<std::uint32_t> normalized_fl_color(std::uint32_t raw) {
    const auto rgb = raw & 0x00FFFFFFu;
    const auto r = raw & 0xFFu;
    const auto g = (raw >> 8) & 0xFFu;
    const auto b = (raw >> 16) & 0xFFu;
    if (raw == 0xFFFFFFFFu || rgb == 0x00FFFFFFu || std::max(r, std::max(g, b)) < 8u) {
        // sentinel or packed junk, dont block later real colors
        return std::nullopt;
    }
    return raw;
}

std::uint16_t read_u16(std::span<const std::uint8_t> raw) {
    if (raw.empty()) {
        return 0;
    }
    std::uint16_t value = raw[0];
    if (raw.size() > 1) {
        value |= static_cast<std::uint16_t>(raw[1]) << 8;
    }
    return value;
}

std::uint32_t read_u32(std::span<const std::uint8_t> raw) {
    std::uint32_t value = 0;
    const auto size = std::min<std::size_t>(raw.size(), 4);
    for (std::size_t index = 0; index < size; ++index) {
        value |= static_cast<std::uint32_t>(raw[index]) << (index * 8);
    }
    return value;
}

std::int32_t read_i32(std::span<const std::uint8_t> raw) {
    return static_cast<std::int32_t>(read_u32(raw));
}

std::uint64_t read_u64_local(std::span<const std::uint8_t> raw) {
    std::uint64_t value = 0;
    const auto size = std::min<std::size_t>(raw.size(), 8);
    for (std::size_t index = 0; index < size; ++index) {
        value |= static_cast<std::uint64_t>(raw[index]) << (index * 8);
    }
    return value;
}

float read_f32(std::span<const std::uint8_t> raw) {
    const auto value = read_u32(raw);
    float result = 0.0f;
    static_assert(sizeof(result) == sizeof(value));
    std::memcpy(&result, &value, sizeof(result));
    return result;
}

double read_f64(std::span<const std::uint8_t> raw) {
    std::uint64_t value = 0;
    const auto size = std::min<std::size_t>(raw.size(), 8);
    for (std::size_t index = 0; index < size; ++index) {
        value |= static_cast<std::uint64_t>(raw[index]) << (index * 8);
    }
    double result = 0.0;
    static_assert(sizeof(result) == sizeof(value));
    std::memcpy(&result, &value, sizeof(result));
    return result;
}

std::string signature_label(std::uint8_t numerator, std::uint8_t denominator) {
    return std::to_string(static_cast<int>(numerator)) + "/" + std::to_string(static_cast<int>(denominator));
}

std::optional<std::pair<std::uint8_t, std::uint8_t>> parse_signature_label(const std::string& value) {
    const auto slash = value.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= value.size()) {
        return std::nullopt;
    }
    try {
        const auto numerator = std::stoi(value.substr(0, slash));
        const auto denominator = std::stoi(value.substr(slash + 1));
        if (numerator >= 1 && numerator <= 64 && denominator >= 1 && denominator <= 64) {
            return std::pair{static_cast<std::uint8_t>(numerator), static_cast<std::uint8_t>(denominator)};
        }
    } catch (...) {
    }
    return std::nullopt;
}

bool is_signature_label(const std::string& value) {
    return parse_signature_label(value).has_value();
}

void refresh_signature_marker_name(PlaylistTimeMarker& marker) {
    if (marker.name.empty() || is_signature_label(marker.name)) {
        marker.name = signature_label(marker.numerator, marker.denominator);
    }
}

std::optional<std::int64_t> integer_value(const Event& event) {
    if (const auto* value = std::get_if<std::int64_t>(&event.value)) {
        return *value;
    }
    if (const auto* value = std::get_if<std::uint64_t>(&event.value)) {
        return static_cast<std::int64_t>(*value);
    }
    return std::nullopt;
}

std::string string_value(const Event& event) {
    if (const auto* value = std::get_if<std::string>(&event.value)) {
        return *value;
    }
    return event.text.value_or(std::string{});
}

std::uint32_t arrangement_id_value(const Event& event, std::size_t fallback) {
    if (auto value = integer_value(event)) {
        return static_cast<std::uint32_t>(std::max<std::int64_t>(0, *value));
    }
    return static_cast<std::uint32_t>(fallback);
}

PlaylistClipKind kind_for_channel_type(int type, const std::string& sample_path) {
    if (type == 5) {
        return PlaylistClipKind::Automation;
    }
    if (type == 0 || type == 4 || !sample_path.empty()) {
        return PlaylistClipKind::Audio;
    }
    if (type >= 0) {
        return PlaylistClipKind::Channel;
    }
    return PlaylistClipKind::Unknown;
}

std::vector<PlaylistAutomationPoint> parse_automation_points(std::span<const std::uint8_t> raw);

bool valid_playlist_record(std::span<const std::uint8_t> record, int max_track_rvidx) {
    if (record.size() < 32) {
        return false;
    }
    const auto pattern_base = read_u16(record.subspan(4, 2));
    const auto length = read_u32(record.subspan(8, 4));
    const auto track_rvidx = read_u16(record.subspan(12, 2));
    if (pattern_base != kPatternBase) {
        return false;
    }
    if (length == 0 || length > 20000000) {
        return false;
    }
    // Flags are a bit set (muted, selected, ...) and say nothing about whether this is a clip
    return track_rvidx <= static_cast<std::uint16_t>(std::max(0, max_track_rvidx));
}

std::size_t choose_playlist_stride(std::span<const std::uint8_t> raw, int max_track_rvidx) {
    // FL changes the record width between versions (32, 60, 80, 88 so far), so read it from the data:
    // every record starts its second field with the pattern base
    for (std::size_t width = 32; width <= 512 && width <= raw.size(); width += 4) {
        if (raw.size() % width != 0) {
            continue;
        }
        bool aligned = true;
        for (std::size_t offset = 0; offset < raw.size() && aligned; offset += width) {
            aligned = read_u16(raw.subspan(offset + 4, 2)) == kPatternBase;
        }
        if (aligned) {
            return width;
        }
    }
    // Damaged event: settle for the known layout that makes the most sense of it
    const std::array<std::size_t, 8> candidates{32, 60, 80, 88, 120, 160, 200, 240};
    std::size_t best_stride = 0;
    std::size_t best_valid = 0;
    double best_ratio = 0.0;
    for (const auto stride : candidates) {
        const auto count = raw.size() / stride;
        if (count == 0) {
            continue;
        }
        std::size_t valid = 0;
        for (std::size_t offset = 0; offset + stride <= raw.size(); offset += stride) {
            if (valid_playlist_record(raw.subspan(offset, stride), max_track_rvidx)) {
                ++valid;
            }
        }
        const auto ratio = static_cast<double>(valid) / static_cast<double>(count);
        if (valid > best_valid || (valid == best_valid && ratio > best_ratio) || (valid == best_valid && ratio == best_ratio && stride < best_stride)) {
            best_stride = stride;
            best_valid = valid;
            best_ratio = ratio;
        }
    }
    if (best_valid == 0) {
        return 0;
    }
    return best_stride;
}

int max_track_rvidx_for(const PlaylistArrangement& arrangement) {
    if (arrangement.tracks.size() >= 500) {
        return 499;
    }
    int observed = 0;
    for (const auto& clip : arrangement.clips) {
        observed = std::max<int>(observed, clip.track_rvidx);
    }
    if (observed > 198) {
        return 499;
    }
    return 198;
}

bool bool_value(const Event& event, bool fallback) {
    if (const auto* value = std::get_if<bool>(&event.value)) {
        return *value;
    }
    if (auto integer = integer_value(event)) {
        return *integer != 0;
    }
    return fallback;
}

bool is_channel_state_event(std::uint8_t id) {
    switch (id) {
        case 0:
        case 2:
        case 3:
        case 15:
        case 20:
        case 21:
        case 22:
        case 32:
        case 41:
        case 48:
        case 51:
        case 69:
        case 70:
        case 71:
        case 72:
        case 73:
        case 74:
        case 75:
        case 76:
        case 83:
        case 85:
        case 86:
        case 89:
        case 94:
        case 97:
        case 104:
        case 128:
        case 131:
        case 132:
        case 135:
        case 138:
        case 139:
        case 140:
        case 142:
        case 143:
        case 144:
        case 145:
        case 153:
        case 155:
        case 170:
        case 192:
        case 196:
        case 201:
        case 203:
        case 209:
        case 212:
        case 213:
        case 215:
        case 218:
        case 219:
        case 220:
        case 221:
        case 228:
        case 229:
        case 231:
        case 234:
        case 237:
            return true;
        default:
            return false;
    }
}

std::vector<std::string> collect_channel_group_names(const std::vector<Event>& events) {
    std::vector<std::string> names;
    for (const auto& event : events) {
        if (event.id != 231) {
            continue;
        }
        auto value = strip_nuls(string_value(event));
        if (value.empty() || value.size() > 64 || !looks_like_text(value) || looks_like_path(value)) {
            continue;
        }
        names.push_back(value);
    }
    return unique_preserve(names);
}

int channel_volume_from_byte(std::int64_t value) {
    return static_cast<int>(std::clamp<std::int64_t>(value, 0, 128) * 100);
}

int channel_pan_from_byte(std::int64_t value) {
    return static_cast<int>((std::clamp<std::int64_t>(value, 0, 128) - 64) * 100);
}

int channel_level_value(std::int64_t value) {
    if (value >= 0 && value <= 160) {
        value *= 100;
    }
    return static_cast<int>(std::clamp<std::int64_t>(value, 0, 16000));
}

int channel_pan_value(std::int64_t value) {
    if (value >= 0 && value <= 128) {
        value *= 100;
    }
    return static_cast<int>(std::clamp<std::int64_t>(value, 0, 12800) - 6400);
}

void apply_channel_levels(PlaylistChannel& channel, std::span<const std::uint8_t> raw) {
    if (raw.size() < 8) {
        return;
    }
    const auto pan_or_min = read_i32(raw.subspan(0, 4));
    const auto volume_or_max = read_i32(raw.subspan(4, 4));
    channel.pan = channel_pan_value(pan_or_min);
    channel.volume = channel_level_value(volume_or_max);
    channel.automation_min = channel_level_value(pan_or_min);
    channel.automation_max = channel_level_value(volume_or_max);
}

void apply_channel_fx_flags(PlaylistChannel& channel, std::int64_t value) {
    channel.fx_flags = static_cast<std::uint32_t>(std::max<std::int64_t>(0, value));
    channel.fade_stereo = (channel.fx_flags & (1u << 0)) != 0;
    channel.reverse = (channel.fx_flags & (1u << 1)) != 0;
    channel.swap_stereo = (channel.fx_flags & (1u << 8)) != 0;
}

void apply_sampler_flags(PlaylistChannel& channel, std::int64_t value) {
    channel.sampler_flags = static_cast<std::uint32_t>(std::max<std::int64_t>(0, value));
}

std::int32_t optional_i32(std::span<const std::uint8_t> raw, std::size_t offset) {
    if (raw.size() < offset + 4) {
        return 0;
    }
    return read_i32(raw.subspan(offset, 4));
}

std::uint16_t optional_u16(std::span<const std::uint8_t> raw, std::size_t offset) {
    if (raw.size() < offset + 2) {
        return 0;
    }
    return read_u16(raw.subspan(offset, 2));
}

void apply_sampler_parameters(PlaylistChannel& channel, std::span<const std::uint8_t> raw) {
    if (raw.size() > 9) {
        channel.remove_dc = raw[9] != 0;
    }
    if (raw.size() > 80) {
        channel.normalize = raw[80] != 0;
    }
    if (raw.size() > 81) {
        channel.reverse_polarity = raw[81] != 0;
    }
    if (raw.size() > 83) {
        channel.declick_mode = raw[83];
    }
    channel.crossfade = optional_i32(raw, 84);
    channel.trim = optional_i32(raw, 88);
    channel.stretch_time = optional_i32(raw, 96);
    channel.stretch_pitch = optional_i32(raw, 100);
    channel.stretch_multiplier_raw = optional_i32(raw, 104);
    channel.stretch_mode = optional_i32(raw, 108);
    channel.sample_start_a = optional_u16(raw, 133);
    channel.sample_start_b = optional_u16(raw, 135);
    channel.sample_length_a = optional_u16(raw, 141);
    channel.sample_length_b = optional_u16(raw, 143);
    channel.playback_start_offset = optional_i32(raw, 148);
}

std::vector<PlaylistChannel> collect_channels(const std::vector<Event>& events) {
    const auto group_names = collect_channel_group_names(events);
    std::map<std::uint32_t, PlaylistChannel> channels;
    std::optional<std::uint32_t> current;
    auto ensure = [&](std::uint32_t id) -> PlaylistChannel& {
        auto& channel = channels[id];
        channel.id = id;
        if (channel.name.empty()) {
            channel.name = "Channel " + std::to_string(id + 1);
        }
        return channel;
    };
    for (const auto& event : events) {
        if (event.id == 64) {
            if (auto value = integer_value(event)) {
                current = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *value));
                ensure(*current);
            }
            continue;
        }
        if (event.id == 65 || event.id == 29 || event.id == 99 || event.id == 225 || event.id == 233 || event.id == 238) {
            current.reset();
        }
        if (!current) {
            continue;
        }
        auto& channel = ensure(*current);
        if (is_channel_state_event(event.id)) {
            channel.preset_events.push_back(RawFlpEvent{event.id, event.raw});
        }
        if (event.id == 0) {
            channel.enabled = bool_value(event, channel.enabled);
            continue;
        }
        if (event.id == 2) {
            if (auto value = integer_value(event)) {
                channel.volume = channel_volume_from_byte(*value);
            }
            continue;
        }
        if (event.id == 3) {
            if (auto value = integer_value(event)) {
                channel.pan = channel_pan_from_byte(*value);
            }
            continue;
        }
        if (event.id == 21) {
            if (auto value = integer_value(event)) {
                channel.type = static_cast<int>(*value);
            }
            continue;
        }
        if (event.id == 22) {
            if (auto value = integer_value(event)) {
                channel.mixer_track = static_cast<std::int32_t>(*value);
            }
            continue;
        }
        if (event.id == 104) {
            if (auto value = integer_value(event)) {
                channel.mixer_track = static_cast<std::int32_t>(*value);
            }
            continue;
        }
        if (event.id == 32) {
            channel.locked = bool_value(event, channel.locked);
            continue;
        }
        if (event.id == 72) {
            if (auto value = integer_value(event)) {
                channel.volume = channel_level_value(*value);
            }
            continue;
        }
        if (event.id == 73) {
            if (auto value = integer_value(event)) {
                channel.pan = channel_pan_value(*value);
            }
            continue;
        }
        if (event.id == 70) {
            if (auto value = integer_value(event)) {
                apply_channel_fx_flags(channel, *value);
            }
            continue;
        }
        if (event.id == 74) {
            if (auto value = integer_value(event)) {
                channel.preamp = static_cast<int>(std::clamp<std::int64_t>(*value, 0, 256));
            }
            continue;
        }
        if (event.id == 75) {
            if (auto value = integer_value(event)) {
                channel.fade_out = static_cast<int>(std::clamp<std::int64_t>(*value, 0, 1024));
            }
            continue;
        }
        if (event.id == 76) {
            if (auto value = integer_value(event)) {
                channel.fade_in = static_cast<int>(std::clamp<std::int64_t>(*value, 0, 1024));
            }
            continue;
        }
        if (event.id == 97) {
            if (auto value = integer_value(event)) {
                channel.swing = static_cast<int>(std::clamp<std::int64_t>(*value, 0, 12800));
            }
            continue;
        }
        if (event.id == 145) {
            if (auto value = integer_value(event)) {
                channel.group = static_cast<std::int32_t>(*value);
            }
            continue;
        }
        if (event.id == 219 && !event.raw.empty()) {
            apply_channel_levels(channel, event.raw);
            continue;
        }
        if ((event.id == 192 || event.id == 201 || event.id == 203) && !string_value(event).empty()) {
            const auto text = string_value(event);
            if (channel.name.rfind("Channel ", 0) == 0 || event.id == 203) {
                channel.name = text;
            }
            continue;
        }
        if (event.id == 196 && !string_value(event).empty()) {
            channel.sample_path = string_value(event);
            continue;
        }
        if (event.id == 128) {
            if (auto value = integer_value(event)) {
                channel.color = static_cast<std::uint32_t>(*value);
            }
            continue;
        }
        if (event.id == 143) {
            if (auto value = integer_value(event)) {
                apply_sampler_flags(channel, *value);
            }
            continue;
        }
        if (event.id == 215 && !event.raw.empty()) {
            apply_sampler_parameters(channel, event.raw);
            continue;
        }
        if (event.id == 234 && !event.raw.empty()) {
            channel.automation_points = parse_automation_points(event.raw);
        }
    }
    std::vector<PlaylistChannel> result;
    result.reserve(channels.size());
    for (auto& [id, channel] : channels) {
        if (channel.group) {
            const auto index = static_cast<int>(*channel.group);
            if (index >= 0 && index < static_cast<int>(group_names.size())) {
                channel.group_name = group_names[static_cast<std::size_t>(index)];
            } else {
                channel.group_name = "Group " + std::to_string(index);
            }
        } else if (channel.type == 5) {
            channel.group_name = "Automation";
        }
        if (channel.type != 5 && channel.automation_points.empty()) {
            channel.automation_min.reset();
            channel.automation_max.reset();
        }
        result.push_back(std::move(channel));
    }
    return result;
}

std::vector<PlaylistPattern> collect_patterns(const std::vector<Event>& events, const std::vector<MidiPattern>& midi_patterns) {
    std::map<std::uint32_t, PlaylistPattern> patterns;
    std::vector<std::uint32_t> order;
    std::optional<std::uint32_t> current;
    auto ensure = [&](std::uint32_t id) -> PlaylistPattern& {
        if (!patterns.contains(id)) {
            PlaylistPattern pattern;
            pattern.id = id;
            pattern.name = "Pattern " + std::to_string(id);
            patterns[id] = std::move(pattern);
            order.push_back(id);
        }
        return patterns[id];
    };
    for (const auto& event : events) {
        if (event.id == 65) {
            if (auto value = integer_value(event)) {
                current = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *value));
                ensure(*current);
            }
            continue;
        }
        if (!current) {
            continue;
        }
        auto& pattern = ensure(*current);
        if (event.id == 193 && !string_value(event).empty()) {
            pattern.name = string_value(event);
            continue;
        }
        if (event.id == 164) {
            if (auto value = integer_value(event)) {
                pattern.duration_ticks = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *value));
            }
            continue;
        }
        if (event.id == 150) {
            if (auto value = integer_value(event)) {
                pattern.color = normalized_fl_color(static_cast<std::uint32_t>(*value));
            }
        }
    }
    for (const auto& source : midi_patterns) {
        auto& pattern = ensure(source.pattern_id);
        pattern.name = source.pattern_name;
        pattern.duration_ticks = source.duration_ticks;
        pattern.note_count = source.note_count;
        const auto source_color = source.color ? normalized_fl_color(*source.color) : std::optional<std::uint32_t>{};
        if (source_color && !pattern.color) {
            // keep playlist color evt if present, midi pass can be generic
            pattern.color = source_color;
        }
        pattern.pitch_min = source.pitch_min;
        pattern.pitch_max = source.pitch_max;
        pattern.notes = source.notes;
    }
    std::vector<PlaylistPattern> result;
    result.reserve(order.size());
    for (const auto id : order) {
        result.push_back(std::move(patterns[id]));
    }
    return result;
}

std::vector<PlaylistAutomationPoint> parse_automation_points(std::span<const std::uint8_t> raw) {
    std::vector<PlaylistAutomationPoint> points;
    if (raw.size() < 21) {
        return points;
    }
    const auto count = read_u32(raw.subspan(17, 4));
    const auto available = (raw.size() - 21) / 24;
    const auto point_count = std::min<std::size_t>(available, count);
    points.reserve(point_count);
    double position = 0.0;
    for (std::size_t index = 0; index < point_count; ++index) {
        const auto record = raw.subspan(21 + index * 24, 24);
        const auto offset = read_f64(record.subspan(0, 8));
        const auto value = read_f64(record.subspan(8, 8));
        const auto tension = read_f32(record.subspan(16, 4));
        if (!std::isfinite(offset) || !std::isfinite(value) || !std::isfinite(tension)) {
            continue;
        }
        position += offset;
        PlaylistAutomationPoint point;
        point.position = position;
        point.value = std::clamp(value, 0.0, 1.0);
        point.tension = tension;
        point.shape = record[20];
        point.mode = record[23];
        points.push_back(point);
    }
    return points;
}

std::string clean_mixer_plugin_text(std::string value, const std::string& field) {
    value = strip_nuls(std::move(value));
    if (field != "plugin_path") {
        return value;
    }
    auto lower = value;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    static const std::array<std::string, 4> suffixes{".component", ".vst3", ".dll", ".vst"};
    for (const auto& suffix : suffixes) {
        const auto marker = lower.find(suffix);
        if (marker != std::string::npos) {
            return value.substr(0, marker + suffix.size());
        }
    }
    return value;
}

void merge_mixer_plugin_data(MixerEffectSlot& slot, const Event& event) {
    const auto raw = std::span<const std::uint8_t>(event.raw);
    if (raw.size() < 4) {
        return;
    }
    const auto plugin_type = read_u32(raw.subspan(0, 4));
    if (plugin_type != 8 && plugin_type != 10 && plugin_type != 12) {
        return;
    }
    std::size_t pos = 4;
    while (pos < raw.size()) {
        if (pos + 12 > raw.size()) {
            return;
        }
        const auto sub_id = read_u32(raw.subspan(pos, 4));
        pos += 4;
        const auto size = read_u64_local(raw.subspan(pos, 8));
        pos += 8;
        if (size > raw.size() - pos) {
            return;
        }
        const auto chunk = raw.subspan(pos, static_cast<std::size_t>(size));
        pos += static_cast<std::size_t>(size);
        if (sub_id == 51) {
            slot.fourcc = strip_nuls(decode_text(chunk));
        } else if (sub_id == 54) {
            slot.name = clean_mixer_plugin_text(decode_text(chunk), "name");
        } else if (sub_id == 55) {
            slot.plugin_path = clean_mixer_plugin_text(decode_text(chunk), "plugin_path");
        } else if (sub_id == 56) {
            slot.vendor = clean_mixer_plugin_text(decode_text(chunk), "vendor");
        }
    }
}

void apply_mixer_wrapper_flags(MixerEffectSlot& slot, std::span<const std::uint8_t> raw) {
    if (raw.size() < 18) {
        return;
    }
    const auto flags = read_u16(raw.subspan(16, 2));
    slot.wrapper_flags = flags;
    slot.smart_disable = (flags & (1u << 5)) != 0;
    if ((flags & (1u << 1)) != 0) {
        slot.enabled = false;
    }
}

std::string mixer_effect_label(const MixerEffectSlot& slot) {
    if (!slot.display_name.empty()) {
        return slot.display_name;
    }
    if (!slot.name.empty()) {
        return slot.name;
    }
    return slot.internal_name;
}

bool has_mixer_effect_identity(const MixerEffectSlot& slot) {
    return !slot.internal_name.empty() || !slot.display_name.empty() || !slot.name.empty() || !slot.plugin_path.empty() || !slot.vendor.empty() || !slot.fourcc.empty();
}

std::string default_mixer_track_name(int index) {
    if (index == 0) {
        return "Master";
    }
    return "Insert " + std::to_string(index);
}

struct MixerTrackParams {
    std::map<int, int> own;
    std::map<int, std::map<int, int>> slots;
    std::map<int, int> route_levels;
    std::vector<std::uint8_t> raw_records;
};

std::map<int, MixerTrackParams> parse_mixer_params(std::span<const std::uint8_t> raw) {
    std::map<int, MixerTrackParams> params;
    int insert_base = -1;
    for (std::size_t offset = 0; offset + 12 <= raw.size(); offset += 12) {
        const auto record = raw.subspan(offset, 12);
        const int id = record[4];
        if (id != 192 && id != 193 && id != 194) {
            continue;
        }
        const auto channel_data = read_u16(record.subspan(6, 2));
        const int raw_insert_index = static_cast<int>(channel_data >> 6);
        insert_base = insert_base < 0 ? raw_insert_index : std::min(insert_base, raw_insert_index);
    }
    if (insert_base < 0) {
        insert_base = 0;
    }

    for (std::size_t offset = 0; offset + 12 <= raw.size(); offset += 12) {
        const auto record = raw.subspan(offset, 12);
        const int id = record[4];
        const auto channel_data = read_u16(record.subspan(6, 2));
        const int insert_index = static_cast<int>(channel_data >> 6) - insert_base;
        if (insert_index < 0 || insert_index > 255) {
            continue;
        }
        const int slot_index = static_cast<int>(channel_data & 0x3F);
        const int message = read_i32(record.subspan(8, 4));
        auto& track = params[insert_index];
        track.raw_records.insert(track.raw_records.end(), record.begin(), record.end());
        if (id == 0 || id == 1) {
            track.slots[slot_index][id] = message;
        } else if (id >= 64 && id < 192) {
            track.route_levels[id - 64] = message;
        } else {
            track.own[id] = message;
        }
    }
    return params;
}

void ensure_mixer_slot_states(MixerTrack& track) {
    if (!track.slot_states.empty()) {
        return;
    }
    track.slot_states.reserve(10);
    for (int index = 0; index < 10; ++index) {
        MixerSlotState state;
        state.index = index;
        track.slot_states.push_back(state);
    }
}

MixerSlotState* mutable_mixer_slot_state(MixerTrack& track, int index) {
    if (index < 0 || index >= 64) {
        return nullptr;
    }
    ensure_mixer_slot_states(track);
    const auto found = std::find_if(track.slot_states.begin(), track.slot_states.end(), [index](const MixerSlotState& state) {
        return state.index == index;
    });
    if (found != track.slot_states.end()) {
        return &*found;
    }
    MixerSlotState state;
    state.index = index;
    track.slot_states.push_back(state);
    return &track.slot_states.back();
}

void apply_mixer_track_flags(MixerTrack& track, std::span<const std::uint8_t> raw) {
    if (raw.size() < 8) {
        return;
    }
    const auto flags = read_u32(raw.subspan(4, 4));
    track.flags_raw = flags;
    track.polarity_reversed = (flags & (1u << 0)) != 0;
    track.swap_left_right = (flags & (1u << 1)) != 0;
    track.effects_enabled = (flags & (1u << 2)) != 0;
    track.enabled = (flags & (1u << 3)) != 0;
    track.separator_shown = (flags & (1u << 10)) != 0;
    track.locked = (flags & (1u << 11)) != 0;
    track.solo = (flags & (1u << 12)) != 0;
    track.audio_track = (flags & (1u << 15)) != 0;
}

void apply_mixer_params(MixerPreview& mixer, const std::map<int, MixerTrackParams>& params) {
    for (auto& track : mixer.tracks) {
        ensure_mixer_slot_states(track);
        const auto found = params.find(track.index);
        if (found == params.end()) {
            continue;
        }
        const auto& values = found->second;
        if (auto value = values.own.find(192); value != values.own.end()) {
            track.volume = value->second;
        }
        if (auto value = values.own.find(193); value != values.own.end()) {
            track.pan = value->second;
        }
        if (auto value = values.own.find(194); value != values.own.end()) {
            track.stereo_separation = value->second;
        }
        track.mixer_params_raw = values.raw_records;
        for (const auto& [slot_index, slot_values] : values.slots) {
            auto* state = mutable_mixer_slot_state(track, slot_index);
            if (!state) {
                continue;
            }
            if (auto enabled = slot_values.find(0); enabled != slot_values.end()) {
                state->enabled = enabled->second != 0;
            }
            if (auto mix = slot_values.find(1); mix != slot_values.end()) {
                state->mix_level = mix->second;
            }
        }
        for (auto& slot : track.effects) {
            if (auto* state = mutable_mixer_slot_state(track, slot.index)) {
                slot.enabled = state->enabled;
                slot.mix_level = state->mix_level;
            }
        }
        for (auto& route : track.routes) {
            route.level = 12800;
            route.level_known = false;
            if (auto level = values.route_levels.find(route.destination_index); level != values.route_levels.end()) {
                route.level = level->second;
                route.level_known = true;
            }
            route.sidechain = route.active && route.destination_index != 0 && route.level_known && route.level <= 0;
        }
    }
}

bool is_mixer_preset_event(std::uint8_t id) {
    switch (id) {
        case 41:
        case 42:
        case 98:
        case 128:
        case 149:
        case 155:
        case 201:
        case 203:
        case 204:
        case 212:
        case 213:
        case 236:
            return true;
        default:
            return false;
    }
}

bool is_mixer_preset_prefix_event(std::uint8_t id) {
    switch (id) {
        case 28:
        case 37:
        case 159:
        case 169:
        case 172:
        case 199:
            return true;
        default:
            return false;
    }
}

bool is_mixer_plugin_preset_event(std::uint8_t id) {
    switch (id) {
        case 41:
        case 42:
        case 128:
        case 155:
        case 201:
        case 203:
        case 212:
        case 213:
            return true;
        default:
            return false;
    }
}

MixerPreview collect_mixer_preview(const std::vector<Event>& events) {
    MixerPreview mixer;
    std::optional<MixerTrack> current;
    std::optional<MixerEffectSlot> pending_slot;
    std::map<int, MixerTrackParams> params;

    auto ensure_track = [&]() -> MixerTrack& {
        if (!current) {
            MixerTrack track;
            track.index = static_cast<int>(mixer.tracks.size());
            track.name = default_mixer_track_name(track.index);
            current = std::move(track);
        }
        return *current;
    };
    auto finalize_pending_slot = [&](int slotIndex) {
        if (!pending_slot) {
            return;
        }
        pending_slot->index = std::clamp(slotIndex, 0, 63);
        if (has_mixer_effect_identity(*pending_slot)) {
            if (mixer_effect_label(*pending_slot).empty()) {
                pending_slot->display_name = "Slot " + std::to_string(pending_slot->index + 1);
            }
            ensure_track().effects.push_back(std::move(*pending_slot));
        }
        pending_slot.reset();
    };
    auto next_slot_index = [&]() {
        int next = 0;
        for (const auto& slot : ensure_track().effects) {
            next = std::max(next, slot.index + 1);
        }
        return next;
    };
    auto finish_track = [&]() {
        if (pending_slot) {
            finalize_pending_slot(next_slot_index());
        }
        if (!current) {
            return;
        }
        if (current->name.empty()) {
            current->name = default_mixer_track_name(current->index);
        }
        ensure_mixer_slot_states(*current);
        std::sort(current->effects.begin(), current->effects.end(), [](const MixerEffectSlot& left, const MixerEffectSlot& right) {
            return left.index < right.index;
        });
        mixer.tracks.push_back(std::move(*current));
        current.reset();
    };

    bool mixer_started = false;
    for (const auto& event : events) {
        if (!mixer_started && is_mixer_preset_prefix_event(event.id)) {
            mixer.preset_prefix_events.push_back(RawFlpEvent{event.id, event.raw});
        }
        if (event.id == 29) {
            mixer_started = true;
            mixer.has_apdc = true;
            if (const auto* value = std::get_if<bool>(&event.value)) {
                mixer.apdc = *value;
            } else if (auto integer = integer_value(event)) {
                mixer.apdc = *integer != 0;
            }
            ensure_track();
            continue;
        }
        if (!mixer_started) {
            continue;
        }
        if (event.id == 225 && !event.raw.empty()) {
            if (current && (!current->effects.empty() || !current->routes.empty() || current->color || current->input || current->output || current->flags_raw || current->name != default_mixer_track_name(current->index))) {
                finish_track();
            }
            params = parse_mixer_params(event.raw);
            mixer_started = false;
            continue;
        }
        auto& track = ensure_track();
        if (is_mixer_preset_event(event.id)) {
            track.preset_events.push_back(RawFlpEvent{event.id, event.raw});
        }
        if (event.id == 201 && !string_value(event).empty()) {
            if (pending_slot) {
                finalize_pending_slot(next_slot_index());
            }
            MixerEffectSlot slot;
            slot.internal_name = string_value(event);
            slot.preset_events.push_back(RawFlpEvent{event.id, event.raw});
            pending_slot = std::move(slot);
            continue;
        }
        if (pending_slot && is_mixer_plugin_preset_event(event.id)) {
            pending_slot->preset_events.push_back(RawFlpEvent{event.id, event.raw});
        }
        if (event.id == 203 && pending_slot && !string_value(event).empty()) {
            pending_slot->display_name = string_value(event);
            continue;
        }
        if (event.id == 212 && pending_slot) {
            apply_mixer_wrapper_flags(*pending_slot, event.raw);
            continue;
        }
        if (event.id == 213 && pending_slot) {
            merge_mixer_plugin_data(*pending_slot, event);
            continue;
        }
        if (event.id == 128 && pending_slot) {
            if (auto value = integer_value(event)) {
                pending_slot->color = static_cast<std::uint32_t>(*value);
            }
            continue;
        }
        if (event.id == 98) {
            if (auto value = integer_value(event)) {
                finalize_pending_slot(static_cast<int>(*value));
            }
            continue;
        }
        if (event.id == 204 && !string_value(event).empty()) {
            track.name = string_value(event);
            continue;
        }
        if (event.id == 149) {
            if (auto value = integer_value(event)) {
                track.color = static_cast<std::uint32_t>(*value);
            }
            continue;
        }
        if (event.id == 95) {
            if (auto value = integer_value(event)) {
                track.icon = static_cast<std::int32_t>(*value);
            }
            continue;
        }
        if (event.id == 154) {
            if (auto value = integer_value(event)) {
                track.input = static_cast<std::int32_t>(*value);
            }
            continue;
        }
        if (event.id == 235 && !event.raw.empty()) {
            track.routes.clear();
            for (std::size_t index = 0; index < event.raw.size(); ++index) {
                if (event.raw[index] == 0) {
                    continue;
                }
                MixerRoute route;
                route.destination_index = static_cast<int>(index);
                route.level = 12800;
                route.active = true;
                track.routes.push_back(route);
            }
            continue;
        }
        if (event.id == 236 && !event.raw.empty()) {
            apply_mixer_track_flags(track, event.raw);
            continue;
        }
        if (event.id == 147) {
            if (auto value = integer_value(event)) {
                track.output = static_cast<std::int32_t>(*value);
            }
            finish_track();
            continue;
        }
    }
    if (current && (!current->effects.empty() || !current->routes.empty() || current->color || current->input || current->output || current->flags_raw || current->name != default_mixer_track_name(current->index))) {
        finish_track();
    }
    apply_mixer_params(mixer, params);
    return mixer;
}

PlaylistTrack parse_track(std::span<const std::uint8_t> raw, int fallback_index) {
    PlaylistTrack track;
    track.index = fallback_index;
    track.iid = raw.size() >= 4 ? read_u32(raw.subspan(0, 4)) : static_cast<std::uint32_t>(fallback_index + 1);
    track.color = raw.size() >= 8 ? read_u32(raw.subspan(4, 4)) : 0;
    if (raw.size() > 12) {
        track.enabled = raw[12] != 0;
    }
    if (raw.size() >= 17) {
        const auto height = read_f32(raw.subspan(13, 4));
        if (std::isfinite(height) && height > 0.0f && height < 10.0f) {
            track.height = height;
        }
    }
    track.name = "Track " + std::to_string(track.index + 1);
    return track;
}

void ensure_tracks(PlaylistArrangement& arrangement, int max_index) {
    while (max_index >= 0 && static_cast<int>(arrangement.tracks.size()) <= max_index) {
        PlaylistTrack track;
        track.index = static_cast<int>(arrangement.tracks.size());
        track.iid = static_cast<std::uint32_t>(track.index + 1);
        track.name = "Track " + std::to_string(track.index + 1);
        arrangement.tracks.push_back(std::move(track));
    }
}

void classify_clip(PlaylistClip& clip,
                   const std::unordered_map<std::uint32_t, PlaylistChannel>& channels,
                   const std::unordered_map<std::uint32_t, PlaylistPattern>& patterns) {
    if (clip.item_index > clip.pattern_base) {
        clip.kind = PlaylistClipKind::Pattern;
        clip.source_id = static_cast<std::uint32_t>(clip.item_index - clip.pattern_base);
        if (auto found = patterns.find(clip.source_id); found != patterns.end()) {
            clip.name = found->second.name;
            clip.color = found->second.color;
        } else {
            clip.name = "Pattern " + std::to_string(clip.source_id);
        }
        return;
    }
    clip.source_id = clip.item_index;
    if (auto found = channels.find(clip.source_id); found != channels.end()) {
        clip.channel_type = found->second.type;
        clip.sample_path = found->second.sample_path;
        clip.name = found->second.name;
        clip.color = found->second.color;
        clip.kind = kind_for_channel_type(found->second.type, found->second.sample_path);
        return;
    }
    clip.kind = PlaylistClipKind::Unknown;
    clip.name = "Item " + std::to_string(clip.item_index);
}

std::vector<PlaylistClip> parse_playlist_blob(std::span<const std::uint8_t> raw,
                                               int max_track_rvidx,
                                               const std::unordered_map<std::uint32_t, PlaylistChannel>& channels,
                                               const std::unordered_map<std::uint32_t, PlaylistPattern>& patterns,
                                               std::vector<std::string>& warnings) {
    std::vector<PlaylistClip> clips;
    const auto stride = choose_playlist_stride(raw, max_track_rvidx);
    if (stride == 0) {
        warnings.push_back("Could not detect playlist record stride for " + std::to_string(raw.size()) + " byte playlist event");
        return clips;
    }
    clips.reserve(raw.size() / stride);
    std::size_t unreadable = 0;
    for (std::size_t offset = 0; offset + stride <= raw.size(); offset += stride) {
        const auto record = raw.subspan(offset, stride);
        if (!valid_playlist_record(record, max_track_rvidx)) {
            unreadable += read_u32(record.subspan(8, 4)) != 0 ? 1 : 0;
            continue;
        }
        PlaylistClip clip;
        clip.position_ticks = read_u32(record.subspan(0, 4));
        clip.pattern_base = read_u16(record.subspan(4, 2));
        clip.item_index = read_u16(record.subspan(6, 2));
        clip.length_ticks = read_u32(record.subspan(8, 4));
        clip.track_rvidx = read_u16(record.subspan(12, 2));
        clip.group = read_u16(record.subspan(14, 2));
        clip.flags = read_u16(record.subspan(18, 2));
        clip.muted = (clip.flags & 0x2000) != 0;
        clip.start_offset = read_f32(record.subspan(24, 4));
        clip.end_offset = read_f32(record.subspan(28, 4));
        if (record.size() >= 56) {
            const auto gain = read_f32(record.subspan(52, 4));
            if (std::isfinite(gain) && gain >= 0.0f && gain <= 8.0f) {
                clip.gain = gain;
            }
        }
        clip.track_index = std::max(0, max_track_rvidx - static_cast<int>(clip.track_rvidx));
        classify_clip(clip, channels, patterns);
        clips.push_back(std::move(clip));
    }
    if (unreadable > 0) {
        warnings.push_back("Could not read " + std::to_string(unreadable) + " playlist clips");
    }
    return clips;
}

void attach_clips_to_tracks(PlaylistArrangement& arrangement) {
    int max_index = -1;
    for (const auto& clip : arrangement.clips) {
        max_index = std::max(max_index, clip.track_index);
    }
    ensure_tracks(arrangement, max_index);
    for (auto& track : arrangement.tracks) {
        track.clips.clear();
    }
    for (const auto& clip : arrangement.clips) {
        if (clip.track_index >= 0 && clip.track_index < static_cast<int>(arrangement.tracks.size())) {
            arrangement.tracks[clip.track_index].clips.push_back(clip);
        }
        arrangement.duration_ticks = std::max(arrangement.duration_ticks, clip.position_ticks + clip.length_ticks);
    }
    for (auto& track : arrangement.tracks) {
        // UI culling relies on clips staying start-sorted per track
        std::sort(track.clips.begin(), track.clips.end(), [](const PlaylistClip& left, const PlaylistClip& right) {
            if (left.position_ticks != right.position_ticks) {
                return left.position_ticks < right.position_ticks;
            }
            return left.track_index < right.track_index;
        });
    }
}

void sort_time_markers(PlaylistArrangement& arrangement) {
    std::sort(arrangement.time_markers.begin(), arrangement.time_markers.end(), [](const PlaylistTimeMarker& left, const PlaylistTimeMarker& right) {
        if (left.position_ticks != right.position_ticks) {
            return left.position_ticks < right.position_ticks;
        }
        return left.name < right.name;
    });
}

}  // namespace

const char* playlist_clip_kind_name(PlaylistClipKind kind) noexcept {
    switch (kind) {
        case PlaylistClipKind::Pattern: return "pattern";
        case PlaylistClipKind::Audio: return "audio";
        case PlaylistClipKind::Automation: return "automation";
        case PlaylistClipKind::Channel: return "channel";
        case PlaylistClipKind::Unknown: return "unknown";
    }
    return "unknown";
}

double sampler_log_ratio(std::uint16_t encoded) noexcept {
    if (encoded == 0) {
        return 0.0;
    }
    if (encoded >= 61440) {
        return 1.0;
    }
    return std::clamp(std::pow(2.0, (static_cast<double>(encoded) - 61440.0) / 4096.0), 0.0, 1.0);
}

std::pair<double, double> playlist_audio_clip_source_range(const PlaylistClip& clip, const PlaylistChannel* channel, double sample_duration_ms) noexcept {
    double baseBegin = 0.0;
    double baseEnd = 1.0;
    if (channel) {
        baseBegin = sampler_log_ratio(channel->sample_start_a);
        const double length = channel->sample_length_a == 0 ? 1.0 : sampler_log_ratio(channel->sample_length_a);
        baseEnd = std::clamp(baseBegin + std::max(0.0001, length), baseBegin + 0.0001, 1.0);
    }

    const double startOffset = std::isfinite(clip.start_offset) ? static_cast<double>(clip.start_offset) : -1.0;
    const double endOffset = std::isfinite(clip.end_offset) ? static_cast<double>(clip.end_offset) : -1.0;
    const bool hasStartOffset = startOffset >= 0.0;
    const bool hasEndOffset = endOffset >= 0.0;
    const double baseSpan = std::max(0.0001, baseEnd - baseBegin);

    if (!hasStartOffset && !hasEndOffset) {
        return {baseBegin, baseEnd};
    }

    // Offsets vary by FL version: milliseconds, hidden ticks, or ratios
    if (sample_duration_ms > 0.001 && (startOffset > 0.0 || endOffset > 0.0)) {
        const double beginRatio = std::clamp(startOffset / sample_duration_ms, 0.0, 1.0);
        const double endRatioRaw = endOffset >= 0.0 ? endOffset / sample_duration_ms : 1.0;
        const double endRatio = std::clamp(endRatioRaw, beginRatio + 0.0001, 1.0);
        const double begin = baseBegin + beginRatio * baseSpan;
        const double end = baseBegin + endRatio * baseSpan;
        return {begin, end};
    }

    if (startOffset > 1.0 || endOffset > 1.0) {
        const double hiddenStart = std::max(0.0, startOffset);
        const double hiddenEnd = std::max(0.0, endOffset);
        const double visible = std::max(1.0, static_cast<double>(clip.length_ticks));
        const double total = std::max(visible, hiddenStart + visible + hiddenEnd);
        const double begin = baseBegin + std::clamp(hiddenStart / total, 0.0, 1.0) * baseSpan;
        const double end = baseBegin + std::clamp((hiddenStart + visible) / total, 0.0, 1.0) * baseSpan;
        return {begin, end};
    }

    double beginRatio = hasStartOffset && startOffset > 0.0 && startOffset < 1.0 ? startOffset : 0.0;
    double endRatio = 1.0;
    if (hasEndOffset && endOffset > beginRatio + 0.001 && endOffset <= 1.0) {
        endRatio = endOffset;
    } else if (hasEndOffset && endOffset > 0.0 && endOffset < 1.0) {
        endRatio = 1.0 - endOffset;
    }
    const double begin = baseBegin + std::clamp(beginRatio, 0.0, 1.0) * baseSpan;
    const double end = baseBegin + std::clamp(endRatio, beginRatio + 0.0001, 1.0) * baseSpan;
    return {begin, end};
}

std::vector<SampleUsageInfo> extract_catalog_sample_usages(const Metadata& metadata) {
    const auto channels = collect_channels(metadata.events);
    std::unordered_map<std::uint32_t, PlaylistChannel> channels_by_id;
    channels_by_id.reserve(channels.size());
    for (const auto& channel : channels) {
        channels_by_id.emplace(channel.id, channel);
    }

    struct TempoEvidence {
        double source_ms = 0.0;
        double target_ticks = 0.0;
    };
    std::unordered_map<std::uint32_t, TempoEvidence> tempo_evidence;
    std::unordered_map<std::uint32_t, PlaylistPattern> no_patterns;
    std::vector<std::string> ignored_warnings;

    for (const auto& event : metadata.events) {
        if (event.id != 233 || event.raw.empty()) {
            continue;
        }
        for (const auto& clip : parse_playlist_blob(event.raw, 499, channels_by_id, no_patterns, ignored_warnings)) {
            if (clip.kind != PlaylistClipKind::Audio || clip.length_ticks == 0) {
                continue;
            }
            const auto start_offset = static_cast<double>(clip.start_offset);
            const auto end_offset = static_cast<double>(clip.end_offset);
            if (!std::isfinite(start_offset)
                || !std::isfinite(end_offset)
                || start_offset < 0.0
                || end_offset <= start_offset + 0.001
                || (start_offset <= 1.0 && end_offset <= 1.0)) {
                continue;
            }
            auto& evidence = tempo_evidence[clip.source_id];
            evidence.source_ms += end_offset - start_offset;
            evidence.target_ticks += static_cast<double>(clip.length_ticks);
        }
    }

    std::vector<SampleUsageInfo> usages;
    usages.reserve(channels.size());
    for (const auto& channel : channels) {
        if (channel.sample_path.empty()) {
            continue;
        }
        SampleUsageInfo usage;
        usage.sample_path = channel.sample_path;
        usage.pitch_shift_cents = channel.stretch_pitch;
        usage.explicit_time_stretch = channel.stretch_time != 0 || channel.stretch_multiplier_raw != 0;
        if (metadata.project.tempo_bpm && *metadata.project.tempo_bpm > 0.0) {
            if (!usage.explicit_time_stretch) {
                usage.original_tempo_bpm = metadata.project.tempo_bpm;
            } else if (const auto found = tempo_evidence.find(channel.id);
                       found != tempo_evidence.end()
                       && found->second.source_ms > 0.001
                       && found->second.target_ticks > 0.0
                       && metadata.header.ppq > 0) {
                const double target_ms = found->second.target_ticks * 60000.0 / (*metadata.project.tempo_bpm * static_cast<double>(metadata.header.ppq));
                const double source_tempo = *metadata.project.tempo_bpm * target_ms / found->second.source_ms;
                if (std::isfinite(source_tempo) && source_tempo >= 20.0 && source_tempo <= 400.0) {
                    usage.original_tempo_bpm = source_tempo;
                }
            }
        }
        usages.push_back(std::move(usage));
    }
    return usages;
}

PlaylistPreview extract_playlist_preview(const Metadata& metadata) {
    PlaylistPreview preview;
    preview.path = metadata.path;
    preview.fl_version = metadata.project.fl_version;
    preview.fl_build = metadata.project.fl_build;
    preview.header_channel_count = metadata.header.channel_count;
    preview.tempo_bpm = metadata.project.tempo_bpm;
    preview.ppq = metadata.header.ppq ? metadata.header.ppq : 96;
    preview.time_sig_numerator = 4;
    preview.time_sig_denominator = 4;
    preview.channels = collect_channels(metadata.events);
    preview.patterns = collect_patterns(metadata.events, metadata.midi_patterns);
    preview.mixer = collect_mixer_preview(metadata.events);
    preview.warnings = metadata.data_chunk.warnings;

    std::unordered_map<std::uint32_t, PlaylistChannel> channels;
    for (const auto& channel : preview.channels) {
        channels.emplace(channel.id, channel);
    }
    std::unordered_map<std::uint32_t, PlaylistPattern> patterns;
    for (const auto& pattern : preview.patterns) {
        patterns.emplace(pattern.id, pattern);
    }

    PlaylistArrangement* current = nullptr;
    auto ensure_arrangement = [&]() -> PlaylistArrangement& {
        if (!current) {
            PlaylistArrangement arrangement;
            arrangement.id = static_cast<std::uint32_t>(preview.arrangements.size());
            arrangement.name = "Arrangement";
            preview.arrangements.push_back(std::move(arrangement));
            current = &preview.arrangements.back();
        }
        return *current;
    };
    std::optional<std::pair<std::size_t, std::size_t>> pending_signature_marker;
    auto pending_marker = [&]() -> PlaylistTimeMarker* {
        if (!pending_signature_marker) {
            return nullptr;
        }
        const auto [arrangement_index, marker_index] = *pending_signature_marker;
        if (arrangement_index >= preview.arrangements.size()) {
            return nullptr;
        }
        auto& markers = preview.arrangements[arrangement_index].time_markers;
        if (marker_index >= markers.size() || !markers[marker_index].signature) {
            return nullptr;
        }
        return &markers[marker_index];
    };
    std::optional<std::size_t> pending_playlist_track_name;

    for (const auto& event : metadata.events) {
        if (event.id != 33 && event.id != 34 && event.id != 205) {
            pending_signature_marker.reset();
        }
        if (event.id == 17) {
            if (auto value = integer_value(event)) {
                preview.time_sig_numerator = static_cast<std::uint8_t>(std::clamp<std::int64_t>(*value, 1, 64));
            }
            continue;
        }
        if (event.id == 18) {
            if (auto value = integer_value(event)) {
                preview.time_sig_denominator = static_cast<std::uint8_t>(std::clamp<std::int64_t>(*value, 1, 64));
            }
            continue;
        }
        if (event.id == 99) {
            PlaylistArrangement arrangement;
            arrangement.id = arrangement_id_value(event, preview.arrangements.size());
            arrangement.name = preview.arrangements.empty() ? "Arrangement" : "Arrangement " + std::to_string(preview.arrangements.size() + 1);
            preview.arrangements.push_back(std::move(arrangement));
            current = &preview.arrangements.back();
            pending_playlist_track_name.reset();
            continue;
        }
        if (event.id == 148) {
            if (auto value = integer_value(event)) {
                auto& arrangement = ensure_arrangement();
                const auto arrangement_index = static_cast<std::size_t>(&arrangement - preview.arrangements.data());
                auto raw = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *value));
                PlaylistTimeMarker marker;
                marker.signature = raw >= kTimeSignatureMarkerFlag;
                if (marker.signature) {
                    raw -= kTimeSignatureMarkerFlag;
                    marker.numerator = preview.time_sig_numerator;
                    marker.denominator = preview.time_sig_denominator;
                }
                marker.position_ticks = raw;
                marker.name = marker.signature ? signature_label(marker.numerator, marker.denominator) : std::string{};
                arrangement.time_markers.push_back(std::move(marker));
                if (arrangement.time_markers.back().signature) {
                    pending_signature_marker = std::pair{arrangement_index, arrangement.time_markers.size() - 1};
                } else {
                    pending_signature_marker.reset();
                }
            }
            continue;
        }
        if (event.id == 205 && !string_value(event).empty()) {
            auto& arrangement = ensure_arrangement();
            if (!arrangement.time_markers.empty()) {
                arrangement.time_markers.back().name = string_value(event);
            }
            continue;
        }
        if (event.id == 33) {
            if (auto value = integer_value(event)) {
                const auto numerator = static_cast<std::uint8_t>(std::clamp<std::int64_t>(*value, 1, 64));
                if (auto* marker = pending_marker()) {
                    marker->signature = true;
                    marker->numerator = numerator;
                    if (marker->denominator == 0) {
                        marker->denominator = preview.time_sig_denominator;
                    }
                    refresh_signature_marker_name(*marker);
                } else {
                    preview.time_sig_numerator = numerator;
                }
            }
            continue;
        }
        if (event.id == 34) {
            if (auto value = integer_value(event)) {
                const auto denominator = static_cast<std::uint8_t>(std::clamp<std::int64_t>(*value, 1, 64));
                if (auto* marker = pending_marker()) {
                    marker->signature = true;
                    marker->denominator = denominator;
                    if (marker->numerator == 0) {
                        marker->numerator = preview.time_sig_numerator;
                    }
                    refresh_signature_marker_name(*marker);
                } else {
                    preview.time_sig_denominator = denominator;
                }
            }
            continue;
        }
        if (event.id == 241 && !string_value(event).empty()) {
            ensure_arrangement().name = string_value(event);
            continue;
        }
        if (event.id == 238 && !event.raw.empty()) {
            auto& arrangement = ensure_arrangement();
            arrangement.tracks.push_back(parse_track(event.raw, static_cast<int>(arrangement.tracks.size())));
            pending_playlist_track_name = arrangement.tracks.size() - 1;
            continue;
        }
        if ((event.id == 239 || event.id == 223) && !string_value(event).empty()) {
            auto& arrangement = ensure_arrangement();
            const auto name = strip_nuls(string_value(event));
            if (!name.empty() && looks_like_text(name)) {
                if (pending_playlist_track_name && *pending_playlist_track_name < arrangement.tracks.size()) {
                    arrangement.tracks[*pending_playlist_track_name].name = name;
                    pending_playlist_track_name.reset();
                }
            }
            continue;
        }
        if (event.id == 233 && !event.raw.empty()) {
            auto& arrangement = ensure_arrangement();
            const auto max_track = arrangement.tracks.size() >= 500 ? 499 : 499;
            auto clips = parse_playlist_blob(event.raw, max_track, channels, patterns, preview.warnings);
            arrangement.clips.insert(arrangement.clips.end(), clips.begin(), clips.end());
            continue;
        }
    }

    for (auto& arrangement : preview.arrangements) {
        auto observed_max = max_track_rvidx_for(arrangement);
        if (observed_max != 499) {
            for (auto& clip : arrangement.clips) {
                clip.track_index = std::max(0, observed_max - static_cast<int>(clip.track_rvidx));
            }
        }
        attach_clips_to_tracks(arrangement);
        sort_time_markers(arrangement);
    }

    preview.arrangements.erase(
        std::remove_if(preview.arrangements.begin(), preview.arrangements.end(), [](const PlaylistArrangement& arrangement) {
            return arrangement.clips.empty() && arrangement.tracks.empty();
        }),
        preview.arrangements.end());
    return preview;
}

PlaylistPreview parse_playlist_preview_file(const std::filesystem::path& path, const PlaylistPreviewParseOptions& preview_options) {
    ParseOptions options;
    options.keep_events = true;
    options.include_text_events = false;
    options.include_embedded_strings = false;
    options.include_plugin_details = preview_options.include_plugin_details;
    options.include_note_names = false;
    options.include_catalog_records = false;
    options.include_event_labels = false;
    return extract_playlist_preview(parse_file(path, options));
}

std::string playlist_preview_to_json(const PlaylistPreview& preview, bool include_notes) {
    std::ostringstream output;
    output << "{\n";
    output << "  \"file\": {\"path\": " << quote(narrow_path(preview.path)) << "},\n";
    output << "  \"project\": {\"fl_version\": " << quote(preview.fl_version) << ", \"tempo_bpm\": ";
    if (preview.tempo_bpm) {
        output << *preview.tempo_bpm;
    } else {
        output << "null";
    }
    output << ", \"ppq\": " << preview.ppq
           << ", \"time_sig_numerator\": " << static_cast<int>(preview.time_sig_numerator)
           << ", \"time_sig_denominator\": " << static_cast<int>(preview.time_sig_denominator) << "},\n";
    output << "  \"channels\": [";
    for (std::size_t index = 0; index < preview.channels.size(); ++index) {
        const auto& channel = preview.channels[index];
        if (index) {
            output << ", ";
        }
        output << "{\"id\": " << channel.id << ", \"type\": " << channel.type << ", \"name\": " << quote(channel.name)
               << ", \"sample_path\": " << quote(channel.sample_path)
               << ", \"enabled\": " << (channel.enabled ? "true" : "false")
               << ", \"locked\": " << (channel.locked ? "true" : "false")
               << ", \"volume\": " << channel.volume
               << ", \"pan\": " << channel.pan
               << ", \"swing\": " << channel.swing
               << ", \"fx_flags\": " << channel.fx_flags
               << ", \"sampler_flags\": " << channel.sampler_flags
               << ", \"preamp\": " << channel.preamp
               << ", \"fade_in\": " << channel.fade_in
               << ", \"fade_out\": " << channel.fade_out
               << ", \"remove_dc\": " << (channel.remove_dc ? "true" : "false")
               << ", \"normalize\": " << (channel.normalize ? "true" : "false")
               << ", \"reverse_polarity\": " << (channel.reverse_polarity ? "true" : "false")
               << ", \"reverse\": " << (channel.reverse ? "true" : "false")
               << ", \"fade_stereo\": " << (channel.fade_stereo ? "true" : "false")
               << ", \"swap_stereo\": " << (channel.swap_stereo ? "true" : "false")
               << ", \"declick_mode\": " << channel.declick_mode
               << ", \"crossfade\": " << channel.crossfade
               << ", \"trim\": " << channel.trim
               << ", \"stretch_time\": " << channel.stretch_time
               << ", \"stretch_pitch\": " << channel.stretch_pitch
               << ", \"stretch_multiplier_raw\": " << channel.stretch_multiplier_raw
               << ", \"stretch_mode\": " << channel.stretch_mode
               << ", \"playback_start_offset\": " << channel.playback_start_offset
               << ", \"sample_start_a\": " << channel.sample_start_a
               << ", \"sample_start_b\": " << channel.sample_start_b
               << ", \"sample_length_a\": " << channel.sample_length_a
               << ", \"sample_length_b\": " << channel.sample_length_b
               << ", \"group_name\": " << quote(channel.group_name)
               << ", \"automation_point_count\": " << channel.automation_points.size();
        if (channel.mixer_track) {
            output << ", \"mixer_track\": " << *channel.mixer_track;
        }
        if (channel.group) {
            output << ", \"group\": " << *channel.group;
        }
        if (channel.automation_min) {
            output << ", \"automation_min\": " << *channel.automation_min;
        }
        if (channel.automation_max) {
            output << ", \"automation_max\": " << *channel.automation_max;
        }
        if (channel.color) {
            output << ", \"color\": " << *channel.color;
        }
        output << "}";
    }
    output << "],\n";
    output << "  \"patterns\": [";
    for (std::size_t index = 0; index < preview.patterns.size(); ++index) {
        const auto& pattern = preview.patterns[index];
        if (index) {
            output << ", ";
        }
        output << "{\"id\": " << pattern.id << ", \"name\": " << quote(pattern.name) << ", \"duration_ticks\": " << pattern.duration_ticks << ", \"note_count\": " << pattern.note_count;
        if (pattern.color) {
            output << ", \"color\": " << *pattern.color;
        }
        if (include_notes) {
            output << ", \"notes\": [";
            for (std::size_t note_index = 0; note_index < pattern.notes.size(); ++note_index) {
                const auto& note = pattern.notes[note_index];
                if (note_index) {
                    output << ", ";
                }
                output << "{\"start_tick\": " << note.start_tick << ", \"duration_ticks\": " << note.duration_ticks << ", \"pitch\": " << note.pitch << ", \"channel\": " << note.channel << ", \"velocity\": " << static_cast<int>(note.velocity) << "}";
            }
            output << "]";
        }
        output << "}";
    }
    output << "],\n";
    output << "  \"mixer\": {\"apdc\": " << (preview.mixer.apdc ? "true" : "false") << ", \"tracks\": [";
    for (std::size_t index = 0; index < preview.mixer.tracks.size(); ++index) {
        const auto& track = preview.mixer.tracks[index];
        if (index) {
            output << ", ";
        }
        output << "{\"index\": " << track.index
               << ", \"name\": " << quote(track.name)
               << ", \"enabled\": " << (track.enabled ? "true" : "false")
               << ", \"effects_enabled\": " << (track.effects_enabled ? "true" : "false")
               << ", \"solo\": " << (track.solo ? "true" : "false")
               << ", \"locked\": " << (track.locked ? "true" : "false")
               << ", \"polarity_reversed\": " << (track.polarity_reversed ? "true" : "false")
               << ", \"swap_left_right\": " << (track.swap_left_right ? "true" : "false")
               << ", \"volume\": " << track.volume
               << ", \"pan\": " << track.pan
               << ", \"stereo_separation\": " << track.stereo_separation
               << ", \"latency_samples\": ";
        if (track.latency_samples) {
            output << *track.latency_samples;
        } else {
            output << "null";
        }
        output << ", \"disk_record_armed\": ";
        if (track.disk_record_armed) {
            output << (*track.disk_record_armed ? "true" : "false");
        } else {
            output << "null";
        }
        output << ", \"input\": ";
        if (track.input) {
            output << *track.input;
        } else {
            output << "null";
        }
        output << ", \"output\": ";
        if (track.output) {
            output << *track.output;
        } else {
            output << "null";
        }
        if (track.color) {
            output << ", \"color\": " << *track.color;
        }
        output << ", \"slot_states\": [";
        for (std::size_t slot_index = 0; slot_index < track.slot_states.size(); ++slot_index) {
            const auto& slot = track.slot_states[slot_index];
            if (slot_index) {
                output << ", ";
            }
            output << "{\"slot\": " << slot.index
                   << ", \"enabled\": " << (slot.enabled ? "true" : "false")
                   << ", \"mix_level\": " << slot.mix_level
                   << "}";
        }
        output << "], \"routes\": [";
        for (std::size_t route_index = 0; route_index < track.routes.size(); ++route_index) {
            const auto& route = track.routes[route_index];
            if (route_index) {
                output << ", ";
            }
            output << "{\"destination_index\": " << route.destination_index
                   << ", \"level\": " << route.level
                   << ", \"level_known\": " << (route.level_known ? "true" : "false")
                   << ", \"sidechain\": " << (route.sidechain ? "true" : "false")
                   << "}";
        }
        output << "], \"effects\": [";
        for (std::size_t effect_index = 0; effect_index < track.effects.size(); ++effect_index) {
            const auto& effect = track.effects[effect_index];
            if (effect_index) {
                output << ", ";
            }
            output << "{\"slot\": " << effect.index
                   << ", \"name\": " << quote(mixer_effect_label(effect))
                   << ", \"internal_name\": " << quote(effect.internal_name)
                   << ", \"plugin_path\": " << quote(effect.plugin_path)
                   << ", \"vendor\": " << quote(effect.vendor)
                   << ", \"enabled\": " << (effect.enabled ? "true" : "false")
                   << ", \"mix_level\": " << effect.mix_level;
            if (effect.color) {
                output << ", \"color\": " << *effect.color;
            }
            output << "}";
        }
        output << "]}";
    }
    output << "]},\n";
    output << "  \"arrangements\": [\n";
    for (std::size_t arrangement_index = 0; arrangement_index < preview.arrangements.size(); ++arrangement_index) {
        const auto& arrangement = preview.arrangements[arrangement_index];
        output << "    {\"id\": " << arrangement.id << ", \"name\": " << quote(arrangement.name) << ", \"duration_ticks\": " << arrangement.duration_ticks
               << ", \"track_count\": " << arrangement.tracks.size() << ", \"clip_count\": " << arrangement.clips.size() << ", \"time_markers\": [";
        for (std::size_t marker_index = 0; marker_index < arrangement.time_markers.size(); ++marker_index) {
            const auto& marker = arrangement.time_markers[marker_index];
            if (marker_index) {
                output << ", ";
            }
            output << "{\"position_ticks\": " << marker.position_ticks
                   << ", \"name\": " << quote(marker.name)
                   << ", \"signature\": " << (marker.signature ? "true" : "false")
                   << ", \"numerator\": " << static_cast<int>(marker.numerator)
                   << ", \"denominator\": " << static_cast<int>(marker.denominator)
                   << "}";
        }
        output << "], \"tracks\": [";
        for (std::size_t track_index = 0; track_index < arrangement.tracks.size(); ++track_index) {
            const auto& track = arrangement.tracks[track_index];
            if (track_index) {
                output << ", ";
            }
            output << "{\"index\": " << track.index
                   << ", \"iid\": " << track.iid
                   << ", \"name\": " << quote(track.name)
                   << ", \"color\": " << track.color
                   << ", \"enabled\": " << (track.enabled ? "true" : "false")
                   << ", \"height\": " << json_number(track.height)
                   << ", \"clip_count\": " << track.clips.size()
                   << "}";
        }
        output << "], \"clips\": [";
        for (std::size_t clip_index = 0; clip_index < arrangement.clips.size(); ++clip_index) {
            const auto& clip = arrangement.clips[clip_index];
            if (clip_index) {
                output << ", ";
            }
            output << "{\"kind\": " << quote(playlist_clip_kind_name(clip.kind))
                   << ", \"track_index\": " << clip.track_index
                   << ", \"position_ticks\": " << clip.position_ticks
                   << ", \"length_ticks\": " << clip.length_ticks
                   << ", \"source_id\": " << clip.source_id
                   << ", \"item_index\": " << clip.item_index
                   << ", \"flags\": " << clip.flags
                   << ", \"start_offset\": " << json_number(clip.start_offset)
                   << ", \"end_offset\": " << json_number(clip.end_offset)
                   << ", \"gain\": " << json_number(clip.gain)
                   << ", \"name\": " << quote(clip.name)
                   << ", \"sample_path\": " << quote(clip.sample_path)
                   << ", \"resolved_sample_path\": " << quote(clip.resolved_sample_path)
                   << ", \"automation_point_count\": " << clip.automation_points.size()
                   << ", \"muted\": " << (clip.muted ? "true" : "false");
            if (clip.color) {
                output << ", \"color\": " << *clip.color;
            }
            output << "}";
        }
        output << "]}" << (arrangement_index + 1 < preview.arrangements.size() ? "," : "") << "\n";
    }
    output << "  ],\n";
    output << "  \"warnings\": [";
    for (std::size_t index = 0; index < preview.warnings.size(); ++index) {
        if (index) {
            output << ", ";
        }
        output << quote(preview.warnings[index]);
    }
    output << "]\n";
    output << "}\n";
    return output.str();
}

}  // namespace session_atlas::flp
