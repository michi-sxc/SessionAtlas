#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace session_atlas::flp {

struct Event {
    std::size_t index = 0;
    std::size_t offset = 0;
    std::uint8_t id = 0;
    std::string name;
    std::string kind;
    std::uint64_t length = 0;
    std::vector<std::uint8_t> raw;
    std::variant<std::monostate, bool, std::int64_t, std::uint64_t, double, std::string> value;
    std::optional<std::string> text;
};

struct Header {
    std::int16_t format = 0;
    std::uint16_t channel_count = 0;
    std::uint16_t ppq = 0;
};

struct DataChunk {
    std::uint32_t declared_size = 0;
    std::size_t offset = 0;
    std::size_t parsed_size = 0;
    std::size_t event_count = 0;
    std::vector<std::string> warnings;
};

struct ProjectInfo {
    std::string fl_version;
    std::string title;
    std::string comments;
    std::string url;
    std::string genre;
    std::string artists;
    std::string data_path;
    std::string licensee_encoded;
    std::string licensee_decoded;
    std::optional<double> tempo_bpm;
    std::string created_on;
    std::optional<double> created_on_delphi_days;
    std::optional<double> time_spent_seconds;
    std::string time_spent;
    std::optional<std::size_t> timestamp_offset;
    std::optional<std::uint32_t> fl_build;
    std::optional<bool> loop_active;
    std::optional<bool> show_info_on_open;
    std::optional<bool> licensed;
    std::optional<std::int64_t> main_pitch_cents;
    std::optional<std::int64_t> current_group_id;
    std::vector<std::string> time_signatures;
};

struct XmlSummary {
    std::string root;
    std::vector<std::pair<std::string, std::string>> attributes;
};

struct PluginSubeventInfo {
    std::uint32_t id = 0;
    std::string name;
    std::uint64_t length = 0;
    std::string sha256;
    std::string value;
    std::string raw_value;
    std::string hex;
    std::vector<std::string> embedded_strings;
    std::optional<std::int64_t> midi_input;
    std::optional<std::int64_t> midi_output;
    std::optional<std::uint32_t> midi_pitch_bend_range;
    std::optional<std::uint32_t> flags_raw;
    std::optional<std::uint32_t> flags2_raw;
};

struct PluginInfo {
    std::size_t event_index = 0;
    std::string offset_hex;
    std::uint32_t type = 0;
    std::string internal_name;
    std::string display_name;
    std::string name;
    std::string plugin_path;
    std::string vendor;
    std::string fourcc;
    std::string guid_hex;
    std::size_t data_event_index = 0;
    std::uint64_t data_length = 0;
    std::uint64_t state_length = 0;
    std::string state_sha256;
    std::vector<std::string> state_strings;
    std::optional<XmlSummary> state_xml;
    std::vector<PluginSubeventInfo> subevents;
};

struct TextEventInfo {
    std::size_t event_index = 0;
    std::string offset_hex;
    std::uint8_t id = 0;
    std::string name;
    std::string text;
};

struct EmbeddedStringInfo {
    std::size_t event_index = 0;
    std::string offset_hex;
    std::uint8_t id = 0;
    std::string name;
    std::string text;
};

struct Note {
    std::uint32_t start_tick = 0;
    std::uint16_t flags = 0;
    std::uint16_t channel = 0;
    std::uint32_t duration_ticks = 0;
    std::uint16_t pitch = 0;
    std::uint16_t group = 0;
    std::string note;
    std::uint8_t fine_pitch = 120;
    std::uint8_t note_repeat = 0;
    std::uint8_t release = 64;
    std::uint8_t midi_channel = 0;
    std::uint8_t pan = 64;
    std::uint8_t velocity = 100;
    std::uint8_t mod_x = 128;
    std::uint8_t mod_y = 128;
};

struct ChannelInfo {
    std::uint16_t id = 0;
    std::string name;
};

struct MidiPattern {
    std::uint32_t pattern_id = 0;
    std::string pattern_name;
    std::size_t note_count = 0;
    std::size_t channel_count = 0;
    std::vector<ChannelInfo> channels;
    std::uint32_t duration_ticks = 0;
    double duration_beats = 0.0;
    std::optional<std::uint32_t> color;
    std::optional<std::uint16_t> pitch_min;
    std::optional<std::uint16_t> pitch_max;
    std::optional<std::uint16_t> pitch_span;
    std::string key_signature = "Unknown";
    std::string key_root;
    std::string key_mode;
    double key_confidence = 0.0;
    std::vector<Note> notes;
};

struct Paths {
    std::vector<std::string> sample_paths;
    std::vector<std::string> plugin_paths;
    std::vector<std::string> project_data_paths;
};

struct SampleUsageInfo {
    std::string sample_path;
    int pitch_shift_cents = 0;
    bool explicit_time_stretch = false;
    std::optional<double> original_tempo_bpm;
};

struct Metadata {
    std::filesystem::path path;
    std::uintmax_t size = 0;
    std::string sha256;
    Header header;
    DataChunk data_chunk;
    ProjectInfo project;
    Paths paths;
    std::vector<SampleUsageInfo> sample_usages;
    std::vector<PluginInfo> plugins;
    std::vector<MidiPattern> midi_patterns;
    std::vector<TextEventInfo> text_events;
    std::vector<EmbeddedStringInfo> embedded_strings;
    std::map<std::uint8_t, std::size_t> event_counts;
    std::vector<Event> events;
};

}  // namespace session_atlas::flp
