#include "sample_similarity.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <numeric>
#include <string_view>

namespace session_atlas::sample {
namespace {

constexpr std::array<char, 4> kAcousticBlobMagic{'S', 'A', 'C', '2'};
constexpr std::size_t kAcousticBlobSize = kAcousticBlobMagic.size() + sizeof(std::uint32_t) + kAcousticValues * sizeof(float);
constexpr double kPi = 3.14159265358979323846;
constexpr std::size_t kMelBands = 40;
constexpr double kWholeFileSeconds = 30.0;
constexpr double kLongFileSegmentSeconds = 10.0;

struct SemanticAlias {
    std::string_view alias;
    std::string_view family;
    std::string_view detail;
};

constexpr SemanticAlias kSemanticAliases[] = {
    {"kick", "drum", "kick"}, {"bd", "drum", "kick"}, {"bassdrum", "drum", "kick"},
    {"snare", "drum", "snare"}, {"sd", "drum", "snare"},
    {"clap", "drum", "clap"}, {"rim", "drum", "rim"}, {"rimshot", "drum", "rim"},
    {"tom", "drum", "tom"}, {"toms", "drum", "tom"},
    {"hat", "drum", "hat"}, {"hats", "drum", "hat"}, {"hh", "drum", "hat"},
    {"hihat", "drum", "hat"}, {"hihats", "drum", "hat"}, {"openhat", "drum", "hat"},
    {"closedhat", "drum", "hat"}, {"cymbal", "drum", "cymbal"}, {"crash", "drum", "cymbal"},
    {"ride", "drum", "cymbal"}, {"shaker", "percussion", "shaker"}, {"perc", "percussion", "percussion"},
    {"percussion", "percussion", "percussion"}, {"conga", "percussion", "conga"},
    {"bongo", "percussion", "bongo"}, {"cowbell", "percussion", "cowbell"},
    {"tambourine", "percussion", "tambourine"},
    {"sax", "instrument", "saxophone"}, {"saxo", "instrument", "saxophone"},
    {"saxophone", "instrument", "saxophone"}, {"gtr", "instrument", "guitar"},
    {"guitar", "instrument", "guitar"}, {"bass", "instrument", "bass"},
    {"piano", "instrument", "piano"}, {"keys", "instrument", "keyboard"},
    {"keyboard", "instrument", "keyboard"}, {"rhodes", "instrument", "rhodes"},
    {"organ", "instrument", "organ"}, {"synth", "instrument", "synth"},
    {"synthesizer", "instrument", "synth"}, {"pad", "instrument", "pad"},
    {"lead", "instrument", "lead"}, {"pluck", "instrument", "pluck"},
    {"brass", "instrument", "brass"}, {"trumpet", "instrument", "brass"},
    {"trombone", "instrument", "brass"}, {"horn", "instrument", "brass"},
    {"strings", "instrument", "strings"}, {"string", "instrument", "strings"},
    {"violin", "instrument", "strings"}, {"viola", "instrument", "strings"},
    {"cello", "instrument", "strings"}, {"flute", "instrument", "flute"},
    {"harp", "instrument", "harp"}, {"bell", "instrument", "bell"},
    {"bells", "instrument", "bell"}, {"marimba", "instrument", "mallet"},
    {"xylophone", "instrument", "mallet"}, {"vocal", "voice", "vocal"},
    {"vocals", "voice", "vocal"}, {"vox", "voice", "vocal"},
    {"voice", "voice", "vocal"}, {"choir", "voice", "choir"},
    {"chant", "voice", "chant"}, {"acapella", "voice", "acapella"},
    {"loop", "format", "loop"}, {"loops", "format", "loop"},
    {"oneshot", "format", "oneshot"}, {"fill", "format", "fill"},
    {"riser", "effect", "riser"}, {"uplifter", "effect", "riser"},
    {"sweep", "effect", "riser"},
    {"downlifter", "effect", "downlifter"}, {"impact", "effect", "impact"},
    {"fx", "effect", "effect"}, {"sfx", "effect", "effect"},
    {"ambience", "effect", "ambience"}, {"atmosphere", "effect", "ambience"},
    {"acoustic", "tone", "acoustic"}, {"electric", "tone", "electric"},
    {"clean", "tone", "clean"}, {"distorted", "tone", "distorted"},
    {"sustain", "articulation", "sustain"}, {"staccato", "articulation", "staccato"},
    {"reese", "bassline", "reese"}, {"growl", "bassline", "growl"},
    {"screech", "lead", "screech"}, {"raw", "lead", "raw"}
};

std::string lower_text(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

std::string normalize_path(std::string value) {
    value = lower_text(std::move(value));
    std::replace(value.begin(), value.end(), '\\', '/');
    while (!value.empty() && value.back() == '/') {
        value.pop_back();
    }
    return value;
}

std::vector<std::string> split_words(std::string_view value) {
    std::vector<std::string> words;
    std::string word;
    for (const auto ch : value) {
        if (std::isalnum(static_cast<unsigned char>(ch))) {
            word.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        } else if (!word.empty()) {
            words.push_back(std::move(word));
            word.clear();
        }
    }
    if (!word.empty()) {
        words.push_back(std::move(word));
    }
    std::sort(words.begin(), words.end());
    words.erase(std::unique(words.begin(), words.end()), words.end());
    return words;
}

void add_unique(std::vector<std::string>& values, std::string_view value) {
    if (!value.empty()) {
        values.emplace_back(value);
    }
}

std::string tagged(std::string_view prefix, std::string_view value) {
    return std::string(prefix) + ":" + std::string(value);
}

std::vector<std::string> semantic_tags(const std::vector<std::string>& words) {
    std::vector<std::string> tags;
    for (const auto& word : words) {
        for (const auto& rule : kSemanticAliases) {
            if (word != rule.alias) {
                continue;
            }
            add_unique(tags, tagged("family", rule.family));
            const auto prefix = rule.family == "format" || rule.family == "tone" || rule.family == "articulation"
                                    ? rule.family
                                    : "kind";
            add_unique(tags, tagged(prefix, rule.detail));
        }
    }
    std::sort(tags.begin(), tags.end());
    tags.erase(std::unique(tags.begin(), tags.end()), tags.end());
    return tags;
}

bool has_prefixed_tag(const std::vector<std::string>& tags, std::string_view prefix) {
    return std::any_of(tags.begin(), tags.end(), [prefix](const auto& tag) {
        return tag.starts_with(prefix);
    });
}

bool shares_prefixed_tag(const std::vector<std::string>& left, const std::vector<std::string>& right, std::string_view prefix) {
    return std::any_of(left.begin(), left.end(), [&](const auto& tag) {
        return tag.starts_with(prefix) && std::binary_search(right.begin(), right.end(), tag);
    });
}

std::vector<std::string> split_keys(std::string_view value) {
    std::vector<std::string> keys;
    std::string key;
    for (const auto ch : value) {
        if (ch == ',') {
            if (!key.empty()) {
                keys.push_back(std::move(key));
                key.clear();
            }
        } else if (!std::isspace(static_cast<unsigned char>(ch))) {
            key.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
    }
    if (!key.empty()) {
        keys.push_back(std::move(key));
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

std::vector<std::string> trigrams(std::string_view value) {
    std::string compact;
    compact.reserve(value.size());
    for (const auto ch : value) {
        if (std::isalnum(static_cast<unsigned char>(ch))) {
            compact.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
    }
    if (compact.size() < 3) {
        return compact.empty() ? std::vector<std::string>{} : std::vector<std::string>{compact};
    }
    std::vector<std::string> output;
    output.reserve(compact.size() - 2);
    for (std::size_t index = 0; index + 2 < compact.size(); ++index) {
        output.emplace_back(compact.substr(index, 3));
    }
    std::sort(output.begin(), output.end());
    output.erase(std::unique(output.begin(), output.end()), output.end());
    return output;
}

double jaccard(const std::vector<std::string>& left, const std::vector<std::string>& right) {
    if (left.empty() || right.empty()) {
        return 0.0;
    }
    std::size_t intersection = 0;
    std::size_t left_index = 0;
    std::size_t right_index = 0;
    while (left_index < left.size() && right_index < right.size()) {
        if (left[left_index] < right[right_index]) {
            ++left_index;
        } else if (right[right_index] < left[left_index]) {
            ++right_index;
        } else {
            ++intersection;
            ++left_index;
            ++right_index;
        }
    }
    return static_cast<double>(intersection) / static_cast<double>(left.size() + right.size() - intersection);
}

double tempo_similarity(const MetadataDescriptor& left, const MetadataDescriptor& right) {
    if ((!left.tempo_min_bpm && !left.tempo_max_bpm) || (!right.tempo_min_bpm && !right.tempo_max_bpm)) {
        return 0.0;
    }
    const auto left_min = left.tempo_min_bpm.value_or(left.tempo_max_bpm.value_or(0.0));
    const auto left_max = left.tempo_max_bpm.value_or(left_min);
    const auto right_min = right.tempo_min_bpm.value_or(right.tempo_max_bpm.value_or(0.0));
    const auto right_max = right.tempo_max_bpm.value_or(right_min);
    const auto gap = std::max({0.0, right_min - left_max, left_min - right_max});
    return std::exp(-gap / 24.0);
}

// Audio as it comes off disk: enough to read any part of the file on demand
struct PcmSource {
    std::uint16_t format = 1;  // 1 integer, 3 float
    std::uint16_t channels = 0;
    double sample_rate = 0.0;
    std::uint16_t block_align = 0;
    std::uint16_t bits_per_sample = 0;
    std::uint64_t data_offset = 0;
    std::uint64_t frames = 0;
    bool big_endian = false;
};

struct DecodedAudio {
    std::vector<std::vector<float>> segments;
    double sample_rate = 0.0;
    double duration_seconds = 0.0;
};

std::uint16_t read_u16(const std::uint8_t* data) {
    return static_cast<std::uint16_t>(data[0]) | (static_cast<std::uint16_t>(data[1]) << 8);
}

std::uint32_t read_u32(const std::uint8_t* data) {
    return static_cast<std::uint32_t>(data[0])
           | (static_cast<std::uint32_t>(data[1]) << 8)
           | (static_cast<std::uint32_t>(data[2]) << 16)
           | (static_cast<std::uint32_t>(data[3]) << 24);
}

std::uint16_t read_u16_be(const std::uint8_t* data) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(data[0]) << 8) | data[1]);
}

std::uint32_t read_u32_be(const std::uint8_t* data) {
    return (static_cast<std::uint32_t>(data[0]) << 24)
           | (static_cast<std::uint32_t>(data[1]) << 16)
           | (static_cast<std::uint32_t>(data[2]) << 8)
           | static_cast<std::uint32_t>(data[3]);
}

bool read_exact(std::ifstream& input, void* output, std::size_t size) {
    input.read(static_cast<char*>(output), static_cast<std::streamsize>(size));
    return input.gcount() == static_cast<std::streamsize>(size);
}

std::optional<PcmSource> read_wav_source(std::ifstream& input, std::uint64_t file_size) {
    std::array<std::uint8_t, 12> header{};
    if (!read_exact(input, header.data(), header.size())
        || std::memcmp(header.data(), "RIFF", 4) != 0
        || std::memcmp(header.data() + 8, "WAVE", 4) != 0) {
        return std::nullopt;
    }

    PcmSource source;
    std::uint64_t data_size = 0;
    bool have_format = false;
    bool have_data = false;
    while (input && (!have_format || !have_data)) {
        std::array<std::uint8_t, 8> chunk{};
        if (!read_exact(input, chunk.data(), chunk.size())) {
            break;
        }
        const auto size = static_cast<std::uint64_t>(read_u32(chunk.data() + 4));
        const auto offset = input.tellg();
        if (offset < 0) {
            return std::nullopt;
        }
        const auto data_offset = static_cast<std::uint64_t>(offset);
        if (std::memcmp(chunk.data(), "fmt ", 4) == 0) {
            std::array<std::uint8_t, 40> format{};
            const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(format.size(), size));
            if (wanted < 16 || !read_exact(input, format.data(), wanted)) {
                return std::nullopt;
            }
            source.format = read_u16(format.data());
            source.channels = read_u16(format.data() + 2);
            source.sample_rate = read_u32(format.data() + 4);
            source.block_align = read_u16(format.data() + 12);
            source.bits_per_sample = read_u16(format.data() + 14);
            if (source.format == 0xFFFE && wanted >= 26) {
                source.format = read_u16(format.data() + 24);
            }
            have_format = true;
        } else if (std::memcmp(chunk.data(), "data", 4) == 0) {
            source.data_offset = data_offset;
            data_size = size;
            have_data = true;
        }
        input.clear();
        // RIFF chunks are word-aligned, including unknown chunks
        input.seekg(static_cast<std::streamoff>(data_offset + size + (size & 1)), std::ios::beg);
    }
    if (!have_format || !have_data || (source.format != 1 && source.format != 3)
        || source.channels == 0 || source.sample_rate <= 0.0 || source.block_align == 0 || source.bits_per_sample == 0) {
        return std::nullopt;
    }
    // Headers of interrupted renders claim more than the file holds
    const auto available = file_size > source.data_offset ? file_size - source.data_offset : 0;
    source.frames = std::min(data_size, available) / source.block_align;
    return source;
}

double read_extended_float(const std::uint8_t* data) {
    const int exponent = ((data[0] & 0x7F) << 8) | data[1];
    std::uint64_t mantissa = 0;
    for (int index = 0; index < 8; ++index) {
        mantissa = (mantissa << 8) | data[2 + index];
    }
    const double value = std::ldexp(static_cast<double>(mantissa), exponent - 16383 - 63);
    return (data[0] & 0x80) != 0 ? -value : value;
}

std::optional<PcmSource> read_aiff_source(std::ifstream& input, std::uint64_t file_size) {
    std::array<std::uint8_t, 12> header{};
    if (!read_exact(input, header.data(), header.size()) || std::memcmp(header.data(), "FORM", 4) != 0) {
        return std::nullopt;
    }
    const bool compressed_form = std::memcmp(header.data() + 8, "AIFC", 4) == 0;
    if (!compressed_form && std::memcmp(header.data() + 8, "AIFF", 4) != 0) {
        return std::nullopt;
    }

    PcmSource source;
    source.big_endian = true;
    std::uint64_t claimed_frames = 0;
    bool have_format = false;
    bool have_data = false;
    while (input && (!have_format || !have_data)) {
        std::array<std::uint8_t, 8> chunk{};
        if (!read_exact(input, chunk.data(), chunk.size())) {
            break;
        }
        const auto size = static_cast<std::uint64_t>(read_u32_be(chunk.data() + 4));
        const auto offset = input.tellg();
        if (offset < 0) {
            return std::nullopt;
        }
        const auto chunk_offset = static_cast<std::uint64_t>(offset);
        if (std::memcmp(chunk.data(), "COMM", 4) == 0) {
            std::array<std::uint8_t, 22> common{};
            const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(common.size(), size));
            if (wanted < 18 || !read_exact(input, common.data(), wanted)) {
                return std::nullopt;
            }
            source.channels = read_u16_be(common.data());
            claimed_frames = read_u32_be(common.data() + 2);
            source.bits_per_sample = read_u16_be(common.data() + 6);
            source.sample_rate = read_extended_float(common.data() + 8);
            if (compressed_form && wanted >= 22) {
                if (std::memcmp(common.data() + 18, "sowt", 4) == 0) {
                    source.big_endian = false;
                } else if (std::memcmp(common.data() + 18, "fl32", 4) == 0 || std::memcmp(common.data() + 18, "FL32", 4) == 0) {
                    source.format = 3;
                } else if (std::memcmp(common.data() + 18, "NONE", 4) != 0 && std::memcmp(common.data() + 18, "twos", 4) != 0) {
                    return std::nullopt;
                }
            }
            have_format = true;
        } else if (std::memcmp(chunk.data(), "SSND", 4) == 0) {
            std::array<std::uint8_t, 8> sound{};
            if (!read_exact(input, sound.data(), sound.size())) {
                return std::nullopt;
            }
            source.data_offset = chunk_offset + 8 + read_u32_be(sound.data());
            have_data = true;
        }
        input.clear();
        input.seekg(static_cast<std::streamoff>(chunk_offset + size + (size & 1)), std::ios::beg);
    }
    if (!have_format || !have_data || source.channels == 0 || source.sample_rate <= 0.0 || source.bits_per_sample == 0) {
        return std::nullopt;
    }
    source.block_align = static_cast<std::uint16_t>(source.channels * ((source.bits_per_sample + 7) / 8));
    const auto available = file_size > source.data_offset ? file_size - source.data_offset : 0;
    source.frames = std::min(claimed_frames, available / source.block_align);
    return source;
}

float pcm_sample(const std::uint8_t* sample, const PcmSource& source) {
    const auto width = static_cast<std::size_t>(source.bits_per_sample / 8);
    std::array<std::uint8_t, 8> bytes{};
    for (std::size_t index = 0; index < width && index < bytes.size(); ++index) {
        bytes[index] = source.big_endian ? sample[width - 1 - index] : sample[index];
    }
    if (source.format == 3 && width == 4) {
        float value = 0.0F;
        std::memcpy(&value, bytes.data(), sizeof(value));
        return std::isfinite(value) ? std::clamp(value, -1.0F, 1.0F) : 0.0F;
    }
    if (source.format == 3 && width == 8) {
        double value = 0.0;
        std::memcpy(&value, bytes.data(), sizeof(value));
        return std::isfinite(value) ? static_cast<float>(std::clamp(value, -1.0, 1.0)) : 0.0F;
    }
    switch (width) {
        case 1:
            // WAV stores 8-bit as unsigned, AIFF as signed
            return source.big_endian ? static_cast<std::int8_t>(bytes[0]) / 128.0F : (static_cast<int>(bytes[0]) - 128) / 128.0F;
        case 2:
            return static_cast<float>(static_cast<std::int16_t>(read_u16(bytes.data()))) / 32768.0F;
        case 3: {
            std::int32_t value = static_cast<std::int32_t>(bytes[0])
                                 | (static_cast<std::int32_t>(bytes[1]) << 8)
                                 | (static_cast<std::int32_t>(bytes[2]) << 16);
            if ((value & 0x00800000) != 0) {
                value |= ~0x00FFFFFF;
            }
            return static_cast<float>(value) / 8388608.0F;
        }
        case 4:
            return static_cast<float>(static_cast<double>(static_cast<std::int32_t>(read_u32(bytes.data()))) / 2147483648.0);
        default:
            return 0.0F;
    }
}

std::vector<float> read_mono(std::ifstream& input, const PcmSource& source, std::uint64_t start_frame, std::uint64_t frames) {
    const auto width = std::max<std::size_t>(1, source.bits_per_sample / 8);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(frames * source.block_align));
    input.clear();
    input.seekg(static_cast<std::streamoff>(source.data_offset + start_frame * source.block_align), std::ios::beg);
    input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    const auto got = static_cast<std::size_t>(std::max<std::streamsize>(0, input.gcount())) / source.block_align;
    std::vector<float> mono(got);
    for (std::size_t frame = 0; frame < got; ++frame) {
        const auto* data = bytes.data() + frame * source.block_align;
        float sum = 0.0F;
        for (std::uint16_t channel = 0; channel < source.channels; ++channel) {
            sum += pcm_sample(data + channel * width, source);
        }
        mono[frame] = sum / static_cast<float>(source.channels);
    }
    return mono;
}

std::optional<DecodedAudio> decode_pcm_file(const std::filesystem::path& path, bool aiff) {
    std::error_code size_error;
    const auto file_size = std::filesystem::file_size(path, size_error);
    std::ifstream input(path, std::ios::binary);
    if (!input || size_error) {
        return std::nullopt;
    }
    const auto source = aiff ? read_aiff_source(input, file_size) : read_wav_source(input, file_size);
    if (!source || source->frames < 64 || source->block_align < source->channels * std::max(1, source->bits_per_sample / 8)) {
        return std::nullopt;
    }
    DecodedAudio audio;
    audio.sample_rate = source->sample_rate;
    audio.duration_seconds = static_cast<double>(source->frames) / source->sample_rate;
    if (audio.duration_seconds <= kWholeFileSeconds) {
        audio.segments.push_back(read_mono(input, *source, 0, source->frames));
    } else {
        // Songs and long stems: start, middle and end stand in for the rest
        const auto length = static_cast<std::uint64_t>(kLongFileSegmentSeconds * source->sample_rate);
        for (const auto start : {std::uint64_t{0}, (source->frames - length) / 2, source->frames - length}) {
            audio.segments.push_back(read_mono(input, *source, start, length));
        }
    }
    return audio;
}

// Compressed formats through Windows' own decoders; a file they can't open simply has no fingerprint
std::optional<DecodedAudio> decode_compressed_file(const std::filesystem::path& path) {
    const bool com_started = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        if (com_started) {
            CoUninitialize();
        }
        return std::nullopt;
    }
    std::optional<DecodedAudio> result;
    IMFSourceReader* reader = nullptr;
    IMFMediaType* wanted = nullptr;
    IMFMediaType* actual = nullptr;
    if (SUCCEEDED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader))
        && SUCCEEDED(reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE))
        && SUCCEEDED(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE))
        && SUCCEEDED(MFCreateMediaType(&wanted))
        && SUCCEEDED(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio))
        && SUCCEEDED(wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float))
        && SUCCEEDED(reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, wanted))
        && SUCCEEDED(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &actual))) {
        UINT32 rate = 0;
        UINT32 channels = 0;
        actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        if (rate > 0 && channels > 0) {
            PROPVARIANT duration;
            PropVariantInit(&duration);
            double total_seconds = 0.0;
            if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &duration))) {
                total_seconds = static_cast<double>(duration.uhVal.QuadPart) / 1e7;
            }
            PropVariantClear(&duration);
            std::vector<float> mono;
            const auto limit = static_cast<std::size_t>(kWholeFileSeconds * rate);
            while (mono.size() < limit) {
                DWORD flags = 0;
                IMFSample* sample = nullptr;
                if (FAILED(reader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &sample))) {
                    break;
                }
                if (sample) {
                    IMFMediaBuffer* buffer = nullptr;
                    if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer))) {
                        BYTE* data = nullptr;
                        DWORD bytes = 0;
                        if (SUCCEEDED(buffer->Lock(&data, nullptr, &bytes))) {
                            const auto* floats = reinterpret_cast<const float*>(data);
                            const auto frames = bytes / sizeof(float) / channels;
                            for (DWORD frame = 0; frame < frames; ++frame) {
                                float sum = 0.0F;
                                for (UINT32 channel = 0; channel < channels; ++channel) {
                                    sum += floats[frame * channels + channel];
                                }
                                mono.push_back(sum / static_cast<float>(channels));
                            }
                            buffer->Unlock();
                        }
                        buffer->Release();
                    }
                    sample->Release();
                }
                if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0) {
                    break;
                }
            }
            if (mono.size() >= 64) {
                DecodedAudio audio;
                audio.sample_rate = rate;
                audio.duration_seconds = std::max(total_seconds, static_cast<double>(mono.size()) / rate);
                audio.segments.push_back(std::move(mono));
                result = std::move(audio);
            }
        }
    }
    if (actual) {
        actual->Release();
    }
    if (wanted) {
        wanted->Release();
    }
    if (reader) {
        reader->Release();
    }
    MFShutdown();
    if (com_started) {
        CoUninitialize();
    }
    return result;
}

