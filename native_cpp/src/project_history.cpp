#include "project_history.h"

#include "flp_utils.h"
#include "json_writer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace session_atlas::catalog {
namespace {

using session_atlas::flp::MixerTrack;
using session_atlas::flp::Note;
using session_atlas::flp::PlaylistChannel;
using session_atlas::flp::PlaylistClip;
using session_atlas::flp::PlaylistPattern;

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

std::string normalized_path(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');
    return lower(std::move(value));
}

std::string value(bool input) {
    return input ? "true" : "false";
}

template <typename T>
std::string value(T input) {
    if constexpr (std::is_floating_point_v<T>) {
        if (std::isnan(input)) {
            return "not set";
        }
    }
    return std::to_string(input);
}

std::string value(const std::string& input) {
    return input;
}

template <typename T>
std::string value(const std::optional<T>& input) {
    return input ? value(*input) : std::string{};
}

template <typename T>
bool same_value(const T& before, const T& after) {
    if constexpr (std::is_floating_point_v<T>) {
        // missing numeric fields parse as NaN, treat two missing values as equal
        return before == after || (std::isnan(before) && std::isnan(after));
    }
    return before == after;
}

template <typename T>
void changed(std::vector<FieldChange>& output, std::string_view field, const T& before, const T& after) {
    if (!same_value(before, after)) {
        output.push_back(FieldChange{std::string(field), value(before), value(after)});
    }
}

void count(ProjectDiffSummary& summary, ProjectChangeKind kind) {
    switch (kind) {
        case ProjectChangeKind::Added: ++summary.added; break;
        case ProjectChangeKind::Removed: ++summary.removed; break;
        case ProjectChangeKind::Modified: ++summary.modified; break;
        case ProjectChangeKind::Moved: ++summary.moved; break;
        case ProjectChangeKind::Unchanged: break;
    }
}

auto chronology_key(const ProjectVersionFile& file) {
    return std::tie(file.project.modified, file.project.created_fs, file.project_id);
}

auto version_order_key(const ProjectVersion& version) {
    const bool missing_time = !version.project.time_spent_seconds;
    return std::tuple{missing_time,
                      version.project.time_spent_seconds.value_or(0.0),
                      version.project.modified,
                      version.project_id};
}

std::uint64_t fnv(std::uint64_t hash, std::uint64_t input) {
    constexpr std::uint64_t prime = 1099511628211ULL;
    for (int index = 0; index < 8; ++index) {
        hash ^= input & 0xffU;
        hash *= prime;
        input >>= 8U;
    }
    return hash;
}

std::uint64_t note_hash(const Note& note) {
    std::uint64_t hash = 1469598103934665603ULL;
    hash = fnv(hash, note.start_tick);
    hash = fnv(hash, note.flags);
    hash = fnv(hash, note.channel);
    hash = fnv(hash, note.duration_ticks);
    hash = fnv(hash, note.pitch);
    hash = fnv(hash, note.group);
    hash = fnv(hash, note.fine_pitch);
    hash = fnv(hash, note.note_repeat);
    hash = fnv(hash, note.release);
    hash = fnv(hash, note.midi_channel);
    hash = fnv(hash, note.pan);
    hash = fnv(hash, note.velocity);
    hash = fnv(hash, note.mod_x);
    return fnv(hash, note.mod_y);
}

std::uint64_t pattern_fingerprint(const PlaylistPattern& pattern) {
    std::vector<std::uint64_t> notes;
    notes.reserve(pattern.notes.size());
    for (const auto& note : pattern.notes) {
        notes.push_back(note_hash(note));
    }
    std::sort(notes.begin(), notes.end());
    std::uint64_t hash = fnv(1469598103934665603ULL, pattern.duration_ticks);
    for (const auto note : notes) {
        hash = fnv(hash, note);
    }
    return hash;
}

auto note_identity(const Note& note) {
    return std::tuple{note.start_tick, note.duration_ticks, note.pitch, note.channel, note.group};
}

auto note_move_identity(const Note& note) {
    return std::tuple{note.duration_ticks, note.pitch, note.channel, note.group};
}

bool same_note(const Note& left, const Note& right) {
    return note_hash(left) == note_hash(right);
}

std::vector<std::string> note_fields(const Note& before, const Note& after) {
    std::vector<std::string> fields;
    const auto add = [&](std::string_view field, auto left, auto right) {
        if (left != right) {
            fields.emplace_back(field);
        }
    };
    add("start", before.start_tick, after.start_tick);
    add("duration", before.duration_ticks, after.duration_ticks);
    add("pitch", before.pitch, after.pitch);
    add("flags", before.flags, after.flags);
    add("channel", before.channel, after.channel);
    add("group", before.group, after.group);
    add("fine pitch", before.fine_pitch, after.fine_pitch);
    add("note repeat", before.note_repeat, after.note_repeat);
    add("release", before.release, after.release);
    add("MIDI color", before.midi_channel, after.midi_channel);
    add("pan", before.pan, after.pan);
    add("velocity", before.velocity, after.velocity);
    add("modulation X", before.mod_x, after.mod_x);
    add("modulation Y / aftertouch", before.mod_y, after.mod_y);
    return fields;
}

std::vector<NoteDiff> compare_notes(const std::vector<Note>& before, const std::vector<Note>& after) {
    std::vector<NoteDiff> output;
    std::vector<bool> before_used(before.size());
    std::vector<bool> after_used(after.size());

    // exact pass keeps duplicate note multisets stable
    for (std::size_t left = 0; left < before.size(); ++left) {
        for (std::size_t right = 0; right < after.size(); ++right) {
            if (!after_used[right] && same_note(before[left], after[right])) {
                before_used[left] = true;
                after_used[right] = true;
                break;
            }
        }
    }

    // property pass pairs notes at the same musical position
    for (std::size_t left = 0; left < before.size(); ++left) {
        if (before_used[left]) {
            continue;
        }
        for (std::size_t right = 0; right < after.size(); ++right) {
            if (!after_used[right] && note_identity(before[left]) == note_identity(after[right])) {
                before_used[left] = true;
                after_used[right] = true;
                output.push_back(NoteDiff{
                    ProjectChangeKind::Modified,
                    before[left],
                    after[right],
                    note_fields(before[left], after[right]),
                });
                break;
            }
        }
    }

    // nearest timing pass catches moved notes without turning them into remove/add noise
    for (std::size_t left = 0; left < before.size(); ++left) {
        if (before_used[left]) {
            continue;
        }
        std::size_t best = after.size();
        std::uint64_t best_distance = std::numeric_limits<std::uint64_t>::max();
        for (std::size_t right = 0; right < after.size(); ++right) {
            if (after_used[right] || note_move_identity(before[left]) != note_move_identity(after[right])) {
                continue;
            }
            const auto distance = static_cast<std::uint64_t>(
                std::llabs(static_cast<long long>(before[left].start_tick) - static_cast<long long>(after[right].start_tick)));
            if (distance < best_distance) {
                best = right;
                best_distance = distance;
            }
        }
        if (best != after.size()) {
            before_used[left] = true;
            after_used[best] = true;
            output.push_back(NoteDiff{
                ProjectChangeKind::Moved,
                before[left],
                after[best],
                note_fields(before[left], after[best]),
            });
        }
    }

    for (std::size_t index = 0; index < before.size(); ++index) {
        if (!before_used[index]) {
            output.push_back(NoteDiff{ProjectChangeKind::Removed, before[index], {}, {}});
        }
    }
    for (std::size_t index = 0; index < after.size(); ++index) {
        if (!after_used[index]) {
            output.push_back(NoteDiff{ProjectChangeKind::Added, {}, after[index], {}});
        }
    }
    return output;
}

std::vector<std::pair<std::size_t, std::size_t>> match_patterns(const std::vector<PlaylistPattern>& before,
                                                                const std::vector<PlaylistPattern>& after,
                                                                std::vector<bool>& before_used,
                                                                std::vector<bool>& after_used) {
    std::vector<std::pair<std::size_t, std::size_t>> matches;
    const auto pass = [&](auto predicate) {
        for (std::size_t left = 0; left < before.size(); ++left) {
            if (before_used[left]) {
                continue;
            }
            for (std::size_t right = 0; right < after.size(); ++right) {
                if (!after_used[right] && predicate(before[left], after[right])) {
                    before_used[left] = true;
                    after_used[right] = true;
                    matches.emplace_back(left, right);
                    break;
                }
            }
        }
    };
    pass([](const auto& left, const auto& right) { return left.id == right.id; });
    pass([](const auto& left, const auto& right) { return pattern_fingerprint(left) == pattern_fingerprint(right); });
    pass([](const auto& left, const auto& right) {
        return !left.name.empty() && lower(left.name) == lower(right.name);
    });
    return matches;
}

std::vector<PatternDiff> compare_patterns(const std::vector<PlaylistPattern>& before,
                                          const std::vector<PlaylistPattern>& after) {
    std::vector<PatternDiff> output;
    std::vector<bool> before_used(before.size());
    std::vector<bool> after_used(after.size());
    const auto matches = match_patterns(before, after, before_used, after_used);

    for (const auto& [left, right] : matches) {
        PatternDiff diff;
        diff.before_id = before[left].id;
        diff.after_id = after[right].id;
        diff.before_name = before[left].name;
        diff.after_name = after[right].name;
        changed(diff.fields, "name", before[left].name, after[right].name);
        changed(diff.fields, "pattern ID", before[left].id, after[right].id);
        changed(diff.fields, "duration", before[left].duration_ticks, after[right].duration_ticks);
        changed(diff.fields, "color", before[left].color, after[right].color);
        diff.notes = compare_notes(before[left].notes, after[right].notes);
        const bool moved_note = std::any_of(diff.notes.begin(), diff.notes.end(), [](const auto& note) {
            return note.kind == ProjectChangeKind::Moved;
        });
        diff.kind = moved_note ? ProjectChangeKind::Moved
                              : (!diff.fields.empty() || !diff.notes.empty() ? ProjectChangeKind::Modified
                                                                            : ProjectChangeKind::Unchanged);
        if (diff.kind != ProjectChangeKind::Unchanged) {
            output.push_back(std::move(diff));
        }
    }
    for (std::size_t index = 0; index < before.size(); ++index) {
        if (!before_used[index]) {
            output.push_back(PatternDiff{
                ProjectChangeKind::Removed,
                before[index].id,
                {},
                before[index].name,
                {},
                {},
                compare_notes(before[index].notes, {}),
            });
        }
    }
    for (std::size_t index = 0; index < after.size(); ++index) {
        if (!after_used[index]) {
            output.push_back(PatternDiff{
                ProjectChangeKind::Added,
                {},
                after[index].id,
                {},
                after[index].name,
                {},
                compare_notes({}, after[index].notes),
            });
        }
    }
    return output;
}

std::string clip_source(const PlaylistClip& clip,
                        const std::unordered_map<std::uint32_t, std::uint32_t>* pattern_aliases = nullptr) {
    std::ostringstream output;
    output << static_cast<int>(clip.kind) << ':';
    if (clip.kind == session_atlas::flp::PlaylistClipKind::Pattern && clip.source_id != 0) {
        auto source_id = clip.source_id;
        if (pattern_aliases) {
            if (const auto alias = pattern_aliases->find(source_id); alias != pattern_aliases->end()) {
                source_id = alias->second;
            }
        }
        output << source_id;
    } else if (!clip.sample_path.empty()) {
        output << normalized_path(clip.sample_path);
    } else if (!clip.name.empty()) {
        output << lower(clip.name);
    } else {
        output << clip.source_id;
    }
    return output.str();
}

bool same_clip(const PlaylistClip& left,
               const PlaylistClip& right,
               const std::unordered_map<std::uint32_t, std::uint32_t>& pattern_aliases) {
    return clip_source(left, &pattern_aliases) == clip_source(right)
        && left.position_ticks == right.position_ticks
        && left.length_ticks == right.length_ticks
        && left.track_index == right.track_index
        && same_value(left.start_offset, right.start_offset)
        && same_value(left.end_offset, right.end_offset)
        && same_value(left.gain, right.gain)
        && left.muted == right.muted
        && left.color == right.color;
}

std::vector<FieldChange> clip_fields(const PlaylistClip& before, const PlaylistClip& after) {
    std::vector<FieldChange> fields;
    changed(fields, "position", before.position_ticks, after.position_ticks);
    changed(fields, "length", before.length_ticks, after.length_ticks);
    changed(fields, "track", before.track_index, after.track_index);
    changed(fields, "start offset", before.start_offset, after.start_offset);
    changed(fields, "end offset", before.end_offset, after.end_offset);
    changed(fields, "gain", before.gain, after.gain);
    changed(fields, "muted", before.muted, after.muted);
    changed(fields, "color", before.color, after.color);
    changed(fields, "name", before.name, after.name);
    return fields;
}

std::vector<PlaylistClipDiff> compare_clips(const std::vector<PlaylistClip>& before,
                                            const std::vector<PlaylistClip>& after,
                                            const std::unordered_map<std::uint32_t, std::uint32_t>& pattern_aliases) {
    std::vector<PlaylistClipDiff> output;
    std::vector<bool> before_used(before.size());
    std::vector<bool> after_used(after.size());

    for (std::size_t left = 0; left < before.size(); ++left) {
        for (std::size_t right = 0; right < after.size(); ++right) {
            if (!after_used[right] && same_clip(before[left], after[right], pattern_aliases)) {
                before_used[left] = true;
                after_used[right] = true;
                break;
            }
        }
    }

    for (std::size_t left = 0; left < before.size(); ++left) {
        if (before_used[left]) {
            continue;
        }
        std::size_t best = after.size();
        std::uint64_t best_score = std::numeric_limits<std::uint64_t>::max();
        for (std::size_t right = 0; right < after.size(); ++right) {
            if (after_used[right] || clip_source(before[left], &pattern_aliases) != clip_source(after[right])) {
                continue;
            }
            const auto position = std::llabs(static_cast<long long>(before[left].position_ticks)
                                             - static_cast<long long>(after[right].position_ticks));
            const auto length = std::llabs(static_cast<long long>(before[left].length_ticks)
                                           - static_cast<long long>(after[right].length_ticks));
            const auto track = std::llabs(static_cast<long long>(before[left].track_index)
                                          - static_cast<long long>(after[right].track_index));
            const auto score = static_cast<std::uint64_t>(position + length + track * 1000);
            if (score < best_score) {
                best = right;
                best_score = score;
            }
        }
        if (best != after.size()) {
            before_used[left] = true;
            after_used[best] = true;
            auto fields = clip_fields(before[left], after[best]);
            const bool moved = before[left].position_ticks != after[best].position_ticks
                || before[left].track_index != after[best].track_index
                || before[left].length_ticks != after[best].length_ticks;
            output.push_back(PlaylistClipDiff{
                moved ? ProjectChangeKind::Moved : ProjectChangeKind::Modified,
                before[left],
                after[best],
                std::move(fields),
            });
        }
    }
    for (std::size_t index = 0; index < before.size(); ++index) {
        if (!before_used[index]) {
            output.push_back(PlaylistClipDiff{ProjectChangeKind::Removed, before[index], {}, {}});
        }
    }
    for (std::size_t index = 0; index < after.size(); ++index) {
        if (!after_used[index]) {
            output.push_back(PlaylistClipDiff{ProjectChangeKind::Added, {}, after[index], {}});
        }
    }
    return output;
}

std::vector<PlaylistArrangementDiff> compare_arrangements(const session_atlas::flp::PlaylistPreview& before,
                                                          const session_atlas::flp::PlaylistPreview& after) {
    std::vector<bool> before_patterns_used(before.patterns.size());
    std::vector<bool> after_patterns_used(after.patterns.size());
    std::unordered_map<std::uint32_t, std::uint32_t> pattern_aliases;
    for (const auto& [left, right] : match_patterns(before.patterns, after.patterns, before_patterns_used, after_patterns_used)) {
        pattern_aliases.emplace(before.patterns[left].id, after.patterns[right].id);
    }

    std::vector<bool> before_used(before.arrangements.size());
    std::vector<bool> after_used(after.arrangements.size());
    std::vector<std::pair<std::size_t, std::size_t>> matches;
    const auto pass = [&](auto predicate) {
        for (std::size_t left = 0; left < before.arrangements.size(); ++left) {
            if (before_used[left]) {
                continue;
            }
            for (std::size_t right = 0; right < after.arrangements.size(); ++right) {
                if (after_used[right] || !predicate(before.arrangements[left], after.arrangements[right], left, right)) {
                    continue;
                }
                before_used[left] = true;
                after_used[right] = true;
                matches.emplace_back(left, right);
                break;
            }
        }
    };
    pass([](const auto& left, const auto& right, auto, auto) {
        return left.id != 0 && right.id != 0 && left.id == right.id;
    });
    pass([](const auto& left, const auto& right, auto, auto) {
        return !left.name.empty() && !right.name.empty() && lower(left.name) == lower(right.name);
    });
    // old projects may have no stable arrangement id or name
    pass([](const auto&, const auto&, auto left, auto right) { return left == right; });

    std::vector<PlaylistArrangementDiff> output;
    output.reserve(matches.size() + before.arrangements.size() + after.arrangements.size());
    for (const auto& [leftIndex, rightIndex] : matches) {
        const auto& left = before.arrangements[leftIndex];
        const auto& right = after.arrangements[rightIndex];
        auto clipDiffs = compare_clips(left.clips, right.clips, pattern_aliases);
        output.push_back(PlaylistArrangementDiff{
            clipDiffs.empty() && left.name == right.name ? ProjectChangeKind::Unchanged : ProjectChangeKind::Modified,
            static_cast<int>(leftIndex),
            static_cast<int>(rightIndex),
            left.id,
            right.id,
            left.name,
            right.name,
            std::move(clipDiffs),
        });
    }
    for (std::size_t index = 0; index < before.arrangements.size(); ++index) {
        if (before_used[index]) {
            continue;
        }
        const auto& arrangement = before.arrangements[index];
        std::vector<PlaylistClipDiff> clipDiffs;
        clipDiffs.reserve(arrangement.clips.size());
        for (const auto& clip : arrangement.clips) {
            clipDiffs.push_back(PlaylistClipDiff{ProjectChangeKind::Removed, clip, {}, {}});
        }
        output.push_back(PlaylistArrangementDiff{
            ProjectChangeKind::Removed,
            static_cast<int>(index),
            -1,
            arrangement.id,
            {},
            arrangement.name,
            {},
            std::move(clipDiffs),
        });
    }
    for (std::size_t index = 0; index < after.arrangements.size(); ++index) {
        if (after_used[index]) {
            continue;
        }
        const auto& arrangement = after.arrangements[index];
        std::vector<PlaylistClipDiff> clipDiffs;
        clipDiffs.reserve(arrangement.clips.size());
        for (const auto& clip : arrangement.clips) {
            clipDiffs.push_back(PlaylistClipDiff{ProjectChangeKind::Added, {}, clip, {}});
        }
        output.push_back(PlaylistArrangementDiff{
            ProjectChangeKind::Added,
            -1,
            static_cast<int>(index),
            {},
            arrangement.id,
            {},
            arrangement.name,
            std::move(clipDiffs),
        });
    }
    std::stable_sort(output.begin(), output.end(), [](const auto& left, const auto& right) {
        const auto leftIndex = left.after_index >= 0 ? left.after_index : left.before_index;
        const auto rightIndex = right.after_index >= 0 ? right.after_index : right.before_index;
        return leftIndex < rightIndex;
    });
    return output;
}

std::vector<FieldChange> channel_fields(const PlaylistChannel& before, const PlaylistChannel& after) {
    std::vector<FieldChange> fields;
    changed(fields, "name", before.name, after.name);
    changed(fields, "sample", before.sample_path, after.sample_path);
    changed(fields, "enabled", before.enabled, after.enabled);
    changed(fields, "locked", before.locked, after.locked);
    changed(fields, "volume", before.volume, after.volume);
    changed(fields, "pan", before.pan, after.pan);
    changed(fields, "mixer track", before.mixer_track, after.mixer_track);
    changed(fields, "swing", before.swing, after.swing);
    changed(fields, "color", before.color, after.color);
    changed(fields, "stretch mode", before.stretch_mode, after.stretch_mode);
    changed(fields, "stretch time", before.stretch_time, after.stretch_time);
    changed(fields, "stretch pitch", before.stretch_pitch, after.stretch_pitch);
    return fields;
}

std::vector<ChannelDiff> compare_channels(const std::vector<PlaylistChannel>& before,
                                          const std::vector<PlaylistChannel>& after) {
    std::vector<ChannelDiff> output;
    std::vector<bool> before_used(before.size());
    std::vector<bool> after_used(after.size());
    const auto pass = [&](auto predicate) {
        for (std::size_t left = 0; left < before.size(); ++left) {
            if (before_used[left]) {
                continue;
            }
            for (std::size_t right = 0; right < after.size(); ++right) {
                if (after_used[right] || !predicate(before[left], after[right])) {
                    continue;
                }
                before_used[left] = true;
                after_used[right] = true;
                auto fields = channel_fields(before[left], after[right]);
                if (!fields.empty()) {
                    output.push_back(ChannelDiff{
                        ProjectChangeKind::Modified,
                        before[left].id,
                        after[right].id,
                        before[left].name,
                        after[right].name,
                        std::move(fields),
                    });
                }
                break;
            }
        }
    };
    pass([](const auto& left, const auto& right) { return left.id == right.id; });
    pass([](const auto& left, const auto& right) {
        return (!left.sample_path.empty() && normalized_path(left.sample_path) == normalized_path(right.sample_path))
            || (!left.name.empty() && lower(left.name) == lower(right.name));
    });
    for (std::size_t index = 0; index < before.size(); ++index) {
        if (!before_used[index]) {
            output.push_back(ChannelDiff{ProjectChangeKind::Removed, before[index].id, {}, before[index].name, {}, {}});
        }
    }
    for (std::size_t index = 0; index < after.size(); ++index) {
        if (!after_used[index]) {
            output.push_back(ChannelDiff{ProjectChangeKind::Added, {}, after[index].id, {}, after[index].name, {}});
        }
    }
    return output;
}

std::string effect_signature(const MixerTrack& track) {
    std::ostringstream output;
    for (const auto& effect : track.effects) {
        output << effect.index << ':' << lower(effect.internal_name) << ':' << normalized_path(effect.plugin_path) << ';';
    }
    return output.str();
}

std::string route_signature(const MixerTrack& track) {
    std::ostringstream output;
    for (const auto& route : track.routes) {
        output << route.destination_index << ':' << route.level << ':' << route.active << ':' << route.sidechain << ';';
    }
    return output.str();
}

std::vector<FieldChange> mixer_fields(const MixerTrack& before, const MixerTrack& after) {
    std::vector<FieldChange> fields;
    changed(fields, "name", before.name, after.name);
    changed(fields, "color", before.color, after.color);
    changed(fields, "input", before.input, after.input);
    changed(fields, "output", before.output, after.output);
    changed(fields, "enabled", before.enabled, after.enabled);
    changed(fields, "effects enabled", before.effects_enabled, after.effects_enabled);
    changed(fields, "volume", before.volume, after.volume);
    changed(fields, "pan", before.pan, after.pan);
    changed(fields, "stereo separation", before.stereo_separation, after.stereo_separation);
    changed(fields, "effects", effect_signature(before), effect_signature(after));
    changed(fields, "routes", route_signature(before), route_signature(after));
    return fields;
}

std::vector<MixerTrackDiff> compare_mixer(const std::vector<MixerTrack>& before,
                                          const std::vector<MixerTrack>& after) {
    std::map<int, const MixerTrack*> left;
    std::map<int, const MixerTrack*> right;
    for (const auto& track : before) {
        left[track.index] = &track;
    }
    for (const auto& track : after) {
        right[track.index] = &track;
    }
    std::set<int> indexes;
    for (const auto& [index, _] : left) indexes.insert(index);
    for (const auto& [index, _] : right) indexes.insert(index);

    std::vector<MixerTrackDiff> output;
    for (const auto index : indexes) {
        const auto before_track = left.contains(index) ? left[index] : nullptr;
        const auto after_track = right.contains(index) ? right[index] : nullptr;
        if (!before_track) {
            output.push_back(MixerTrackDiff{ProjectChangeKind::Added, -1, index, {}, after_track->name, {}});
        } else if (!after_track) {
            output.push_back(MixerTrackDiff{ProjectChangeKind::Removed, index, -1, before_track->name, {}, {}});
        } else {
            auto fields = mixer_fields(*before_track, *after_track);
            if (!fields.empty()) {
                output.push_back(MixerTrackDiff{
                    ProjectChangeKind::Modified,
                    index,
                    index,
                    before_track->name,
                    after_track->name,
                    std::move(fields),
                });
            }
        }
    }
    return output;
}

std::vector<AssetDiff> compare_assets(const ProjectSnapshot& before, const ProjectSnapshot& after) {
    std::map<std::string, std::string> left_samples;
    std::map<std::string, std::string> right_samples;
    std::map<std::string, std::string> left_plugins;
    std::map<std::string, std::string> right_plugins;
    for (const auto& sample : before.samples) left_samples[normalized_path(sample.sample_path)] = sample.sample_path;
    for (const auto& sample : after.samples) right_samples[normalized_path(sample.sample_path)] = sample.sample_path;
    for (const auto& plugin : before.plugins) {
        const auto label = plugin.plugin_name.empty() ? plugin.plugin_path : plugin.plugin_name;
        left_plugins[lower(label) + '\n' + normalized_path(plugin.plugin_path)] = label;
    }
    for (const auto& plugin : after.plugins) {
        const auto label = plugin.plugin_name.empty() ? plugin.plugin_path : plugin.plugin_name;
        right_plugins[lower(label) + '\n' + normalized_path(plugin.plugin_path)] = label;
    }
    std::vector<AssetDiff> output;
    const auto append = [&](const auto& left, const auto& right, const char* type) {
        for (const auto& [key, label] : left) {
            if (!right.contains(key)) output.push_back(AssetDiff{ProjectChangeKind::Removed, type, label, {}});
        }
        for (const auto& [key, label] : right) {
            if (!left.contains(key)) output.push_back(AssetDiff{ProjectChangeKind::Added, type, {}, label});
        }
    };
    append(left_samples, right_samples, "Sample");
    append(left_plugins, right_plugins, "Plugin");
    return output;
}

void append_summary(ProjectDiff& diff) {
    for (const auto& item : diff.patterns) count(diff.summary, item.kind);
    for (const auto& item : diff.playlist_clips) count(diff.summary, item.kind);
    for (const auto& item : diff.channels) count(diff.summary, item.kind);
    for (const auto& item : diff.mixer_tracks) count(diff.summary, item.kind);
    for (const auto& item : diff.assets) count(diff.summary, item.kind);
    diff.summary.modified += diff.metadata.size();
}

void append_field_json(std::ostringstream& output, const FieldChange& field) {
    output << "{\"field\":" << quote(field.field)
           << ",\"before\":" << quote(field.before)
           << ",\"after\":" << quote(field.after) << '}';
}

template <typename T>
void append_array(std::ostringstream& output, const std::vector<T>& values, auto append) {
    output << '[';
    for (std::size_t index = 0; index < values.size(); ++index) {
        if (index) output << ',';
        append(output, values[index]);
    }
    output << ']';
}

}  // namespace

