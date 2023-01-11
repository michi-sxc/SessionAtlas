#include "catalog_builder.h"

#include "flp_parser.h"
#include "flp_utils.h"
#include "json_writer.h"
#include "midi_similarity.h"
#include "text_encoding.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace session_atlas::catalog {
namespace {

// Uses the offset in force on the file's own date. FileTimeToLocalFileTime applies today's offset
// to every date, which moves all stored times by an hour at each clock change.
std::string local_filetime_iso(const FILETIME& file_time) {
    SYSTEMTIME utc_time{};
    SYSTEMTIME system_time{};
    if (!FileTimeToSystemTime(&file_time, &utc_time) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc_time, &system_time)) {
        return {};
    }
    std::ostringstream output;
    output << std::setw(4) << std::setfill('0') << system_time.wYear << "-"
           << std::setw(2) << system_time.wMonth << "-"
           << std::setw(2) << system_time.wDay << " "
           << std::setw(2) << system_time.wHour << ":"
           << std::setw(2) << system_time.wMinute << ":"
           << std::setw(2) << system_time.wSecond << std::setfill(' ');
    return output.str();
}

bool is_reasonable_label(const std::string& value) {
    if (value.size() < 2 || value.find('\0') != std::string::npos) {
        return false;
    }
    std::size_t printable = 0;
    bool has_alnum = false;
    for (const unsigned char ch : value) {
        if (std::isprint(ch) || ch == '\t' || ch == '\r' || ch == '\n') {
            ++printable;
        }
        if (std::isalnum(ch)) {
            has_alnum = true;
        }
    }
    return has_alnum && static_cast<double>(printable) / static_cast<double>(value.size()) >= 0.95;
}

std::string normalize_for_key(const std::string& value) {
    std::string normalized;
    bool pending_space = false;
    for (const unsigned char ch : value) {
        if (std::isalnum(ch)) {
            if (pending_space && !normalized.empty()) {
                normalized.push_back(' ');
            }
            normalized.push_back(static_cast<char>(std::tolower(ch)));
            pending_space = false;
        } else {
            pending_space = true;
        }
    }
    return normalized;
}

std::string compact_whitespace(const std::string& value) {
    std::string result;
    bool pending_space = false;
    for (const unsigned char ch : value) {
        if (std::isspace(ch)) {
            pending_space = true;
        } else {
            if (pending_space && !result.empty()) {
                result.push_back(' ');
            }
            result.push_back(static_cast<char>(ch));
            pending_space = false;
        }
    }
    while (!result.empty() && (result.back() == ' ' || result.back() == '-' || result.back() == '_' || result.back() == '(' || result.back() == ')' || result.back() == '[' || result.back() == ']')) {
        result.pop_back();
    }
    return result;
}

std::string collapse_whitespace(const std::string& value) {
    std::string result;
    bool pending_space = false;
    for (const unsigned char ch : value) {
        if (std::isspace(ch)) {
            pending_space = true;
        } else {
            if (pending_space && !result.empty()) {
                result.push_back(' ');
            }
            result.push_back(static_cast<char>(ch));
            pending_space = false;
        }
    }
    return result;
}

std::string trim_family_edges(std::string value) {
    const auto is_edge = [](char ch) {
        return ch == ' ' || ch == '-' || ch == '_' || ch == '(' || ch == ')' || ch == '[' || ch == ']';
    };
    while (!value.empty() && is_edge(value.front())) {
        value.erase(value.begin());
    }
    while (!value.empty() && is_edge(value.back())) {
        value.pop_back();
    }
    return value;
}

bool regex_cleanup(std::string& value, const std::regex& pattern) {
    const auto updated = std::regex_replace(value, pattern, std::string{});
    if (updated != value) {
        value = compact_whitespace(updated);
        return true;
    }
    return false;
}

const std::vector<std::regex>& fl_backup_patterns() {
    static const std::vector<std::regex> patterns{
        std::regex(R"re(\s*\((overwritten|autosaved|auto saved)\s+at\s+[^)]*\)\s*([\s\-_]*\d+)?$)re", std::regex_constants::icase),
        std::regex(R"re([\s\-_]+(overwritten|autosaved|auto saved)\s+at\s+[a-z0-9:._ -]+([\s\-_]*\d+)?$)re", std::regex_constants::icase),
        std::regex(R"re(\s*\((backup|bak|autosave|auto save|recovered|recovery|copy)([^)]*)\)\s*([\s\-_]*\d+)?$)re", std::regex_constants::icase),
    };
    return patterns;
}