// In-place radix-2 FFT; the size never changes during one analysis
class Fft {
public:
    explicit Fft(std::size_t size) : size_(size), cosines_(size / 2), sines_(size / 2), reversed_(size) {
        std::size_t bits = 0;
        while ((std::size_t{1} << bits) < size) {
            ++bits;
        }
        for (std::size_t index = 0; index < size; ++index) {
            std::size_t mirrored = 0;
            for (std::size_t bit = 0; bit < bits; ++bit) {
                mirrored |= ((index >> bit) & 1U) << (bits - 1 - bit);
            }
            reversed_[index] = mirrored;
        }
        for (std::size_t index = 0; index < size / 2; ++index) {
            cosines_[index] = std::cos(2.0 * kPi * static_cast<double>(index) / static_cast<double>(size));
            sines_[index] = -std::sin(2.0 * kPi * static_cast<double>(index) / static_cast<double>(size));
        }
    }

    void power_spectrum(const std::vector<double>& input, std::vector<double>& power) {
        real_.resize(size_);
        imaginary_.assign(size_, 0.0);
        for (std::size_t index = 0; index < size_; ++index) {
            real_[reversed_[index]] = input[index];
        }
        for (std::size_t span = 2; span <= size_; span *= 2) {
            const auto half = span / 2;
            const auto stride = size_ / span;
            for (std::size_t start = 0; start < size_; start += span) {
                for (std::size_t offset = 0; offset < half; ++offset) {
                    const auto cosine = cosines_[offset * stride];
                    const auto sine = sines_[offset * stride];
                    const auto low = start + offset;
                    const auto high = low + half;
                    const auto re = real_[high] * cosine - imaginary_[high] * sine;
                    const auto im = real_[high] * sine + imaginary_[high] * cosine;
                    real_[high] = real_[low] - re;
                    imaginary_[high] = imaginary_[low] - im;
                    real_[low] += re;
                    imaginary_[low] += im;
                }
            }
        }
        power.resize(size_ / 2 + 1);
        for (std::size_t index = 0; index <= size_ / 2; ++index) {
            power[index] = real_[index] * real_[index] + imaginary_[index] * imaginary_[index];
        }
    }

private:
    std::size_t size_;
    std::vector<double> cosines_;
    std::vector<double> sines_;
    std::vector<std::size_t> reversed_;
    std::vector<double> real_;
    std::vector<double> imaginary_;
};

