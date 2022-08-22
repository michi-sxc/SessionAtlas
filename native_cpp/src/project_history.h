#pragma once

#include "catalog_types.h"
#include "playlist_preview.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace session_atlas::catalog {

inline constexpr int kProjectSnapshotSchemaVersion = 1;
inline constexpr int kProjectDiffSchemaVersion = 2;

enum class ProjectChangeKind {
    Unchanged,
    Added,
    Removed,
    Modified,
    Moved,
};

struct ProjectVersionFile {
    std::int64_t project_id = 0;
    ProjectRecord project;
};

struct ProjectVersion {
    std::int64_t project_id = 0;
    ProjectRecord project;
    std::vector<ProjectVersionFile> duplicates;
    std::optional<std::int64_t> parent_project_id;
    double parent_confidence = 0.0;
    std::string parent_reason;
};

struct ProjectHistory {
    std::string group_key;
    std::string group_name;
    std::vector<ProjectVersion> versions;
};

struct ProjectSnapshot {
    std::int64_t project_id = 0;
    ProjectRecord project;
    std::vector<PluginRecord> plugins;
    std::vector<SampleRecord> samples;
    session_atlas::flp::PlaylistPreview preview;
};

struct FieldChange {
    std::string field;
    std::string before;
    std::string after;
};

struct NoteDiff {
    ProjectChangeKind kind = ProjectChangeKind::Unchanged;
    std::optional<session_atlas::flp::Note> before;
    std::optional<session_atlas::flp::Note> after;
    std::vector<std::string> changed_fields;
};

struct PatternDiff {
    ProjectChangeKind kind = ProjectChangeKind::Unchanged;
    std::optional<std::uint32_t> before_id;
    std::optional<std::uint32_t> after_id;
    std::string before_name;
    std::string after_name;
    std::vector<FieldChange> fields;
    std::vector<NoteDiff> notes;
};

struct PlaylistClipDiff {
    ProjectChangeKind kind = ProjectChangeKind::Unchanged;
    std::optional<session_atlas::flp::PlaylistClip> before;
    std::optional<session_atlas::flp::PlaylistClip> after;
    std::vector<FieldChange> fields;
};

struct PlaylistArrangementDiff {
    ProjectChangeKind kind = ProjectChangeKind::Unchanged;
    int before_index = -1;
    int after_index = -1;
    std::optional<std::uint32_t> before_id;
    std::optional<std::uint32_t> after_id;
    std::string before_name;
    std::string after_name;
    std::vector<PlaylistClipDiff> clips;
};

struct ChannelDiff {
    ProjectChangeKind kind = ProjectChangeKind::Unchanged;
    std::optional<std::uint32_t> before_id;
    std::optional<std::uint32_t> after_id;
    std::string before_name;
    std::string after_name;
    std::vector<FieldChange> fields;
};

struct MixerTrackDiff {
    ProjectChangeKind kind = ProjectChangeKind::Unchanged;
    int before_index = -1;
    int after_index = -1;
    std::string before_name;
    std::string after_name;
    std::vector<FieldChange> fields;
};

struct AssetDiff {
    ProjectChangeKind kind = ProjectChangeKind::Unchanged;
    std::string type;
    std::string before;
    std::string after;
};

struct ProjectDiffSummary {
    std::size_t added = 0;
    std::size_t removed = 0;
    std::size_t modified = 0;
    std::size_t moved = 0;
};

struct ProjectDiff {
    std::int64_t before_project_id = 0;
    std::int64_t after_project_id = 0;
    std::string before_sha256;
    std::string after_sha256;
    bool identical = false;
    ProjectDiffSummary summary;
    std::vector<FieldChange> metadata;
    std::vector<PatternDiff> patterns;
    std::vector<PlaylistArrangementDiff> arrangements;
    std::vector<PlaylistClipDiff> playlist_clips;
    std::vector<ChannelDiff> channels;
    std::vector<MixerTrackDiff> mixer_tracks;
    std::vector<AssetDiff> assets;
};

struct ProjectComparison {
    ProjectSnapshot before;
    ProjectSnapshot after;
    ProjectDiff diff;
};

ProjectHistory infer_project_history(std::string group_key, std::vector<ProjectVersionFile> files);
ProjectDiff compare_project_snapshots(const ProjectSnapshot& before, const ProjectSnapshot& after);
bool project_snapshot_file_matches(const ProjectSnapshot& snapshot) noexcept;
std::string project_history_to_json(const ProjectHistory& history);
std::string project_diff_to_json(const ProjectDiff& diff);
const char* project_change_kind_name(ProjectChangeKind kind) noexcept;

}  // namespace session_atlas::catalog