const std::vector<std::regex>& cleanup_patterns() {
    static const std::vector<std::regex> patterns{
        std::regex(R"re([\s\-_()]+(20\d{2}[-_. ]?\d{2}[-_. ]?\d{2})([-_. ]?\d{1,2}[-_. ]?\d{2}([-_. ]?\d{2})?)?$)re", std::regex_constants::icase),
        std::regex(R"re([\s\-_()]+(\d{8})([-_. ]?\d{1,2}[-_. ]?\d{2}([-_. ]?\d{2})?)?$)re", std::regex_constants::icase),
        std::regex(R"re([\s\-_()]+(\d{1,2}[-_.]\d{1,2}[-_.]\d{2,4})([-_. ]?\d{1,2}[-_.]\d{2})?$)re", std::regex_constants::icase),
        std::regex(R"re([\s\-_()]+(v(er(sion)?)?|rev(ision)?|r)[\s\-_]*\d+[a-z]?$)re", std::regex_constants::icase),
        std::regex(R"re([\s\-_()]+(backup|bak|copy|autosave|auto save|recovered|recovery)[\s\-_]*\d*$)re", std::regex_constants::icase),
        std::regex(R"re([\s\-_()]*direct\s*copy[\s\-_]*\d*$)re", std::regex_constants::icase),
        std::regex(R"re([\s\-_()]+edited[\s\-_]*\d*$)re", std::regex_constants::icase),
        std::regex(R"re([\s\-_()]+(old|new|final|final mix|finalmix|master|mixdown)[\s\-_]*\d*$)re", std::regex_constants::icase),
        std::regex(R"re([\s\-_()]+(\(\d+\)|copy\s*\d+)$)re", std::regex_constants::icase),
    };
    return patterns;
}

const std::regex& backup_index_pattern() {
    static const std::regex pattern(R"re([\s\-_()]+(copy[\s\-_]*)?\d{1,4}$)re", std::regex_constants::icase);
    return pattern;
}

std::string family_name(const flp::Metadata& metadata) {
    const bool use_title = is_reasonable_label(metadata.project.title);
    std::string name = use_title ? metadata.project.title : flp::narrow_path(metadata.path.stem());
    const std::string raw_name = name;
    std::replace(name.begin(), name.end(), '_', ' ');
    std::replace(name.begin(), name.end(), '.', ' ');
    name = collapse_whitespace(name);

    bool backup_context = false;
    for (const auto& part : metadata.path) {
        const auto normalized = normalize_for_key(flp::narrow_path(part));
        if (normalized.find("backup") != std::string::npos || normalized.find("autosave") != std::string::npos ||
            normalized.find("auto save") != std::string::npos || normalized.find("recovery") != std::string::npos ||
            normalized.find("recovered") != std::string::npos) {
            backup_context = true;
            break;
        }
    }

    bool had_backup_suffix = false;
    bool changed = true;
    // Strip repeatedly: FL backup suffixes can be stacked
    while (changed) {
        changed = false;
        for (const auto& pattern : fl_backup_patterns()) {
            if (regex_cleanup(name, pattern)) {
                had_backup_suffix = true;
                changed = true;
            }
        }
    }

    changed = true;
    while (changed) {
        changed = false;
        for (const auto& pattern : cleanup_patterns()) {
            changed = regex_cleanup(name, pattern) || changed;
        }
        if (backup_context || had_backup_suffix) {
            changed = regex_cleanup(name, backup_index_pattern()) || changed;
        }
    }

    name = trim_family_edges(compact_whitespace(name));
    if (name.empty()) {
        name = trim_family_edges(compact_whitespace(raw_name.empty() ? flp::narrow_path(metadata.path.stem()) : raw_name));
    }
    return name;
}

std::string plugin_label(const flp::PluginInfo& plugin) {
    if (!plugin.name.empty()) {
        return plugin.name;
    }
    if (!plugin.plugin_path.empty()) {
        const auto stem = flp::narrow_path(std::filesystem::path(plugin.plugin_path).stem());
        if (!stem.empty()) {
            return stem;
        }
    }
    // display_name is usually the user channel alias, not the plugin id
    return plugin.internal_name;
}

