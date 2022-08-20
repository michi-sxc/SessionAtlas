#include "midi_export.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace session_atlas::midi {
namespace {

void append_ascii(std::vector<std::uint8_t>& output, std::string_view value) {
    output.insert(output.end(), value.begin(), value.end());
}

void append_u16_be(std::vector<std::uint8_t>& output, std::uint16_t value) {
    output.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    output.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void append_u32_be(std::vector<std::uint8_t>& output, std::uint32_t value) {
    output.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
    output.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    output.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    output.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void append_varlen(std::vector<std::uint8_t>& output, std::uint64_t value) {
    std::uint64_t buffer = value & 0x7F;
    value >>= 7;
    while (value != 0) {
        buffer <<= 8;
        buffer |= ((value & 0x7F) | 0x80);
        value >>= 7;
    }
    while (true) {
        output.push_back(static_cast<std::uint8_t>(buffer & 0xFF));
        if ((buffer & 0x80) != 0) {
            buffer >>= 8;
        } else {
            break;
        }
    }
}

std::vector<std::uint8_t> text_bytes(std::string value, std::size_t limit = 80) {
    if (value.size() > limit) {
        value.resize(limit);
    }
    return {value.begin(), value.end()};
}

std::vector<std::uint8_t> meta_event(std::uint64_t delta, std::uint8_t meta_type, const std::vector<std::uint8_t>& data) {
    std::vector<std::uint8_t> output;
    append_varlen(output, delta);
    output.push_back(0xFF);
    output.push_back(meta_type);
    append_varlen(output, data.size());
    output.insert(output.end(), data.begin(), data.end());
    return output;
}

std::vector<std::uint8_t> make_track(std::vector<std::vector<std::uint8_t>> chunks) {
    chunks.push_back(meta_event(0, 0x2F, {}));
    std::vector<std::uint8_t> payload;
    for (const auto& chunk : chunks) {
        payload.insert(payload.end(), chunk.begin(), chunk.end());
    }
    std::vector<std::uint8_t> output;
    append_ascii(output, "MTrk");
    append_u32_be(output, static_cast<std::uint32_t>(payload.size()));
    output.insert(output.end(), payload.begin(), payload.end());
    return output;
}

std::vector<std::uint8_t> midi_event(std::uint64_t delta, std::uint8_t status, std::uint8_t data1, std::uint8_t data2) {
    std::vector<std::uint8_t> output;
    append_varlen(output, delta);
    output.push_back(status);
    output.push_back(data1);
    output.push_back(data2);
    return output;
}

std::string fallback_channel_name(std::uint16_t source_channel) {
    return "Channel " + std::to_string(static_cast<unsigned int>(source_channel) + 1U);
}

std::map<std::uint16_t, std::string> channel_names(const flp::MidiPattern& pattern) {
    std::map<std::uint16_t, std::string> names;
    for (const auto& channel : pattern.channels) {
        names[channel.id] = channel.name.empty() ? fallback_channel_name(channel.id) : channel.name;
    }
    return names;
}

std::string channel_name(const std::map<std::uint16_t, std::string>& names, std::uint16_t source_channel) {
    if (const auto found = names.find(source_channel); found != names.end()) {
        return found->second;
    }
    return fallback_channel_name(source_channel);
}

std::uint8_t clamp_midi_data(std::uint16_t value) {
    return static_cast<std::uint8_t>(std::min<std::uint16_t>(127, value));
}

std::uint8_t clamp_velocity(std::uint8_t value) {
    return static_cast<std::uint8_t>(std::clamp<int>(value == 0 ? 96 : value, 1, 127));
}

std::uint8_t clamp_release(std::uint8_t value) {
    return static_cast<std::uint8_t>(std::min<int>(value, 127));
}

std::uint8_t denominator_power(std::uint8_t denominator) {
    std::uint8_t value = std::max<std::uint8_t>(1, denominator);
    std::uint8_t power = 0;
    while (value > 1) {
        value = static_cast<std::uint8_t>(value >> 1);
        ++power;
    }
    return power;
}

std::uint32_t note_duration(const flp::Note& note, std::uint16_t ppq) {
    if (note.duration_ticks != 0) {
        return note.duration_ticks;
    }
    return std::max<std::uint32_t>(1, static_cast<std::uint32_t>(ppq) / 4U);
}

struct TimedEvent {
    std::uint64_t tick = 0;
    int order = 0;
    std::uint8_t status = 0;
    std::uint8_t data1 = 0;
    std::uint8_t data2 = 0;
};

}  // namespace

std::vector<std::uint8_t> build_midi_bytes(const flp::MidiPattern& pattern, const MidiExportOptions& options) {
    const std::uint16_t ppq = std::max<std::uint16_t>(24, options.ppq == 0 ? 96 : options.ppq);
    const double tempo = options.tempo_bpm > 0.0 ? options.tempo_bpm : 120.0;
    const auto mpqn = static_cast<std::uint32_t>(std::max<long long>(1, std::llround(60'000'000.0 / tempo)));
    const auto names = channel_names(pattern);

    std::map<std::uint16_t, std::vector<const flp::Note*>> by_source_channel;
    for (const auto& note : pattern.notes) {
        if (options.source_channel_filter && note.channel != *options.source_channel_filter) {
            continue;
        }
        by_source_channel[note.channel].push_back(&note);
    }

    std::string title = options.title.empty() ? pattern.pattern_name : options.title;
    if (options.source_channel_filter) {
        title += " - " + channel_name(names, *options.source_channel_filter);
    }

    std::vector<std::vector<std::uint8_t>> tracks;
    std::vector<std::vector<std::uint8_t>> meta_chunks;
    meta_chunks.push_back(meta_event(0, 0x03, text_bytes(title)));
    meta_chunks.push_back(meta_event(0, 0x51, {
        static_cast<std::uint8_t>((mpqn >> 16) & 0xFF),
        static_cast<std::uint8_t>((mpqn >> 8) & 0xFF),
        static_cast<std::uint8_t>(mpqn & 0xFF),
    }));
    meta_chunks.push_back(meta_event(0, 0x58, {
        static_cast<std::uint8_t>(std::clamp<int>(options.time_sig_numerator, 1, 255)),
        denominator_power(options.time_sig_denominator),
        24,
        8,
    }));
    tracks.push_back(make_track(std::move(meta_chunks)));

    for (const auto& [source_channel, notes] : by_source_channel) {
        std::vector<TimedEvent> events;
        for (const auto* note : notes) {
            const std::uint64_t start = note->start_tick;
            const std::uint64_t end = start + note_duration(*note, ppq);
            const auto pitch = clamp_midi_data(note->pitch);
            const auto velocity = clamp_velocity(note->velocity);
            // FL note colors are MIDI channels 1..16
            const auto midi_channel = static_cast<std::uint8_t>(note->midi_channel & 0x0F);
            events.push_back(TimedEvent{start, 1, static_cast<std::uint8_t>(0x90 | midi_channel), pitch, velocity});
            events.push_back(TimedEvent{end, 0, static_cast<std::uint8_t>(0x80 | midi_channel), pitch, clamp_release(note->release)});
        }
        // Note-off first on ties to avoid stuck retriggers
        std::sort(events.begin(), events.end(), [](const TimedEvent& left, const TimedEvent& right) {
            if (left.tick != right.tick) {
                return left.tick < right.tick;
            }
            return left.order < right.order;
        });

        std::vector<std::vector<std::uint8_t>> chunks;
        chunks.push_back(meta_event(0, 0x03, text_bytes(channel_name(names, source_channel))));
        std::uint64_t last_tick = 0;
        for (const auto& event : events) {
            chunks.push_back(midi_event(event.tick - last_tick, event.status, event.data1, event.data2));
            last_tick = event.tick;
        }
        tracks.push_back(make_track(std::move(chunks)));
    }

    std::vector<std::uint8_t> output;
    append_ascii(output, "MThd");
    append_u32_be(output, 6);
    append_u16_be(output, 1);
    append_u16_be(output, static_cast<std::uint16_t>(tracks.size()));
    append_u16_be(output, ppq);
    for (const auto& track : tracks) {
        output.insert(output.end(), track.begin(), track.end());
    }
    return output;
}

void write_midi_file(const std::filesystem::path& path, const flp::MidiPattern& pattern, const MidiExportOptions& options) {
    const auto bytes = build_midi_bytes(pattern, options);
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        throw std::runtime_error("could not open MIDI output file");
    }
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!output) {
        throw std::runtime_error("could not write MIDI output file");
    }
}

}  // namespace session_atlas::midi