double mel_of(double hz) {
    return 2595.0 * std::log10(1.0 + hz / 700.0);
}

double hz_of(double mel) {
    return 700.0 * (std::pow(10.0, mel / 2595.0) - 1.0);
}

struct MelBand {
    std::size_t first_bin = 0;
    std::vector<double> weights;
};

std::vector<MelBand> build_mel_bands(std::size_t fft_size, double sample_rate) {
    const auto low = mel_of(30.0);
    const auto high = mel_of(std::min(16000.0, sample_rate * 0.5));
    std::array<double, kMelBands + 2> edges{};
    for (std::size_t index = 0; index < edges.size(); ++index) {
        const auto mel = low + (high - low) * static_cast<double>(index) / static_cast<double>(edges.size() - 1);
        edges[index] = hz_of(mel) * static_cast<double>(fft_size) / sample_rate;
    }
    std::vector<MelBand> bands(kMelBands);
    for (std::size_t band = 0; band < kMelBands; ++band) {
        const auto left = edges[band];
        const auto center = edges[band + 1];
        const auto right = edges[band + 2];
        const auto first = static_cast<std::size_t>(std::ceil(left));
        const auto last = std::min(static_cast<std::size_t>(std::floor(right)), fft_size / 2);
        bands[band].first_bin = first;
        for (std::size_t bin = first; bin <= last; ++bin) {
            const auto position = static_cast<double>(bin);
            const auto rise = (position - left) / std::max(center - left, 1e-6);
            const auto fall = (right - position) / std::max(right - center, 1e-6);
            bands[band].weights.push_back(std::max(0.0, std::min(rise, fall)));
        }
    }
    return bands;
}