std::string notes_json(const flp::MidiPattern& pattern) {
    std::ostringstream output;
    output << "[";
    for (std::size_t index = 0; index < pattern.notes.size(); ++index) {
        const auto& note = pattern.notes[index];
        if (index) {
            output << ",";
        }
        output << "{\"start_tick\":" << note.start_tick
               << ",\"flags\":" << note.flags
               << ",\"channel\":" << note.channel
               << ",\"duration_ticks\":" << note.duration_ticks
               << ",\"pitch\":" << note.pitch
               << ",\"group\":" << note.group
               << ",\"note\":" << quote(note.note)
               << ",\"fine_pitch\":" << static_cast<int>(note.fine_pitch)
               << ",\"note_repeat\":" << static_cast<int>(note.note_repeat)
               << ",\"release\":" << static_cast<int>(note.release)
               << ",\"midi_channel\":" << static_cast<int>(note.midi_channel)
               << ",\"pan\":" << static_cast<int>(note.pan)
               << ",\"velocity\":" << static_cast<int>(note.velocity)
               << ",\"mod_x\":" << static_cast<int>(note.mod_x)
               << ",\"mod_y\":" << static_cast<int>(note.mod_y)
               << "}";
    }
    output << "]";
    return output.str();
}

std::string channels_json(const flp::MidiPattern& pattern) {
    std::ostringstream output;
    output << "[";
    for (std::size_t index = 0; index < pattern.channels.size(); ++index) {
        const auto& channel = pattern.channels[index];
        if (index) {
            output << ",";
        }
        output << "{\"id\":" << channel.id << ",\"name\":" << quote(channel.name) << "}";
    }
    output << "]";
    return output.str();
}

std::string most_common_key_signature(const std::vector<flp::MidiPattern>& patterns) {
    struct KeyUsage {
        std::size_t patterns = 0;
        std::size_t notes = 0;
    };

    std::map<std::string, KeyUsage> usage;
    for (const auto& pattern : patterns) {
        if (pattern.key_signature.empty() || pattern.key_signature == "Unknown") {
            continue;
        }
        auto& key = usage[pattern.key_signature];
        ++key.patterns;
        key.notes += pattern.note_count;
    }

    std::string selected;
    KeyUsage selected_usage;
    for (const auto& [key, count] : usage) {
        if (selected.empty() || count.patterns > selected_usage.patterns
            || (count.patterns == selected_usage.patterns && count.notes > selected_usage.notes)) {
            selected = key;
            selected_usage = count;
        }
    }
    return selected;
}

std::string transposed_sample_key(const std::string& played_key, int pitch_shift_cents) {
    if (played_key.empty() || played_key == "Unknown") {
        return {};
    }
    static const std::array<std::string_view, 12> note_names{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const auto root_end = played_key.find(' ');
    const auto root = played_key.substr(0, root_end);
    const auto found = std::find(note_names.begin(), note_names.end(), root);
    if (found == note_names.end()) {
        return played_key;
    }
    const auto played_index = static_cast<int>(std::distance(note_names.begin(), found));
    const auto pitch_steps = static_cast<int>(std::llround(static_cast<double>(pitch_shift_cents) / 100.0));
    const auto source_index = (played_index - pitch_steps % 12 + 12) % 12;
    std::string key(note_names[static_cast<std::size_t>(source_index)]);
    if (root_end != std::string::npos) {
        key += played_key.substr(root_end);
    }
    return key;
}

void absorb_tempo(std::optional<double>& min_value, std::optional<double>& max_value, const std::optional<double>& value) {
    if (!value || !std::isfinite(*value) || *value <= 0.0) {
        return;
    }
    min_value = min_value ? std::min(*min_value, *value) : value;
    max_value = max_value ? std::max(*max_value, *value) : value;
}

std::vector<std::string> catalog_time_signatures(const flp::Metadata& metadata) {
    if (!metadata.project.time_signatures.empty()) {
        return metadata.project.time_signatures;
    }
    return {"4/4"};
}

std::string time_signature_summary(const std::vector<std::string>& signatures) {
    std::ostringstream output;
    const auto shown = std::min<std::size_t>(3, signatures.size());
    for (std::size_t index = 0; index < shown; ++index) {
        if (index) {
            output << ", ";
        }
        output << signatures[index];
    }
    if (signatures.size() > shown) {
        output << "...";
    }
    return output.str();
}

template <typename T>
void optional_json(std::ostringstream& output, const std::optional<T>& value) {
    if (value) {
        output << *value;
    } else {
        output << "null";
    }
}

void append_json_number(std::ostringstream& output, double value) {
    const auto old_precision = output.precision();
    output << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
    output.precision(old_precision);
}

void optional_json(std::ostringstream& output, const std::optional<double>& value) {
    if (value) {
        append_json_number(output, *value);
    } else {
        output << "null";
    }
}

}  // namespace