const char* project_change_kind_name(ProjectChangeKind kind) noexcept {
    switch (kind) {
        case ProjectChangeKind::Added: return "added";
        case ProjectChangeKind::Removed: return "removed";
        case ProjectChangeKind::Modified: return "modified";
        case ProjectChangeKind::Moved: return "moved";
        case ProjectChangeKind::Unchanged: return "unchanged";
    }
    return "unchanged";
}

ProjectHistory infer_project_history(std::string group_key, std::vector<ProjectVersionFile> files) {
    ProjectHistory history;
    history.group_key = std::move(group_key);
    if (files.empty()) {
        return history;
    }
    std::sort(files.begin(), files.end(), [](const auto& left, const auto& right) {
        return chronology_key(left) < chronology_key(right);
    });
    history.group_name = files.front().project.group_name;

    std::unordered_map<std::string, std::size_t> hash_nodes;
    for (auto& file : files) {
        const auto hash = file.project.sha256.empty() ? ("id:" + std::to_string(file.project_id)) : file.project.sha256;
        const auto found = hash_nodes.find(hash);
        if (found == hash_nodes.end()) {
            hash_nodes.emplace(hash, history.versions.size());
            history.versions.push_back(ProjectVersion{file.project_id, std::move(file.project), {}, {}, 0.0, {}});
        } else {
            history.versions[found->second].duplicates.push_back(std::move(file));
        }
    }
    std::sort(history.versions.begin(), history.versions.end(), [](const auto& left, const auto& right) {
        return version_order_key(left) < version_order_key(right);
    });

    for (std::size_t index = 1; index < history.versions.size(); ++index) {
        const auto& current = history.versions[index];
        std::size_t best = index - 1;
        bool used_work_time = false;
        if (current.project.time_spent_seconds) {
            double best_time = -1.0;
            for (std::size_t candidate = 0; candidate < index; ++candidate) {
                const auto candidate_time = history.versions[candidate].project.time_spent_seconds;
                if (candidate_time && *candidate_time < *current.project.time_spent_seconds && *candidate_time >= best_time) {
                    best = candidate;
                    best_time = *candidate_time;
                    used_work_time = true;
                }
            }
        }
        history.versions[index].parent_project_id = history.versions[best].project_id;
        history.versions[index].parent_confidence = used_work_time ? 0.85 : 0.55;
        history.versions[index].parent_reason = used_work_time
            ? "inferred from FL work time"
            : "inferred from modified time";
    }
    return history;
}

