#include "flp_parser.h"

#include "playlist_preview.h"
#include "flp_utils.h"
#include "json_writer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <iomanip>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

namespace session_atlas::flp {
namespace {

constexpr std::uint8_t WORD = 64;
constexpr std::uint8_t DWORD = 128;
constexpr std::uint8_t TEXT = 192;
constexpr std::uint8_t DATA = 208;

constexpr std::array<int, 9> BOOL_EVENT_IDS{0, 9, 10, 15, 20, 28, 29, 30, 32};
constexpr std::array<int, 2> SIGNED_16_EVENT_IDS{80, 95};
constexpr std::array<int, 6> SIGNED_32_EVENT_IDS{142, 145, 146, 147, 154, 161};
constexpr std::array<int, 20> TEXT_LIKE_IDS{192, 193, 194, 195, 196, 197, 198, 199, 200, 201, 202, 203, 204, 206, 207, 216, 223, 231, 237, 239};
constexpr std::array<std::string_view, 12> NOTE_NAMES{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
constexpr std::array<double, 12> MAJOR_KEY_PROFILE{6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
constexpr std::array<double, 12> MINOR_KEY_PROFILE{6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
constexpr double MAX_TIME_SPENT_DAYS = 3660.0;

bool contains(std::span<const int> values, int target) {
    return std::find(values.begin(), values.end(), target) != values.end();
}

std::string event_name(std::uint8_t id) {
    static const std::unordered_map<int, std::string> names{
        {0, "ChannelIsEnabled"}, {9, "ProjectLoopActive"}, {10, "ProjectShowInfo"}, {12, "ProjectMainVolumeByte"},
        {17, "ProjectTimeSignatureNumerator"}, {18, "ProjectTimeSignatureDenominator"},
        {21, "ChannelType"}, {23, "ProjectPanLaw"}, {28, "ProjectLicensed"}, {29, "MixerAPDC"}, {33, "TimeSignatureNumerator"}, {34, "TimeSignatureDenominator"}, {64, "ChannelNew"},
        {65, "PatternNew"}, {66, "ProjectTempoCoarse"}, {80, "ProjectPitch"}, {93, "ProjectTempoFine"}, {95, "InsertIcon"}, {98, "SlotIndex"},
        {128, "PluginColor"}, {140, "ChannelStretchTime"}, {146, "ProjectCurrentGroupId"}, {149, "InsertColor"},
        {147, "InsertOutput"}, {150, "PatternColor"}, {154, "InsertInput"}, {155, "PluginIcon"}, {156, "ProjectTempo"}, {157, "PatternUnknown157"}, {159, "ProjectFLBuild"}, {164, "PatternLength"},
        {172, "ProjectFLVersionInfo"}, {192, "ChannelNameOrText"}, {193, "PatternName"}, {194, "ProjectTitle"},
        {195, "ProjectComments"}, {196, "ChannelSamplePath"}, {197, "ProjectUrl"}, {198, "ProjectRTFComments"},
        {199, "ProjectFLVersion"}, {200, "ProjectLicensee"}, {201, "PluginInternalName"}, {202, "ProjectDataPath"},
        {203, "PluginName"}, {204, "MixerInsertName"}, {206, "ProjectGenre"}, {207, "ProjectArtists"},
        {212, "PluginWrapper"}, {213, "PluginData"}, {216, "ArrangementName"}, {223, "PlaylistTrackMetadata"}, {239, "PlaylistTrackName"},
        {224, "PatternNotes"}, {225, "MixerParams"}, {231, "DisplayGroupNameOrChannelParameters"}, {235, "InsertRouting"}, {236, "PatternNotesOrInsertFlags"},
        {237, "ProjectTimestampOrChannelPolyphony"},
    };
    if (auto found = names.find(id); found != names.end()) {
        return found->second;
    }
    return "Event" + std::to_string(id);
}

std::string event_kind(std::uint8_t id) {
    if (id < WORD) {
        return "byte";
    }
    if (id < DWORD) {
        return "word";
    }
    if (id < TEXT) {
        return "dword";
    }
    if (id < DATA) {
        return "text";
    }
    if (contains(TEXT_LIKE_IDS, id)) {
        return "text_or_data";
    }
    return "data";
}

std::string string_value(const Event& event) {
    if (const auto* value = std::get_if<std::string>(&event.value)) {
        return *value;
    }
    return event.text.value_or(std::string{});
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

std::optional<double> numeric_value(const Event& event) {
    if (const auto* value = std::get_if<double>(&event.value)) {
        return *value;
    }
    if (const auto* value = std::get_if<std::int64_t>(&event.value)) {
        return static_cast<double>(*value);
    }
    if (const auto* value = std::get_if<std::uint64_t>(&event.value)) {
        return static_cast<double>(*value);
    }
    return std::nullopt;
}

bool bool_value(const Event& event) {
    if (const auto* value = std::get_if<bool>(&event.value)) {
        return *value;
    }
    if (auto number = integer_value(event)) {
        return *number != 0;
    }
    return false;
}

std::string vst_subevent_name(std::uint32_t id) {
    static const std::unordered_map<std::uint32_t, std::string> names{
        {1, "midi"}, {2, "flags"}, {30, "io"}, {31, "inputs"}, {32, "outputs"}, {50, "plugin_info"},
        {51, "fourcc"}, {52, "guid"}, {53, "state"}, {54, "name"}, {55, "plugin_path"}, {56, "vendor"}, {57, "unknown_57"},
    };
    if (auto found = names.find(id); found != names.end()) {
        return found->second;
    }
    return "unknown_" + std::to_string(id);
}

std::optional<XmlSummary> parse_xml_text(std::string text) {
    text = strip_nuls(std::move(text));
    auto first = text.find('<');
    if (first == std::string::npos) {
        return std::nullopt;
    }
    if (text.rfind("<?", first) == first) {
        const auto declaration_end = text.find("?>", first + 2);
        if (declaration_end == std::string::npos) {
            return std::nullopt;
        }
        first = text.find('<', declaration_end + 2);
        if (first == std::string::npos) {
            return std::nullopt;
        }
    }
    if (first + 1 >= text.size() || text[first + 1] == '/' || text[first + 1] == '!' || text[first + 1] == '?') {
        return std::nullopt;
    }
    const auto tag_end = text.find('>', first + 1);
    if (tag_end == std::string::npos) {
        return std::nullopt;
    }
    std::size_t pos = first + 1;
    while (pos < tag_end && !std::isspace(static_cast<unsigned char>(text[pos])) && text[pos] != '/' && text[pos] != '>') {
        ++pos;
    }
    XmlSummary summary;
    summary.root = text.substr(first + 1, pos - first - 1);
    if (summary.root.empty()) {
        return std::nullopt;
    }
    while (pos < tag_end) {
        while (pos < tag_end && (std::isspace(static_cast<unsigned char>(text[pos])) || text[pos] == '/')) {
            ++pos;
        }
        const auto key_start = pos;
        while (pos < tag_end && (std::isalnum(static_cast<unsigned char>(text[pos])) || text[pos] == '_' || text[pos] == '-' || text[pos] == ':' || text[pos] == '.')) {
            ++pos;
        }
        if (pos <= key_start) {
            break;
        }
        const auto key = text.substr(key_start, pos - key_start);
        while (pos < tag_end && std::isspace(static_cast<unsigned char>(text[pos]))) {
            ++pos;
        }
        if (pos >= tag_end || text[pos] != '=') {
            continue;
        }
        ++pos;
        while (pos < tag_end && std::isspace(static_cast<unsigned char>(text[pos]))) {
            ++pos;
        }
        if (pos >= tag_end || (text[pos] != '"' && text[pos] != '\'')) {
            continue;
        }
        const char quote = text[pos++];
        const auto value_start = pos;
        const auto value_end = text.find(quote, value_start);
        if (value_end == std::string::npos || value_end > tag_end) {
            break;
        }
        summary.attributes.emplace_back(key, text.substr(value_start, value_end - value_start));
        pos = value_end + 1;
    }
    return summary;
}

std::pair<std::string, std::string> clean_vst_string(std::string value, const std::string& field) {
    value = strip_nuls(std::move(value));
    std::string cleaned = value;
    if (field == "plugin_path") {
        auto lower = cleaned;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        static const std::array<std::string, 4> suffixes{".component", ".vst3", ".dll", ".vst"};
        for (const auto& suffix : suffixes) {
            const auto marker = lower.find(suffix);
            if (marker != std::string::npos) {
                cleaned = cleaned.substr(0, marker + suffix.size());
                break;
            }
        }
    }
    return {cleaned, value == cleaned ? std::string{} : value};
}

std::string seconds_to_hms(double seconds) {
    const auto whole = static_cast<long long>(std::llround(seconds));
    const auto hours = whole / 3600;
    const auto minutes = (whole % 3600) / 60;
    const auto secs = whole % 60;
    std::ostringstream output;
    output << std::setw(2) << std::setfill('0') << hours << ":"
           << std::setw(2) << std::setfill('0') << minutes << ":"
           << std::setw(2) << std::setfill('0') << secs << std::setfill(' ');
    return output.str();
}

std::optional<ProjectInfo> parse_timestamp_pair(std::span<const std::uint8_t> raw, std::size_t offset) {
    if (raw.size() < 16) {
        return std::nullopt;
    }
    const double created_days = read_f64(raw.subspan(0, 8));
    const double spent_days = read_f64(raw.subspan(8, 8));
    if (!(created_days >= 1.0 && created_days <= 100000.0)) {
        return std::nullopt;
    }
    if (spent_days < 0.0 || spent_days > MAX_TIME_SPENT_DAYS) {
        return std::nullopt;
    }

    const auto delphi_epoch = std::chrono::sys_days{std::chrono::year{1899} / std::chrono::December / 30};
    const auto min_project_date = std::chrono::sys_days{std::chrono::year{1980} / std::chrono::January / 1};
    const auto now = std::chrono::system_clock::now();
    const auto created_duration = std::chrono::duration<double, std::ratio<86400>>(created_days);
    const auto created_time = std::chrono::time_point_cast<std::chrono::system_clock::duration>(delphi_epoch + created_duration);
    if (created_time < min_project_date || created_time > now + std::chrono::hours{24 * 366}) {
        return std::nullopt;
    }

    const std::time_t created_time_t = std::chrono::system_clock::to_time_t(created_time);
    std::tm tm{};
    gmtime_s(&tm, &created_time_t);
    std::ostringstream created;
    created << std::put_time(&tm, "%Y-%m-%d %H:%M:%S");

    ProjectInfo parsed;
    parsed.created_on = created.str();
    parsed.created_on_delphi_days = created_days;
    parsed.time_spent_seconds = spent_days * 86400.0;
    parsed.time_spent = seconds_to_hms(*parsed.time_spent_seconds);
    if (offset != 0) {
        parsed.timestamp_offset = offset;
    }
    return parsed;
}

std::optional<ProjectInfo> parse_timestamp(std::span<const std::uint8_t> raw) {
    if (raw.size() < 16) {
        return std::nullopt;
    }
    for (std::size_t offset = 0; offset + 16 <= raw.size(); ++offset) {
        if (auto parsed = parse_timestamp_pair(raw.subspan(offset, 16), offset)) {
            return parsed;
        }
    }
    return std::nullopt;
}

std::optional<std::string> parse_version_info_tail(std::span<const std::uint8_t> raw) {
    if (raw.size() <= 5) {
        return std::nullopt;
    }
    const auto varint = read_varint(raw, 4, raw.size());
    if (!varint || varint->value == 0 || varint->value > raw.size() - varint->next) {
        return std::nullopt;
    }
    const auto start = varint->next;
    const auto length = static_cast<std::size_t>(varint->value);
    const auto text = decode_text(raw.subspan(start, length));
    if (text.rfind("FL Studio ", 0) == 0) {
        return text;
    }
    return std::nullopt;
}

std::vector<std::uint8_t> consume_version_info_tail(std::span<const std::uint8_t> blob, std::size_t pos, std::size_t end) {
    // Event 172: 4-byte value plus an uncounted UTF-16 version tail
    const auto varint = read_varint(blob, pos, end);
    if (!varint || varint->value > 512 || varint->value > end - varint->next) {
        return {};
    }
    // FL 26.1 writes a second 172 whose tail is empty
    if (varint->value == 0) {
        return varint->bytes;
    }
    const auto length = static_cast<std::size_t>(varint->value);
    if (length % 2 != 0) {
        return {};
    }
    const auto payload = blob.subspan(varint->next, length);
    const auto text = decode_text(payload);
    if (text.rfind("FL Studio ", 0) != 0) {
        return {};
    }
    std::vector<std::uint8_t> tail = varint->bytes;
    tail.insert(tail.end(), payload.begin(), payload.end());
    return tail;
}

std::variant<std::monostate, bool, std::int64_t, std::uint64_t, double, std::string> decode_event_value(
    Event& event,
    std::span<const std::uint8_t> raw,
    std::size_t text_limit) {
    const int id = event.id;
    if (id < WORD) {
        const auto value = read_u8(raw);
        if (contains(BOOL_EVENT_IDS, id)) {
            return static_cast<bool>(value);
        }
        return static_cast<std::uint64_t>(value);
    }
    if (id < DWORD) {
        if (contains(SIGNED_16_EVENT_IDS, id)) {
            return static_cast<std::int64_t>(read_i16(raw));
        }
        return static_cast<std::uint64_t>(read_u16(raw));
    }
    if (id < TEXT) {
        if (id == 140) {
            return read_f32(raw);
        }
        if (id == 172) {
            if (auto version = parse_version_info_tail(raw)) {
                event.text = *version;
            }
            return static_cast<std::uint64_t>(read_u32(raw));
        }
        if (contains(SIGNED_32_EVENT_IDS, id)) {
            return static_cast<std::int64_t>(read_i32(raw));
        }
        return static_cast<std::uint64_t>(read_u32(raw));
    }
    if (contains(TEXT_LIKE_IDS, id)) {
        const auto text = decode_text(raw, id == 199);
        event.text = text;
        return text;
    }
    const auto maybe_text = decode_text(raw);
    if (looks_like_text(maybe_text)) {
        event.text = truncate_text(maybe_text, text_limit);
        return event.text.value();
    }
    return std::monostate{};
}

bool lean_catalog_parse(const ParseOptions& options) {
    return !options.keep_events && !options.include_text_events && !options.include_embedded_strings;
}

std::string time_signature_label(std::uint8_t numerator, std::uint8_t denominator) {
    return std::to_string(std::max<std::uint8_t>(1, numerator)) + "/" + std::to_string(std::max<std::uint8_t>(1, denominator));
}

std::vector<std::string> collect_catalog_time_signatures(const std::vector<Event>& events) {
    constexpr std::uint32_t time_signature_marker_flag = 134217728u;
    struct Marker {
        std::uint32_t position_ticks = 0;
        std::uint8_t numerator = 4;
        std::uint8_t denominator = 4;
    };

    std::vector<Marker> markers;
    std::optional<std::size_t> pending_signature_marker;
    std::uint8_t numerator = 4;
    std::uint8_t denominator = 4;
    std::vector<bool> arrangement_has_start_marker;
    std::optional<std::size_t> current_arrangement;

    auto ensure_arrangement = [&]() -> std::size_t {
        if (!current_arrangement) {
            arrangement_has_start_marker.push_back(false);
            current_arrangement = arrangement_has_start_marker.size() - 1;
        }
        return *current_arrangement;
    };
    auto pending_marker = [&]() -> Marker* {
        if (!pending_signature_marker || *pending_signature_marker >= markers.size()) {
            return nullptr;
        }
        return &markers[*pending_signature_marker];
    };

    for (const auto& event : events) {
        if (event.id != 33 && event.id != 34 && event.id != 205) {
            pending_signature_marker.reset();
        }
        if (event.id == 17) {
            if (auto value = integer_value(event)) {
                numerator = static_cast<std::uint8_t>(std::clamp<std::int64_t>(*value, 1, 64));
            }
            continue;
        }
        if (event.id == 18) {
            if (auto value = integer_value(event)) {
                denominator = static_cast<std::uint8_t>(std::clamp<std::int64_t>(*value, 1, 64));
            }
            continue;
        }
        if (event.id == 99) {
            arrangement_has_start_marker.push_back(false);
            current_arrangement = arrangement_has_start_marker.size() - 1;
            continue;
        }
        if (event.id == 148) {
            if (auto value = integer_value(event)) {
                const auto arrangement_index = ensure_arrangement();
                auto raw = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *value));
                if (raw >= time_signature_marker_flag) {
                    raw -= time_signature_marker_flag;
                    if (raw == 0) {
                        arrangement_has_start_marker[arrangement_index] = true;
                    }
                    markers.push_back(Marker{raw, numerator, denominator});
                    pending_signature_marker = markers.size() - 1;
                }
            }
            continue;
        }
        if (event.id == 33) {
            if (auto value = integer_value(event)) {
                const auto value_numerator = static_cast<std::uint8_t>(std::clamp<std::int64_t>(*value, 1, 64));
                if (auto* marker = pending_marker()) {
                    marker->numerator = value_numerator;
                } else {
                    numerator = value_numerator;
                }
            }
            continue;
        }
        if (event.id == 34) {
            if (auto value = integer_value(event)) {
                const auto value_denominator = static_cast<std::uint8_t>(std::clamp<std::int64_t>(*value, 1, 64));
                if (auto* marker = pending_marker()) {
                    marker->denominator = value_denominator;
                } else {
                    denominator = value_denominator;
                }
            }
        }
    }

    if (markers.empty()) {
        return {"4/4"};
    }

    std::vector<std::string> signatures;
    signatures.reserve(markers.size() + 1);
    if (std::any_of(arrangement_has_start_marker.begin(), arrangement_has_start_marker.end(), [](bool has_start_marker) {
            return !has_start_marker;
        })) {
        signatures.push_back("4/4");
    }
    for (const auto& marker : markers) {
        const auto signature = time_signature_label(marker.numerator, marker.denominator);
        if (std::find(signatures.begin(), signatures.end(), signature) == signatures.end()) {
            signatures.push_back(signature);
        }
    }
    return signatures;
}

bool catalog_event_needs_decode(std::uint8_t id) {
    return id < TEXT || contains(TEXT_LIKE_IDS, id);
}

bool catalog_event_needs_raw(std::uint8_t id) {
    if (catalog_event_needs_decode(id)) {
        return true;
    }
    return id == 213 || id == 215 || id == 224 || id == 233;
}

std::vector<Note> parse_pattern_note_blob(std::span<const std::uint8_t> raw, bool include_note_names) {
    std::vector<Note> notes;
    notes.reserve(raw.size() / 24);
    for (std::size_t offset = 0; offset + 24 <= raw.size(); offset += 24) {
        const auto record = raw.subspan(offset, 24);
        const auto pitch = read_u16(record.subspan(12, 2));
        if (pitch > 131) {
            continue;
        }
        Note note;
        note.start_tick = read_u32(record.subspan(0, 4));
        note.flags = read_u16(record.subspan(4, 2));
        note.channel = read_u16(record.subspan(6, 2));
        note.duration_ticks = read_u32(record.subspan(8, 4));
        note.pitch = pitch;
        note.group = read_u16(record.subspan(14, 2));
        if (include_note_names) {
            note.note = midi_note_name(pitch);
        }
        // FL 21+ note tail, keep raw ranges for lossless FSC export
        note.fine_pitch = record[16];
        note.note_repeat = record[17];
        note.release = record[18];
        note.midi_channel = static_cast<std::uint8_t>(record[19] & 0x0F);
        note.pan = record[20];
        note.velocity = record[21];
        note.mod_x = record[22];
        note.mod_y = record[23];
        notes.push_back(std::move(note));
    }
    return notes;
}

std::map<std::uint16_t, std::string> collect_channel_names(const std::vector<Event>& events) {
    std::map<std::uint16_t, std::string> channels;
    std::optional<std::uint16_t> current_channel;
    for (const auto& event : events) {
        if (event.id == 64) {
            if (auto value = integer_value(event)) {
                current_channel = static_cast<std::uint16_t>(*value);
                channels.try_emplace(*current_channel, "Channel " + std::to_string(*current_channel + 1));
            }
            continue;
        }
        if (!current_channel) {
            continue;
        }
        if ((event.id == 192 || event.id == 201 || event.id == 203) && !string_value(event).empty()) {
            auto& existing = channels[*current_channel];
            if (existing.rfind("Channel ", 0) == 0 || event.id == 203) {
                existing = string_value(event);
            }
        }
    }
    return channels;
}


double correlation_score(const std::array<double, 12>& histogram, const std::array<double, 12>& profile, int root) {
    std::array<double, 12> rotated{};
    for (int index = 0; index < 12; ++index) {
        rotated[index] = profile[(index - root + 12) % 12];
    }
    const double hist_mean = std::accumulate(histogram.begin(), histogram.end(), 0.0) / 12.0;
    const double profile_mean = std::accumulate(rotated.begin(), rotated.end(), 0.0) / 12.0;
    double numerator = 0.0;
    double hist_denominator = 0.0;
    double profile_denominator = 0.0;
    for (int index = 0; index < 12; ++index) {
        const double hist_centered = histogram[index] - hist_mean;
        const double profile_centered = rotated[index] - profile_mean;
        numerator += hist_centered * profile_centered;
        hist_denominator += hist_centered * hist_centered;
        profile_denominator += profile_centered * profile_centered;
    }
    if (hist_denominator == 0.0 || profile_denominator == 0.0) {
        return 0.0;
    }
    return numerator / (std::sqrt(hist_denominator) * std::sqrt(profile_denominator));
}

void infer_key_signature(MidiPattern& pattern) {
    std::array<double, 12> histogram{};
    for (const auto& note : pattern.notes) {
        histogram[note.pitch % 12] += static_cast<double>(std::max<std::uint32_t>(1, note.duration_ticks)) * static_cast<double>(std::max<int>(1, note.velocity));
    }
    const auto active = std::count_if(histogram.begin(), histogram.end(), [](double value) { return value > 0.0; });
    if (active < 3) {
        return;
    }
    struct Candidate {
        double score = 0.0;
        int root = 0;
        std::string mode;
    };
    std::vector<Candidate> candidates;
    for (int root = 0; root < 12; ++root) {
        candidates.push_back({correlation_score(histogram, MAJOR_KEY_PROFILE, root), root, "major"});
        candidates.push_back({correlation_score(histogram, MINOR_KEY_PROFILE, root), root, "minor"});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& left, const Candidate& right) { return left.score > right.score; });
    const auto& best = candidates.front();
    const double second = candidates.size() > 1 ? candidates[1].score : 0.0;
    pattern.key_root = std::string(NOTE_NAMES[best.root]);
    pattern.key_mode = best.mode;
    pattern.key_signature = pattern.key_root + " " + pattern.key_mode;
    pattern.key_confidence = std::round(std::clamp((best.score - second) / 0.35, 0.0, 1.0) * 1000.0) / 1000.0;
}

std::vector<MidiPattern> collect_midi_patterns(const std::vector<Event>& events, const Header& header, const ParseOptions& options) {
    struct PatternWork {
        std::uint32_t id = 0;
        std::string name;
        std::uint32_t length_ticks = 0;
        std::optional<std::uint32_t> color;
        std::vector<Note> notes;
    };
    const std::uint16_t ppq = header.ppq ? header.ppq : 96;
    const auto channel_names = collect_channel_names(events);
    std::map<std::uint32_t, PatternWork> patterns;
    std::vector<std::uint32_t> order;
    std::optional<std::uint32_t> current_pattern;
    auto ensure_pattern = [&](std::uint32_t id) -> PatternWork& {
        if (!patterns.contains(id)) {
            patterns[id] = PatternWork{id, "Pattern " + std::to_string(id), 0, std::nullopt, {}};
            order.push_back(id);
        }
        return patterns[id];
    };

    for (const auto& event : events) {
        if (event.id == 65) {
            if (auto value = integer_value(event)) {
                current_pattern = static_cast<std::uint32_t>(*value);
                ensure_pattern(*current_pattern);
            }
            continue;
        }
        if (!current_pattern) {
            continue;
        }
        if (event.id == 193 && !string_value(event).empty()) {
            ensure_pattern(*current_pattern).name = string_value(event);
            continue;
        }
        if (event.id == 164) {
            if (auto value = integer_value(event)) {
                ensure_pattern(*current_pattern).length_ticks = static_cast<std::uint32_t>(std::max<std::int64_t>(0, *value));
            }
            continue;
        }
        if (event.id == 150) {
            if (auto value = integer_value(event)) {
                ensure_pattern(*current_pattern).color = static_cast<std::uint32_t>(*value);
            }
            continue;
        }
        if (event.id == 224 && !event.raw.empty()) {
            auto parsed = parse_pattern_note_blob(event.raw, options.include_note_names);
            auto& notes = ensure_pattern(*current_pattern).notes;
            notes.insert(notes.end(), parsed.begin(), parsed.end());
        }
    }

    std::vector<MidiPattern> result;
    for (const auto pattern_id : order) {
        auto& source = patterns[pattern_id];
        if (source.notes.empty()) {
            continue;
        }
        std::sort(source.notes.begin(), source.notes.end(), [](const Note& left, const Note& right) {
            if (left.start_tick != right.start_tick) {
                return left.start_tick < right.start_tick;
            }
            if (left.pitch != right.pitch) {
                return left.pitch < right.pitch;
            }
            return left.channel < right.channel;
        });
        MidiPattern pattern;
        pattern.pattern_id = source.id;
        pattern.pattern_name = source.name;
        pattern.notes = std::move(source.notes);
        pattern.note_count = pattern.notes.size();
        std::set<std::uint16_t> channel_ids;
        std::uint32_t duration_ticks = source.length_ticks;
        std::optional<std::uint16_t> pitch_min;
        std::optional<std::uint16_t> pitch_max;
        for (const auto& note : pattern.notes) {
            channel_ids.insert(note.channel);
            const auto note_end = static_cast<std::uint64_t>(note.start_tick) + std::max<std::uint32_t>(1, note.duration_ticks);
            duration_ticks = std::max(duration_ticks, static_cast<std::uint32_t>(std::min<std::uint64_t>(note_end, std::numeric_limits<std::uint32_t>::max())));
            pitch_min = pitch_min ? std::min(*pitch_min, note.pitch) : note.pitch;
            pitch_max = pitch_max ? std::max(*pitch_max, note.pitch) : note.pitch;
        }
        for (const auto channel : channel_ids) {
            const auto found = channel_names.find(channel);
            pattern.channels.push_back(ChannelInfo{channel, found != channel_names.end() ? found->second : "Channel " + std::to_string(channel + 1)});
        }
        pattern.channel_count = pattern.channels.size();
        pattern.duration_ticks = duration_ticks;
        pattern.duration_beats = std::round((static_cast<double>(duration_ticks) / static_cast<double>(ppq)) * 1000.0) / 1000.0;
        pattern.color = source.color;
        pattern.pitch_min = pitch_min;
        pattern.pitch_max = pitch_max;
        if (pitch_min && pitch_max) {
            pattern.pitch_span = static_cast<std::uint16_t>(*pitch_max - *pitch_min);
        }
        infer_key_signature(pattern);
        result.push_back(std::move(pattern));
    }
    return result;
}

std::optional<PluginInfo> parse_vst_plugin_data(const Event& event, const ParseOptions& options) {
    const auto raw = std::span<const std::uint8_t>(event.raw);
    if (raw.size() < 4) {
        return std::nullopt;
    }
    const auto plugin_type = read_u32(raw.subspan(0, 4));
    if (plugin_type != 8 && plugin_type != 10 && plugin_type != 12) {
        return std::nullopt;
    }
    PluginInfo info;
    info.event_index = event.index;
    info.offset_hex = offset_hex(event.offset);
    info.type = plugin_type;
    info.data_event_index = event.index;
    info.data_length = event.length;
    std::size_t pos = 4;
    while (pos < raw.size()) {
        if (pos + 12 > raw.size()) {
            return std::nullopt;
        }
        const auto sub_id = read_u32(raw.subspan(pos, 4));
        pos += 4;
        const auto size = read_u64(raw.subspan(pos, 8));
        pos += 8;
        if (size > raw.size() - pos) {
            return std::nullopt;
        }
        const auto chunk = raw.subspan(pos, static_cast<std::size_t>(size));
        pos += static_cast<std::size_t>(size);
        if (!options.include_plugin_details) {
            if (sub_id == 54 || sub_id == 55 || sub_id == 56) {
                const auto field = sub_id == 54 ? std::string("name") : (sub_id == 55 ? std::string("plugin_path") : std::string("vendor"));
                auto cleaned = clean_vst_string(decode_text(chunk), field).first;
                if (sub_id == 54) {
                    info.name = cleaned;
                } else if (sub_id == 55) {
                    info.plugin_path = cleaned;
                } else {
                    info.vendor = cleaned;
                }
            }
            continue;
        }
        const auto name = vst_subevent_name(sub_id);
        PluginSubeventInfo subevent;
        subevent.id = sub_id;
        subevent.name = name;
        subevent.length = size;
        subevent.sha256 = sha256_hex(chunk);
        if (name == "fourcc") {
            const auto value = decode_text(chunk);
            subevent.value = value;
            info.fourcc = value;
        } else if (name == "guid") {
            const auto hex = hex_encode(chunk);
            subevent.hex = hex;
            info.guid_hex = hex;
        } else if (name == "name" || name == "plugin_path" || name == "vendor") {
            auto [cleaned, raw_value] = clean_vst_string(decode_text(chunk), name);
            subevent.value = cleaned;
            subevent.raw_value = raw_value;
            if (name == "name") {
                info.name = cleaned;
            } else if (name == "plugin_path") {
                info.plugin_path = cleaned;
            } else {
                info.vendor = cleaned;
            }
        } else if (name == "state") {
            subevent.embedded_strings = extract_printable_strings(chunk, 4, 25);
            for (auto& value : subevent.embedded_strings) {
                value = truncate_text(value, 1200);
            }
            info.state_length = size;
            info.state_sha256 = subevent.sha256;
            info.state_strings = subevent.embedded_strings;
            for (const auto& value : subevent.embedded_strings) {
                if (auto xml = parse_xml_text(value)) {
                    info.state_xml = std::move(xml);
                    break;
                }
            }
        } else if (name == "midi" && chunk.size() >= 12) {
            subevent.midi_input = read_i32(chunk.subspan(0, 4));
            subevent.midi_output = read_i32(chunk.subspan(4, 4));
            subevent.midi_pitch_bend_range = read_u32(chunk.subspan(8, 4));
        } else if (name == "flags" && chunk.size() >= 17) {
            subevent.flags_raw = read_u32(chunk.subspan(9, 4));
            subevent.flags2_raw = read_u32(chunk.subspan(13, 4));
        }
        info.subevents.push_back(std::move(subevent));
    }
    if (!info.name.empty() || !info.plugin_path.empty() || !info.vendor.empty() || !info.fourcc.empty() || !info.subevents.empty()) {
        return info;
    }
    return std::nullopt;
}

std::vector<PluginInfo> collect_plugins(const std::vector<Event>& events, const ParseOptions& options) {
    std::vector<PluginInfo> plugins;
    std::optional<std::size_t> current;
    auto ensure_current = [&](const Event& event) -> PluginInfo& {
        if (!current) {
            PluginInfo plugin;
            plugin.event_index = event.index;
            plugin.offset_hex = offset_hex(event.offset);
            plugins.push_back(std::move(plugin));
            current = plugins.size() - 1;
        }
        return plugins[*current];
    };

    for (const auto& event : events) {
        if (event.id == 201) {
            PluginInfo plugin;
            plugin.event_index = event.index;
            plugin.offset_hex = offset_hex(event.offset);
            plugin.internal_name = string_value(event);
            plugins.push_back(std::move(plugin));
            current = plugins.size() - 1;
            continue;
        }
        if (event.id == 203) {
            if (current) {
                plugins[*current].display_name = string_value(event);
            }
            continue;
        }
        if (event.id == 212) {
            ensure_current(event);
            continue;
        }
        if (event.id == 213) {
            auto parsed = parse_vst_plugin_data(event, options);
            if (!parsed) {
                continue;
            }
            auto& plugin = ensure_current(event);
            plugin.type = parsed->type;
            plugin.data_event_index = parsed->data_event_index;
            plugin.data_length = parsed->data_length;
            if (!parsed->name.empty()) {
                plugin.name = parsed->name;
            }
            if (!parsed->plugin_path.empty()) {
                plugin.plugin_path = parsed->plugin_path;
            }
            if (!parsed->vendor.empty()) {
                plugin.vendor = parsed->vendor;
            }
            if (!parsed->fourcc.empty()) {
                plugin.fourcc = parsed->fourcc;
            }
            if (!parsed->guid_hex.empty()) {
                plugin.guid_hex = parsed->guid_hex;
            }
            if (parsed->state_length) {
                plugin.state_length = parsed->state_length;
                plugin.state_sha256 = parsed->state_sha256;
                plugin.state_strings = std::move(parsed->state_strings);
                plugin.state_xml = std::move(parsed->state_xml);
            }
            plugin.subevents = std::move(parsed->subevents);
        }
    }

    std::vector<PluginInfo> useful;
    for (auto& plugin : plugins) {
        const bool has_vst_identity = !plugin.name.empty() || !plugin.plugin_path.empty() || !plugin.vendor.empty() || !plugin.fourcc.empty();
        const bool has_native_identity = !plugin.internal_name.empty();
        if (has_vst_identity || has_native_identity) {
            useful.push_back(std::move(plugin));
        }
    }
    return useful;
}

ProjectInfo extract_project(const std::vector<Event>& events) {
    ProjectInfo project;
    std::map<int, const Event*> first_by_id;
    for (const auto& event : events) {
        first_by_id.try_emplace(event.id, &event);
    }
    auto copy_text = [&](int id, std::string& target) {
        if (auto found = first_by_id.find(id); found != first_by_id.end()) {
            target = string_value(*found->second);
        }
    };
    copy_text(194, project.title);
    copy_text(195, project.comments);
    copy_text(197, project.url);
    copy_text(199, project.fl_version);
    copy_text(200, project.licensee_encoded);
    copy_text(202, project.data_path);
    copy_text(206, project.genre);
    copy_text(207, project.artists);
    if (!project.licensee_encoded.empty()) {
        project.licensee_decoded = decode_licensee(project.licensee_encoded);
    }
    if (auto found = first_by_id.find(9); found != first_by_id.end()) {
        project.loop_active = bool_value(*found->second);
    }
    if (auto found = first_by_id.find(10); found != first_by_id.end()) {
        project.show_info_on_open = bool_value(*found->second);
    }
    if (auto found = first_by_id.find(28); found != first_by_id.end()) {
        project.licensed = bool_value(*found->second);
    }
    if (auto found = first_by_id.find(80); found != first_by_id.end()) {
        project.main_pitch_cents = integer_value(*found->second);
    }
    if (auto found = first_by_id.find(146); found != first_by_id.end()) {
        project.current_group_id = integer_value(*found->second);
    }
    if (auto found = first_by_id.find(159); found != first_by_id.end()) {
        if (auto value = integer_value(*found->second)) {
            project.fl_build = static_cast<std::uint32_t>(*value);
        }
    }

    std::vector<double> candidates;
    for (const auto& event : events) {
        if (event.id == 156) {
            if (auto value = numeric_value(event)) {
                candidates.push_back(*value / 1000.0);
                candidates.push_back(*value);
            }
            if (event.raw.size() >= 4) {
                candidates.push_back(read_f32(event.raw));
            }
        }
    }
    if (auto coarse = first_by_id.find(66); coarse != first_by_id.end()) {
        if (auto coarse_value = numeric_value(*coarse->second)) {
            double fine = 0.0;
            if (auto fine_event = first_by_id.find(93); fine_event != first_by_id.end()) {
                if (auto fine_value = numeric_value(*fine_event->second)) {
                    fine = *fine_value / 1000.0;
                }
            }
            candidates.push_back(*coarse_value + fine);
            candidates.push_back(*coarse_value);
        }
    }
    for (const auto candidate : candidates) {
        if (candidate >= 10.0 && candidate <= 999.0) {
            project.tempo_bpm = candidate;
            break;
        }
    }
    for (const auto& event : events) {
        if (event.id == 237) {
            if (auto timestamp = parse_timestamp(event.raw)) {
                project.created_on = timestamp->created_on;
                project.created_on_delphi_days = timestamp->created_on_delphi_days;
                project.time_spent_seconds = timestamp->time_spent_seconds;
                project.time_spent = timestamp->time_spent;
                project.timestamp_offset = timestamp->timestamp_offset;
                break;
            }
        }
    }
    return project;
}

Paths collect_paths(const std::vector<Event>& events, const std::vector<PluginInfo>& plugins) {
    Paths paths;
    for (const auto& event : events) {
        const auto value = string_value(event);
        if (value.empty()) {
            continue;
        }
        if (event.id == 202) {
            paths.project_data_paths.push_back(value);
        } else if (event.id == 196) {
            paths.sample_paths.push_back(value);
        }
    }
    for (const auto& plugin : plugins) {
        if (!plugin.plugin_path.empty()) {
            paths.plugin_paths.push_back(plugin.plugin_path);
        }
    }
    paths.sample_paths = unique_preserve(paths.sample_paths);
    paths.plugin_paths = unique_preserve(paths.plugin_paths);
    paths.project_data_paths = unique_preserve(paths.project_data_paths);
    return paths;
}

std::vector<TextEventInfo> collect_text_events(const std::vector<Event>& events, std::size_t text_limit) {
    std::vector<TextEventInfo> result;
    for (const auto& event : events) {
        const auto text = event.text.value_or(string_value(event));
        if (text.empty() || !looks_like_text(text)) {
            continue;
        }
        result.push_back(TextEventInfo{event.index, offset_hex(event.offset), event.id, event.name, truncate_text(text, text_limit)});
    }
    return result;
}

std::vector<EmbeddedStringInfo> collect_embedded_strings(const std::vector<Event>& events, std::size_t text_limit) {
    std::vector<EmbeddedStringInfo> result;
    for (const auto& event : events) {
        if (event.kind != "data" && event.kind != "text_or_data") {
            continue;
        }
        for (auto text : extract_printable_strings(event.raw, 4, 20)) {
            result.push_back(EmbeddedStringInfo{event.index, offset_hex(event.offset), event.id, event.name, truncate_text(text, text_limit)});
            if (result.size() >= 240) {
                return result;
            }
        }
    }
    return result;
}

}  // namespace

Metadata parse_file(const std::filesystem::path& path, const ParseOptions& options) {
    const auto blob = read_binary_file(path);
    if (blob.size() < 22) {
        throw std::runtime_error("file is too small to be an FLP");
    }
    if (!(blob[0] == 'F' && blob[1] == 'L' && blob[2] == 'h' && blob[3] == 'd')) {
        throw std::runtime_error("missing FLhd header");
    }
    Metadata metadata;
    metadata.path = path;
    metadata.size = blob.size();
    metadata.sha256 = sha256_hex(blob);

    const auto all = std::span<const std::uint8_t>(blob);
    const auto header_size = read_u32(all.subspan(4, 4));
    const std::size_t header_start = 8;
    const std::size_t header_end = header_start + header_size;
    if (header_size < 6 || header_end + 8 > blob.size()) {
        throw std::runtime_error("unexpected FLhd size " + std::to_string(header_size));
    }
    metadata.header.format = read_i16(all.subspan(header_start, 2));
    metadata.header.channel_count = read_u16(all.subspan(header_start + 2, 2));
    metadata.header.ppq = read_u16(all.subspan(header_start + 4, 2));
    if (!(blob[header_end] == 'F' && blob[header_end + 1] == 'L' && blob[header_end + 2] == 'd' && blob[header_end + 3] == 't')) {
        throw std::runtime_error("missing FLdt data chunk");
    }
    metadata.data_chunk.declared_size = read_u32(all.subspan(header_end + 4, 4));
    metadata.data_chunk.offset = header_end + 8;
    std::size_t data_end = blob.size();
    if (metadata.data_chunk.declared_size > blob.size() - metadata.data_chunk.offset) {
        metadata.data_chunk.warnings.push_back("FLdt chunk declares more bytes than the file contains; parsed available bytes");
    } else {
        data_end = metadata.data_chunk.offset + metadata.data_chunk.declared_size;
    }

    std::size_t pos = metadata.data_chunk.offset;
    const bool need_event_labels = options.include_event_labels
        && (options.keep_events || options.include_text_events || options.include_embedded_strings);
    const bool lean_catalog = lean_catalog_parse(options);
    std::array<std::size_t, 256> event_counts{};
    metadata.events.reserve(std::min<std::size_t>((data_end - metadata.data_chunk.offset) / 8, 200000));
    while (pos < data_end) {
        const std::size_t event_offset = pos;
        Event event;
        event.index = metadata.events.size();
        event.offset = event_offset;
        event.id = blob[pos++];
        if (need_event_labels) {
            event.name = event_name(event.id);
            event.kind = event_kind(event.id);
        }

        if (event.id < WORD) {
            event.length = 1;
        } else if (event.id < DWORD) {
            event.length = 2;
        } else if (event.id < TEXT) {
            event.length = 4;
        } else {
            const auto varint = read_varint(all, pos, data_end);
            if (!varint) {
                metadata.data_chunk.warnings.push_back("unterminated varint at " + offset_hex(event_offset));
                break;
            }
            event.length = varint->value;
            pos = varint->next;
        }

        const auto payload_start = pos;
        std::size_t payload_end = pos;
        if (event.length > data_end - pos) {
            metadata.data_chunk.warnings.push_back("event at " + offset_hex(event_offset) + " overruns FLdt chunk; parsed partial event");
            payload_end = data_end;
            pos = data_end;
        } else {
            payload_end = pos + static_cast<std::size_t>(event.length);
            pos = payload_end;
            if (event.id == 172) {
                auto tail = consume_version_info_tail(all, pos, data_end);
                if (!tail.empty()) {
                    payload_end += tail.size();
                    event.length += tail.size();
                    pos += tail.size();
                }
            }
        }
        const auto raw = all.subspan(payload_start, payload_end - payload_start);
        // Lean scans retain only blobs needed by catalog projection
        const bool keep_raw = !lean_catalog || catalog_event_needs_raw(event.id);
        if (keep_raw) {
            event.raw.assign(raw.begin(), raw.end());
        }
        if (!lean_catalog || catalog_event_needs_decode(event.id)) {
            event.value = decode_event_value(event, raw, options.text_limit);
        }
        ++event_counts[event.id];
        metadata.events.push_back(std::move(event));
    }
    metadata.data_chunk.parsed_size = pos - metadata.data_chunk.offset;
    metadata.data_chunk.event_count = metadata.events.size();
    for (std::size_t id = 0; id < event_counts.size(); ++id) {
        if (event_counts[id] != 0) {
            metadata.event_counts[static_cast<std::uint8_t>(id)] = event_counts[id];
        }
    }
    metadata.project = extract_project(metadata.events);
    metadata.project.time_signatures = collect_catalog_time_signatures(metadata.events);
    metadata.midi_patterns = collect_midi_patterns(metadata.events, metadata.header, options);
    if (options.include_catalog_records) {
        metadata.plugins = collect_plugins(metadata.events, options);
        metadata.paths = collect_paths(metadata.events, metadata.plugins);
        metadata.sample_usages = extract_catalog_sample_usages(metadata);
    }
    if (options.include_text_events) {
        metadata.text_events = collect_text_events(metadata.events, options.text_limit);
    }
    if (options.include_embedded_strings) {
        metadata.embedded_strings = collect_embedded_strings(metadata.events, options.text_limit);
    }
    if (!options.keep_events) {
        metadata.events.clear();
    }
    return metadata;
}

std::string to_summary(const Metadata& metadata) {
    std::ostringstream output;
    output << "File: " << narrow_path(metadata.path) << "\n";
    output << "FLP: " << (metadata.project.fl_version.empty() ? "unknown version" : metadata.project.fl_version)
           << " (build " << (metadata.project.fl_build ? std::to_string(*metadata.project.fl_build) : std::string("unknown")) << "); "
           << metadata.header.channel_count << " channels; PPQ " << metadata.header.ppq << "\n";
    if (!metadata.project.title.empty()) {
        output << "Title: " << metadata.project.title << "\n";
    }
    if (!metadata.project.comments.empty()) {
        output << "Comments: " << metadata.project.comments << "\n";
    }
    if (metadata.project.tempo_bpm) {
        output << "Tempo: " << *metadata.project.tempo_bpm << " BPM\n";
    }
    output << "Events: " << metadata.data_chunk.event_count << "; unique IDs: " << metadata.event_counts.size() << "\n";
    output << "Plugins: " << metadata.plugins.size() << "\n";
    for (const auto& plugin : metadata.plugins) {
        const auto label = !plugin.name.empty() ? plugin.name : (!plugin.display_name.empty() ? plugin.display_name : plugin.internal_name);
        output << "  - " << label;
        if (!plugin.vendor.empty()) {
            output << " (" << plugin.vendor << ")";
        }
        output << "\n";
    }
    output << "Sample paths: " << metadata.paths.sample_paths.size() << "\n";
    for (const auto& sample : metadata.paths.sample_paths) {
        output << "  - " << sample << "\n";
    }
    output << "MIDI patterns: " << metadata.midi_patterns.size() << "\n";
    for (const auto& pattern : metadata.midi_patterns) {
        output << "  - " << pattern.pattern_name << ": " << pattern.note_count << " notes, " << pattern.channel_count
               << " channels, " << pattern.duration_beats << " beats, " << pattern.key_signature;
        if (pattern.key_signature != "Unknown") {
            output << " " << std::fixed << std::setprecision(3) << pattern.key_confidence;
        }
        output << "\n";
    }
    return output.str();
}

std::string to_json(const Metadata& metadata, bool include_notes) {
    std::ostringstream output;
    auto append_double = [&](double value) {
        const auto old_precision = output.precision();
        output << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
        output.precision(old_precision);
    };
    auto append_optional_double = [&](const std::optional<double>& value) {
        if (value) {
            append_double(*value);
        } else {
            output << "null";
        }
    };
    auto append_optional_u32 = [&](const std::optional<std::uint32_t>& value) {
        if (value) {
            output << *value;
        } else {
            output << "null";
        }
    };
    auto append_string_array = [&](const std::vector<std::string>& values) {
        output << "[";
        for (std::size_t index = 0; index < values.size(); ++index) {
            if (index) {
                output << ", ";
            }
            output << quote(values[index]);
        }
        output << "]";
    };
    auto append_xml = [&](const std::optional<XmlSummary>& xml) {
        if (!xml) {
            output << "null";
            return;
        }
        output << "{\"root\": " << quote(xml->root) << ", \"attributes\": {";
        for (std::size_t index = 0; index < xml->attributes.size(); ++index) {
            if (index) {
                output << ", ";
            }
            output << quote(xml->attributes[index].first) << ": " << quote(xml->attributes[index].second);
        }
        output << "}}";
    };
    output << "{\n";
    output << "  \"file\": {\"path\": " << quote(narrow_path(metadata.path)) << ", \"size\": " << metadata.size << ", \"sha256\": " << quote(metadata.sha256) << "},\n";
    output << "  \"header\": {\"format\": " << metadata.header.format << ", \"channel_count\": " << metadata.header.channel_count << ", \"ppq\": " << metadata.header.ppq << "},\n";
    output << "  \"data_chunk\": {\"declared_size\": " << metadata.data_chunk.declared_size << ", \"parsed_size\": " << metadata.data_chunk.parsed_size << ", \"event_count\": " << metadata.data_chunk.event_count << ", \"warnings\": ";
    append_string_array(metadata.data_chunk.warnings);
    output << "},\n";
    output << "  \"project\": {\"fl_version\": " << quote(metadata.project.fl_version)
           << ", \"fl_build\": ";
    append_optional_u32(metadata.project.fl_build);
    output << ", \"title\": " << quote(metadata.project.title)
           << ", \"comments\": " << quote(metadata.project.comments)
           << ", \"url\": " << quote(metadata.project.url)
           << ", \"genre\": " << quote(metadata.project.genre)
           << ", \"artists\": " << quote(metadata.project.artists)
           << ", \"data_path\": " << quote(metadata.project.data_path)
           << ", \"licensee_encoded\": " << quote(metadata.project.licensee_encoded)
           << ", \"licensee_decoded\": " << quote(metadata.project.licensee_decoded)
           << ", \"tempo_bpm\": ";
    append_optional_double(metadata.project.tempo_bpm);
    output << ", \"created_on\": " << quote(metadata.project.created_on) << ", \"time_spent_seconds\": ";
    append_optional_double(metadata.project.time_spent_seconds);
    output << ", \"time_spent\": " << quote(metadata.project.time_spent);
    output << "},\n";
    output << "  \"paths\": {\"sample_paths\": ";
    append_string_array(metadata.paths.sample_paths);
    output << ", \"plugin_paths\": ";
    append_string_array(metadata.paths.plugin_paths);
    output << ", \"project_data_paths\": ";
    append_string_array(metadata.paths.project_data_paths);
    output << "},\n";
    output << "  \"plugins\": [";
    for (std::size_t index = 0; index < metadata.plugins.size(); ++index) {
        const auto& plugin = metadata.plugins[index];
        if (index) {
            output << ", ";
        }
        output << "{\"event_index\": " << plugin.event_index
               << ", \"offset_hex\": " << quote(plugin.offset_hex)
               << ", \"type\": " << plugin.type
               << ", \"internal_name\": " << quote(plugin.internal_name)
               << ", \"display_name\": " << quote(plugin.display_name)
               << ", \"name\": " << quote(plugin.name.empty() ? plugin.display_name : plugin.name)
               << ", \"plugin_path\": " << quote(plugin.plugin_path)
               << ", \"vendor\": " << quote(plugin.vendor)
               << ", \"fourcc\": " << quote(plugin.fourcc)
               << ", \"guid_hex\": " << quote(plugin.guid_hex)
               << ", \"data_event_index\": " << plugin.data_event_index
               << ", \"data_length\": " << plugin.data_length
               << ", \"state_length\": " << plugin.state_length
               << ", \"state_sha256\": " << quote(plugin.state_sha256)
               << ", \"state_strings\": ";
        append_string_array(plugin.state_strings);
        output << ", \"state_xml\": ";
        append_xml(plugin.state_xml);
        output << ", \"subevents\": [";
        for (std::size_t subevent_index = 0; subevent_index < plugin.subevents.size(); ++subevent_index) {
            const auto& subevent = plugin.subevents[subevent_index];
            if (subevent_index) {
                output << ", ";
            }
            output << "{\"id\": " << subevent.id
                   << ", \"name\": " << quote(subevent.name)
                   << ", \"length\": " << subevent.length
                   << ", \"sha256\": " << quote(subevent.sha256);
            if (!subevent.value.empty()) {
                output << ", \"value\": " << quote(subevent.value);
            }
            if (!subevent.raw_value.empty()) {
                output << ", \"raw_value\": " << quote(subevent.raw_value);
            }
            if (!subevent.hex.empty()) {
                output << ", \"hex\": " << quote(subevent.hex);
            }
            if (!subevent.embedded_strings.empty()) {
                output << ", \"embedded_strings\": ";
                append_string_array(subevent.embedded_strings);
            }
            if (subevent.midi_input || subevent.midi_output || subevent.midi_pitch_bend_range) {
                output << ", \"midi\": {\"input\": " << subevent.midi_input.value_or(0)
                       << ", \"output\": " << subevent.midi_output.value_or(0)
                       << ", \"pitch_bend_range\": " << subevent.midi_pitch_bend_range.value_or(0)
                       << "}";
            }
            if (subevent.flags_raw || subevent.flags2_raw) {
                output << ", \"flags_raw\": " << subevent.flags_raw.value_or(0)
                       << ", \"flags2_raw\": " << subevent.flags2_raw.value_or(0);
            }
            output << "}";
        }
        output << "]}";
    }
    output << "],\n";
    output << "  \"midi_patterns\": [\n";
    for (std::size_t index = 0; index < metadata.midi_patterns.size(); ++index) {
        const auto& pattern = metadata.midi_patterns[index];
        output << "    {\"pattern_id\": " << pattern.pattern_id << ", \"pattern_name\": " << quote(pattern.pattern_name) << ", \"note_count\": " << pattern.note_count
               << ", \"channel_count\": " << pattern.channel_count << ", \"duration_ticks\": " << pattern.duration_ticks << ", \"duration_beats\": ";
        append_double(pattern.duration_beats);
        output << ", \"key_signature\": " << quote(pattern.key_signature);
        if (include_notes) {
            output << ", \"notes\": [";
            for (std::size_t note_index = 0; note_index < pattern.notes.size(); ++note_index) {
                const auto& note = pattern.notes[note_index];
                if (note_index) {
                    output << ", ";
                }
                output << "{\"start_tick\": " << note.start_tick
                       << ", \"duration_ticks\": " << note.duration_ticks
                       << ", \"pitch\": " << note.pitch
                       << ", \"channel\": " << note.channel
                       << ", \"group\": " << note.group
                       << ", \"fine_pitch\": " << static_cast<int>(note.fine_pitch)
                       << ", \"note_repeat\": " << static_cast<int>(note.note_repeat)
                       << ", \"release\": " << static_cast<int>(note.release)
                       << ", \"midi_channel\": " << static_cast<int>(note.midi_channel)
                       << ", \"pan\": " << static_cast<int>(note.pan)
                       << ", \"velocity\": " << static_cast<int>(note.velocity)
                       << ", \"mod_x\": " << static_cast<int>(note.mod_x)
                       << ", \"mod_y\": " << static_cast<int>(note.mod_y)
                       << "}";
            }
            output << "]";
        }
        output << "}" << (index + 1 < metadata.midi_patterns.size() ? "," : "") << "\n";
    }
    output << "  ],\n";
    output << "  \"text_events\": [";
    for (std::size_t index = 0; index < metadata.text_events.size(); ++index) {
        const auto& event = metadata.text_events[index];
        if (index) {
            output << ", ";
        }
        output << "{\"event_index\": " << event.event_index
               << ", \"offset_hex\": " << quote(event.offset_hex)
               << ", \"id\": " << static_cast<int>(event.id)
               << ", \"name\": " << quote(event.name)
               << ", \"text\": " << quote(event.text)
               << "}";
    }
    output << "],\n";
    output << "  \"embedded_strings\": [";
    for (std::size_t index = 0; index < metadata.embedded_strings.size(); ++index) {
        const auto& item = metadata.embedded_strings[index];
        if (index) {
            output << ", ";
        }
        output << "{\"event_index\": " << item.event_index
               << ", \"offset_hex\": " << quote(item.offset_hex)
               << ", \"id\": " << static_cast<int>(item.id)
               << ", \"name\": " << quote(item.name)
               << ", \"text\": " << quote(item.text)
               << "}";
    }
    output << "],\n";
    output << "  \"event_summary\": {\"unique_event_ids\": " << metadata.event_counts.size() << ", \"by_id\": [";
    std::size_t event_index = 0;
    for (const auto& [id, count] : metadata.event_counts) {
        if (event_index++) {
            output << ", ";
        }
        output << "{\"id\": " << static_cast<int>(id)
               << ", \"name\": " << quote(event_name(id))
               << ", \"count\": " << count
               << "}";
    }
    output << "]}\n";
    output << "}\n";
    return output.str();
}

}  // namespace session_atlas::flp
