#include "midi_similarity.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace session_atlas::midi {
namespace {

constexpr std::array<std::uint8_t, 4> kBlobMagic{'S', 'A', 'M', 'D'};
constexpr std::size_t kMaxMelodySteps = 64;
constexpr std::size_t kMaxHarmonyBeats = 64;
constexpr int kMaxInterval = 24;
constexpr int kPitched = -1;

// Fixed plugin kits and drum machines play a different sound on every key
constexpr std::string_view kKickNames[] = {"kick", "bassdrum", "bd "};
constexpr std::string_view kSnareNames[] = {"snare", "clap", "rim", "snap"};
constexpr std::string_view kHatNames[] = {"hat", "hh", "cymbal", "crash", "ride", "shaker", "tamb"};
constexpr std::string_view kPercNames[] = {"perc", "tom", "conga", "bongo", "cowbell", "fpc", "drum", "battery", "kit"};
constexpr std::string_view kPitchedNames[] = {"bass", "sub", "808", "lead", "pad", "chord", "piano", "keys", "synth", "pluck", "string", "arp", "vox", "vocal", "guitar", "brass", "bell"};

template <std::size_t Size>
bool name_has_any(const std::string& name, const std::string_view (&words)[Size]) {
    return std::any_of(std::begin(words), std::end(words), [&](std::string_view word) {
        return name.find(word) != std::string::npos;
    });
}

int drum_voice_for_channel(const std::string& channel_name, std::size_t distinct_pitches, std::size_t notes) {
    std::string name = channel_name + " ";
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (name_has_any(name, kKickNames)) {
        return 0;
    }
    if (name_has_any(name, kSnareNames)) {
        return 1;
    }
    if (name_has_any(name, kHatNames)) {
        return 2;
    }
    if (name_has_any(name, kPitchedNames)) {
        return kPitched;
    }
    if (name_has_any(name, kPercNames)) {
        return 3;
    }
    // A sample triggered over and over on one key is a rhythm, not a melody
    return distinct_pitches == 1 && notes >= 4 ? 3 : kPitched;
}

std::uint8_t gap_class(double gap_beats) {
    constexpr double kEdges[] = {0.1875, 0.375, 0.75, 1.5, 3.0};
    std::uint8_t result = 0;
    for (const auto edge : kEdges) {
        result += gap_beats >= edge ? 1 : 0;
    }
    return result;
}

void normalize_peak(StepGrid& grid) {
    const auto peak = *std::max_element(grid.begin(), grid.end());
    if (peak > 0.0F) {
        for (auto& value : grid) {
            value /= peak;
        }
    }
}

void append_u32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        output.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

void append_u64(std::vector<std::uint8_t>& output, std::uint64_t value) {
    append_u32(output, static_cast<std::uint32_t>(value & 0xffffffffULL));
    append_u32(output, static_cast<std::uint32_t>(value >> 32));
}

void append_float(std::vector<std::uint8_t>& output, float value) {
    static_assert(sizeof(float) == sizeof(std::uint32_t));
    append_u32(output, std::bit_cast<std::uint32_t>(value));
}

class BlobReader {
public:
    explicit BlobReader(std::span<const std::uint8_t> blob) : blob_(blob) {}

    bool has(std::size_t bytes) const { return offset_ + bytes <= blob_.size(); }
    bool at_end() const { return offset_ == blob_.size(); }

    std::uint8_t u8() { return blob_[offset_++]; }

    std::uint16_t u16() {
        const auto low = static_cast<std::uint16_t>(u8());
        return static_cast<std::uint16_t>(low | (static_cast<std::uint16_t>(u8()) << 8));
    }

    std::uint32_t u32() {
        std::uint32_t value = 0;
        for (int shift = 0; shift < 32; shift += 8) {
            value |= static_cast<std::uint32_t>(u8()) << shift;
        }
        return value;
    }

    std::uint64_t u64() {
        const std::uint64_t low = u32();
        return low | (static_cast<std::uint64_t>(u32()) << 32);
    }

