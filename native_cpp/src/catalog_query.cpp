#include "catalog_service.h"
#include "cli_args.h"
#include "json_writer.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

using session_atlas::quote;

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

void print_usage() {
    std::cout << "Usage: session_atlas_query <catalog.sqlite3> [--sqlite-dll <path>] [--groups] [--detail <group-key>] [--playlist-preview <group-key>] [--stats] [--lookups] [--analytics] [--sample-stats] [--samples] [--sample-similar <sample-key>] [--sample-sources <path>] [--sample-resolution <path>] [--build-sample-features] [--midi-stats] [--midi-patterns] [--midi-detail <id>] [--midi-similar <id>] [--midi-preserve-key] [--build-midi-features] [--health-issues] [--refresh-health-project <id>] [--refresh-health-group <group-key>] [--refresh-health-all] [--maintenance-status] [--optimize-db] [--vacuum-db] [--prune-deleted] [--rescan-changed] [--scan-errors] [--user-state <group-key>] [--set-user-state <group-key>] [--open-flp <group-key>] [--reveal-flp <group-key>] [--open-path <path>] [--reveal-path <path>] [--copy-path <path>] [--export-json <path>] [--export-csv <path>] [--export-midi <pattern-row-id> <path>] [--reveal-midi <pattern-row-id> <path>] [--midi-channel <source-channel>] [--export-group <group-key>] [--favorite <0|1>] [--ignored <0|1>] [--tags <text>] [--notes <text>] [--search <text>] [--plugin <name>] [--vendor <name>] [--key <key>] [--time-signature <meter>] [--tag <tag>] [--fl-major <n>] [--year <yyyy>] [--tempo-min <bpm>] [--tempo-max <bpm>] [--sample-extension <ext>] [--sample-status <status>] [--sample-key <key>] [--sample-tempo-min <bpm>] [--sample-tempo-max <bpm>] [--sample-min-projects <n>] [--midi-key <key>] [--midi-min-notes <n>] [--health-kind <sample|plugin>] [--health-status <issues|missing|unresolved|found|all>] [--tempo-bucket <bpm>] [--timing] [--has-comments] [--has-missing-samples] [--hide-ignored] [--favorite-only] [--ignored-only] [--has-midi] [--sort <field>] [--asc] [--page <n>] [--page-size <n>]\n";
}

using namespace session_atlas::cli;

std::size_t parse_size(const std::string& value, std::size_t fallback) {
    try {
        return static_cast<std::size_t>(std::stoull(value));
    } catch (...) {
        return fallback;
    }
}

int parse_int(const std::string& value, int fallback) {
    try {
        return std::stoi(value);
    } catch (...) {
        return fallback;
    }
}

std::int64_t parse_int64(const std::string& value, std::int64_t fallback) {
    try {
        return static_cast<std::int64_t>(std::stoll(value));
    } catch (...) {
        return fallback;
    }
}

double parse_double(const std::string& value, double fallback) {
    try {
        return std::stod(value);
    } catch (...) {
        return fallback;
    }
}

bool parse_bool(const std::string& value, bool fallback) {
    if (value == "1" || value == "true" || value == "TRUE" || value == "yes" || value == "on") {
        return true;
    }
    if (value == "0" || value == "false" || value == "FALSE" || value == "no" || value == "off") {
        return false;
    }
    return fallback;
}

void append_health(std::ostringstream& output, const session_atlas::catalog::HealthRecord& health) {
    output << "{\"checked_at\":" << quote(health.checked_at)
           << ",\"checked_sample_count\":" << health.checked_sample_count
           << ",\"missing_sample_count\":" << health.missing_sample_count
           << ",\"unresolved_sample_count\":" << health.unresolved_sample_count
           << ",\"deferred_sample_count\":" << health.deferred_sample_count
           << ",\"checked_plugin_path_count\":" << health.checked_plugin_path_count
           << ",\"missing_plugin_path_count\":" << health.missing_plugin_path_count
           << ",\"unresolved_plugin_path_count\":" << health.unresolved_plugin_path_count
           << ",\"deferred_plugin_path_count\":" << health.deferred_plugin_path_count
           << "}";
}

void append_user_state(std::ostringstream& output, const session_atlas::catalog::UserStateRecord& state) {
    output << "{\"group_key\":" << quote(state.group_key)
           << ",\"favorite\":" << (state.favorite ? "true" : "false")
           << ",\"ignored\":" << (state.ignored ? "true" : "false")
           << ",\"tags\":" << quote(state.tags)
           << ",\"notes\":" << quote(state.notes)
           << ",\"updated_at\":" << quote(state.updated_at)
           << "}";
}

void append_group_row(std::ostringstream& output, const session_atlas::catalog::GroupRow& row) {
    output << "{\"project_id\":" << row.project_id
           << ",\"group_key\":" << quote(row.group_key)
           << ",\"group_name\":" << quote(row.group_name)
           << ",\"path\":" << quote(row.path)
           << ",\"folder\":" << quote(row.folder)
           << ",\"file_name\":" << quote(row.file_name)
           << ",\"modified\":" << quote(row.modified)
           << ",\"created_on\":" << quote(row.created_on)
           << ",\"fl_version\":" << quote(row.fl_version)
           << ",\"tempo_bpm\":";
    optional_json(output, row.tempo_bpm);
    output << ",\"time_spent_seconds\":";
    optional_json(output, row.time_spent_seconds);
    output << ",\"key_signature\":" << quote(row.key_signature)
           << ",\"time_signature_summary\":" << quote(row.time_signature_summary)
           << ",\"channel_count\":" << row.channel_count
           << ",\"ppq\":" << row.ppq
           << ",\"sample_count\":" << row.sample_count
           << ",\"plugin_count\":" << row.plugin_count
           << ",\"file_count\":" << row.file_count
           << ",\"distinct_hash_count\":" << row.distinct_hash_count
           << ",\"size\":" << row.size
           << ",\"health\":";
    append_health(output, row.health);
    output << ",\"user_state\":";
    append_user_state(output, row.user_state);
    output << "}";
}

