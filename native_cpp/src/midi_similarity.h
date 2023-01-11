#pragma once

#include "flp_types.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace session_atlas::midi {

inline constexpr std::uint32_t similarity_feature_version = 2;
inline constexpr std::size_t kDrumVoices = 4;  // kick, snare/clap, hats and cymbals, other percussion
inline constexpr std::size_t kStepsPerBar = 16;

using StepGrid = std::array<float, kStepsPerBar>;

// One step of the top voice: how far it moved and how long after the previous note
struct MelodyStep {
    std::int8_t interval = 0;
    std::uint8_t gap_class = 0;
};

struct SimilarityDescriptor {
    std::array<float, 12> chroma{};
    StepGrid pitched_rhythm{};
    std::array<StepGrid, kDrumVoices> drum_rhythm{};
    std::vector<MelodyStep> melody;
    std::vector<std::uint16_t> harmony;  // pitch classes sounding on each beat
    float pitched_notes = 0.0F;
    float drum_notes = 0.0F;
    float density = 0.0F;
    float mean_pitch = 0.0F;
    float pitch_range = 0.0F;
    float average_polyphony = 0.0F;
    std::uint64_t content_hash = 0;  // same notes at the same times, whatever the channel
};

struct SimilarityScore {
    double score = 0.0;
    int semitone_shift = 0;
};

SimilarityDescriptor describe_pattern(const flp::MidiPattern& pattern, std::uint16_t ppq);
std::vector<std::uint8_t> encode_descriptor(const SimilarityDescriptor& descriptor);
std::optional<SimilarityDescriptor> decode_descriptor(std::span<const std::uint8_t> blob);
SimilarityScore score_similarity(const SimilarityDescriptor& source,
                                 const SimilarityDescriptor& candidate,
                                 bool ignore_key = true);

}  // namespace session_atlas::midi
