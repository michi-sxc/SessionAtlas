#include "flp_parser.h"
#include "midi_export.h"
#include "score_export.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using session_atlas::flp::Metadata;
using session_atlas::flp::MidiPattern;
using session_atlas::flp::Note;

void check(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

Metadata parse(const std::filesystem::path& root, const std::string& name) {
    session_atlas::flp::ParseOptions options;
    options.keep_events = false;
    options.include_text_events = false;
    options.include_embedded_strings = false;
    options.include_plugin_details = false;
    options.include_note_names = false;
    return session_atlas::flp::parse_file(root / name, options);
}

const MidiPattern& pattern(const Metadata& metadata, std::uint32_t id) {
    const auto found = std::find_if(metadata.midi_patterns.begin(), metadata.midi_patterns.end(), [id](const MidiPattern& item) {
        return item.pattern_id == id;
    });
    check(found != metadata.midi_patterns.end(), "missing pattern " + std::to_string(id));
    return *found;
}

const Note& only_note(const Metadata& metadata, std::uint32_t id) {
    const auto& item = pattern(metadata, id);
    check(item.notes.size() == 1, "pattern " + std::to_string(id) + " should have one note");
    return item.notes.front();
}

std::uint64_t read_varint(std::span<const std::uint8_t> bytes, std::size_t& pos) {
    std::uint64_t value = 0;
    int shift = 0;
    while (pos < bytes.size() && shift <= 63) {
        const auto byte = bytes[pos++];
        value |= static_cast<std::uint64_t>(byte & 0x7F) << shift;
        if ((byte & 0x80) == 0) {
            return value;
        }
        shift += 7;
    }
    throw std::runtime_error("bad varint");
}

std::span<const std::uint8_t> score_note_blob(const std::vector<std::uint8_t>& bytes) {
    check(bytes.size() >= 22, "score too small");
    std::size_t pos = 22;
    const auto all = std::span<const std::uint8_t>(bytes);
    while (pos < bytes.size()) {
        const auto id = bytes[pos++];
        std::size_t length = 0;
        if (id < 64) {
            length = 1;
        } else if (id < 128) {
            length = 2;
        } else if (id < 192) {
            length = 4;
        } else {
            length = static_cast<std::size_t>(read_varint(all, pos));
        }
        check(pos + length <= bytes.size(), "score event overrun");
        if (id == 224) {
            return all.subspan(pos, length);
        }
        pos += length;
    }
    throw std::runtime_error("score has no note blob");
}

void check_fixture_properties(const std::filesystem::path& root) {
    {
        const auto metadata = parse(root, "test_notepanning.flp");
        check(only_note(metadata, 1).pan == 128, "pan max");
        check(only_note(metadata, 2).pan == 0, "pan min");
    }
    {
        const auto metadata = parse(root, "test_noterelease.flp");
        check(only_note(metadata, 1).release == 128, "release max");
        check(only_note(metadata, 2).release == 0, "release min");
    }
    {
        const auto metadata = parse(root, "test_notecutoff.flp");
        check(only_note(metadata, 1).mod_x == 255, "cutoff max");
        check(only_note(metadata, 2).mod_x == 0, "cutoff min");
    }
    {
        const auto metadata = parse(root, "test_noteresonance.flp");
        check(only_note(metadata, 1).mod_y == 255, "resonance max");
        check(only_note(metadata, 2).mod_y == 0, "resonance min");
    }
    {
        const auto metadata = parse(root, "test_notefinepitch.flp");
        check(only_note(metadata, 1).fine_pitch == 240, "fine pitch max");
        check(only_note(metadata, 2).fine_pitch == 0, "fine pitch min");
    }
    {
        const auto metadata = parse(root, "test_noterepeat.flp");
        check(only_note(metadata, 1).note_repeat == 14, "note repeat max");
        check(only_note(metadata, 2).note_repeat == 0, "note repeat min");
    }
    {
        const auto metadata = parse(root, "test_notevelocity.flp");
        check(only_note(metadata, 1).velocity == 128 && only_note(metadata, 2).velocity == 128,
              "velocity fixture should expose its identical values");
    }
    {
        const auto metadata = parse(root, "test_notemidicolors16.flp");
        check(pattern(metadata, 1).notes.size() == 2, "color fixture pattern 1 duplicate changed");
        for (std::uint32_t id = 1; id <= 16; ++id) {
            const auto& notes = pattern(metadata, id).notes;
            check(!notes.empty(), "missing color note");
            check(notes.front().midi_channel == id - 1, "wrong MIDI color for pattern " + std::to_string(id));
        }
    }
    {
        const auto metadata = parse(root, "test_notemodx.flp");
        check(only_note(metadata, 1).mod_x == 255, "Mod X max");
        check(only_note(metadata, 2).mod_x == 0, "Mod X min");
    }
    {
        const auto metadata = parse(root, "test_notemody.flp");
        check(only_note(metadata, 1).mod_y == 255, "Mod Y max");
        check(only_note(metadata, 2).mod_y == 0, "Mod Y min");
    }
    {
        const auto metadata = parse(root, "test_aftertouch.flp");
        check(only_note(metadata, 1).mod_x == 255 && only_note(metadata, 1).mod_y == 255, "aftertouch max");
        check(only_note(metadata, 2).mod_x == 0 && only_note(metadata, 2).mod_y == 0, "aftertouch min");
    }
}

std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    check(static_cast<bool>(input), "could not open " + path.string());
    const auto size = input.tellg();
    check(size >= 0, "could not size " + path.string());
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    check(static_cast<bool>(input), "could not read " + path.string());
    return bytes;
}

