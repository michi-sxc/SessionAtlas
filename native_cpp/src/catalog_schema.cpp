#include "catalog_schema.h"

namespace session_atlas::catalog {

std::string_view schema_sql() {
    return R"SQL(
PRAGMA foreign_keys = ON;

CREATE TABLE IF NOT EXISTS projects (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    path TEXT NOT NULL UNIQUE,
    file_name TEXT NOT NULL,
    folder TEXT NOT NULL,
    size INTEGER NOT NULL,
    modified TEXT,
    created_fs TEXT,
    sha256 TEXT NOT NULL,
    group_key TEXT NOT NULL,
    group_name TEXT NOT NULL,
    duplicate_reason TEXT,
    parsed_at TEXT NOT NULL,
    parse_error TEXT,
    fl_version TEXT,
    fl_build INTEGER,
    title TEXT,
    comments TEXT,
    genre TEXT,
    artists TEXT,
    created_on TEXT,
    time_spent_seconds REAL,
    tempo_bpm REAL,
    key_signature TEXT,
    time_signature_summary TEXT NOT NULL DEFAULT '4/4',
    channel_count INTEGER,
    ppq INTEGER,
    plugin_count INTEGER NOT NULL DEFAULT 0,
    sample_count INTEGER NOT NULL DEFAULT 0,
    plugin_path_count INTEGER NOT NULL DEFAULT 0,
    text_event_count INTEGER NOT NULL DEFAULT 0,
    event_count INTEGER NOT NULL DEFAULT 0,
    unique_event_ids INTEGER NOT NULL DEFAULT 0,
    metadata_json TEXT NOT NULL,
    catalog_version INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX IF NOT EXISTS idx_projects_group_key ON projects(group_key);
CREATE INDEX IF NOT EXISTS idx_projects_sha256 ON projects(sha256);
CREATE INDEX IF NOT EXISTS idx_projects_modified ON projects(modified);
CREATE INDEX IF NOT EXISTS idx_projects_created_on ON projects(created_on);
CREATE INDEX IF NOT EXISTS idx_projects_catalog_group ON projects(parse_error, group_key, modified, size);
CREATE INDEX IF NOT EXISTS idx_projects_fl_version ON projects(fl_version);
CREATE INDEX IF NOT EXISTS idx_projects_tempo ON projects(tempo_bpm);
CREATE INDEX IF NOT EXISTS idx_projects_key_signature ON projects(key_signature);
CREATE INDEX IF NOT EXISTS idx_projects_parse_modified_size ON projects(parse_error, modified, size);
CREATE INDEX IF NOT EXISTS idx_projects_activity_year ON projects(parse_error, strftime('%Y', COALESCE(created_on, modified, created_fs)));

CREATE TABLE IF NOT EXISTS project_plugins (
    project_id INTEGER NOT NULL,
    plugin_name TEXT NOT NULL,
    plugin_path TEXT,
    vendor TEXT,
    FOREIGN KEY(project_id) REFERENCES projects(id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_project_plugins_project_id ON project_plugins(project_id);
CREATE INDEX IF NOT EXISTS idx_project_plugins_name ON project_plugins(plugin_name);
CREATE INDEX IF NOT EXISTS idx_project_plugins_name_nocase_project ON project_plugins(plugin_name COLLATE NOCASE, project_id);
CREATE INDEX IF NOT EXISTS idx_project_plugins_vendor_nocase_project ON project_plugins(vendor COLLATE NOCASE, project_id);

CREATE TABLE IF NOT EXISTS project_samples (
    project_id INTEGER NOT NULL,
    sample_path TEXT NOT NULL,
    tempo_min_bpm REAL,
    tempo_max_bpm REAL,
    FOREIGN KEY(project_id) REFERENCES projects(id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_project_samples_project_id ON project_samples(project_id);
CREATE INDEX IF NOT EXISTS idx_project_samples_path ON project_samples(sample_path);
CREATE INDEX IF NOT EXISTS idx_project_samples_path_project ON project_samples(sample_path, project_id);
CREATE INDEX IF NOT EXISTS idx_project_samples_path_nocase_project ON project_samples(sample_path COLLATE NOCASE, project_id);
CREATE INDEX IF NOT EXISTS idx_project_samples_sample_key_project ON project_samples(lower(trim(sample_path)), project_id);
CREATE INDEX IF NOT EXISTS idx_project_samples_project_sample_key ON project_samples(project_id, lower(trim(sample_path)));
CREATE INDEX IF NOT EXISTS idx_project_samples_tempo_sample_key ON project_samples(tempo_min_bpm, tempo_max_bpm, lower(trim(sample_path)));

CREATE TABLE IF NOT EXISTS project_sample_keys (
    project_id INTEGER NOT NULL,
    sample_path TEXT NOT NULL,
    key_signature TEXT NOT NULL,
    UNIQUE(project_id, sample_path, key_signature),
    FOREIGN KEY(project_id) REFERENCES projects(id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_project_sample_keys_project_sample ON project_sample_keys(project_id, lower(trim(sample_path)));
CREATE INDEX IF NOT EXISTS idx_project_sample_keys_key_sample ON project_sample_keys(key_signature, lower(trim(sample_path)), project_id);

CREATE TABLE IF NOT EXISTS sample_features (
    sample_key TEXT PRIMARY KEY,
    resolved_path TEXT NOT NULL,
    file_size INTEGER NOT NULL DEFAULT 0,
    modified TEXT,
    feature_version INTEGER NOT NULL DEFAULT 0,
    feature_blob BLOB,
    updated_at TEXT NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_sample_features_version ON sample_features(feature_version);

CREATE TABLE IF NOT EXISTS project_time_signatures (
    project_id INTEGER NOT NULL,
    signature TEXT NOT NULL,
    sort_index INTEGER NOT NULL DEFAULT 0,
    UNIQUE(project_id, signature),
    FOREIGN KEY(project_id) REFERENCES projects(id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_project_time_signatures_project_id ON project_time_signatures(project_id);
CREATE INDEX IF NOT EXISTS idx_project_time_signatures_signature_project ON project_time_signatures(signature, project_id);

CREATE TABLE IF NOT EXISTS project_health (
    project_id INTEGER PRIMARY KEY,
    checked_at TEXT NOT NULL,
    checked_sample_count INTEGER NOT NULL DEFAULT 0,
    missing_sample_count INTEGER NOT NULL DEFAULT 0,
    unresolved_sample_count INTEGER NOT NULL DEFAULT 0,
    deferred_sample_count INTEGER NOT NULL DEFAULT 0,
    checked_plugin_path_count INTEGER NOT NULL DEFAULT 0,
    missing_plugin_path_count INTEGER NOT NULL DEFAULT 0,
    unresolved_plugin_path_count INTEGER NOT NULL DEFAULT 0,
    deferred_plugin_path_count INTEGER NOT NULL DEFAULT 0,
    FOREIGN KEY(project_id) REFERENCES projects(id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS project_health_items (
    project_id INTEGER NOT NULL,
    kind TEXT NOT NULL,
    label TEXT,
    path TEXT NOT NULL,
    exists_on_disk INTEGER NOT NULL,
    resolved_path TEXT,
    status TEXT NOT NULL DEFAULT 'missing',
    reason TEXT,
    FOREIGN KEY(project_id) REFERENCES projects(id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_project_health_items_project_id ON project_health_items(project_id);
CREATE INDEX IF NOT EXISTS idx_project_health_items_kind_exists ON project_health_items(kind, exists_on_disk);
CREATE INDEX IF NOT EXISTS idx_project_health_items_status_kind_project ON project_health_items(status, kind, project_id);
CREATE INDEX IF NOT EXISTS idx_project_health_items_kind_path_nocase ON project_health_items(kind, path COLLATE NOCASE);
CREATE INDEX IF NOT EXISTS idx_project_health_items_kind_sample_key ON project_health_items(kind, lower(trim(path)));

CREATE TABLE IF NOT EXISTS project_midi_patterns (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    project_id INTEGER NOT NULL,
    pattern_id INTEGER NOT NULL,
    pattern_name TEXT NOT NULL,
    tempo_bpm REAL,
    ppq INTEGER,
    key_signature TEXT,
    key_root TEXT,
    key_mode TEXT,
    key_confidence REAL,
    note_count INTEGER NOT NULL DEFAULT 0,
    channel_count INTEGER NOT NULL DEFAULT 0,
    duration_ticks INTEGER NOT NULL DEFAULT 0,
    duration_beats REAL NOT NULL DEFAULT 0,
    pitch_min INTEGER,
    pitch_max INTEGER,
    notes_json TEXT NOT NULL,
    channels_json TEXT,
    feature_version INTEGER NOT NULL DEFAULT 0,
    feature_blob BLOB,
    updated_at TEXT NOT NULL,
    UNIQUE(project_id, pattern_id),
    FOREIGN KEY(project_id) REFERENCES projects(id) ON DELETE CASCADE
);

CREATE INDEX IF NOT EXISTS idx_project_midi_patterns_project_id ON project_midi_patterns(project_id);
CREATE INDEX IF NOT EXISTS idx_project_midi_patterns_key ON project_midi_patterns(key_signature);
CREATE INDEX IF NOT EXISTS idx_project_midi_patterns_tempo ON project_midi_patterns(tempo_bpm);
CREATE INDEX IF NOT EXISTS idx_project_midi_patterns_note_count ON project_midi_patterns(note_count);
CREATE INDEX IF NOT EXISTS idx_project_midi_patterns_key_notes_tempo ON project_midi_patterns(key_signature, note_count, tempo_bpm);
CREATE INDEX IF NOT EXISTS idx_project_midi_patterns_project_key_notes ON project_midi_patterns(project_id, key_signature, note_count);
CREATE INDEX IF NOT EXISTS idx_project_midi_patterns_project_pattern ON project_midi_patterns(project_id, pattern_id);

CREATE TABLE IF NOT EXISTS project_user_state (
    group_key TEXT PRIMARY KEY,
    favorite INTEGER NOT NULL DEFAULT 0,
    ignored INTEGER NOT NULL DEFAULT 0,
    tags TEXT,
    notes TEXT,
    updated_at TEXT NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_project_user_state_flags ON project_user_state(favorite, ignored);

CREATE TABLE IF NOT EXISTS scan_errors (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    created_at TEXT NOT NULL,
    path TEXT NOT NULL,
    message TEXT NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_scan_errors_created_at ON scan_errors(created_at);
CREATE INDEX IF NOT EXISTS idx_scan_errors_path ON scan_errors(path);

CREATE TABLE IF NOT EXISTS project_snapshots (
    sha256 TEXT NOT NULL,
    parser_schema_version INTEGER NOT NULL,
    snapshot_blob BLOB NOT NULL,
    updated_at TEXT NOT NULL,
    PRIMARY KEY(sha256, parser_schema_version)
);

CREATE TABLE IF NOT EXISTS project_diffs (
    left_sha256 TEXT NOT NULL,
    right_sha256 TEXT NOT NULL,
    diff_schema_version INTEGER NOT NULL,
    diff_blob BLOB NOT NULL,
    updated_at TEXT NOT NULL,
    PRIMARY KEY(left_sha256, right_sha256, diff_schema_version)
);

CREATE INDEX IF NOT EXISTS idx_project_snapshots_updated ON project_snapshots(updated_at);
CREATE INDEX IF NOT EXISTS idx_project_diffs_updated ON project_diffs(updated_at);

CREATE TABLE IF NOT EXISTS catalog_schema_migrations (
    version INTEGER PRIMARY KEY,
    name TEXT NOT NULL,
    applied_at TEXT NOT NULL
);
)SQL";
}

std::string_view sqlite_probe_sql() {
    return R"SQL(
SELECT
    projects.id,
    projects.group_key,
    projects.group_name,
    projects.file_name,
    projects.folder,
    projects.modified,
    projects.fl_version,
    projects.tempo_bpm,
    projects.plugin_count,
    projects.sample_count,
    projects.event_count
FROM projects
ORDER BY datetime(COALESCE(projects.modified, '1970-01-01')) DESC, projects.group_name COLLATE NOCASE ASC;
)SQL";
}

}  // namespace session_atlas::catalog