template <std::size_t Size>
void write_group(AcousticDescriptor& descriptor, std::size_t offset, const std::array<double, Size>& values) {
    for (std::size_t index = 0; index < Size; ++index) {
        descriptor.values[offset + index] = std::isfinite(values[index]) ? static_cast<float>(values[index]) : 0.0F;
    }
}

std::optional<AcousticDescriptor> describe_audio(DecodedAudio audio) {
    // One analysis rate for everything up to 44.1/48 kHz; high-rate files are brought down first
    const auto factor = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(audio.sample_rate / 44100.0)));
    const auto rate = audio.sample_rate / static_cast<double>(factor);
    const std::size_t fft_size = rate >= 32000.0 ? 2048 : 1024;
    const auto hop = fft_size / 4;
    const double frame_seconds = static_cast<double>(hop) / rate;

    std::vector<double> window(fft_size);
    for (std::size_t index = 0; index < fft_size; ++index) {
        window[index] = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(index) / static_cast<double>(fft_size - 1));
    }
    const auto bands = build_mel_bands(fft_size, rate);
    Fft fft(fft_size);

    std::vector<double> frame_energy;
    std::vector<double> frame_crossings;
    std::vector<std::array<float, kMelBands>> frame_mel;
    std::vector<double> frame_centroid;
    std::vector<double> frame_rolloff;
    std::vector<double> frame_flatness;
    std::vector<std::array<float, kChromaBins>> frame_chroma;

    const auto bin_count = fft_size / 2 + 1;
    std::vector<double> log_frequency(bin_count);
    std::vector<int> pitch_class(bin_count, -1);
    for (std::size_t bin = 0; bin < bin_count; ++bin) {
        const auto frequency = static_cast<double>(bin) * rate / static_cast<double>(fft_size);
        log_frequency[bin] = std::log2(frequency + 30.0);
        if (frequency >= 80.0 && frequency <= 5000.0) {
            const auto semitone = static_cast<int>(std::lround(12.0 * std::log2(frequency / 440.0)));
            pitch_class[bin] = ((semitone % 12) + 12) % 12;
        }
    }

    std::vector<double> frame(fft_size);
    std::vector<double> power;
    for (auto& segment : audio.segments) {
        if (factor > 1) {
            const auto reduced = segment.size() / factor;
            for (std::size_t index = 0; index < reduced; ++index) {
                float sum = 0.0F;
                for (std::size_t part = 0; part < factor; ++part) {
                    sum += segment[index * factor + part];
                }
                segment[index] = sum / static_cast<float>(factor);
            }
            segment.resize(reduced);
        }
        if (segment.size() < fft_size) {
            segment.resize(fft_size, 0.0F);
        }
        for (std::size_t start = 0; start + fft_size <= segment.size(); start += hop) {
            std::size_t crossings = 0;
            for (std::size_t index = 0; index < fft_size; ++index) {
                frame[index] = static_cast<double>(segment[start + index]) * window[index];
                if (index > 0 && (segment[start + index] < 0.0F) != (segment[start + index - 1] < 0.0F)) {
                    ++crossings;
                }
            }
            fft.power_spectrum(frame, power);

            double energy = 0.0;
            double weighted_log = 0.0;
            for (std::size_t bin = 0; bin < bin_count; ++bin) {
                energy += power[bin];
                weighted_log += power[bin] * log_frequency[bin];
            }
            double running = 0.0;
            std::size_t rolloff_bin = bin_count - 1;
            for (std::size_t bin = 0; bin < bin_count; ++bin) {
                running += power[bin];
                if (running >= 0.85 * (energy + 1e-12)) {
                    rolloff_bin = bin;
                    break;
                }
            }

            std::array<float, kMelBands> mel{};
            double log_sum = 0.0;
            double linear_sum = 0.0;
            for (std::size_t band = 0; band < kMelBands; ++band) {
                double value = 0.0;
                const auto& filter = bands[band];
                for (std::size_t weight = 0; weight < filter.weights.size(); ++weight) {
                    value += power[filter.first_bin + weight] * filter.weights[weight];
                }
                mel[band] = static_cast<float>(10.0 * std::log10(value + 1e-10));
                log_sum += std::log(value + 1e-10);
                linear_sum += value + 1e-10;
            }

            std::array<float, kChromaBins> chroma{};
            for (std::size_t bin = 0; bin < bin_count; ++bin) {
                if (pitch_class[bin] >= 0) {
                    chroma[static_cast<std::size_t>(pitch_class[bin])] += static_cast<float>(power[bin]);
                }
            }

            frame_energy.push_back(energy);
            frame_crossings.push_back(static_cast<double>(crossings) / static_cast<double>(fft_size - 1));
            frame_mel.push_back(mel);
            frame_centroid.push_back(weighted_log / (energy + 1e-12));
            frame_rolloff.push_back(log_frequency[rolloff_bin]);
            frame_flatness.push_back(std::exp(log_sum / kMelBands) / (linear_sum / kMelBands));
            frame_chroma.push_back(chroma);
        }
    }

    const auto frames = frame_energy.size();
    if (frames == 0) {
        return std::nullopt;
    }
    const auto peak_at = static_cast<std::size_t>(std::max_element(frame_energy.begin(), frame_energy.end()) - frame_energy.begin());
    const auto peak_energy = frame_energy[peak_at];
    if (peak_energy <= 1e-9) {
        return std::nullopt;
    }
    std::vector<double> frame_db(frames);
    std::vector<std::size_t> active;
    active.reserve(frames);
    for (std::size_t index = 0; index < frames; ++index) {
        frame_db[index] = 10.0 * std::log10(frame_energy[index] / peak_energy + 1e-12);
        if (frame_db[index] > -50.0) {
            active.push_back(index);
        }
    }
    const auto active_count = static_cast<double>(active.size());

    // Timbre: cepstrum of the active frames, and how it moves
    static const auto dct = []() {
        std::array<std::array<double, kMelBands>, kCepstra + 1> table{};
        for (std::size_t order = 0; order <= kCepstra; ++order) {
            for (std::size_t band = 0; band < kMelBands; ++band) {
                table[order][band] = std::cos(kPi / kMelBands * (static_cast<double>(band) + 0.5) * static_cast<double>(order)) * 2.0 / kMelBands;
            }
        }
        return table;
    }();
    std::array<double, kCepstra> cepstra_mean{};
    std::array<double, kCepstra> cepstra_square{};
    std::array<double, kCepstra> delta_mean{};
    std::array<double, kCepstra> delta_square{};
    std::array<double, kCepstra> previous{};
    std::size_t deltas = 0;
    bool have_previous = false;
    for (const auto index : active) {
        std::array<double, kCepstra> current{};
        for (std::size_t order = 0; order < kCepstra; ++order) {
            double value = 0.0;
            for (std::size_t band = 0; band < kMelBands; ++band) {
                value += frame_mel[index][band] * dct[order + 1][band];
            }
            current[order] = value;
            cepstra_mean[order] += value;
            cepstra_square[order] += value * value;
            if (have_previous) {
                const auto delta = value - previous[order];
                delta_mean[order] += delta;
                delta_square[order] += delta * delta;
            }
        }
        if (have_previous) {
            ++deltas;
        }
        previous = current;
        have_previous = true;
    }
    std::array<double, kCepstra> cepstra_deviation{};
    std::array<double, kCepstra> delta_deviation{};
    for (std::size_t order = 0; order < kCepstra; ++order) {
        cepstra_mean[order] /= active_count;
        cepstra_deviation[order] = std::sqrt(std::max(0.0, cepstra_square[order] / active_count - cepstra_mean[order] * cepstra_mean[order]));
        if (deltas > 0) {
            const auto mean = delta_mean[order] / static_cast<double>(deltas);
            delta_deviation[order] = std::sqrt(std::max(0.0, delta_square[order] / static_cast<double>(deltas) - mean * mean));
        }
    }

    const auto mean_deviation = [&](const std::vector<double>& values) {
        double sum = 0.0;
        double square = 0.0;
        for (const auto index : active) {
            sum += values[index];
            square += values[index] * values[index];
        }
        const auto mean = sum / active_count;
        return std::pair{mean, std::sqrt(std::max(0.0, square / active_count - mean * mean))};
    };

    std::vector<double> flux(frames, 0.0);
    double flux_sum = 0.0;
    double flux_square = 0.0;
    for (std::size_t index = 1; index < frames; ++index) {
        double rise = 0.0;
        for (std::size_t band = 0; band < kMelBands; ++band) {
            rise += std::max(0.0F, frame_mel[index][band] - frame_mel[index - 1][band]);
        }
        flux[index] = std::sqrt(rise / kMelBands);
        flux_sum += flux[index];
        flux_square += flux[index] * flux[index];
    }
    double active_flux = 0.0;
    std::size_t active_flux_count = 0;
    for (const auto index : active) {
        if (index > 0) {
            active_flux += flux[index];
            ++active_flux_count;
        }
    }

    const auto [centroid_mean, centroid_deviation] = mean_deviation(frame_centroid);
    const auto rolloff_mean = mean_deviation(frame_rolloff).first;
    const auto [flatness_mean, flatness_deviation] = mean_deviation(frame_flatness);
    const auto crossings_mean = mean_deviation(frame_crossings).first;

    // Envelope
    const auto first = active.front();
    const auto last = active.back();
    const auto attack = static_cast<double>(peak_at >= first ? peak_at - first : 0) * frame_seconds;
    std::size_t decay_frames = 0;
    for (std::size_t index = peak_at; index < frames; ++index) {
        if (frame_db[index] > -20.0) {
            decay_frames = index - peak_at;
        }
    }
    const auto decay = static_cast<double>(decay_frames) * frame_seconds;
    const auto active_time = active_count * frame_seconds;
    double energy_moment = 0.0;
    double energy_total = 0.0;
    for (std::size_t index = first; index <= last; ++index) {
        energy_moment += static_cast<double>(index - first) * frame_energy[index];
        energy_total += frame_energy[index];
    }
    const auto energy_centroid = energy_moment / (energy_total + 1e-12) * frame_seconds;
    double onsets = 0.0;
    if (frames > 5) {
        std::vector<double> sorted(flux.begin() + 1, flux.end());
        std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(sorted.size() / 2), sorted.end());
        const auto median = sorted[sorted.size() / 2];
        const auto count = static_cast<double>(frames - 1);
        const auto mean = flux_sum / count;
        const auto deviation = std::sqrt(std::max(0.0, flux_square / count - mean * mean));
        const auto floor = median + 0.5 * deviation;
        std::size_t peaks = 0;
        for (std::size_t index = 2; index + 1 < frames; ++index) {
            peaks += flux[index] > flux[index - 1] && flux[index] >= flux[index + 1] && flux[index] > floor ? 1 : 0;
        }
        onsets = static_cast<double>(peaks) / std::max(active_time, frame_seconds);
    }
    double active_energy = 0.0;
    for (const auto index : active) {
        active_energy += frame_energy[index];
    }
    const auto loudness = 10.0 * std::log10(active_energy / active_count / peak_energy + 1e-12);

    // Coarse spectrogram over the sounding part, log-spaced in time so the attack gets detail
    double all_mel = 0.0;
    for (const auto index : active) {
        for (std::size_t band = 0; band < kMelBands; ++band) {
            all_mel += frame_mel[index][band];
        }
    }
    all_mel /= active_count * kMelBands;
    const auto span = last - first + 1;
    std::array<std::size_t, kShapeSlices + 1> slice_edges{};
    std::size_t edge_count = 0;
    for (std::size_t index = 0; index <= kShapeSlices; ++index) {
        const auto position = std::pow(static_cast<double>(span + 1), static_cast<double>(index) / kShapeSlices) - 1.0;
        const auto edge = static_cast<std::size_t>(std::lround(position));
        if (edge_count == 0 || edge != slice_edges[edge_count - 1]) {
            slice_edges[edge_count++] = edge;
        }
    }
    std::array<double, kShapeSlices * kShapeBands> shape{};
    for (std::size_t slice = 0; slice < kShapeSlices; ++slice) {
        const auto begin = slice + 1 < edge_count ? slice_edges[slice] : span - 1;
        const auto end = slice + 1 < edge_count ? std::max(slice_edges[slice + 1], slice_edges[slice] + 1) : span;
        for (std::size_t group = 0; group < kShapeBands; ++group) {
            const auto low_band = group * kMelBands / kShapeBands;
            const auto high_band = (group + 1) * kMelBands / kShapeBands;
            double sum = 0.0;
            std::size_t count = 0;
            for (std::size_t index = begin; index < end; ++index) {
                for (std::size_t band = low_band; band < high_band; ++band) {
                    sum += frame_mel[first + index][band];
                    ++count;
                }
            }
            shape[slice * kShapeBands + group] = count > 0 ? sum / static_cast<double>(count) - all_mel : 0.0;
        }
    }

    std::array<double, kChromaBins> chroma{};
    for (const auto index : active) {
        for (std::size_t bin = 0; bin < kChromaBins; ++bin) {
            chroma[bin] += frame_chroma[index][bin];
        }
    }
    double chroma_peak = 0.0;
    double chroma_sum = 0.0;
    double chroma_square = 0.0;
    for (const auto value : chroma) {
        chroma_peak = std::max(chroma_peak, value);
        chroma_sum += value;
        chroma_square += value * value;
    }
    const auto chroma_norm = std::sqrt(chroma_square) + 1e-12;
    for (auto& value : chroma) {
        value /= chroma_norm;
    }

    AcousticDescriptor descriptor;
    write_group(descriptor, kMeanOffset, cepstra_mean);
    write_group(descriptor, kDeviationOffset, cepstra_deviation);
    write_group(descriptor, kDeltaOffset, delta_deviation);
    write_group(descriptor, kSpectralOffset, std::array<double, kSpectralValues>{
        centroid_mean, centroid_deviation, rolloff_mean, flatness_mean, flatness_deviation,
        active_flux_count > 0 ? active_flux / static_cast<double>(active_flux_count) : 0.0, crossings_mean});
    write_group(descriptor, kEnvelopeOffset, std::array<double, kEnvelopeValues>{
        std::log(attack + 0.002), std::log(decay + 0.005), std::log(active_time + 0.005),
        std::log(audio.duration_seconds + 0.005), std::log(energy_centroid + 0.005), std::log1p(onsets), loudness});
    write_group(descriptor, kShapeOffset, shape);
    write_group(descriptor, kChromaOffset, chroma);
    write_group(descriptor, kTonalOffset, std::array<double, 1>{chroma_peak / (chroma_sum / kChromaBins + 1e-12)});
    return descriptor;
}