bool is_score_prefix_event(std::uint8_t id) {
    return id == 28 || id == 37 || id == 159 || id == 169 || id == 172 || id == 199;
}

void check_fsc_roundtrip(const std::filesystem::path& path) {
    session_atlas::flp::ParseOptions parse_options;
    parse_options.include_text_events = false;
    parse_options.include_embedded_strings = false;
    parse_options.include_plugin_details = false;
    parse_options.include_note_names = false;
    parse_options.include_catalog_records = false;
    parse_options.include_event_labels = false;
    const auto metadata = session_atlas::flp::parse_file(path, parse_options);
    const auto& source_pattern = pattern(metadata, 0);
    check(source_pattern.notes.size() == 34, "all-parameters FSC note count");

    session_atlas::score::ScoreExportOptions options;
    options.ppq = metadata.header.ppq;
    options.header_channel_count = metadata.header.channel_count;
    for (const auto& event : metadata.events) {
        if (is_score_prefix_event(event.id)) {
            options.prefix_events.push_back({event.id, event.raw});
        }
    }
    check(options.prefix_events.size() == 6, "all-parameters FSC prefix");
    check(session_atlas::score::build_score_bytes(source_pattern, options) == read_file(path),
          "all-parameters FSC did not roundtrip byte-for-byte");
}

void check_exports() {
    MidiPattern pattern;
    Note note;
    note.flags = 0x4000;
    note.channel = 7;
    note.duration_ticks = 96;
    note.pitch = 60;
    note.group = 9;
    note.fine_pitch = 240;
    note.note_repeat = 14;
    note.release = 128;
    note.midi_channel = 15;
    note.pan = 128;
    note.velocity = 128;
    note.mod_x = 255;
    note.mod_y = 0;
    pattern.notes.push_back(note);

    session_atlas::score::ScoreExportOptions score_options;
    score_options.source_channel_filter = 7;
    const auto score = session_atlas::score::build_score_bytes(pattern, score_options);
    const auto raw = score_note_blob(score);
    check(raw.size() == 24, "score note width");
    const std::array<std::uint8_t, 8> tail{240, 14, 128, 15, 128, 128, 255, 0};
    check(std::equal(tail.begin(), tail.end(), raw.begin() + 16), "score note properties changed");
    check(raw[6] == 0 && raw[7] == 0, "score channel was not normalized");

    const auto roundtrip_path = std::filesystem::temp_directory_path() / "session_atlas_note_properties_test.fsc";
    session_atlas::score::write_score_file(roundtrip_path, pattern, score_options);
    session_atlas::flp::ParseOptions parse_options;
    parse_options.keep_events = false;
    parse_options.include_text_events = false;
    parse_options.include_embedded_strings = false;
    parse_options.include_plugin_details = false;
    parse_options.include_note_names = false;
    const auto roundtrip = session_atlas::flp::parse_file(roundtrip_path, parse_options);
    std::error_code remove_error;
    std::filesystem::remove(roundtrip_path, remove_error);
    const auto& parsed = only_note(roundtrip, 0);
    check(parsed.fine_pitch == note.fine_pitch
              && parsed.note_repeat == note.note_repeat
              && parsed.release == note.release
              && parsed.midi_channel == note.midi_channel
              && parsed.pan == note.pan
              && parsed.velocity == note.velocity
              && parsed.mod_x == note.mod_x
              && parsed.mod_y == note.mod_y,
          "score parser roundtrip changed note properties");

    session_atlas::midi::MidiExportOptions midi_options;
    const auto midi = session_atlas::midi::build_midi_bytes(pattern, midi_options);
    const std::array<std::uint8_t, 3> note_on{0x9F, 60, 127};
    const std::array<std::uint8_t, 3> note_off{0x8F, 60, 127};
    check(std::search(midi.begin(), midi.end(), note_on.begin(), note_on.end()) != midi.end(), "MIDI color/velocity");
    check(std::search(midi.begin(), midi.end(), note_off.begin(), note_off.end()) != midi.end(), "MIDI color/release");
}

}  // namespace

int main(int argc, char** argv) {
    try {
        check(argc == 3, "usage: session_atlas_note_properties_test <flp-fixture-dir> <fsc-fixture-dir>");
        check_fixture_properties(argv[1]);
        check_fsc_roundtrip(std::filesystem::path(argv[2]) / "testscorewithallparameters.fsc");
        check_exports();
        std::cout << "note property fixtures and exports OK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }
}