    float f32() { return std::bit_cast<float>(u32()); }

private:
    std::span<const std::uint8_t> blob_;
    std::size_t offset_ = 0;
};

double grid_similarity(const StepGrid& left, const StepGrid& right) {
    double dot = 0.0;
    double left_norm = 0.0;
    double right_norm = 0.0;
    for (std::size_t step = 0; step < kStepsPerBar; ++step) {
        dot += static_cast<double>(left[step]) * right[step];
        left_norm += static_cast<double>(left[step]) * left[step];
        right_norm += static_cast<double>(right[step]) * right[step];
    }
    if (left_norm <= 0.0 || right_norm <= 0.0) {
        return 0.0;
    }
    return dot / std::sqrt(left_norm * right_norm);
}

double drum_similarity(const SimilarityDescriptor& source, const SimilarityDescriptor& candidate) {
    // A beat is mostly its kick and snare
    constexpr std::array<double, kDrumVoices> kVoiceWeights{0.38, 0.32, 0.18, 0.12};
    double total = 0.0;
    double weight_total = 0.0;
    for (std::size_t voice = 0; voice < kDrumVoices; ++voice) {
        const bool in_source = source.drum_rhythm[voice] != StepGrid{};
        const bool in_candidate = candidate.drum_rhythm[voice] != StepGrid{};
        if (!in_source && !in_candidate) {
            continue;
        }
        weight_total += kVoiceWeights[voice];
        if (in_source && in_candidate) {
            total += kVoiceWeights[voice] * grid_similarity(source.drum_rhythm[voice], candidate.drum_rhythm[voice]);
        }
    }
    return weight_total > 0.0 ? total / weight_total : 0.0;
}

// Local alignment, so a phrase is still found inside a longer line
double melody_similarity(const std::vector<MelodyStep>& left, const std::vector<MelodyStep>& right) {
    if (left.size() < 2 || right.size() < 2) {
        return left.size() == right.size() ? 0.5 : 0.0;
    }
    constexpr int kSameMove = 2;
    constexpr int kSameTiming = 1;
    constexpr int kMismatch = -2;
    constexpr int kGap = -2;
    std::vector<int> previous(right.size() + 1, 0);
    std::vector<int> current(right.size() + 1, 0);
    int best = 0;
    for (const auto& step : left) {
        for (std::size_t column = 0; column < right.size(); ++column) {
            const auto& other = right[column];
            int match = kMismatch;
            if (step.interval == other.interval) {
                match = kSameMove + (step.gap_class == other.gap_class ? kSameTiming : 0);
            }
            current[column + 1] = std::max({0, previous[column] + match, previous[column + 1] + kGap, current[column] + kGap});
            best = std::max(best, current[column + 1]);
        }
        std::swap(previous, current);
    }
    const auto shorter = static_cast<double>(std::min(left.size(), right.size()));
    const auto coverage = std::clamp(static_cast<double>(best) / ((kSameMove + kSameTiming) * shorter), 0.0, 1.0);
    // Two notes in common means little on its own, unless that's all either pattern has
    const auto longer = static_cast<double>(std::max(left.size(), right.size()));
    return coverage * std::max(shorter / (shorter + 3.0), shorter / longer);
}

std::uint16_t rotate_mask(std::uint16_t mask, int semitones) {
    const auto shift = (semitones % 12 + 12) % 12;
    return static_cast<std::uint16_t>(((mask << shift) | (mask >> (12 - shift))) & 0x0fffU);
}

// Best transposition of the beat-by-beat harmony; the shorter pattern repeats along the longer one
std::pair<double, int> harmony_similarity(const std::vector<std::uint16_t>& left, const std::vector<std::uint16_t>& right, bool ignore_key) {
    if (left.empty() || right.empty()) {
        return {0.0, 0};
    }
    const auto length = std::max(left.size(), right.size());
    double best = -1.0;
    int best_shift = 0;
    const int shifts = ignore_key ? 12 : 1;
    for (int shift = 0; shift < shifts; ++shift) {
        double shared = 0.0;
        double counted = 0.0;
        for (std::size_t beat = 0; beat < length; ++beat) {
            const auto a = left[beat % left.size()];
            const auto b = rotate_mask(right[beat % right.size()], shift);
            const auto both = std::popcount(static_cast<unsigned>(a & b));
            const auto either = std::popcount(static_cast<unsigned>(a | b));
            if (either > 0) {
                shared += static_cast<double>(both) / either;
                counted += 1.0;
            }
        }
        const auto value = counted > 0.0 ? shared / counted : 0.0;
        if (value > best) {
            best = value;
            best_shift = shift;
        }
    }
    return {best, best_shift > 6 ? best_shift - 12 : best_shift};
}

double chroma_similarity(const std::array<float, 12>& source, const std::array<float, 12>& candidate, int shift) {
    double distance = 0.0;
    for (int pitch_class = 0; pitch_class < 12; ++pitch_class) {
        const auto rotated = ((pitch_class - shift) % 12 + 12) % 12;
        distance += std::abs(static_cast<double>(source[static_cast<std::size_t>(pitch_class)])
                             - static_cast<double>(candidate[static_cast<std::size_t>(rotated)]));
    }
    return 1.0 - std::clamp(distance * 0.5, 0.0, 1.0);
}

double ratio_similarity(double left, double right, double scale) {
    return 1.0 - std::clamp(std::abs(std::log1p(std::max(0.0, left)) - std::log1p(std::max(0.0, right))) / scale, 0.0, 1.0);
}

}  // namespace