void append_u32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    output.push_back(static_cast<std::uint8_t>(value & 0xFF));
    output.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    output.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    output.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
}

void append_float(std::vector<std::uint8_t>& output, float value) {
    std::array<std::uint8_t, sizeof(float)> bytes{};
    std::memcpy(bytes.data(), &value, sizeof(value));
    output.insert(output.end(), bytes.begin(), bytes.end());
}

float read_float(std::span<const std::uint8_t> blob, std::size_t& offset) {
    float value = 0.0F;
    std::memcpy(&value, blob.data() + offset, sizeof(value));
    offset += sizeof(value);
    return value;
}

}  // namespace

MetadataDescriptor describe_metadata(const std::string& path,
                                     const std::string& key_signatures,
                                     std::optional<double> tempo_min_bpm,
                                     std::optional<double> tempo_max_bpm,
                                     std::size_t project_families) {
    MetadataDescriptor descriptor;
    const auto normalized = normalize_path(path);
    const auto slash = normalized.find_last_of('/');
    const auto filename = slash == std::string::npos ? normalized : normalized.substr(slash + 1);
    descriptor.parent = slash == std::string::npos ? std::string{} : normalized.substr(0, slash);
    const auto parent_slash = descriptor.parent.find_last_of('/');
    descriptor.parent_name = parent_slash == std::string::npos ? descriptor.parent : descriptor.parent.substr(parent_slash + 1);
    const auto dot = filename.find_last_of('.');
    const auto stem = dot == std::string::npos ? filename : filename.substr(0, dot);
    descriptor.extension = dot == std::string::npos ? std::string{} : filename.substr(dot + 1);
    descriptor.name_tokens = split_words(stem);
    descriptor.name_trigrams = trigrams(stem);
    descriptor.semantic_tags = semantic_tags(descriptor.name_tokens);
    descriptor.keys = split_keys(key_signatures);
    descriptor.tempo_min_bpm = tempo_min_bpm;
    descriptor.tempo_max_bpm = tempo_max_bpm;
    descriptor.project_families = project_families;
    return descriptor;
}

