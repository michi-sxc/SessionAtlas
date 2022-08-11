#include "midi_similarity.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <tuple>

namespace {

session_atlas::flp::MidiPattern phrase(int transpose, std::uint32_t tick_scale = 1) {
    session_atlas::flp::MidiPattern pattern;
    for (const auto [start, duration, pitch] : {
             std::tuple{0U, 96U, 60},
             std::tuple{96U, 96U, 64},
             std::tuple{192U, 96U, 67},
             std::tuple{288U, 96U, 72},
         }) {
        session_atlas::flp::Note note;
        note.start_tick = start * tick_scale;
        note.duration_ticks = duration * tick_scale;
        note.pitch = static_cast<std::uint16_t>(pitch + transpose);
        pattern.notes.push_back(note);
    }
    pattern.note_count = pattern.notes.size();
    pattern.duration_ticks = 384U * tick_scale;
    pattern.duration_beats = static_cast<double>(pattern.duration_ticks) / 96.0;
    pattern.pitch_min = pattern.notes.front().pitch;
    pattern.pitch_max = pattern.notes.back().pitch;
    return pattern;
}

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

}  // namespace

int main() {
    try {
        const auto source = session_atlas::midi::describe_pattern(phrase(0), 96);
        const auto transposed = session_atlas::midi::describe_pattern(phrase(5), 96);
        const auto stretched = session_atlas::midi::describe_pattern(phrase(0, 2), 96);
        const auto decoded = session_atlas::midi::decode_descriptor(session_atlas::midi::encode_descriptor(source));
        require(decoded.has_value(), "descriptor round trip failed");

        const auto invariant = session_atlas::midi::score_similarity(source, transposed, true);
        const auto preserved = session_atlas::midi::score_similarity(source, transposed, false);
        const auto rhythm_changed = session_atlas::midi::score_similarity(source, stretched, true);
        require(std::abs(invariant.score - 100.0) < 0.001, "transposition invariant score drifted");
        require(invariant.semitone_shift == -5, "transposition shift is incorrect");
        require(preserved.score < invariant.score, "preserve-key score did not penalize transposition");
        require(rhythm_changed.score < invariant.score, "rhythm score did not penalize timing change");

        std::cout << "ok"
                  << " invariant_score=" << invariant.score
                  << " shift=" << invariant.semitone_shift
                  << " preserve_key_score=" << preserved.score
                  << " rhythm_changed_score=" << rhythm_changed.score
                  << "\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }
}