std::string groups_json(const session_atlas::catalog::GroupQueryResult& result) {
    std::ostringstream output;
    output << "{\"total_groups\":" << result.total_groups << ",\"page_count\":" << result.page_count << ",\"rows\":[";
    for (std::size_t index = 0; index < result.rows.size(); ++index) {
        if (index) {
            output << ",";
        }
        append_group_row(output, result.rows[index]);
    }
    output << "]}\n";
    return output.str();
}

void append_project(std::ostringstream& output, const session_atlas::catalog::ProjectRecord& project, bool include_metadata = false) {
    output << "{\"path\":" << quote(project.path)
           << ",\"file_name\":" << quote(project.file_name)
           << ",\"folder\":" << quote(project.folder)
           << ",\"size\":" << project.size
           << ",\"modified\":" << quote(project.modified)
           << ",\"created_fs\":" << quote(project.created_fs)
           << ",\"sha256\":" << quote(project.sha256)
           << ",\"group_key\":" << quote(project.group_key)
           << ",\"group_name\":" << quote(project.group_name)
           << ",\"duplicate_reason\":" << quote(project.duplicate_reason)
           << ",\"fl_version\":" << quote(project.fl_version)
           << ",\"title\":" << quote(project.title)
           << ",\"created_on\":" << quote(project.created_on)
           << ",\"time_spent_seconds\":";
    optional_json(output, project.time_spent_seconds);
    output
           << ",\"tempo_bpm\":";
    optional_json(output, project.tempo_bpm);
    output << ",\"key_signature\":" << quote(project.key_signature)
           << ",\"time_signature_summary\":" << quote(project.time_signature_summary)
           << ",\"channel_count\":" << project.channel_count
           << ",\"ppq\":" << project.ppq
           << ",\"plugin_count\":" << project.plugin_count
           << ",\"sample_count\":" << project.sample_count
           << ",\"plugin_path_count\":" << project.plugin_path_count
           << ",\"text_event_count\":" << project.text_event_count
           << ",\"event_count\":" << project.event_count
           << ",\"unique_event_ids\":" << project.unique_event_ids;
    if (include_metadata) {
        output << ",\"metadata\":";
        if (project.metadata_json.empty()) {
            output << "null";
        } else {
            output << project.metadata_json;
        }
    }
    output
           << "}";
}

std::string detail_json(const session_atlas::catalog::GroupDetail& detail) {
    std::ostringstream output;
    output << "{\"group_key\":" << quote(detail.group_key)
           << ",\"representative_project_id\":" << detail.representative_project_id
           << ",\"representative\":";
    append_project(output, detail.representative, true);
    output << ",\"files\":[";
    for (std::size_t index = 0; index < detail.files.size(); ++index) {
        if (index) {
            output << ",";
        }
        append_project(output, detail.files[index]);
    }
    output << "],\"plugins\":[";
    for (std::size_t index = 0; index < detail.plugins.size(); ++index) {
        const auto& plugin = detail.plugins[index];
        if (index) {
            output << ",";
        }
        output << "{\"plugin_name\":" << quote(plugin.plugin_name) << ",\"plugin_path\":" << quote(plugin.plugin_path) << ",\"vendor\":" << quote(plugin.vendor) << "}";
    }
    output << "],\"samples\":[";
    for (std::size_t index = 0; index < detail.samples.size(); ++index) {
        if (index) {
            output << ",";
        }
        output << "{\"sample_path\":" << quote(detail.samples[index].sample_path) << "}";
    }
    output << "],\"health\":";
    append_health(output, detail.health);
    output << ",\"user_state\":";
    append_user_state(output, detail.user_state);
    output << ",\"health_items\":[";
    for (std::size_t index = 0; index < detail.health_items.size(); ++index) {
        const auto& item = detail.health_items[index];
        if (index) {
            output << ",";
        }
        output << "{\"kind\":" << quote(item.kind)
               << ",\"label\":" << quote(item.label)
               << ",\"path\":" << quote(item.path)
               << ",\"exists_on_disk\":" << (item.exists_on_disk ? "true" : "false")
               << ",\"resolved_path\":" << quote(item.resolved_path)
               << ",\"status\":" << quote(item.status)
               << ",\"reason\":" << quote(item.reason)
               << "}";
    }
    output << "],\"midi_patterns\":[";
    for (std::size_t index = 0; index < detail.midi_patterns.size(); ++index) {
        const auto& pattern = detail.midi_patterns[index];
        if (index) {
            output << ",";
        }
        output << "{\"pattern_id\":" << pattern.pattern_id
               << ",\"pattern_name\":" << quote(pattern.pattern_name)
               << ",\"key_signature\":" << quote(pattern.key_signature)
               << ",\"note_count\":" << pattern.note_count
               << ",\"channel_count\":" << pattern.channel_count
               << ",\"duration_beats\":";
        append_json_number(output, pattern.duration_beats);
        output << "}";
    }
    output << "]}\n";
    return output.str();
}

std::string playlist_preview_summary_json(const session_atlas::flp::PlaylistPreview& preview) {
    std::size_t clips = 0;
    std::size_t populated_tracks = 0;
    std::size_t mixer_effects = 0;
    for (const auto& arrangement : preview.arrangements) {
        clips += arrangement.clips.size();
        for (const auto& track : arrangement.tracks) {
            if (!track.clips.empty()) {
                ++populated_tracks;
            }
        }
    }
    for (const auto& track : preview.mixer.tracks) {
        mixer_effects += track.effects.size();
    }

    std::ostringstream output;
    output << "{\"path\":" << quote(preview.path.string())
           << ",\"arrangements\":" << preview.arrangements.size()
           << ",\"clips\":" << clips
           << ",\"populated_tracks\":" << populated_tracks
           << ",\"patterns\":" << preview.patterns.size()
           << ",\"channels\":" << preview.channels.size()
           << ",\"mixer_tracks\":" << preview.mixer.tracks.size()
           << ",\"mixer_effects\":" << mixer_effects
           << "}\n";
    return output.str();
}