double score_metadata_similarity(const MetadataDescriptor& source,
                                 const MetadataDescriptor& candidate,
                                 std::size_t cooccurrence_projects) {
    const auto family_floor = std::min(source.project_families, candidate.project_families);
    const auto cooccurrence = family_floor > 0
                                  ? std::min(1.0, static_cast<double>(cooccurrence_projects) / static_cast<double>(family_floor))
                                  : 0.0;
    const auto name = std::max(jaccard(source.name_tokens, candidate.name_tokens),
                               jaccard(source.name_trigrams, candidate.name_trigrams));
    const auto semantics = jaccard(source.semantic_tags, candidate.semantic_tags);
    const bool source_has_kind = has_prefixed_tag(source.semantic_tags, "kind:");
    const bool candidate_has_kind = has_prefixed_tag(candidate.semantic_tags, "kind:");
    const bool semantic_kind_conflict = source_has_kind
                                        && candidate_has_kind
                                        && !shares_prefixed_tag(source.semantic_tags, candidate.semantic_tags, "kind:");
    const auto tempo = tempo_similarity(source, candidate);
    const auto keys = jaccard(source.keys, candidate.keys);
    const auto extension = !source.extension.empty() && source.extension == candidate.extension ? 1.0 : 0.0;
    const auto folder = !source.parent.empty() && source.parent == candidate.parent
                            ? 1.0
                            : !source.parent_name.empty() && source.parent_name == candidate.parent_name ? 0.5 : 0.0;
    const auto score = 100.0 * (semantics * 0.42
                                + name * 0.24
                                + cooccurrence * 0.12
                                + folder * 0.10
                                + tempo * 0.06
                                + keys * 0.03
                                + extension * 0.03);
    return semantic_kind_conflict ? score * 0.22 : source_has_kind && !candidate_has_kind ? score * 0.38 : score;
}

