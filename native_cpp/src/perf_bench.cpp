#include "catalog_service.h"
#include "flp_parser.h"
#include "playlist_preview.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct Args {
    std::filesystem::path flp_path;
    std::filesystem::path database_path;
    std::filesystem::path sqlite_dll_path;
    std::string search = "kick";
    std::size_t page_size = 100;
    int repeats = 5;
};

struct TimingStats {
    double min_ms = std::numeric_limits<double>::max();
    double max_ms = 0.0;
    double total_ms = 0.0;
    int count = 0;

    void add(double value_ms) {
        min_ms = std::min(min_ms, value_ms);
        max_ms = std::max(max_ms, value_ms);
        total_ms += value_ms;
        ++count;
    }

    double average_ms() const {
        return count > 0 ? total_ms / static_cast<double>(count) : 0.0;
    }
};

struct ArrangementStats {
    std::string name;
    std::size_t clips = 0;
    std::size_t tracks = 0;
    std::size_t populated_tracks = 0;
    std::uint32_t duration_ticks = 0;
};

double elapsed_ms(Clock::time_point start, Clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

std::string narrow_arg(
#ifdef _WIN32
    const std::wstring& value
#else
    const std::string& value
#endif
) {
#ifdef _WIN32
    return std::filesystem::path(value).string();
#else
    return value;
#endif
}

std::filesystem::path path_arg(
#ifdef _WIN32
    const std::wstring& value
#else
    const std::string& value
#endif
) {
    return std::filesystem::path(value);
}

void print_usage() {
    std::cout << "Usage: session_atlas_perf_bench [--flp <file.flp>] [--database <catalog.sqlite3>] "
                 "[--sqlite-dll <sqlite3.dll>] [--search <text>] [--page-size <n>] [--repeats <n>]\n";
}

std::size_t parse_size(const std::string& value, std::size_t fallback) {
    try {
        const auto parsed = std::stoull(value);
        return static_cast<std::size_t>(std::max<unsigned long long>(1, parsed));
    } catch (...) {
        return fallback;
    }
}

int parse_int(const std::string& value, int fallback) {
    try {
        return std::max(1, std::stoi(value));
    } catch (...) {
        return fallback;
    }
}

#ifdef _WIN32
Args parse_args(int argc, wchar_t** argv) {
#else
Args parse_args(int argc, char** argv) {
#endif
    Args args;
    for (int index = 1; index < argc; ++index) {
#ifdef _WIN32
        const std::wstring arg = argv[index];
        const auto arg_text = narrow_arg(arg);
#else
        const std::string arg = argv[index];
        const auto& arg_text = arg;
#endif
        const auto take_value = [&](const char* name) {
            if (index + 1 >= argc) {
                throw std::runtime_error(std::string("Missing value for ") + name);
            }
            ++index;
        };
        if (arg_text == "--help" || arg_text == "-h") {
            print_usage();
            std::exit(0);
        }
        if (arg_text == "--flp") {
            take_value("--flp");
            args.flp_path = path_arg(argv[index]);
        } else if (arg_text == "--database") {
            take_value("--database");
            args.database_path = path_arg(argv[index]);
        } else if (arg_text == "--sqlite-dll") {
            take_value("--sqlite-dll");
            args.sqlite_dll_path = path_arg(argv[index]);
        } else if (arg_text == "--search") {
            take_value("--search");
            args.search = narrow_arg(argv[index]);
        } else if (arg_text == "--page-size") {
            take_value("--page-size");
            args.page_size = parse_size(narrow_arg(argv[index]), args.page_size);
        } else if (arg_text == "--repeats") {
            take_value("--repeats");
            args.repeats = parse_int(narrow_arg(argv[index]), args.repeats);
        } else if (args.flp_path.empty()) {
            args.flp_path = path_arg(argv[index]);
        } else {
            throw std::runtime_error("Unexpected argument: " + arg_text);
        }
    }
    return args;
}

void run_playlist_benchmark(const std::filesystem::path& flp_path, int repeats) {
    session_atlas::flp::ParseOptions options;
    options.keep_events = true;
    options.include_text_events = false;
    options.include_embedded_strings = false;
    options.include_plugin_details = false;
    options.include_note_names = false;
    options.include_catalog_records = false;
    options.include_event_labels = false;

    TimingStats parse_stats;
    TimingStats preview_stats;
    std::size_t events = 0;
    std::size_t arrangements = 0;
    std::size_t clips = 0;
    std::size_t tracks = 0;
    std::size_t populated_tracks = 0;
    std::size_t patterns = 0;
    std::size_t channels = 0;
    std::size_t mixer_tracks = 0;
    std::size_t automation_points = 0;
    std::vector<ArrangementStats> arrangement_stats;

    for (int run = 0; run < repeats; ++run) {
        const auto parse_start = Clock::now();
        auto metadata = session_atlas::flp::parse_file(flp_path, options);
        const auto parse_end = Clock::now();
        auto preview = session_atlas::flp::extract_playlist_preview(metadata);
        const auto preview_end = Clock::now();

        parse_stats.add(elapsed_ms(parse_start, parse_end));
        preview_stats.add(elapsed_ms(parse_end, preview_end));
        events = metadata.events.size();
        arrangements = preview.arrangements.size();
        clips = 0;
        tracks = 0;
        populated_tracks = 0;
        automation_points = 0;
        for (const auto& channel : preview.channels) {
            automation_points += channel.automation_points.size();
        }
        for (const auto& arrangement : preview.arrangements) {
            clips += arrangement.clips.size();
            tracks += arrangement.tracks.size();
            for (const auto& track : arrangement.tracks) {
                if (!track.clips.empty()) {
                    ++populated_tracks;
                }
            }
        }
        patterns = preview.patterns.size();
        channels = preview.channels.size();
        mixer_tracks = preview.mixer.tracks.size();
        arrangement_stats.clear();
        arrangement_stats.reserve(preview.arrangements.size());
        for (const auto& arrangement : preview.arrangements) {
            ArrangementStats stats;
            stats.name = arrangement.name;
            stats.clips = arrangement.clips.size();
            stats.tracks = arrangement.tracks.size();
            stats.duration_ticks = arrangement.duration_ticks;
            for (const auto& track : arrangement.tracks) {
                if (!track.clips.empty()) {
                    ++stats.populated_tracks;
                }
            }
            arrangement_stats.push_back(std::move(stats));
        }
    }

    std::cout << "playlist_bench"
              << " repeats=" << repeats
              << " parse_avg_ms=" << parse_stats.average_ms()
              << " parse_min_ms=" << parse_stats.min_ms
              << " preview_avg_ms=" << preview_stats.average_ms()
              << " preview_min_ms=" << preview_stats.min_ms
              << " events=" << events
              << " arrangements=" << arrangements
              << " clips=" << clips
              << " tracks=" << tracks
              << " populated_tracks=" << populated_tracks
              << " patterns=" << patterns
              << " channels=" << channels
              << " mixer_tracks=" << mixer_tracks
              << " automation_points=" << automation_points
              << "\n";
    for (std::size_t index = 0; index < arrangement_stats.size(); ++index) {
        const auto& stats = arrangement_stats[index];
        std::cout << "arrangement_bench"
                  << " index=" << index
                  << " name=\"" << stats.name << "\""
                  << " clips=" << stats.clips
                  << " tracks=" << stats.tracks
                  << " populated_tracks=" << stats.populated_tracks
                  << " duration_ticks=" << stats.duration_ticks
                  << "\n";
    }
}

void run_query_benchmark(const Args& args) {
    session_atlas::catalog::CatalogServiceConfig config;
    config.database_path = args.database_path;
    config.sqlite_dll_path = args.sqlite_dll_path;
    config.ensure_schema_on_open = true;
    session_atlas::catalog::CatalogService service(config);
    service.open();

    session_atlas::catalog::SampleQueryOptions sample_options;
    sample_options.search = args.search;
    sample_options.page_size = args.page_size;

    session_atlas::catalog::MidiPatternQueryOptions midi_options;
    midi_options.search = args.search;
    midi_options.page_size = args.page_size;

    TimingStats sample_stats;
    TimingStats sample_similarity_stats;
    TimingStats midi_stats;
    std::size_t sample_total = 0;
    std::size_t sample_rows = 0;
    std::size_t sample_similarity_candidates = 0;
    std::size_t sample_similarity_rows = 0;
    std::size_t midi_total = 0;
    std::size_t midi_rows = 0;
    for (int run = 0; run < args.repeats; ++run) {
        auto start = Clock::now();
        auto sample_result = service.query_samples(sample_options);
        auto end = Clock::now();
        sample_stats.add(elapsed_ms(start, end));
        sample_total = sample_result.total_samples;
        sample_rows = sample_result.rows.size();
        if (!sample_result.rows.empty()) {
            session_atlas::catalog::SampleSimilarityOptions similarity_options;
            similarity_options.sample_key = sample_result.rows.front().sample_key;
            similarity_options.limit = std::min<std::size_t>(100, args.page_size);
            start = Clock::now();
            auto similarity_result = service.find_similar_samples(similarity_options);
            end = Clock::now();
            sample_similarity_stats.add(elapsed_ms(start, end));
            sample_similarity_candidates = similarity_result.candidates_scored;
            sample_similarity_rows = similarity_result.rows.size();
        }

        start = Clock::now();
        auto midi_result = service.query_midi_patterns(midi_options);
        end = Clock::now();
        midi_stats.add(elapsed_ms(start, end));
        midi_total = midi_result.total_patterns;
        midi_rows = midi_result.rows.size();
    }

    std::cout << "query_bench"
              << " repeats=" << args.repeats
              << " search=\"" << args.search << "\""
              << " page_size=" << args.page_size
              << " sample_avg_ms=" << sample_stats.average_ms()
              << " sample_min_ms=" << sample_stats.min_ms
              << " sample_total=" << sample_total
              << " sample_rows=" << sample_rows
              << " sample_similarity_avg_ms=" << sample_similarity_stats.average_ms()
              << " sample_similarity_min_ms=" << (sample_similarity_stats.count > 0 ? sample_similarity_stats.min_ms : 0.0)
              << " sample_similarity_candidates=" << sample_similarity_candidates
              << " sample_similarity_rows=" << sample_similarity_rows
              << " midi_avg_ms=" << midi_stats.average_ms()
              << " midi_min_ms=" << midi_stats.min_ms
              << " midi_total=" << midi_total
              << " midi_rows=" << midi_rows
              << "\n";
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        const auto args = parse_args(argc, argv);
        if (args.flp_path.empty() && args.database_path.empty()) {
            print_usage();
            return 2;
        }
        if (!args.flp_path.empty()) {
            run_playlist_benchmark(args.flp_path, args.repeats);
        }
        if (!args.database_path.empty()) {
            run_query_benchmark(args);
        }
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