std::string scan_errors_json(const std::vector<session_atlas::catalog::ScanErrorRecord>& errors) {
    std::ostringstream output;
    output << "{\"errors\":[";
    for (std::size_t index = 0; index < errors.size(); ++index) {
        const auto& error = errors[index];
        if (index) {
            output << ",";
        }
        output << "{\"id\":" << error.id
               << ",\"created_at\":" << quote(error.created_at)
               << ",\"path\":" << quote(error.path)
               << ",\"message\":" << quote(error.message)
               << "}";
    }
    output << "]}\n";
    return output.str();
}

void append_usage_array(std::ostringstream& output, const std::vector<session_atlas::catalog::UsageRecord>& records) {
    output << "[";
    for (std::size_t index = 0; index < records.size(); ++index) {
        if (index) {
            output << ",";
        }
        output << "{\"name\":" << quote(records[index].name) << ",\"count\":" << records[index].count << "}";
    }
    output << "]";
}

void append_integer_usage_array(std::ostringstream& output, const std::vector<session_atlas::catalog::IntegerUsageRecord>& records) {
    output << "[";
    for (std::size_t index = 0; index < records.size(); ++index) {
        if (index) {
            output << ",";
        }
        output << "{\"value\":" << records[index].value << ",\"count\":" << records[index].count << "}";
    }
    output << "]";
}

void append_double_bucket_array(std::ostringstream& output, const std::vector<session_atlas::catalog::DoubleBucketRecord>& records) {
    output << "[";
    for (std::size_t index = 0; index < records.size(); ++index) {
        if (index) {
            output << ",";
        }
        output << "{\"start\":" << records[index].start << ",\"end\":" << records[index].end << ",\"count\":" << records[index].count << "}";
    }
    output << "]";
}

void append_health_summary(std::ostringstream& output, const session_atlas::catalog::HealthSummary& health) {
    output << "{\"projects\":" << health.projects
           << ",\"checked\":" << health.checked
           << ",\"checked_samples\":" << health.checked_samples
           << ",\"missing_samples\":" << health.missing_samples
           << ",\"unresolved_samples\":" << health.unresolved_samples
           << ",\"deferred_samples\":" << health.deferred_samples
           << ",\"checked_plugin_paths\":" << health.checked_plugin_paths
           << ",\"missing_plugin_paths\":" << health.missing_plugin_paths
           << ",\"unresolved_plugin_paths\":" << health.unresolved_plugin_paths
           << ",\"deferred_plugin_paths\":" << health.deferred_plugin_paths
           << ",\"checked_at\":" << quote(health.checked_at)
           << "}";
}

std::string stats_json(const session_atlas::catalog::CatalogStats& stats) {
    std::ostringstream output;
    output << "{\"groups\":" << stats.groups
           << ",\"files\":" << stats.files
           << ",\"variant_files\":" << stats.variant_files
           << ",\"duplicates\":" << stats.duplicates
           << ",\"exact_duplicate_files\":" << stats.exact_duplicate_files
           << ",\"samples\":" << stats.samples
           << ",\"sample_refs\":" << stats.sample_refs
           << ",\"plugin_paths\":" << stats.plugin_paths
           << ",\"plugin_names\":" << stats.plugin_names
           << ",\"plugin_instances\":" << stats.plugin_instances
           << ",\"midi_patterns\":" << stats.midi_patterns
           << ",\"midi_projects\":" << stats.midi_projects
           << ",\"midi_notes\":" << stats.midi_notes
           << ",\"versions\":" << stats.versions
           << ",\"canonical_size\":" << stats.canonical_size
           << ",\"physical_size\":" << stats.physical_size
           << ",\"canonical_time_seconds\":" << stats.canonical_time_seconds
           << ",\"avg_plugins\":" << stats.avg_plugins
           << ",\"avg_samples\":" << stats.avg_samples
           << ",\"errors\":" << stats.errors
           << "}\n";
    return output.str();
}

std::string lookups_json(const session_atlas::catalog::CatalogLookups& lookups) {
    std::ostringstream output;
    output << "{\"plugins\":";
    append_usage_array(output, lookups.plugins);
    output << ",\"vendors\":";
    append_usage_array(output, lookups.vendors);
    output << ",\"samples\":";
    append_usage_array(output, lookups.samples);
    output << ",\"versions\":";
    append_usage_array(output, lookups.versions);
    output << ",\"keys\":";
    append_usage_array(output, lookups.keys);
    output << ",\"time_signatures\":";
    append_usage_array(output, lookups.time_signatures);
    output << ",\"tags\":";
    append_usage_array(output, lookups.tags);
    output << ",\"fl_majors\":";
    append_integer_usage_array(output, lookups.fl_majors);
    output << ",\"years\":";
    append_integer_usage_array(output, lookups.years);
    output << "}\n";
    return output.str();
}

std::string analytics_json(const session_atlas::catalog::CatalogAnalytics& analytics) {
    std::ostringstream output;
    output << "{\"plugins\":";
    append_usage_array(output, analytics.plugins);
    output << ",\"vendors\":";
    append_usage_array(output, analytics.vendors);
    output << ",\"samples\":";
    append_usage_array(output, analytics.samples);
    output << ",\"versions\":";
    append_usage_array(output, analytics.versions);
    output << ",\"yearly_activity\":";
    append_integer_usage_array(output, analytics.yearly_activity);
    output << ",\"tempo_histogram\":";
    append_double_bucket_array(output, analytics.tempo_histogram);
    output << ",\"health\":";
    append_health_summary(output, analytics.health);
    output << "}\n";
    return output.str();
}

std::string sample_status(const session_atlas::catalog::SampleRow& row) {
    if (row.found_count) {
        return "found";
    }
    if (row.missing_count) {
        return "missing";
    }
    if (row.unresolved_count) {
        return "unresolved";
    }
    return "unchecked";
}