bool can_analyze_audio(const std::filesystem::path& path) {
    auto extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    constexpr std::string_view kFormats[] = {".wav", ".aif", ".aiff", ".mp3", ".flac", ".m4a", ".ogg", ".wma"};
    return std::find(std::begin(kFormats), std::end(kFormats), extension) != std::end(kFormats);
}

std::optional<AcousticDescriptor> analyze_audio_file(const std::filesystem::path& path) {
    auto extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    auto audio = extension == ".wav"                          ? decode_pcm_file(path, false)
                 : extension == ".aif" || extension == ".aiff" ? decode_pcm_file(path, true)
                                                               : decode_compressed_file(path);
    if (!audio) {
        return std::nullopt;
    }
    return describe_audio(std::move(*audio));
}

std::vector<std::uint8_t> encode_acoustic_descriptor(const AcousticDescriptor& descriptor) {
    std::vector<std::uint8_t> output;
    output.reserve(kAcousticBlobSize);
    output.insert(output.end(), kAcousticBlobMagic.begin(), kAcousticBlobMagic.end());
    append_u32(output, acoustic_feature_version);
    for (const auto value : descriptor.values) {
        append_float(output, value);
    }
    return output;
}

std::optional<AcousticDescriptor> decode_acoustic_descriptor(std::span<const std::uint8_t> blob) {
    if (blob.size() != kAcousticBlobSize || !std::equal(kAcousticBlobMagic.begin(), kAcousticBlobMagic.end(), blob.begin())) {
        return std::nullopt;
    }
    std::size_t offset = kAcousticBlobMagic.size();
    if (read_u32(blob.data() + offset) != acoustic_feature_version) {
        return std::nullopt;
    }
    offset += sizeof(std::uint32_t);
    AcousticDescriptor descriptor;
    for (auto& value : descriptor.values) {
        value = read_float(blob, offset);
    }
    return descriptor;
}