SimilarityDescriptor describe_pattern(const flp::MidiPattern& pattern, std::uint16_t ppq) {
    SimilarityDescriptor descriptor;
    if (pattern.notes.empty()) {
        return descriptor;
    }

    const auto effective_ppq = static_cast<std::uint32_t>(std::max<std::uint16_t>(24, ppq == 0 ? 96 : ppq));
    const auto step_ticks = static_cast<double>(effective_ppq) / 4.0;
    const auto bar_ticks = effective_ppq * 4U;

    std::unordered_map<std::uint16_t, std::set<std::uint16_t>> channel_pitches;
    std::unordered_map<std::uint16_t, std::size_t> channel_notes;
    std::unordered_map<std::uint16_t, std::string> channel_names;
    for (const auto& note : pattern.notes) {
        channel_pitches[note.channel].insert(note.pitch);
        ++channel_notes[note.channel];
    }
    for (const auto& channel : pattern.channels) {
        channel_names[channel.id] = channel.name;
    }
    std::unordered_map<std::uint16_t, int> channel_voice;
    for (const auto& [channel, pitches] : channel_pitches) {
        channel_voice[channel] = drum_voice_for_channel(channel_names[channel], pitches.size(), channel_notes[channel]);
    }

    const auto bars = std::max(1.0, static_cast<double>(std::max<std::uint32_t>(1, pattern.duration_ticks)) / bar_ticks);
    std::map<std::uint32_t, int> top_voice;
    std::vector<std::pair<std::uint32_t, std::uint16_t>> content;
    content.reserve(pattern.notes.size());
    std::vector<std::pair<std::uint32_t, int>> polyphony_events;
    double weighted_pitch_total = 0.0;
    double pitch_weight_total = 0.0;
    int lowest = std::numeric_limits<int>::max();
    int highest = std::numeric_limits<int>::min();

    for (const auto& note : pattern.notes) {
        const auto quantized = static_cast<std::uint32_t>(std::llround(static_cast<double>(note.start_tick) / step_ticks));
        const auto step = static_cast<std::size_t>(quantized % kStepsPerBar);
        content.emplace_back(quantized, note.pitch);
        const int voice = channel_voice[note.channel];
        if (voice != kPitched) {
            descriptor.drum_rhythm[static_cast<std::size_t>(voice)][step] += 1.0F;
            descriptor.drum_notes += 1.0F;
            continue;
        }

        descriptor.pitched_notes += 1.0F;
        descriptor.pitched_rhythm[step] += 1.0F;
        const auto duration = std::max<std::uint32_t>(1, note.duration_ticks);
        const auto weight = static_cast<double>(duration) * std::max<int>(1, note.velocity);
        const auto pitch_class = static_cast<std::size_t>(note.pitch % 12);
        descriptor.chroma[pitch_class] += static_cast<float>(weight);
        weighted_pitch_total += static_cast<double>(note.pitch) * weight;
        pitch_weight_total += weight;
        lowest = std::min<int>(lowest, note.pitch);
        highest = std::max<int>(highest, note.pitch);
        polyphony_events.emplace_back(note.start_tick, 1);
        polyphony_events.emplace_back(note.start_tick + duration, -1);

        const auto [top, inserted] = top_voice.try_emplace(quantized, note.pitch);
        if (!inserted) {
            top->second = std::max<int>(top->second, note.pitch);
        }

        const auto first_beat = note.start_tick / effective_ppq;
        const auto last_beat = (note.start_tick + std::max<std::uint32_t>(1, duration - 1)) / effective_ppq;
        for (auto beat = first_beat; beat <= last_beat && beat < kMaxHarmonyBeats; ++beat) {
            if (descriptor.harmony.size() <= beat) {
                descriptor.harmony.resize(beat + 1, 0);
            }
            descriptor.harmony[beat] |= static_cast<std::uint16_t>(1U << pitch_class);
        }
    }

    int previous_pitch = -1;
    std::uint32_t previous_step = 0;
    for (const auto& [step, pitch] : top_voice) {
        if (descriptor.melody.size() >= kMaxMelodySteps) {
            break;
        }
        if (previous_pitch >= 0) {
            descriptor.melody.push_back(MelodyStep{
                static_cast<std::int8_t>(std::clamp(pitch - previous_pitch, -kMaxInterval, kMaxInterval)),
                gap_class(static_cast<double>(step - previous_step) / 4.0)});
        }
        previous_pitch = pitch;
        previous_step = step;
    }

    double chroma_total = 0.0;
    for (const auto value : descriptor.chroma) {
        chroma_total += value;
    }
    if (chroma_total > 0.0) {
        for (auto& value : descriptor.chroma) {
            value = static_cast<float>(value / chroma_total);
        }
    }
    normalize_peak(descriptor.pitched_rhythm);
    for (auto& grid : descriptor.drum_rhythm) {
        normalize_peak(grid);
    }

    std::sort(polyphony_events.begin(), polyphony_events.end());
    double polyphony_ticks = 0.0;
    std::uint32_t previous_tick = 0;
    int sounding = 0;
    for (const auto& [tick, delta] : polyphony_events) {
        polyphony_ticks += static_cast<double>(tick - previous_tick) * sounding;
        previous_tick = tick;
        sounding += delta;
    }
    const auto spanned = polyphony_events.empty() ? 0U : polyphony_events.back().first - polyphony_events.front().first;

    descriptor.density = static_cast<float>(static_cast<double>(pattern.notes.size()) / (bars * 4.0));
    descriptor.mean_pitch = pitch_weight_total > 0.0 ? static_cast<float>(weighted_pitch_total / pitch_weight_total) : 0.0F;
    descriptor.pitch_range = highest >= lowest ? static_cast<float>(highest - lowest) : 0.0F;
    descriptor.average_polyphony = spanned > 0 ? static_cast<float>(polyphony_ticks / spanned) : 0.0F;

    std::sort(content.begin(), content.end());
    content.erase(std::unique(content.begin(), content.end()), content.end());
    const auto first_bar = content.front().first / kStepsPerBar;
    std::uint64_t hash = 14695981039346656037ULL;
    const auto mix = [&hash](std::uint64_t value) {
        hash = (hash ^ value) * 1099511628211ULL;
    };
    for (const auto& [step, pitch] : content) {
        mix(step - first_bar * kStepsPerBar);
        mix(pitch);
    }
    descriptor.content_hash = hash;
    return descriptor;
}

