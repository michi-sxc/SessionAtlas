#include "project_history.h"
#include "flp_utils.h"
#include "sqlite_store.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

namespace catalog = session_atlas::catalog;
namespace flp = session_atlas::flp;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

catalog::ProjectVersionFile version(std::int64_t id,
                                    std::string hash,
                                    double work_time,
                                    std::string modified,
                                    std::string name) {
    catalog::ProjectVersionFile file;
    file.project_id = id;
    file.project.file_name = std::move(name);
    file.project.group_name = "history test";
    file.project.sha256 = std::move(hash);
    file.project.time_spent_seconds = work_time;
    file.project.modified = std::move(modified);
    return file;
}

flp::Note note(std::uint32_t start, std::uint8_t velocity = 100) {
    flp::Note result;
    result.start_tick = start;
    result.duration_ticks = 96;
    result.pitch = 60;
    result.velocity = velocity;
    return result;
}

catalog::ProjectSnapshot snapshot(std::int64_t id, std::string hash, bool changed) {
    catalog::ProjectSnapshot result;
    result.project_id = id;
    result.project.sha256 = std::move(hash);
    result.project.fl_version = "25.2";
    result.project.tempo_bpm = changed ? 140.0 : 130.0;
    result.project.time_signature_summary = "4/4";

    flp::PlaylistPattern pattern;
    pattern.id = 1;
    pattern.name = changed ? "Renamed" : "Pattern 1";
    pattern.duration_ticks = 192;
    pattern.notes.push_back(note(changed ? 24 : 0, changed ? 127 : 100));
    result.preview.patterns.push_back(pattern);

    flp::PlaylistClip clip;
    clip.kind = flp::PlaylistClipKind::Pattern;
    clip.source_id = pattern.id;
    clip.name = pattern.name;
    clip.position_ticks = changed ? 192 : 0;
    clip.length_ticks = 192;
    clip.track_index = changed ? 2 : 1;
    result.preview.arrangements.push_back(flp::PlaylistArrangement{});
    result.preview.arrangements.back().clips.push_back(clip);

    flp::PlaylistChannel channel;
    channel.id = 1;
    channel.name = "Sampler";
    channel.pan = changed ? 32 : 0;
    result.preview.channels.push_back(channel);

    flp::MixerTrack mixer;
    mixer.index = 1;
    mixer.name = "Insert 1";
    mixer.volume = changed ? 10000 : 12800;
    result.preview.mixer.tracks.push_back(mixer);

    result.samples.push_back(catalog::SampleRecord{changed ? "new.wav" : "old.wav", {}, {}});
    return result;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: project_history_test <sqlite3.dll>\n";
        return 2;
    }

    const auto unique = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto root = std::filesystem::temp_directory_path() / ("session_atlas_history_test_" + unique);
    const auto database = root / "catalog.sqlite3";
    try {
        auto history = catalog::infer_project_history(
            "history",
            {
                version(1, "base", 60.0, "2026-01-01 10:00:00", "base.flp"),
                version(2, "base", 60.0, "2026-01-01 10:01:00", "copy.flp"),
                version(3, "edit-a", 120.0, "2026-01-01 11:00:00", "branch-a.flp"),
                version(4, "edit-b", 120.0, "2026-01-01 11:05:00", "branch-b.flp"),
            });
        require(history.versions.size() == 3, "identical copies should collapse into one history node");
        require(history.versions.front().duplicates.size() == 1, "collapsed node should retain duplicate path");
        require(history.versions[1].parent_project_id == 1 && history.versions[2].parent_project_id == 1,
                "same-work-time edits should branch from the lower-work-time ancestor");
        require(history.versions[1].parent_reason == "inferred from FL work time", "work-time reason should be visible");

        const auto diff = catalog::compare_project_snapshots(snapshot(1, "left", false), snapshot(2, "right", true));
        require(!diff.identical, "different hashes should be compared");
        require(!diff.patterns.empty(), "pattern changes should be detected");
        require(diff.patterns.front().kind == catalog::ProjectChangeKind::Moved,
                "moved note should take visual precedence over property changes");
        require(!diff.playlist_clips.empty() && diff.playlist_clips.front().kind == catalog::ProjectChangeKind::Moved,
                "moved playlist clips should not become remove/add pairs");
        require(!diff.channels.empty() && !diff.mixer_tracks.empty(), "channel and mixer changes should be detected");
        require(diff.assets.size() == 2, "sample replacement should report remove and add");

        auto id_before = snapshot(3, "id-left", false);
        auto id_after = snapshot(4, "id-right", false);
        id_after.preview.patterns.front().id = 9;
        id_after.preview.arrangements.front().clips.front().source_id = 9;
        const auto id_diff = catalog::compare_project_snapshots(id_before, id_after);
        require(id_diff.patterns.size() == 1, "content fingerprint should match a reordered pattern ID");
        require(id_diff.playlist_clips.empty(), "pattern ID aliases should keep unchanged clips matched");

        auto nan_before = snapshot(5, "nan-left", false);
        auto nan_after = snapshot(6, "nan-right", false);
        nan_before.preview.arrangements.front().clips.front().start_offset = std::numeric_limits<float>::quiet_NaN();
        nan_before.preview.arrangements.front().clips.front().end_offset = std::numeric_limits<float>::quiet_NaN();
        nan_after.preview.arrangements.front().clips.front().start_offset = std::numeric_limits<float>::quiet_NaN();
        nan_after.preview.arrangements.front().clips.front().end_offset = std::numeric_limits<float>::quiet_NaN();
        require(catalog::compare_project_snapshots(nan_before, nan_after).playlist_clips.empty(),
                "matching missing clip offsets should not become false modifications");

        auto arrangement_before = snapshot(7, "arr-left", false);
        auto arrangement_after = snapshot(8, "arr-right", false);
        arrangement_before.preview.arrangements.front().id = 1;
        arrangement_before.preview.arrangements.front().name = "Main";
        arrangement_before.preview.arrangements.push_back(flp::PlaylistArrangement{});
        arrangement_before.preview.arrangements.back().id = 2;
        arrangement_before.preview.arrangements.back().name = "Alt";
        arrangement_after.preview.arrangements.front().id = 1;
        arrangement_after.preview.arrangements.front().name = "Main";
        arrangement_after.preview.arrangements.push_back(flp::PlaylistArrangement{});
        arrangement_after.preview.arrangements.back().id = 2;
        arrangement_after.preview.arrangements.back().name = "Alt";
        arrangement_after.preview.arrangements.back().clips = arrangement_after.preview.arrangements.front().clips;
        arrangement_after.preview.arrangements.front().clips.clear();
        const auto arrangement_diff = catalog::compare_project_snapshots(arrangement_before, arrangement_after);
        require(arrangement_diff.arrangements.size() == 2, "arrangements should be paired before comparing clips");
        require(arrangement_diff.playlist_clips.size() == 2,
                "identical clips in different arrangements should remain separate remove and add changes");

        std::filesystem::create_directories(root);
        const auto export_source = root / "export-source.flp";
        {
            std::ofstream output(export_source, std::ios::binary);
            output << "before";
        }
        catalog::ProjectSnapshot export_snapshot;
        export_snapshot.project.path = export_source.string();
        export_snapshot.project.sha256 = flp::read_file_sha256(export_source);
        require(catalog::project_snapshot_file_matches(export_snapshot), "unchanged export source should pass its hash check");
        {
            std::ofstream output(export_source, std::ios::binary | std::ios::app);
            output << "after";
        }
        require(!catalog::project_snapshot_file_matches(export_snapshot),
                "modified export source should fail without starting a drag");

        catalog::CatalogStore store{argv[1]};
        store.open(database);
        store.ensure_schema();
        store.save_project_snapshot_cache("left", 1, "snapshot-v1");
        store.save_project_diff_cache("left", "right", 1, "diff-v1");
        require(store.load_project_snapshot_cache("left", 1) == "snapshot-v1", "snapshot cache should round-trip");
        require(!store.load_project_snapshot_cache("left", 2), "snapshot schema bump should invalidate snapshots");
        require(store.load_project_diff_cache("left", "right", 1) == "diff-v1", "diff cache should round-trip");
        require(!store.load_project_diff_cache("left", "right", 2), "diff schema bump should not reuse old diffs");
        require(store.load_project_snapshot_cache("left", 1) == "snapshot-v1",
                "diff schema bump should leave the snapshot cache valid");
        store.close();

        std::filesystem::remove_all(root);
        std::cout << "project history tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::error_code cleanup_error;
        std::filesystem::remove_all(root, cleanup_error);
        std::cerr << error.what() << '\n';
        return 1;
    }
}