std::string file_time_iso(const std::filesystem::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.wstring().c_str(), GetFileExInfoStandard, &data)) {
        return {};
    }
    return local_filetime_iso(data.ftLastWriteTime);
}

std::string file_created_iso(const std::filesystem::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.wstring().c_str(), GetFileExInfoStandard, &data)) {
        return {};
    }
    return local_filetime_iso(data.ftCreationTime);
}

bool same_file_time(const std::string& left, const std::string& right) {
    if (left.empty() || right.empty()) {
        return false;
    }
    if (left == right) {
        return true;
    }
    const auto seconds = [](const std::string& text) -> std::optional<long long> {
        std::tm parts{};
        if (std::sscanf(text.c_str(), "%d-%d-%d %d:%d:%d", &parts.tm_year, &parts.tm_mon, &parts.tm_mday, &parts.tm_hour, &parts.tm_min, &parts.tm_sec) != 6) {
            return std::nullopt;
        }
        parts.tm_year -= 1900;
        parts.tm_mon -= 1;
        const auto value = _mkgmtime(&parts);
        return value == static_cast<std::time_t>(-1) ? std::nullopt : std::optional<long long>(static_cast<long long>(value));
    };
    const auto left_seconds = seconds(left);
    const auto right_seconds = seconds(right);
    // Exactly one hour apart is the same instant stored under the other daylight-saving offset
    return left_seconds && right_seconds && std::llabs(*left_seconds - *right_seconds) == 3600;
}

