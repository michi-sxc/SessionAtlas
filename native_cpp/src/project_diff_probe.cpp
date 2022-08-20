#include "flp_utils.h"
#include "project_history.h"

#include <filesystem>
#include <iostream>

namespace catalog = session_atlas::catalog;
namespace flp = session_atlas::flp;

catalog::ProjectSnapshot load_snapshot(std::int64_t id, const std::filesystem::path& path) {
    catalog::ProjectSnapshot snapshot;
    snapshot.project_id = id;
    snapshot.project.path = flp::narrow_path(path);
    snapshot.project.file_name = flp::narrow_path(path.filename());
    snapshot.project.sha256 = flp::read_file_sha256(path);
    snapshot.preview = flp::parse_playlist_preview_file(
        path,
        flp::PlaylistPreviewParseOptions{.include_plugin_details = true});
    return snapshot;
}

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: session_atlas_diff_probe <before.flp> <after.flp>\n";
        return 2;
    }
    try {
        const auto before = load_snapshot(1, argv[1]);
        const auto after = load_snapshot(2, argv[2]);
        std::cout << catalog::project_diff_to_json(catalog::compare_project_snapshots(before, after)) << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
