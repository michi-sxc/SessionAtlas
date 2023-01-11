#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace session_atlas::sample {

inline constexpr std::uint32_t acoustic_feature_version = 2;

inline constexpr std::size_t kCepstra = 13;
inline constexpr std::size_t kSpectralValues = 7;
inline constexpr std::size_t kEnvelopeValues = 7;
inline constexpr std::size_t kShapeSlices = 6;
inline constexpr std::size_t kShapeBands = 8;
inline constexpr std::size_t kChromaBins = 12;
inline constexpr std::size_t kMeanOffset = 0;
inline constexpr std::size_t kDeviationOffset = kMeanOffset + kCepstra;
inline constexpr std::size_t kDeltaOffset = kDeviationOffset + kCepstra;
inline constexpr std::size_t kSpectralOffset = kDeltaOffset + kCepstra;
inline constexpr std::size_t kEnvelopeOffset = kSpectralOffset + kSpectralValues;
inline constexpr std::size_t kShapeOffset = kEnvelopeOffset + kEnvelopeValues;
inline constexpr std::size_t kChromaOffset = kShapeOffset + kShapeSlices * kShapeBands;
inline constexpr std::size_t kTonalOffset = kChromaOffset + kChromaBins;
inline constexpr std::size_t kAcousticValues = kTonalOffset + 1;

struct MetadataDescriptor {
    std::string extension;
    std::string parent;
    std::string parent_name;
    std::vector<std::string> name_tokens;
    std::vector<std::string> name_trigrams;
    std::vector<std::string> semantic_tags;
    std::vector<std::string> keys;
    std::optional<double> tempo_min_bpm;
    std::optional<double> tempo_max_bpm;
    std::size_t project_families = 0;
};

// What a sound is like: timbre and how it moves, envelope, a coarse spectrogram, pitch content
struct AcousticDescriptor {
    std::array<float, kAcousticValues> values{};
};

// Each measure has its own range; distances are taken in units of its spread across the library
class AcousticScale {
public:
    void add(const AcousticDescriptor& descriptor);
    void finish();
    double spread(std::size_t index) const { return spread_[index]; }

private:
    std::size_t count_ = 0;
    std::array<double, kAcousticValues> sum_{};
    std::array<double, kAcousticValues> square_{};
    std::array<double, kAcousticValues> spread_{};
};

MetadataDescriptor describe_metadata(const std::string& path,
                                     const std::string& key_signatures,
                                     std::optional<double> tempo_min_bpm,
                                     std::optional<double> tempo_max_bpm,
                                     std::size_t project_families);
double score_metadata_similarity(const MetadataDescriptor& source,
                                 const MetadataDescriptor& candidate,
                                 std::size_t cooccurrence_projects);
bool can_analyze_audio(const std::filesystem::path& path);
std::optional<AcousticDescriptor> analyze_audio_file(const std::filesystem::path& path);
std::vector<std::uint8_t> encode_acoustic_descriptor(const AcousticDescriptor& descriptor);
std::optional<AcousticDescriptor> decode_acoustic_descriptor(std::span<const std::uint8_t> blob);
double acoustic_distance(const AcousticDescriptor& left, const AcousticDescriptor& right, const AcousticScale& scale);
double score_acoustic_similarity(const AcousticDescriptor& source, const AcousticDescriptor& candidate, const AcousticScale& scale);
bool same_recording(const AcousticDescriptor& left, const AcousticDescriptor& right, const AcousticScale& scale);
double blend_similarity_scores(double metadata_score,
                               std::optional<double> acoustic_score,
                               bool source_has_sound,
                               const MetadataDescriptor& source,
                               const MetadataDescriptor& candidate);

}  // namespace session_atlas::sample