ProjectCatalogEntry build_entry(const flp::Metadata& metadata, const BuildEntryOptions& options) {
    ProjectCatalogEntry entry;
    const auto group_name = family_name(metadata);
    auto group_key = normalize_for_key(group_name);
    if (group_key.empty()) {
        group_key = normalize_for_key(flp::narrow_path(metadata.path.stem()));
    }
    if (group_key.empty()) {
        group_key = metadata.sha256.substr(0, std::min<std::size_t>(metadata.sha256.size(), 16));
    }

    entry.project.path = flp::narrow_path(metadata.path);
    entry.project.file_name = flp::narrow_path(metadata.path.filename());
    entry.project.folder = flp::narrow_path(metadata.path.parent_path());
    entry.project.size = metadata.size;
    entry.project.modified = file_time_iso(metadata.path);
    entry.project.created_fs = file_created_iso(metadata.path);
    entry.project.sha256 = metadata.sha256;
    entry.project.group_key = group_key;
    entry.project.group_name = group_name.empty() ? flp::narrow_path(metadata.path.stem()) : group_name;
    entry.project.duplicate_reason = is_reasonable_label(metadata.project.title) ? "project title" : "filename cleanup";
    entry.project.parsed_at = utc_now_iso();
    entry.project.fl_version = metadata.project.fl_version;
    entry.project.fl_build = metadata.project.fl_build;
    entry.project.title = metadata.project.title;
    entry.project.comments = metadata.project.comments;
    entry.project.genre = metadata.project.genre;
    entry.project.artists = metadata.project.artists;
    entry.project.created_on = metadata.project.created_on;
    entry.project.time_spent_seconds = metadata.project.time_spent_seconds;
    entry.project.tempo_bpm = metadata.project.tempo_bpm;
    entry.project.key_signature = most_common_key_signature(metadata.midi_patterns);
    const auto time_signatures = catalog_time_signatures(metadata);
    entry.project.time_signature_summary = time_signature_summary(time_signatures);
    entry.project.channel_count = metadata.header.channel_count;
    entry.project.ppq = metadata.header.ppq;
    entry.project.plugin_count = metadata.plugins.size();
    entry.project.sample_count = metadata.paths.sample_paths.size();
    entry.project.plugin_path_count = metadata.paths.plugin_paths.size();
    entry.project.event_count = metadata.data_chunk.event_count;
    entry.project.unique_event_ids = metadata.event_counts.size();
    entry.project.metadata_json = options.include_metadata_json ? flp::to_json(metadata, false) : "{}";

    for (const auto& plugin : metadata.plugins) {
        PluginRecord record;
        record.plugin_name = plugin_label(plugin);
        record.plugin_path = plugin.plugin_path;
        record.vendor = plugin.vendor;
        entry.plugins.push_back(std::move(record));
    }
    std::map<std::string, std::vector<const flp::SampleUsageInfo*>> sample_usages_by_path;
    for (const auto& usage : metadata.sample_usages) {
        if (!usage.sample_path.empty()) {
            sample_usages_by_path[usage.sample_path].push_back(&usage);
        }
    }
    for (const auto& sample_path : metadata.paths.sample_paths) {
        SampleRecord record;
        record.sample_path = sample_path;
        std::set<std::string> keys;
        bool had_usage = false;
        if (const auto found = sample_usages_by_path.find(sample_path); found != sample_usages_by_path.end()) {
            had_usage = true;
            for (const auto* usage : found->second) {
                absorb_tempo(record.tempo_min_bpm, record.tempo_max_bpm, usage->original_tempo_bpm);
                const auto key = transposed_sample_key(entry.project.key_signature, usage->pitch_shift_cents);
                if (!key.empty()) {
                    keys.insert(key);
                }
            }
        }
        if (!had_usage && !record.tempo_min_bpm) {
            absorb_tempo(record.tempo_min_bpm, record.tempo_max_bpm, metadata.project.tempo_bpm);
        }
        if (keys.empty() && !entry.project.key_signature.empty()) {
            keys.insert(entry.project.key_signature);
        }
        entry.samples.push_back(std::move(record));
        for (const auto& key : keys) {
            entry.sample_keys.push_back(SampleKeyRecord{sample_path, key});
        }
    }
    for (const auto& signature : time_signatures) {
        entry.time_signatures.push_back(TimeSignatureRecord{signature});
    }
    for (const auto& pattern : metadata.midi_patterns) {
        MidiPatternRecord record;
        record.pattern_id = pattern.pattern_id;
        record.pattern_name = pattern.pattern_name;
        record.tempo_bpm = metadata.project.tempo_bpm;
        record.ppq = metadata.header.ppq;
        record.key_signature = pattern.key_signature;
        record.key_root = pattern.key_root;
        record.key_mode = pattern.key_mode;
        record.key_confidence = pattern.key_confidence;
        record.note_count = pattern.note_count;
        record.channel_count = pattern.channel_count;
        record.duration_ticks = pattern.duration_ticks;
        record.duration_beats = pattern.duration_beats;
        record.pitch_min = pattern.pitch_min;
        record.pitch_max = pattern.pitch_max;
        // Note JSON is optional heavy data; similarity blob stays eager
        record.notes_json = options.include_midi_note_json ? notes_json(pattern) : "[]";
        record.channels_json = channels_json(pattern);
        record.feature_version = midi::similarity_feature_version;
        record.feature_blob = midi::encode_descriptor(midi::describe_pattern(pattern, metadata.header.ppq));
        entry.midi_patterns.push_back(std::move(record));
    }
    return entry;
}