std::vector<std::uint8_t> encode_descriptor(const SimilarityDescriptor& descriptor) {
    std::vector<std::uint8_t> output;
    output.insert(output.end(), kBlobMagic.begin(), kBlobMagic.end());
    append_u32(output, similarity_feature_version);
    append_u64(output, descriptor.content_hash);
    for (const auto value : descriptor.chroma) {
        append_float(output, value);
    }
    for (const auto value : descriptor.pitched_rhythm) {
        append_float(output, value);
    }
    for (const auto& grid : descriptor.drum_rhythm) {
        for (const auto value : grid) {
            append_float(output, value);
        }
    }
    append_float(output, descriptor.pitched_notes);
    append_float(output, descriptor.drum_notes);
    append_float(output, descriptor.density);
    append_float(output, descriptor.mean_pitch);
    append_float(output, descriptor.pitch_range);
    append_float(output, descriptor.average_polyphony);
    append_u32(output, static_cast<std::uint32_t>(descriptor.melody.size()));
    for (const auto& step : descriptor.melody) {
        output.push_back(static_cast<std::uint8_t>(step.interval));
        output.push_back(step.gap_class);
    }
    append_u32(output, static_cast<std::uint32_t>(descriptor.harmony.size()));
    for (const auto mask : descriptor.harmony) {
        output.push_back(static_cast<std::uint8_t>(mask & 0xffU));
        output.push_back(static_cast<std::uint8_t>(mask >> 8));
    }
    return output;
}