ProjectDiff compare_project_snapshots(const ProjectSnapshot& before, const ProjectSnapshot& after) {
    ProjectDiff diff;
    diff.before_project_id = before.project_id;
    diff.after_project_id = after.project_id;
    diff.before_sha256 = before.project.sha256;
    diff.after_sha256 = after.project.sha256;
    diff.identical = !diff.before_sha256.empty() && diff.before_sha256 == diff.after_sha256;
    if (diff.identical) {
        return diff;
    }

    changed(diff.metadata, "FL Studio version", before.project.fl_version, after.project.fl_version);
    changed(diff.metadata, "tempo", before.project.tempo_bpm, after.project.tempo_bpm);
    changed(diff.metadata, "key", before.project.key_signature, after.project.key_signature);
    changed(diff.metadata, "time signature", before.project.time_signature_summary, after.project.time_signature_summary);
    changed(diff.metadata, "title", before.project.title, after.project.title);
    changed(diff.metadata, "comments", before.project.comments, after.project.comments);
    changed(diff.metadata, "genre", before.project.genre, after.project.genre);
    changed(diff.metadata, "artists", before.project.artists, after.project.artists);
    changed(diff.metadata, "work time", before.project.time_spent_seconds, after.project.time_spent_seconds);

    diff.patterns = compare_patterns(before.preview.patterns, after.preview.patterns);
    diff.arrangements = compare_arrangements(before.preview, after.preview);
    for (const auto& arrangement : diff.arrangements) {
        diff.playlist_clips.insert(diff.playlist_clips.end(), arrangement.clips.begin(), arrangement.clips.end());
    }
    diff.channels = compare_channels(before.preview.channels, after.preview.channels);
    diff.mixer_tracks = compare_mixer(before.preview.mixer.tracks, after.preview.mixer.tracks);
    diff.assets = compare_assets(before, after);
    append_summary(diff);
    return diff;
}