std::string sample_library_stats_json(const session_atlas::catalog::SampleLibraryStats& stats) {
    std::ostringstream output;
    output << "{\"references\":" << stats.references
           << ",\"samples\":" << stats.samples
           << ",\"project_files\":" << stats.project_files
           << ",\"project_families\":" << stats.project_families
           << ",\"found\":" << stats.found
           << "}\n";
    return output.str();
}

void append_sample_row(std::ostringstream& output, const session_atlas::catalog::SampleRow& row) {
    output << "{\"sample_key\":" << quote(row.sample_key)
           << ",\"sample_path\":" << quote(row.sample_path)
           << ",\"reference_count\":" << row.reference_count
           << ",\"project_files\":" << row.project_files
           << ",\"project_families\":" << row.project_families
           << ",\"latest_modified\":" << quote(row.latest_modified)
           << ",\"key_signatures\":" << quote(row.key_signatures)
           << ",\"tempo_min_bpm\":";
    optional_json(output, row.tempo_min_bpm);
    output << ",\"tempo_max_bpm\":";
    optional_json(output, row.tempo_max_bpm);
    output
           << ",\"found_count\":" << row.found_count
           << ",\"missing_count\":" << row.missing_count
           << ",\"unresolved_count\":" << row.unresolved_count
           << ",\"status\":" << quote(sample_status(row))
           << ",\"resolved_path\":" << quote(row.resolved_path)
           << "}";
}

std::string samples_json(const session_atlas::catalog::SampleQueryResult& result) {
    std::ostringstream output;
    output << "{\"total_samples\":" << result.total_samples << ",\"page_count\":" << result.page_count << ",\"rows\":[";
    for (std::size_t index = 0; index < result.rows.size(); ++index) {
        if (index) {
            output << ",";
        }
        append_sample_row(output, result.rows[index]);
    }
    output << "]}\n";
    return output.str();
}

std::string sample_similarity_json(const session_atlas::catalog::SampleSimilarityResult& result) {
    std::ostringstream output;
    output << "{\"source_available\":" << (result.source_available ? "true" : "false")
           << ",\"candidates_scored\":" << result.candidates_scored
           << ",\"acoustic_candidates_scored\":" << result.acoustic_candidates_scored
           << ",\"acoustic_features_analyzed\":" << result.acoustic_features_analyzed
           << ",\"rows\":[";
    for (std::size_t index = 0; index < result.rows.size(); ++index) {
        if (index) {
            output << ",";
        }
        output << "{\"score\":";
        append_json_number(output, result.rows[index].score);
        output << ",\"acoustic_score\":";
        optional_json(output, result.rows[index].acoustic_score);
        output << ",\"cooccurrence_projects\":" << result.rows[index].cooccurrence_projects
               << ",\"sample\":";
        append_sample_row(output, result.rows[index].row);
        output << "}";
    }
    output << "]}\n";
    return output.str();
}

std::string sample_sources_json(const std::vector<session_atlas::catalog::SampleSourceProject>& projects) {
    std::ostringstream output;
    output << "{\"projects\":[";
    for (std::size_t index = 0; index < projects.size(); ++index) {
        const auto& project = projects[index];
        if (index) {
            output << ",";
        }
        output << "{\"group_key\":" << quote(project.group_key)
               << ",\"group_name\":" << quote(project.group_name)
               << ",\"file_name\":" << quote(project.file_name)
               << ",\"path\":" << quote(project.path)
               << ",\"folder\":" << quote(project.folder)
               << ",\"modified\":" << quote(project.modified)
               << ",\"fl_version\":" << quote(project.fl_version)
               << ",\"tempo_bpm\":";
        optional_json(output, project.tempo_bpm);
        output << ",\"file_count\":" << project.file_count
               << ",\"reference_count\":" << project.reference_count
               << "}";
    }
    output << "]}\n";
    return output.str();
}

std::string sample_resolution_json(const session_atlas::catalog::SampleResolution& resolution) {
    std::ostringstream output;
    output << "{\"sample_path\":" << quote(resolution.sample_path)
           << ",\"status\":" << quote(resolution.status)
           << ",\"exists_on_disk\":" << (resolution.exists_on_disk ? "true" : "false")
           << ",\"resolved_path\":" << quote(resolution.resolved_path)
           << ",\"reason\":" << quote(resolution.reason)
           << "}\n";
    return output.str();
}

std::string json_array_or_empty(const std::string& value) {
    return value.empty() ? "[]" : value;
}

std::string midi_library_stats_json(const session_atlas::catalog::MidiLibraryStats& stats) {
    std::ostringstream output;
    output << "{\"patterns\":" << stats.patterns
           << ",\"projects\":" << stats.projects
           << ",\"notes\":" << stats.notes
           << ",\"keys\":" << stats.keys
           << ",\"similarity_features\":" << stats.similarity_features
           << "}\n";
    return output.str();
}

void append_midi_pattern_row(std::ostringstream& output, const session_atlas::catalog::MidiPatternRow& row, bool include_notes) {
    output << "{\"id\":" << row.id
           << ",\"project_id\":" << row.project_id
           << ",\"pattern_id\":" << row.pattern.pattern_id
           << ",\"pattern_name\":" << quote(row.pattern.pattern_name)
           << ",\"tempo_bpm\":";
    optional_json(output, row.pattern.tempo_bpm);
    output << ",\"ppq\":" << row.pattern.ppq
           << ",\"key_signature\":" << quote(row.pattern.key_signature)
           << ",\"key_root\":" << quote(row.pattern.key_root)
           << ",\"key_mode\":" << quote(row.pattern.key_mode)
           << ",\"key_confidence\":";
    append_json_number(output, row.pattern.key_confidence);
    output
           << ",\"note_count\":" << row.pattern.note_count
           << ",\"channel_count\":" << row.pattern.channel_count
           << ",\"duration_ticks\":" << row.pattern.duration_ticks
           << ",\"duration_beats\":";
    append_json_number(output, row.pattern.duration_beats);
    output << ",\"pitch_min\":";
    optional_json(output, row.pattern.pitch_min);
    output << ",\"pitch_max\":";
    optional_json(output, row.pattern.pitch_max);
    output << ",\"channels\":" << json_array_or_empty(row.pattern.channels_json);
    if (include_notes) {
        output << ",\"notes\":" << json_array_or_empty(row.pattern.notes_json);
    }
    output << ",\"updated_at\":" << quote(row.updated_at)
           << ",\"group_key\":" << quote(row.group_key)
           << ",\"group_name\":" << quote(row.group_name)
           << ",\"file_name\":" << quote(row.file_name)
           << ",\"path\":" << quote(row.path)
           << ",\"modified\":" << quote(row.modified)
           << ",\"fl_version\":" << quote(row.fl_version)
           << "}";
}

