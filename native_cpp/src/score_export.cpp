#include "score_export.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace session_atlas::score {
namespace {

void append_ascii(std::vector<std::uint8_t>& output, std::string_view value) {
    output.insert(output.end(), value.begin(), value.end());
}

void append_u16(std::vector<std::uint8_t>& output, std::uint16_t value) {
    output.push_back(static_cast<std::uint8_t>(value & 0xFF));
    output.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
}

void append_u32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    output.push_back(static_cast<std::uint8_t>(value & 0xFF));
    output.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    output.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    output.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
}

void append_varint(std::vector<std::uint8_t>& output, std::uint64_t value) {
    do {
        std::uint8_t byte = static_cast<std::uint8_t>(value & 0x7F);
        value >>= 7;
        if (value != 0) {
            byte |= 0x80;
        }
        output.push_back(byte);
    } while (value != 0);
}

void append_event(std::vector<std::uint8_t>& output, std::uint8_t id, const std::vector<std::uint8_t>& raw) {
    output.push_back(id);
    if (id < 192) {
        const std::size_t length = id < 64 ? 1 : (id < 128 ? 2 : 4);
        output.insert(output.end(), raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(std::min(length, raw.size())));
        output.insert(output.end(), length > raw.size() ? length - raw.size() : 0, 0);
        // FL appends version text after event 172's nominal dword
        if (id == 172 && raw.size() > length) {
            output.insert(output.end(), raw.begin() + static_cast<std::ptrdiff_t>(length), raw.end());
        }
        return;
    }
    append_varint(output, raw.size());
    output.insert(output.end(), raw.begin(), raw.end());
}

std::vector<std::uint8_t> note_blob(const flp::MidiPattern& pattern, const ScoreExportOptions& options) {
    std::vector<std::uint8_t> raw;
    raw.reserve(pattern.notes.size() * 24);
    for (const auto& note : pattern.notes) {
        if (options.source_channel_filter && note.channel != *options.source_channel_filter) {
            continue;
        }
        append_u32(raw, note.start_tick);
        append_u16(raw, note.flags);
        // FSC notes target the piano roll receiving the drop
        append_u16(raw, 0);
        append_u32(raw, note.duration_ticks);
        append_u16(raw, note.pitch);
        append_u16(raw, note.group);
        raw.push_back(note.fine_pitch);
        raw.push_back(note.note_repeat);
        raw.push_back(note.release);
        raw.push_back(static_cast<std::uint8_t>(note.midi_channel & 0x0F));
        raw.push_back(note.pan);
        raw.push_back(note.velocity);
        raw.push_back(note.mod_x);
        raw.push_back(note.mod_y);
    }
    return raw;
}

std::uint16_t score_channel_count(const flp::MidiPattern& pattern, const ScoreExportOptions& options) {
    if (options.header_channel_count) {
        return *options.header_channel_count;
    }
    if (options.source_channel_filter) {
        return 1;
    }
    std::uint32_t count = 1;
    for (const auto& note : pattern.notes) {
        count = std::max(count, static_cast<std::uint32_t>(note.channel) + 1U);
    }
    return static_cast<std::uint16_t>(std::min<std::uint32_t>(count, 65535));
}

}  // namespace

std::vector<std::uint8_t> build_score_bytes(const flp::MidiPattern& pattern, const ScoreExportOptions& options) {
    const auto notes = note_blob(pattern, options);
    if (notes.empty()) {
        return {};
    }

    std::vector<std::uint8_t> data;
    if (!options.prefix_events.empty()) {
        for (const auto& event : options.prefix_events) {
            append_event(data, event.id, event.raw);
        }
    } else {
        auto version = options.fl_version.empty() ? std::string{"21.0.0"} : options.fl_version;
        version.push_back('\0');
        append_event(data, 199, std::vector<std::uint8_t>(version.begin(), version.end()));
        if (options.fl_build) {
            std::vector<std::uint8_t> build;
            append_u32(build, *options.fl_build);
            append_event(data, 159, build);
        }
        append_event(data, 28, {1});
        append_event(data, 37, {1});
    }
    append_event(data, 65, {0, 0});
    append_event(data, 224, notes);

    std::vector<std::uint8_t> output;
    append_ascii(output, "FLhd");
    append_u32(output, 6);
    append_u16(output, 16);
    append_u16(output, score_channel_count(pattern, options));
    append_u16(output, std::max<std::uint16_t>(24, options.ppq == 0 ? 96 : options.ppq));
    append_ascii(output, "FLdt");
    append_u32(output, static_cast<std::uint32_t>(data.size()));
    output.insert(output.end(), data.begin(), data.end());
    return output;
}

void write_score_file(const std::filesystem::path& path, const flp::MidiPattern& pattern, const ScoreExportOptions& options) {
    const auto bytes = build_score_bytes(pattern, options);
    if (bytes.empty()) {
        throw std::runtime_error("score has no notes");
    }
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        throw std::runtime_error("could not open score output file");
    }
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!output) {
        throw std::runtime_error("could not write score output file");
    }
}

}  // namespace session_atlas::score