bool project_snapshot_file_matches(const ProjectSnapshot& snapshot) noexcept {
    if (snapshot.project.path.empty() || snapshot.project.sha256.empty()) {
        return false;
    }
    try {
        return session_atlas::flp::read_file_sha256(std::filesystem::path(snapshot.project.path))
            == snapshot.project.sha256;
    } catch (...) {
        return false;
    }
}

std::string project_history_to_json(const ProjectHistory& history) {
    std::ostringstream output;
    output << "{\"group_key\":" << quote(history.group_key)
           << ",\"group_name\":" << quote(history.group_name)
           << ",\"versions\":";
    append_array(output, history.versions, [](auto& stream, const auto& version) {
        stream << "{\"project_id\":" << version.project_id
               << ",\"file_name\":" << quote(version.project.file_name)
               << ",\"path\":" << quote(version.project.path)
               << ",\"sha256\":" << quote(version.project.sha256)
               << ",\"modified\":" << quote(version.project.modified)
               << ",\"time_spent_seconds\":";
        if (version.project.time_spent_seconds) stream << *version.project.time_spent_seconds; else stream << "null";
        stream << ",\"parent_project_id\":";
        if (version.parent_project_id) stream << *version.parent_project_id; else stream << "null";
        stream << ",\"parent_confidence\":" << version.parent_confidence
               << ",\"parent_reason\":" << quote(version.parent_reason)
               << ",\"duplicates\":";
        append_array(stream, version.duplicates, [](auto& duplicate_stream, const auto& duplicate) {
            duplicate_stream << "{\"project_id\":" << duplicate.project_id
                             << ",\"file_name\":" << quote(duplicate.project.file_name)
                             << ",\"path\":" << quote(duplicate.project.path) << '}';
        });
        stream << '}';
    });
    output << "]}";
    return output.str();
}