std::string midi_patterns_json(const session_atlas::catalog::MidiPatternQueryResult& result) {
    std::ostringstream output;
    output << "{\"total_patterns\":" << result.total_patterns << ",\"page_count\":" << result.page_count << ",\"rows\":[";
    for (std::size_t index = 0; index < result.rows.size(); ++index) {
        if (index) {
            output << ",";
        }
        append_midi_pattern_row(output, result.rows[index], false);
    }
    output << "]}\n";
    return output.str();
}

std::string midi_pattern_detail_json(const session_atlas::catalog::MidiPatternRow& row) {
    std::ostringstream output;
    append_midi_pattern_row(output, row, true);
    output << "\n";
    return output.str();
}

std::string midi_similarity_json(const session_atlas::catalog::MidiSimilarityResult& result) {
    std::ostringstream output;
    output << "{\"source_features_available\":" << (result.source_features_available ? "true" : "false")
           << ",\"candidates_scored\":" << result.candidates_scored
           << ",\"unavailable_patterns\":" << result.unavailable_patterns
           << ",\"rows\":[";
    for (std::size_t index = 0; index < result.rows.size(); ++index) {
        if (index) {
            output << ",";
        }
        output << "{\"score\":";
        append_json_number(output, result.rows[index].score);
        output << ",\"semitone_shift\":" << result.rows[index].semitone_shift << ",\"pattern\":";
        append_midi_pattern_row(output, result.rows[index].row, false);
        output << "}";
    }
    output << "]}\n";
    return output.str();
}

std::string health_issues_json(const session_atlas::catalog::HealthIssueQueryResult& result) {
    std::ostringstream output;
    output << "{\"total_issues\":" << result.total_issues << ",\"page_count\":" << result.page_count << ",\"rows\":[";
    for (std::size_t index = 0; index < result.rows.size(); ++index) {
        const auto& row = result.rows[index];
        if (index) {
            output << ",";
        }
        output << "{\"project_id\":" << row.project_id
               << ",\"group_key\":" << quote(row.group_key)
               << ",\"group_name\":" << quote(row.group_name)
               << ",\"file_name\":" << quote(row.file_name)
               << ",\"kind\":" << quote(row.kind)
               << ",\"label\":" << quote(row.label)
               << ",\"path\":" << quote(row.path)
               << ",\"exists_on_disk\":" << (row.exists_on_disk ? "true" : "false")
               << ",\"resolved_path\":" << quote(row.resolved_path)
               << ",\"status\":" << quote(row.status)
               << ",\"reason\":" << quote(row.reason)
               << "}";
    }
    output << "]}\n";
    return output.str();
}

std::string health_refresh_json(const session_atlas::catalog::HealthRefreshResult& result) {
    std::ostringstream output;
    output << "{\"projects_checked\":" << result.projects_checked
           << ",\"checked_samples\":" << result.checked_samples
           << ",\"missing_samples\":" << result.missing_samples
           << ",\"unresolved_samples\":" << result.unresolved_samples
           << ",\"deferred_samples\":" << result.deferred_samples
           << ",\"checked_plugin_paths\":" << result.checked_plugin_paths
           << ",\"missing_plugin_paths\":" << result.missing_plugin_paths
           << ",\"unresolved_plugin_paths\":" << result.unresolved_plugin_paths
           << ",\"deferred_plugin_paths\":" << result.deferred_plugin_paths
           << "}\n";
    return output.str();
}

std::string maintenance_status_json(const session_atlas::catalog::CatalogMaintenanceStatus& status) {
    std::ostringstream output;
    output << "{\"schema_version\":" << status.schema_version
           << ",\"latest_schema_version\":" << status.latest_schema_version
           << ",\"projects\":" << status.projects
           << ",\"missing_files\":" << status.missing_files
           << ",\"changed_files\":" << status.changed_files
           << ",\"migrations\":[";
    for (std::size_t index = 0; index < status.migrations.size(); ++index) {
        const auto& migration = status.migrations[index];
        if (index) {
            output << ",";
        }
        output << "{\"version\":" << migration.version
               << ",\"name\":" << quote(migration.name)
               << ",\"applied_at\":" << quote(migration.applied_at)
               << "}";
    }
    output << "]}\n";
    return output.str();
}

std::string maintenance_result_json(const session_atlas::catalog::CatalogMaintenanceResult& result) {
    std::ostringstream output;
    output << "{\"ok\":" << (result.ok ? "true" : "false")
           << ",\"cancelled\":" << (result.cancelled ? "true" : "false")
           << ",\"action\":" << quote(result.action)
           << ",\"projects_checked\":" << result.projects_checked
           << ",\"projects_pruned\":" << result.projects_pruned
           << ",\"projects_rescanned\":" << result.projects_rescanned
           << ",\"changed_files\":" << result.changed_files
           << ",\"parse_errors\":" << result.parse_errors
           << ",\"patterns_updated\":" << result.patterns_updated
           << ",\"samples_checked\":" << result.samples_checked
           << ",\"samples_updated\":" << result.samples_updated
           << ",\"message\":" << quote(result.message)
           << "}\n";
    return output.str();
}

std::string action_result_json(const session_atlas::catalog::FileActionResult& result) {
    std::ostringstream output;
    output << "{\"ok\":" << (result.ok ? "true" : "false")
           << ",\"action\":" << quote(result.action)
           << ",\"target\":" << quote(result.target)
           << ",\"message\":" << quote(result.message)
           << "}\n";
    return output.str();
}