std::optional<SimilarityDescriptor> decode_descriptor(std::span<const std::uint8_t> blob) {
    constexpr std::size_t kFixedFloats = 12 + kStepsPerBar + kDrumVoices * kStepsPerBar + 6;
    constexpr std::size_t kFixedBytes = kBlobMagic.size() + 4 + 8 + kFixedFloats * 4 + 4;
    if (blob.size() < kFixedBytes || !std::equal(kBlobMagic.begin(), kBlobMagic.end(), blob.begin())) {
        return std::nullopt;
    }
    BlobReader reader(blob.subspan(kBlobMagic.size()));
    if (reader.u32() != similarity_feature_version) {
        return std::nullopt;
    }
    SimilarityDescriptor descriptor;
    descriptor.content_hash = reader.u64();
    for (auto& value : descriptor.chroma) {
        value = reader.f32();
    }
    for (auto& value : descriptor.pitched_rhythm) {
        value = reader.f32();
    }
    for (auto& grid : descriptor.drum_rhythm) {
        for (auto& value : grid) {
            value = reader.f32();
        }
    }
    descriptor.pitched_notes = reader.f32();
    descriptor.drum_notes = reader.f32();
    descriptor.density = reader.f32();
    descriptor.mean_pitch = reader.f32();
    descriptor.pitch_range = reader.f32();
    descriptor.average_polyphony = reader.f32();

    const auto melody_steps = reader.u32();
    if (melody_steps > kMaxMelodySteps || !reader.has(melody_steps * 2ULL + 4)) {
        return std::nullopt;
    }
    descriptor.melody.resize(melody_steps);
    for (auto& step : descriptor.melody) {
        step.interval = static_cast<std::int8_t>(reader.u8());
        step.gap_class = reader.u8();
    }
    const auto harmony_beats = reader.u32();
    if (harmony_beats > kMaxHarmonyBeats || !reader.has(harmony_beats * 2ULL)) {
        return std::nullopt;
    }
    descriptor.harmony.resize(harmony_beats);
    for (auto& mask : descriptor.harmony) {
        mask = reader.u16();
    }
    if (!reader.at_end()) {
        return std::nullopt;
    }
    return descriptor;
}

SimilarityScore score_similarity(const SimilarityDescriptor& source,
                                 const SimilarityDescriptor& candidate,
                                 bool ignore_key) {
    SimilarityScore result;
    const auto source_total = source.pitched_notes + source.drum_notes;
    const auto candidate_total = candidate.pitched_notes + candidate.drum_notes;
    if (source_total <= 0.0F || candidate_total <= 0.0F) {
        return result;
    }

    const bool both_pitched = source.pitched_notes > 0.0F && candidate.pitched_notes > 0.0F;
    const bool both_drums = source.drum_notes > 0.0F && candidate.drum_notes > 0.0F;
    // A bare melody and a bare beat have nothing to share
    if (!both_pitched && !both_drums) {
        return result;
    }
    const double source_pitched_share = source.pitched_notes / source_total;
    const double candidate_pitched_share = candidate.pitched_notes / candidate_total;

    double pitched_score = 0.0;
    if (both_pitched) {
        const auto [harmony, shift] = harmony_similarity(source.harmony, candidate.harmony, ignore_key);
        result.semitone_shift = shift;
        const auto melody = melody_similarity(source.melody, candidate.melody);
        const auto rhythm = grid_similarity(source.pitched_rhythm, candidate.pitched_rhythm);
        const auto chroma = chroma_similarity(source.chroma, candidate.chroma, shift);
        const auto density = ratio_similarity(source.density, candidate.density, std::log(5.0));
        const auto range = 1.0 - std::clamp(std::abs(static_cast<double>(source.pitch_range - candidate.pitch_range)) / 24.0, 0.0, 1.0);
        const auto polyphony = ratio_similarity(source.average_polyphony, candidate.average_polyphony, std::log(4.0));
        const auto register_gap = std::abs(static_cast<double>(source.mean_pitch - candidate.mean_pitch));
        // Bass and lead lines stay apart even when transposing is fine, so only beyond an octave
        const auto register_match = 1.0 - std::clamp(std::max(0.0, register_gap - 12.0) / 24.0, 0.0, 1.0);
        pitched_score = 0.36 * melody + 0.22 * harmony + 0.13 * rhythm + 0.07 * chroma + 0.05 * density + 0.03 * range + 0.08 * polyphony + 0.06 * register_match;
        if (!ignore_key) {
            pitched_score = 0.85 * pitched_score + 0.15 * (1.0 - std::clamp(register_gap / 24.0, 0.0, 1.0));
        }
    }
    const auto drum_score = both_drums ? drum_similarity(source, candidate) : 0.0;

    // Compare what both patterns have, by how much of each they are made of
    const auto pitched_weight = both_pitched ? (source_pitched_share + candidate_pitched_share) * 0.5 : 0.0;
    const auto drum_weight = both_drums ? (2.0 - source_pitched_share - candidate_pitched_share) * 0.5 : 0.0;
    auto combined = (pitched_score * pitched_weight + drum_score * drum_weight) / (pitched_weight + drum_weight);
    combined *= 1.0 - 0.35 * std::abs(source_pitched_share - candidate_pitched_share);
    result.score = 100.0 * std::clamp(combined, 0.0, 1.0);
    return result;
}

}  // namespace session_atlas::midi