std::string to_json(const ProjectCatalogEntry& entry, bool include_pattern_notes) {
    std::ostringstream output;
    output << "{\n";
    output << "  \"project\": {";
    output << "\"path\":" << quote(entry.project.path)
           << ",\"file_name\":" << quote(entry.project.file_name)
           << ",\"folder\":" << quote(entry.project.folder)
           << ",\"size\":" << entry.project.size
           << ",\"modified\":" << quote(entry.project.modified)
           << ",\"created_fs\":" << quote(entry.project.created_fs)
           << ",\"sha256\":" << quote(entry.project.sha256)
           << ",\"group_key\":" << quote(entry.project.group_key)
           << ",\"group_name\":" << quote(entry.project.group_name)
           << ",\"duplicate_reason\":" << quote(entry.project.duplicate_reason)
           << ",\"fl_version\":" << quote(entry.project.fl_version)
           << ",\"fl_build\":";
    optional_json(output, entry.project.fl_build);
    output << ",\"title\":" << quote(entry.project.title)
           << ",\"created_on\":" << quote(entry.project.created_on)
           << ",\"time_spent_seconds\":";
    optional_json(output, entry.project.time_spent_seconds);
    output
           << ",\"tempo_bpm\":";
    optional_json(output, entry.project.tempo_bpm);
    output << ",\"key_signature\":" << quote(entry.project.key_signature)
           << ",\"time_signature_summary\":" << quote(entry.project.time_signature_summary)
           << ",\"channel_count\":" << entry.project.channel_count
           << ",\"ppq\":" << entry.project.ppq
           << ",\"plugin_count\":" << entry.project.plugin_count
           << ",\"sample_count\":" << entry.project.sample_count
           << ",\"plugin_path_count\":" << entry.project.plugin_path_count
           << ",\"event_count\":" << entry.project.event_count
           << ",\"unique_event_ids\":" << entry.project.unique_event_ids
           << "},\n";

    output << "  \"plugins\": [";
    for (std::size_t index = 0; index < entry.plugins.size(); ++index) {
        const auto& plugin = entry.plugins[index];
        if (index) {
            output << ",";
        }
        output << "{\"plugin_name\":" << quote(plugin.plugin_name) << ",\"plugin_path\":" << quote(plugin.plugin_path) << ",\"vendor\":" << quote(plugin.vendor) << "}";
    }
    output << "],\n";

    output << "  \"samples\": [";
    for (std::size_t index = 0; index < entry.samples.size(); ++index) {
        const auto& sample = entry.samples[index];
        if (index) {
            output << ",";
        }
        output << "{\"sample_path\":" << quote(sample.sample_path) << ",\"tempo_min_bpm\":";
        optional_json(output, sample.tempo_min_bpm);
        output << ",\"tempo_max_bpm\":";
        optional_json(output, sample.tempo_max_bpm);
        output << "}";
    }
    output << "],\n";

    output << "  \"sample_keys\": [";
    for (std::size_t index = 0; index < entry.sample_keys.size(); ++index) {
        if (index) {
            output << ",";
        }
        output << "{\"sample_path\":" << quote(entry.sample_keys[index].sample_path)
               << ",\"key_signature\":" << quote(entry.sample_keys[index].key_signature) << "}";
    }
    output << "],\n";

    output << "  \"midi_patterns\": [";
    for (std::size_t index = 0; index < entry.midi_patterns.size(); ++index) {
        const auto& pattern = entry.midi_patterns[index];
        if (index) {
            output << ",";
        }
        output << "{\"pattern_id\":" << pattern.pattern_id
               << ",\"pattern_name\":" << quote(pattern.pattern_name)
               << ",\"tempo_bpm\":";
        optional_json(output, pattern.tempo_bpm);
        output << ",\"ppq\":" << pattern.ppq
               << ",\"key_signature\":" << quote(pattern.key_signature)
               << ",\"key_root\":" << quote(pattern.key_root)
               << ",\"key_mode\":" << quote(pattern.key_mode)
               << ",\"key_confidence\":";
        append_json_number(output, pattern.key_confidence);
        output
               << ",\"note_count\":" << pattern.note_count
               << ",\"channel_count\":" << pattern.channel_count
               << ",\"duration_ticks\":" << pattern.duration_ticks
               << ",\"duration_beats\":";
        append_json_number(output, pattern.duration_beats);
        output << ",\"pitch_min\":";
        optional_json(output, pattern.pitch_min);
        output << ",\"pitch_max\":";
        optional_json(output, pattern.pitch_max);
        output << ",\"channels\":" << pattern.channels_json;
        if (include_pattern_notes) {
            output << ",\"notes\":" << pattern.notes_json;
        }
        output << "}";
    }
    output << "]\n";
    output << "}\n";
    return output.str();
}

}  // namespace session_atlas::catalog
