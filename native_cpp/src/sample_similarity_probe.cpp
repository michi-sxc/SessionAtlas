#include "sample_similarity.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace {

using session_atlas::sample::MetadataDescriptor;

MetadataDescriptor describe(const std::string& path, std::size_t families = 1) {
    return session_atlas::sample::describe_metadata(path, "C minor", 128.0, 128.0, families);
}

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 44100;

void put_le(std::ofstream& output, std::uint32_t value, int bytes) {
    for (int index = 0; index < bytes; ++index) {
        output.put(static_cast<char>((value >> (8 * index)) & 0xFF));
    }
}

void put_be(std::ofstream& output, std::uint32_t value, int bytes) {
    for (int index = bytes - 1; index >= 0; --index) {
        output.put(static_cast<char>((value >> (8 * index)) & 0xFF));
    }
}

void write_wav(const std::filesystem::path& path, const std::vector<float>& mono) {
    std::ofstream output(path, std::ios::binary);
    const auto bytes = static_cast<std::uint32_t>(mono.size() * 2);
    output.write("RIFF", 4);
    put_le(output, 36 + bytes, 4);
    output.write("WAVEfmt ", 8);
    put_le(output, 16, 4);
    put_le(output, 1, 2);
    put_le(output, 1, 2);
    put_le(output, kRate, 4);
    put_le(output, kRate * 2, 4);
    put_le(output, 2, 2);
    put_le(output, 16, 2);
    output.write("data", 4);
    put_le(output, bytes, 4);
    for (const auto value : mono) {
        put_le(output, static_cast<std::uint16_t>(static_cast<std::int16_t>(value * 32767.0F)), 2);
    }
}

void write_aiff(const std::filesystem::path& path, const std::vector<float>& mono) {
    std::ofstream output(path, std::ios::binary);
    const auto bytes = static_cast<std::uint32_t>(mono.size() * 2);
    output.write("FORM", 4);
    put_be(output, 4 + 8 + 18 + 8 + 8 + bytes, 4);
    output.write("AIFFCOMM", 8);
    put_be(output, 18, 4);
    put_be(output, 1, 2);
    put_be(output, static_cast<std::uint32_t>(mono.size()), 4);
    put_be(output, 16, 2);
    // 44100 as an 80-bit float
    constexpr unsigned char kRateBytes[] = {0x40, 0x0E, 0xAC, 0x44, 0, 0, 0, 0, 0, 0};
    output.write(reinterpret_cast<const char*>(kRateBytes), sizeof(kRateBytes));
    output.write("SSND", 4);
    put_be(output, 8 + bytes, 4);
    put_be(output, 0, 4);
    put_be(output, 0, 4);
    for (const auto value : mono) {
        put_be(output, static_cast<std::uint16_t>(static_cast<std::int16_t>(value * 32767.0F)), 2);
    }
}

std::vector<float> kick(double base_hz) {
    std::vector<float> mono(kRate / 2);
    double phase = 0.0;
    for (std::size_t index = 0; index < mono.size(); ++index) {
        const auto seconds = static_cast<double>(index) / kRate;
        phase += 2.0 * kPi * (base_hz + 180.0 * std::exp(-seconds * 40.0)) / kRate;
        mono[index] = static_cast<float>(std::sin(phase) * std::exp(-seconds * 9.0) * 0.9);
    }
    return mono;
}

std::vector<float> hat(double decay_seconds) {
    std::mt19937 random(static_cast<std::uint32_t>(decay_seconds * 1000.0));
    std::uniform_real_distribution<float> noise(-1.0F, 1.0F);
    std::vector<float> mono(kRate / 4);
    float previous = 0.0F;
    for (std::size_t index = 0; index < mono.size(); ++index) {
        const auto value = noise(random);
        const auto seconds = static_cast<double>(index) / kRate;
        mono[index] = static_cast<float>((value - previous) * 0.45 * std::exp(-seconds / decay_seconds));
        previous = value;
    }
    return mono;
}

std::vector<float> steady_tone(double hz) {
    std::vector<float> mono(kRate * 2);
    for (std::size_t index = 0; index < mono.size(); ++index) {
        mono[index] = static_cast<float>(0.5 * std::sin(2.0 * kPi * hz * static_cast<double>(index) / kRate));
    }
    return mono;
}

}  // namespace