void AcousticScale::add(const AcousticDescriptor& descriptor) {
    ++count_;
    for (std::size_t index = 0; index < kAcousticValues; ++index) {
        sum_[index] += descriptor.values[index];
        square_[index] += static_cast<double>(descriptor.values[index]) * descriptor.values[index];
    }
}

void AcousticScale::finish() {
    for (std::size_t index = 0; index < kAcousticValues; ++index) {
        const auto mean = count_ > 0 ? sum_[index] / static_cast<double>(count_) : 0.0;
        const auto variance = count_ > 0 ? square_[index] / static_cast<double>(count_) - mean * mean : 0.0;
        spread_[index] = variance > 1e-12 ? std::sqrt(variance) : 1.0;
    }
}

double acoustic_distance(const AcousticDescriptor& left, const AcousticDescriptor& right, const AcousticScale& scale) {
    struct Group {
        std::size_t offset;
        std::size_t size;
        double weight;
    };
    // Validated on a real sample library: no single group wins, and tuning them further only fits that library
    constexpr Group kGroups[] = {
        {kMeanOffset, kCepstra, 0.70},
        {kDeviationOffset, kCepstra, 0.35},
        {kDeltaOffset, kCepstra, 0.20},
        {kSpectralOffset, kSpectralValues, 0.30},
        {kEnvelopeOffset, kEnvelopeValues, 0.40},
        {kShapeOffset, kShapeSlices * kShapeBands, 0.70},
        {kChromaOffset, kChromaBins, 0.10},
        {kTonalOffset, 1, 0.10},
    };
    double distance = 0.0;
    for (const auto& group : kGroups) {
        double sum = 0.0;
        for (std::size_t index = group.offset; index < group.offset + group.size; ++index) {
            const auto difference = (static_cast<double>(left.values[index]) - right.values[index]) / scale.spread(index);
            sum += difference * difference;
        }
        distance += group.weight * std::sqrt(sum / static_cast<double>(group.size));
    }
    return distance;
}

double score_acoustic_similarity(const AcousticDescriptor& source, const AcousticDescriptor& candidate, const AcousticScale& scale) {
    // On a real library the closest sound sits near 1.25 and an unrelated one near 3.5
    const auto ratio = acoustic_distance(source, candidate, scale) / 2.0;
    return 100.0 * std::exp(-ratio * ratio);
}

bool same_recording(const AcousticDescriptor& left, const AcousticDescriptor& right, const AcousticScale& scale) {
    return acoustic_distance(left, right, scale) < 0.1;
}

double blend_similarity_scores(double metadata_score,
                               std::optional<double> acoustic_score,
                               bool source_has_sound,
                               const MetadataDescriptor& source,
                               const MetadataDescriptor& candidate) {
    if (!acoustic_score) {
        // A file nobody can listen to never outranks one that was actually compared
        return source_has_sound ? metadata_score * 0.5 : metadata_score;
    }
    const bool both_named = has_prefixed_tag(source.semantic_tags, "kind:") && has_prefixed_tag(candidate.semantic_tags, "kind:");
    if (!both_named) {
        return *acoustic_score;
    }
    // A name can't make two sounds alike, but a kick named as one is a safer match than a snare that measures close
    return shares_prefixed_tag(source.semantic_tags, candidate.semantic_tags, "kind:")
               ? *acoustic_score + (100.0 - *acoustic_score) * 0.35
               : *acoustic_score * 0.65;
}

}  // namespace session_atlas::sample
