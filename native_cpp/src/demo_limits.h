#pragma once

#include <algorithm>
#include <cstddef>

#ifndef SESSION_ATLAS_DEMO_PROJECT_LIMIT
#define SESSION_ATLAS_DEMO_PROJECT_LIMIT 50
#endif

#ifndef SESSION_ATLAS_DEMO_SAMPLE_LIMIT
#define SESSION_ATLAS_DEMO_SAMPLE_LIMIT 100
#endif

#ifndef SESSION_ATLAS_DEMO_MIDI_LIMIT
#define SESSION_ATLAS_DEMO_MIDI_LIMIT 100
#endif

namespace session_atlas::demo {

#if defined(SESSION_ATLAS_DEMO_BUILD) && SESSION_ATLAS_DEMO_BUILD
inline constexpr bool enabled = true;
#else
inline constexpr bool enabled = false;
#endif

inline constexpr std::size_t project_limit = SESSION_ATLAS_DEMO_PROJECT_LIMIT > 0
                                                ? static_cast<std::size_t>(SESSION_ATLAS_DEMO_PROJECT_LIMIT)
                                                : 1;
inline constexpr std::size_t sample_limit = SESSION_ATLAS_DEMO_SAMPLE_LIMIT > 0
                                             ? static_cast<std::size_t>(SESSION_ATLAS_DEMO_SAMPLE_LIMIT)
                                             : 1;
inline constexpr std::size_t midi_limit = SESSION_ATLAS_DEMO_MIDI_LIMIT > 0
                                           ? static_cast<std::size_t>(SESSION_ATLAS_DEMO_MIDI_LIMIT)
                                           : 1;

inline std::size_t limit_projects(std::size_t value) noexcept {
    return enabled ? std::min(value, project_limit) : value;
}

inline std::size_t limit_samples(std::size_t value) noexcept {
    return enabled ? std::min(value, sample_limit) : value;
}

inline std::size_t limit_midi_patterns(std::size_t value) noexcept {
    return enabled ? std::min(value, midi_limit) : value;
}

inline std::size_t requested_page_size(std::size_t requested, std::size_t fallback) noexcept {
    return std::max<std::size_t>(1, requested == 0 ? fallback : requested);
}

}  // namespace session_atlas::demo