int main() {
    try {
        const auto source = describe("Packs/House/Drums/Kick Tight 01.wav");
        const auto related = describe("Packs/House/Drums/Kick Tight 02.wav");
        const auto same_name = describe("Archive/Kick Tight 01.wav");
        const auto unrelated = describe("Packs/Orchestral/Strings/Violin Sustain.flac");
        const auto saxophone = describe("Packs/Instruments/Saxophone Solo 01.wav");
        const auto sax_abbreviation = describe("Archive/Sax Short 11.wav");
        const auto guitar = describe("Archive/Guitar Short 11.wav");
        const auto related_score = session_atlas::sample::score_metadata_similarity(source, related, 1);
        const auto same_name_score = session_atlas::sample::score_metadata_similarity(source, same_name, 0);
        const auto unrelated_score = session_atlas::sample::score_metadata_similarity(source, unrelated, 0);
        const auto sax_score = session_atlas::sample::score_metadata_similarity(saxophone, sax_abbreviation, 0);
        const auto guitar_score = session_atlas::sample::score_metadata_similarity(saxophone, guitar, 0);
        require(related_score > same_name_score, "co-occurrence did not improve ranking");
        require(same_name_score > unrelated_score, "filename affinity did not improve ranking");
        require(unrelated_score < 10.0, "unrelated sample scored too highly");
        require(sax_score > guitar_score + 10.0, "semantic instrument aliases did not improve ranking");

        // Sounds rendered here, so the test needs no sample library and can't leak one
        const auto folder = std::filesystem::temp_directory_path() / "session_atlas_sample_similarity_probe";
        std::filesystem::create_directories(folder);
        const auto analyze = [&](const char* name, const std::vector<float>& mono, bool aiff = false) {
            const auto path = folder / name;
            aiff ? write_aiff(path, mono) : write_wav(path, mono);
            const auto descriptor = session_atlas::sample::analyze_audio_file(path);
            require(descriptor.has_value(), "rendered sound should be analyzable");
            return *descriptor;
        };
        const auto kick_a = analyze("kick_a.wav", kick(52.0));
        const auto kick_b = analyze("kick_b.wav", kick(60.0));
        const auto hat_a = analyze("hat_a.wav", hat(0.05));
        const auto hat_b = analyze("hat_b.wav", hat(0.07));
        const auto tone = analyze("tone.wav", steady_tone(440.0));
        const auto kick_aiff = analyze("kick_a.aif", kick(52.0), true);

        session_atlas::sample::AcousticScale scale;
        for (const auto* descriptor : {&kick_a, &kick_b, &hat_a, &hat_b, &tone}) {
            scale.add(*descriptor);
        }
        scale.finish();

        const auto score = [&](const auto& left, const auto& right) {
            return session_atlas::sample::score_acoustic_similarity(left, right, scale);
        };
        const auto acoustic_related = score(kick_a, kick_b);
        const auto acoustic_unrelated = score(kick_a, hat_a);
        require(acoustic_related > acoustic_unrelated + 20.0, "a kick should be closer to a kick than to a hat");
        require(score(hat_a, hat_b) > score(hat_a, tone) + 20.0, "a hat should be closer to a hat than to a tone");
        require(session_atlas::sample::same_recording(kick_a, kick_aiff, scale), "one sound in two formats is one recording");
        require(!session_atlas::sample::same_recording(kick_a, kick_b, scale), "two kicks are not one recording");

        const auto encoded = session_atlas::sample::encode_acoustic_descriptor(kick_a);
        const auto decoded = session_atlas::sample::decode_acoustic_descriptor(encoded);
        require(decoded.has_value(), "acoustic descriptor round trip failed");
        require(score(kick_a, *decoded) > 99.9, "decoded acoustic descriptor changed");
        auto wrong_version = encoded;
        wrong_version[4] ^= 0xFF;
        require(!session_atlas::sample::decode_acoustic_descriptor(wrong_version).has_value(), "another version must not decode");

        const auto silence_path = folder / "silence.wav";
        write_wav(silence_path, std::vector<float>(44100, 0.0F));
        require(!session_atlas::sample::analyze_audio_file(silence_path).has_value(), "silence has no fingerprint");

        // A render cut short: the header promises more than the file holds
        const auto cut_path = folder / "cut.wav";
        write_wav(cut_path, kick(52.0));
        std::filesystem::resize_file(cut_path, 44 + 20000);
        require(session_atlas::sample::analyze_audio_file(cut_path).has_value(), "a truncated file should still be analyzable");

        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);

        const auto kick_tags = describe("Packs/Kick One.wav");
        const auto kick_other = describe("Packs/Kick Two.wav");
        const auto snare_tags = describe("Packs/Snare One.wav");
        const auto unnamed = describe("Packs/Thing.wav");
        const auto blend = [](const auto& left, const auto& right, std::optional<double> sound, bool source_has_sound = true) {
            return session_atlas::sample::blend_similarity_scores(40.0, sound, source_has_sound, left, right);
        };
        require(blend(kick_tags, kick_other, 60.0) > 60.0, "same kind by name lifts a measured match");
        require(blend(kick_tags, snare_tags, 60.0) < 60.0, "another kind by name lowers a measured match");
        require(blend(kick_tags, unnamed, 60.0) == 60.0, "no name, only the sound counts");
        require(blend(kick_tags, kick_other, std::nullopt) < blend(kick_tags, kick_other, std::nullopt, false), "unmeasured files rank below measured ones");
        std::cout << "ok"
                  << " related_score=" << related_score
                  << " same_name_score=" << same_name_score
                  << " unrelated_score=" << unrelated_score
                  << " sax_score=" << sax_score
                  << " acoustic_related=" << acoustic_related
                  << " acoustic_unrelated=" << acoustic_unrelated
                  << "\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }
}