std::string export_result_json(const session_atlas::catalog::CatalogExportResult& result) {
    std::ostringstream output;
    output << "{\"ok\":" << (result.ok ? "true" : "false")
           << ",\"action\":" << quote(result.action)
           << ",\"format\":" << quote(result.format)
           << ",\"target\":" << quote(result.target)
           << ",\"rows_exported\":" << result.rows_exported
           << ",\"bytes_written\":" << result.bytes_written
           << ",\"message\":" << quote(result.message)
           << "}\n";
    return output.str();
}

enum class OutputMode {
    Groups,
    Detail,
    PlaylistPreview,
    Stats,
    Lookups,
    Analytics,
    SampleStats,
    Samples,
    SampleSimilar,
    SampleSources,
    SampleResolution,
    MidiStats,
    MidiPatterns,
    MidiDetail,
    MidiSimilar,
    HealthIssues,
    RefreshHealthProject,
    RefreshHealthGroup,
    RefreshHealthAll,
    MaintenanceStatus,
    OptimizeDatabase,
    VacuumDatabase,
    PruneDeleted,
    RescanChanged,
    BuildMidiFeatures,
    BuildSampleFeatures,
    ScanErrors,
    UserState,
    SetUserState,
    OpenFlp,
    RevealFlp,
    OpenPath,
    RevealPath,
    CopyPath,
    ExportJson,
    ExportCsv,
    ExportMidi,
    RevealMidi,
};

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    std::filesystem::path database;
    std::filesystem::path sqlite_dll;
    session_atlas::catalog::CatalogQueryOptions options;
    session_atlas::catalog::SampleQueryOptions sample_options;
    session_atlas::catalog::SampleSimilarityOptions sample_similarity_options;
    session_atlas::catalog::MidiPatternQueryOptions midi_options;
    session_atlas::catalog::MidiSimilarityOptions midi_similarity_options;
    session_atlas::catalog::HealthIssueQueryOptions health_options;
    OutputMode mode = OutputMode::Groups;
    double tempo_bucket_size = 5.0;
    std::int64_t midi_detail_id = 0;
    std::int64_t refresh_project_id = 0;
    std::string detail_group_key;
    std::string refresh_group_key;
    std::string sample_path_arg;
    session_atlas::catalog::UserStateRecord user_state;
    bool show_timing = false;
    std::filesystem::path action_path;
    std::filesystem::path export_path;
    std::vector<std::string> export_group_keys;
    std::int64_t export_midi_pattern_id = 0;
    std::optional<std::uint16_t> export_midi_source_channel;

    for (int index = 1; index < argc; ++index) {
#ifdef _WIN32
        const std::wstring arg = argv[index];
#else
        const std::string arg = argv[index];
#endif
        if (equals_arg(arg, "--sqlite-dll")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            sqlite_dll = argv[index];
        } else if (equals_arg(arg, "--groups")) {
            mode = OutputMode::Groups;
        } else if (equals_arg(arg, "--detail")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::Detail;
            detail_group_key = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--playlist-preview")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::PlaylistPreview;
            detail_group_key = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--stats")) {
            mode = OutputMode::Stats;
        } else if (equals_arg(arg, "--lookups")) {
            mode = OutputMode::Lookups;
        } else if (equals_arg(arg, "--analytics")) {
            mode = OutputMode::Analytics;
        } else if (equals_arg(arg, "--sample-stats")) {
            mode = OutputMode::SampleStats;
        } else if (equals_arg(arg, "--samples")) {
            mode = OutputMode::Samples;
        } else if (equals_arg(arg, "--sample-similar")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::SampleSimilar;
            sample_similarity_options.sample_key = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--sample-sources")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::SampleSources;
            sample_path_arg = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--sample-resolution")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::SampleResolution;
            sample_path_arg = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--midi-stats")) {
            mode = OutputMode::MidiStats;
        } else if (equals_arg(arg, "--midi-patterns")) {
            mode = OutputMode::MidiPatterns;
        } else if (equals_arg(arg, "--midi-detail")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::MidiDetail;
            midi_detail_id = parse_int64(narrow_arg(argv[index]), 0);
        } else if (equals_arg(arg, "--midi-similar")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::MidiSimilar;
            midi_similarity_options.pattern_row_id = parse_int64(narrow_arg(argv[index]), 0);
        } else if (equals_arg(arg, "--midi-preserve-key")) {
            midi_similarity_options.ignore_key = false;
        } else if (equals_arg(arg, "--health-issues")) {
            mode = OutputMode::HealthIssues;
        } else if (equals_arg(arg, "--refresh-health-project")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::RefreshHealthProject;
            refresh_project_id = parse_int64(narrow_arg(argv[index]), 0);
        } else if (equals_arg(arg, "--refresh-health-group")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::RefreshHealthGroup;
            refresh_group_key = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--refresh-health-all")) {
            mode = OutputMode::RefreshHealthAll;
        } else if (equals_arg(arg, "--maintenance-status")) {
            mode = OutputMode::MaintenanceStatus;
        } else if (equals_arg(arg, "--optimize-db")) {
            mode = OutputMode::OptimizeDatabase;
        } else if (equals_arg(arg, "--vacuum-db")) {
            mode = OutputMode::VacuumDatabase;
        } else if (equals_arg(arg, "--prune-deleted")) {
            mode = OutputMode::PruneDeleted;
        } else if (equals_arg(arg, "--rescan-changed")) {
            mode = OutputMode::RescanChanged;
        } else if (equals_arg(arg, "--build-midi-features")) {
            mode = OutputMode::BuildMidiFeatures;
        } else if (equals_arg(arg, "--build-sample-features")) {
            mode = OutputMode::BuildSampleFeatures;
        } else if (equals_arg(arg, "--scan-errors")) {
            mode = OutputMode::ScanErrors;
        } else if (equals_arg(arg, "--user-state")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::UserState;
            user_state.group_key = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--set-user-state")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::SetUserState;
            user_state.group_key = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--open-flp")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::OpenFlp;
            detail_group_key = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--reveal-flp")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::RevealFlp;
            detail_group_key = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--open-path")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::OpenPath;
            action_path = argv[index];
        } else if (equals_arg(arg, "--reveal-path")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::RevealPath;
            action_path = argv[index];
        } else if (equals_arg(arg, "--copy-path")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::CopyPath;
            sample_path_arg = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--export-json")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::ExportJson;
            export_path = argv[index];
        } else if (equals_arg(arg, "--export-csv")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::ExportCsv;
            export_path = argv[index];
        } else if (equals_arg(arg, "--export-midi")) {
            if (index + 2 >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::ExportMidi;
            export_midi_pattern_id = parse_int64(narrow_arg(argv[++index]), 0);
            export_path = argv[++index];
        } else if (equals_arg(arg, "--reveal-midi")) {
            if (index + 2 >= argc) {
                print_usage();
                return 2;
            }
            mode = OutputMode::RevealMidi;
            export_midi_pattern_id = parse_int64(narrow_arg(argv[++index]), 0);
            export_path = argv[++index];
        } else if (equals_arg(arg, "--midi-channel")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            const auto value = parse_int64(narrow_arg(argv[index]), -1);
            if (value < 0 || value > 65535) {
                print_usage();
                return 2;
            }
            export_midi_source_channel = static_cast<std::uint16_t>(value);
        } else if (equals_arg(arg, "--export-group")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            export_group_keys.push_back(narrow_arg(argv[index]));
        } else if (equals_arg(arg, "--favorite")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            user_state.favorite = parse_bool(narrow_arg(argv[index]), user_state.favorite);
        } else if (equals_arg(arg, "--ignored")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            user_state.ignored = parse_bool(narrow_arg(argv[index]), user_state.ignored);
        } else if (equals_arg(arg, "--tags")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            user_state.tags = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--notes")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            user_state.notes = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--search")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            const auto value = narrow_arg(argv[index]);
            options.search = value;
            sample_options.search = value;
            midi_options.search = value;
            health_options.search = value;
        } else if (equals_arg(arg, "--plugin")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            options.plugin = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--vendor")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            options.vendor = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--key")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            options.key_signature = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--time-signature")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            options.time_signature = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--tag")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            options.tag = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--fl-major")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            options.fl_major = parse_int(narrow_arg(argv[index]), 0);
        } else if (equals_arg(arg, "--year")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            options.year = parse_int(narrow_arg(argv[index]), 0);
        } else if (equals_arg(arg, "--tempo-min")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            const auto value = parse_double(narrow_arg(argv[index]), 0.0);
            options.tempo_min = value;
            midi_options.tempo_min = value;
        } else if (equals_arg(arg, "--tempo-max")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            const auto value = parse_double(narrow_arg(argv[index]), 0.0);
            options.tempo_max = value;
            midi_options.tempo_max = value;
        } else if (equals_arg(arg, "--sample-extension")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            sample_options.extension = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--sample-status")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            sample_options.status = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--sample-key")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            sample_options.key_signature = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--sample-tempo-min")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            sample_options.tempo_min = parse_double(narrow_arg(argv[index]), 0.0);
        } else if (equals_arg(arg, "--sample-tempo-max")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            sample_options.tempo_max = parse_double(narrow_arg(argv[index]), 0.0);
        } else if (equals_arg(arg, "--sample-min-projects")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            sample_options.min_projects = parse_size(narrow_arg(argv[index]), 0);
        } else if (equals_arg(arg, "--midi-key")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            midi_options.key_signature = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--midi-min-notes")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            midi_options.min_notes = parse_size(narrow_arg(argv[index]), 0);
        } else if (equals_arg(arg, "--health-kind")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            health_options.kind = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--health-status")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            health_options.status = narrow_arg(argv[index]);
        } else if (equals_arg(arg, "--tempo-bucket")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            tempo_bucket_size = parse_double(narrow_arg(argv[index]), tempo_bucket_size);
        } else if (equals_arg(arg, "--timing")) {
            show_timing = true;
        } else if (equals_arg(arg, "--has-comments")) {
            options.has_comments = true;
        } else if (equals_arg(arg, "--has-missing-samples")) {
            options.has_missing_samples = true;
        } else if (equals_arg(arg, "--hide-ignored")) {
            options.hide_ignored = true;
        } else if (equals_arg(arg, "--favorite-only")) {
            options.favorite_only = true;
        } else if (equals_arg(arg, "--ignored-only")) {
            options.ignored_only = true;
        } else if (equals_arg(arg, "--has-midi")) {
            options.has_midi = true;
        } else if (equals_arg(arg, "--sort")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            const auto value = narrow_arg(argv[index]);
            options.sort = value;
            sample_options.sort = value;
            midi_options.sort = value;
        } else if (equals_arg(arg, "--asc")) {
            options.descending = false;
            sample_options.descending = false;
            midi_options.descending = false;
        } else if (equals_arg(arg, "--page")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            const auto value = parse_size(narrow_arg(argv[index]), options.page);
            options.page = value;
            sample_options.page = value;
            midi_options.page = value;
            health_options.page = value;
        } else if (equals_arg(arg, "--page-size")) {
            if (++index >= argc) {
                print_usage();
                return 2;
            }
            const auto value = parse_size(narrow_arg(argv[index]), options.page_size);
            options.page_size = value;
            sample_options.page_size = value;
            sample_similarity_options.limit = value;
            midi_options.page_size = value;
            midi_similarity_options.limit = value;
            health_options.page_size = value;
        } else if (equals_arg(arg, "--help") || equals_arg(arg, "-h")) {
            print_usage();
            return 0;
        } else if (database.empty()) {
            database = arg;
        } else {
            print_usage();
            return 2;
        }
    }

    if (database.empty()) {
        print_usage();
        return 2;
    }

    try {
        session_atlas::catalog::CatalogService service({
            .database_path = database,
            .sqlite_dll_path = sqlite_dll,
            .sample_search_roots = {},
            .ensure_schema_on_open = true,
        });
        service.open();
        const auto query_start = std::chrono::steady_clock::now();
        if (mode == OutputMode::Detail) {
            const auto detail = service.load_group_detail(detail_group_key);
            if (!detail) {
                std::cout << "null\n";
                return 1;
            }
            std::cout << detail_json(*detail);
        } else if (mode == OutputMode::PlaylistPreview) {
            const auto preview = service.load_playlist_preview(detail_group_key);
            if (!preview) {
                std::cout << "null\n";
                return 1;
            }
            std::cout << playlist_preview_summary_json(*preview);
        } else if (mode == OutputMode::Stats) {
            std::cout << stats_json(service.load_stats());
        } else if (mode == OutputMode::Lookups) {
            std::cout << lookups_json(service.load_lookups(options.page_size));
        } else if (mode == OutputMode::Analytics) {
            std::cout << analytics_json(service.load_analytics(options.page_size, tempo_bucket_size));
        } else if (mode == OutputMode::SampleStats) {
            std::cout << sample_library_stats_json(service.load_sample_library_stats());
        } else if (mode == OutputMode::Samples) {
            std::cout << samples_json(service.query_samples(sample_options));
        } else if (mode == OutputMode::SampleSimilar) {
            std::cout << sample_similarity_json(service.find_similar_samples(sample_similarity_options));
        } else if (mode == OutputMode::SampleSources) {
            std::cout << sample_sources_json(service.load_sample_source_projects(sample_path_arg, options.page_size));
        } else if (mode == OutputMode::SampleResolution) {
            std::cout << sample_resolution_json(service.load_sample_resolution(sample_path_arg));
        } else if (mode == OutputMode::MidiStats) {
            std::cout << midi_library_stats_json(service.load_midi_library_stats());
        } else if (mode == OutputMode::MidiPatterns) {
            std::cout << midi_patterns_json(service.query_midi_patterns(midi_options));
        } else if (mode == OutputMode::MidiDetail) {
            const auto pattern = service.load_midi_pattern_detail(midi_detail_id);
            if (!pattern) {
                std::cout << "null\n";
                return 1;
            }
            std::cout << midi_pattern_detail_json(*pattern);
        } else if (mode == OutputMode::MidiSimilar) {
            std::cout << midi_similarity_json(service.find_similar_midi_patterns(midi_similarity_options));
        } else if (mode == OutputMode::HealthIssues) {
            std::cout << health_issues_json(service.query_health_issues(health_options));
        } else if (mode == OutputMode::RefreshHealthProject) {
            std::cout << health_refresh_json(service.refresh_health_for_project(refresh_project_id));
        } else if (mode == OutputMode::RefreshHealthGroup) {
            std::cout << health_refresh_json(service.refresh_health_for_group(refresh_group_key));
        } else if (mode == OutputMode::RefreshHealthAll) {
            std::cout << health_refresh_json(service.refresh_health_for_all());
        } else if (mode == OutputMode::MaintenanceStatus) {
            std::cout << maintenance_status_json(service.load_maintenance_status());
        } else if (mode == OutputMode::OptimizeDatabase) {
            std::cout << maintenance_result_json(service.optimize_database());
        } else if (mode == OutputMode::VacuumDatabase) {
            std::cout << maintenance_result_json(service.vacuum_database());
        } else if (mode == OutputMode::PruneDeleted) {
            std::cout << maintenance_result_json(service.prune_deleted_projects());
        } else if (mode == OutputMode::RescanChanged) {
            std::cout << maintenance_result_json(service.rescan_changed_projects());
        } else if (mode == OutputMode::BuildMidiFeatures) {
            std::cout << maintenance_result_json(service.build_midi_features());
        } else if (mode == OutputMode::BuildSampleFeatures) {
            std::cout << maintenance_result_json(service.build_sample_features());
        } else if (mode == OutputMode::ScanErrors) {
            std::cout << scan_errors_json(service.load_scan_errors(options.page_size));
        } else if (mode == OutputMode::UserState) {
            std::ostringstream output;
            append_user_state(output, service.load_user_state(user_state.group_key));
            output << "\n";
            std::cout << output.str();
        } else if (mode == OutputMode::SetUserState) {
            service.save_user_state(user_state);
            std::ostringstream output;
            append_user_state(output, service.load_user_state(user_state.group_key));
            output << "\n";
            std::cout << output.str();
        } else if (mode == OutputMode::OpenFlp || mode == OutputMode::RevealFlp) {
            std::cout << action_result_json(mode == OutputMode::OpenFlp ? service.open_project(detail_group_key) : service.reveal_project(detail_group_key));
        } else if (mode == OutputMode::OpenPath) {
            std::cout << action_result_json(service.open_file_path(action_path));
        } else if (mode == OutputMode::RevealPath) {
            std::cout << action_result_json(service.reveal_file_path(action_path));
        } else if (mode == OutputMode::CopyPath) {
            std::cout << action_result_json(service.copy_path_text(sample_path_arg));
        } else if (mode == OutputMode::ExportJson) {
            session_atlas::catalog::CatalogExportRequest request;
            request.options = options;
            request.group_keys = export_group_keys;
            request.output_path = export_path;
            std::cout << export_result_json(service.export_groups_json(request));
        } else if (mode == OutputMode::ExportCsv) {
            session_atlas::catalog::CatalogExportRequest request;
            request.options = options;
            request.group_keys = export_group_keys;
            request.output_path = export_path;
            std::cout << export_result_json(service.export_groups_csv(request));
        } else if (mode == OutputMode::ExportMidi) {
            std::cout << export_result_json(service.export_midi_pattern({export_midi_pattern_id, export_path, export_midi_source_channel}));
        } else if (mode == OutputMode::RevealMidi) {
            std::cout << action_result_json(service.reveal_midi_pattern_export({export_midi_pattern_id, export_path, export_midi_source_channel}));
        } else {
            std::cout << groups_json(service.query_groups(options));
        }
        if (show_timing) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - query_start);
            std::cerr << "timing_us=" << elapsed.count() << "\n";
        }
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }

    return 0;
}