std::string project_diff_to_json(const ProjectDiff& diff) {
    std::ostringstream output;
    output << "{\"before_project_id\":" << diff.before_project_id
           << ",\"after_project_id\":" << diff.after_project_id
           << ",\"before_sha256\":" << quote(diff.before_sha256)
           << ",\"after_sha256\":" << quote(diff.after_sha256)
           << ",\"identical\":" << (diff.identical ? "true" : "false")
           << ",\"summary\":{\"added\":" << diff.summary.added
           << ",\"removed\":" << diff.summary.removed
           << ",\"modified\":" << diff.summary.modified
           << ",\"moved\":" << diff.summary.moved << "},\"metadata\":";
    append_array(output, diff.metadata, append_field_json);
    output << ",\"patterns\":";
    append_array(output, diff.patterns, [](auto& stream, const auto& pattern) {
        stream << "{\"kind\":" << quote(project_change_kind_name(pattern.kind))
               << ",\"before_id\":";
        if (pattern.before_id) stream << *pattern.before_id; else stream << "null";
        stream << ",\"after_id\":";
        if (pattern.after_id) stream << *pattern.after_id; else stream << "null";
        stream << ",\"before_name\":" << quote(pattern.before_name)
               << ",\"after_name\":" << quote(pattern.after_name)
               << ",\"note_changes\":" << pattern.notes.size() << '}';
    });
    output << ",\"arrangements\":" << diff.arrangements.size()
           << ",\"playlist_clips\":" << diff.playlist_clips.size()
           << ",\"channels\":" << diff.channels.size()
           << ",\"mixer_tracks\":" << diff.mixer_tracks.size()
           << ",\"assets\":" << diff.assets.size() << '}';
    return output.str();
}

}  // namespace session_atlas::catalog
