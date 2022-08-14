#include "flp_utils.h"
#include "text_encoding.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

#ifdef _MSC_VER
#pragma comment(lib, "Bcrypt.lib")
#endif

namespace session_atlas::flp {
namespace {

constexpr std::size_t kFileHashBufferSize = 1024 * 1024;

std::uint8_t byte_at(std::span<const std::uint8_t> data, std::size_t index) {
    return index < data.size() ? data[index] : 0;
}

class Sha256Hasher {
public:
    ~Sha256Hasher() {
        if (hash_) {
            BCryptDestroyHash(hash_);
        }
        if (algorithm_) {
            BCryptCloseAlgorithmProvider(algorithm_, 0);
        }
    }

    bool init() {
        DWORD object_length = 0;
        DWORD data_length = 0;
        if (BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
            return false;
        }
        if (BCryptGetProperty(algorithm_, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_length), sizeof(object_length), &data_length, 0) != 0) {
            return false;
        }
        object_.resize(object_length);
        return BCryptCreateHash(algorithm_, &hash_, object_.data(), object_length, nullptr, 0, 0) == 0;
    }

    bool update(std::span<const std::uint8_t> data) {
        while (!data.empty()) {
            const auto chunk_size = std::min<std::size_t>(data.size(), static_cast<std::size_t>(std::numeric_limits<ULONG>::max()));
            if (BCryptHashData(hash_, const_cast<PUCHAR>(reinterpret_cast<const UCHAR*>(data.data())), static_cast<ULONG>(chunk_size), 0) != 0) {
                return false;
            }
            data = data.subspan(chunk_size);
        }
        return true;
    }

    std::string finish() {
        std::array<std::uint8_t, 32> digest{};
        if (BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0) != 0) {
            return {};
        }
        return hex_encode(digest);
    }

private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    std::vector<std::uint8_t> object_;
};

std::string bytes_to_text(std::span<const std::uint8_t> raw, UINT code_page) {
    if (raw.empty()) {
        return {};
    }
    const auto* bytes = reinterpret_cast<const char*>(raw.data());
    const int byte_count = static_cast<int>(raw.size());
    const int wide_count = MultiByteToWideChar(code_page, MB_ERR_INVALID_CHARS, bytes, byte_count, nullptr, 0);
    if (wide_count <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(wide_count), L'\0');
    MultiByteToWideChar(code_page, MB_ERR_INVALID_CHARS, bytes, byte_count, wide.data(), wide_count);
    return wide_to_utf8(wide);
}

std::string bytes_to_text_lossy(std::span<const std::uint8_t> raw, UINT code_page) {
    if (raw.empty()) {
        return {};
    }
    const auto* bytes = reinterpret_cast<const char*>(raw.data());
    const int byte_count = static_cast<int>(raw.size());
    const int wide_count = MultiByteToWideChar(code_page, 0, bytes, byte_count, nullptr, 0);
    if (wide_count <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(wide_count), L'\0');
    MultiByteToWideChar(code_page, 0, bytes, byte_count, wide.data(), wide_count);
    return wide_to_utf8(wide);
}

std::string decode_utf16le(std::span<const std::uint8_t> raw) {
    if (raw.empty()) {
        return {};
    }
    const std::size_t even_size = raw.size() - (raw.size() % 2);
    std::wstring wide;
    wide.reserve(even_size / 2);
    for (std::size_t index = 0; index + 1 < even_size; index += 2) {
        const wchar_t ch = static_cast<wchar_t>(raw[index] | (static_cast<std::uint16_t>(raw[index + 1]) << 8));
        wide.push_back(ch);
    }
    return wide_to_utf8(wide);
}

bool is_ascii_printable(std::uint8_t value) {
    return (value >= 32 && value < 127) || value == 9 || value == 10 || value == 13;
}

bool mostly_ascii_printable(const std::string& text) {
    if (text.empty()) {
        return false;
    }
    std::size_t useful = 0;
    std::size_t alpha = 0;
    for (const unsigned char ch : text) {
        if (std::isprint(ch) || ch == '\r' || ch == '\n' || ch == '\t') {
            ++useful;
        }
        if (std::isalpha(ch)) {
            ++alpha;
        }
    }
    return static_cast<double>(useful) / static_cast<double>(text.size()) >= 0.9 && alpha > 0;
}

}  // namespace

std::uint8_t read_u8(std::span<const std::uint8_t> data) {
    return byte_at(data, 0);
}

std::uint16_t read_u16(std::span<const std::uint8_t> data) {
    return static_cast<std::uint16_t>(byte_at(data, 0) | (static_cast<std::uint16_t>(byte_at(data, 1)) << 8));
}

std::int16_t read_i16(std::span<const std::uint8_t> data) {
    return static_cast<std::int16_t>(read_u16(data));
}

std::uint32_t read_u32(std::span<const std::uint8_t> data) {
    return static_cast<std::uint32_t>(byte_at(data, 0)) |
           (static_cast<std::uint32_t>(byte_at(data, 1)) << 8) |
           (static_cast<std::uint32_t>(byte_at(data, 2)) << 16) |
           (static_cast<std::uint32_t>(byte_at(data, 3)) << 24);
}

std::int32_t read_i32(std::span<const std::uint8_t> data) {
    return static_cast<std::int32_t>(read_u32(data));
}

std::uint64_t read_u64(std::span<const std::uint8_t> data) {
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < 8; ++index) {
        value |= static_cast<std::uint64_t>(byte_at(data, index)) << (8 * index);
    }
    return value;
}

double read_f32(std::span<const std::uint8_t> data) {
    const std::uint32_t raw = read_u32(data);
    float value = 0.0F;
    static_assert(sizeof(value) == sizeof(raw));
    std::memcpy(&value, &raw, sizeof(value));
    return static_cast<double>(value);
}

double read_f64(std::span<const std::uint8_t> data) {
    const std::uint64_t raw = read_u64(data);
    double value = 0.0;
    static_assert(sizeof(value) == sizeof(raw));
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

std::optional<VarintResult> read_varint(std::span<const std::uint8_t> data, std::size_t pos, std::size_t end) {
    std::uint64_t value = 0;
    int shift = 0;
    const std::size_t start = pos;
    while (pos < end && pos < data.size()) {
        const std::uint8_t byte = data[pos++];
        value |= static_cast<std::uint64_t>(byte & 0x7F) << shift;
        if (byte < 0x80) {
            return VarintResult{value, pos, std::vector<std::uint8_t>(data.begin() + static_cast<std::ptrdiff_t>(start), data.begin() + static_cast<std::ptrdiff_t>(pos))};
        }
        shift += 7;
        if (shift > 63) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

std::vector<std::uint8_t> read_binary_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("could not open file");
    }
    input.seekg(0, std::ios::end);
    const std::streamoff size = input.tellg();
    if (size < 0) {
        throw std::runtime_error("could not read file");
    }
    if (static_cast<std::uintmax_t>(size) > static_cast<std::uintmax_t>(std::numeric_limits<std::size_t>::max())) {
        throw std::runtime_error("file too large");
    }
    input.seekg(0, std::ios::beg);
    if (!input) {
        throw std::runtime_error("could not read file");
    }
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    if (!data.empty()) {
        if (data.size() > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
            throw std::runtime_error("file too large");
        }
        input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (input.gcount() != static_cast<std::streamsize>(data.size())) {
            throw std::runtime_error("could not read file");
        }
    }
    return data;
}

std::string sha256_hex(std::span<const std::uint8_t> data) {
    Sha256Hasher hasher;
    if (!hasher.init() || !hasher.update(data)) {
        return {};
    }
    return hasher.finish();
}

std::string read_file_sha256(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("could not open file");
    }
    Sha256Hasher hasher;
    if (!hasher.init()) {
        return {};
    }
    std::vector<std::uint8_t> buffer(kFileHashBufferSize);
    while (input) {
        input.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        const auto bytes_read = input.gcount();
        if (bytes_read > 0 && !hasher.update(std::span<const std::uint8_t>(buffer.data(), static_cast<std::size_t>(bytes_read)))) {
            return {};
        }
    }
    if (!input.eof()) {
        throw std::runtime_error("could not read file");
    }
    return hasher.finish();
}

std::string hex_encode(std::span<const std::uint8_t> data) {
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (const auto byte : data) {
        output << std::setw(2) << static_cast<int>(byte);
    }
    return output.str();
}

std::string offset_hex(std::size_t offset) {
    std::ostringstream output;
    output << "0x" << std::hex << offset;
    return output.str();
}

std::string strip_nuls(std::string text) {
    constexpr std::string_view bom = "\xEF\xBB\xBF";
    if (text.rfind(std::string(bom), 0) == 0) {
        text.erase(0, bom.size());
    }
    while (!text.empty() && text.back() == '\0') {
        text.pop_back();
    }
    const auto first = std::find_if_not(text.begin(), text.end(), [](unsigned char ch) { return std::isspace(ch); });
    const auto last = std::find_if_not(text.rbegin(), text.rend(), [](unsigned char ch) { return std::isspace(ch); }).base();
    if (first >= last) {
        return {};
    }
    return std::string(first, last);
}

std::string decode_text(std::span<const std::uint8_t> raw, bool force_ascii) {
    if (raw.empty()) {
        return {};
    }
    if (force_ascii) {
        std::string ascii;
        ascii.reserve(raw.size());
        for (const auto byte : raw) {
            ascii.push_back(byte < 128 ? static_cast<char>(byte) : '?');
        }
        return strip_nuls(ascii);
    }

    std::size_t odd_nuls = 0;
    std::size_t odd_count = 0;
    std::size_t even_printable = 0;
    std::size_t even_count = 0;
    for (std::size_t index = 0; index < raw.size(); ++index) {
        if (index % 2 == 1) {
            ++odd_count;
            if (raw[index] == 0) {
                ++odd_nuls;
            }
        } else {
            ++even_count;
            if (is_ascii_printable(raw[index])) {
                ++even_printable;
            }
        }
    }
    // FL text blobs mix UTF-16LE and legacy encodings without a flag
    const double odd_nul_ratio = odd_count ? static_cast<double>(odd_nuls) / static_cast<double>(odd_count) : 0.0;
    const double even_ratio = even_count ? static_cast<double>(even_printable) / static_cast<double>(even_count) : 0.0;
    if (raw.size() >= 2 && odd_nul_ratio > 0.35 && even_ratio > 0.45) {
        return strip_nuls(decode_utf16le(raw));
    }

    if (auto utf8 = bytes_to_text(raw, CP_UTF8); !utf8.empty()) {
        return strip_nuls(utf8);
    }
    if (auto cp1252 = bytes_to_text_lossy(raw, 1252); !cp1252.empty()) {
        return strip_nuls(cp1252);
    }
    std::string latin1;
    latin1.reserve(raw.size());
    for (const auto byte : raw) {
        latin1.push_back(static_cast<char>(byte));
    }
    return strip_nuls(latin1);
}

bool looks_like_text(const std::string& text) {
    if (text.size() < 2) {
        return false;
    }
    return mostly_ascii_printable(text);
}

bool looks_like_path(const std::string& text) {
    if (text.size() >= 3 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':' && (text[2] == '\\' || text[2] == '/')) {
        return true;
    }
    return text.rfind("\\\\", 0) == 0 || text.find('/') != std::string::npos || text.find('\\') != std::string::npos;
}

std::string truncate_text(const std::string& text, std::size_t limit) {
    if (limit == 0 || text.size() <= limit) {
        return text;
    }
    return text.substr(0, limit) + "... <truncated " + std::to_string(text.size() - limit) + " chars>";
}

std::string decode_licensee(const std::string& encoded) {
    std::string decoded;
    decoded.reserve(encoded.size());
    for (std::size_t index = 0; index < encoded.size(); ++index) {
        const int ch = static_cast<unsigned char>(encoded[index]);
        const std::array<int, 2> candidates{ch - 26 + static_cast<int>(index), ch + 49 + static_cast<int>(index)};
        for (const int candidate : candidates) {
            if (candidate >= 0 && candidate <= 255 && std::isalnum(static_cast<unsigned char>(candidate))) {
                decoded.push_back(static_cast<char>(candidate));
                break;
            }
        }
    }
    return decoded;
}

std::vector<std::string> extract_printable_strings(std::span<const std::uint8_t> raw, std::size_t min_len, std::size_t max_count) {
    std::vector<std::string> found;
    std::unordered_set<std::string> seen;
    auto add = [&](std::string value) {
        value = strip_nuls(std::move(value));
        if (value.size() < min_len || seen.contains(value) || !looks_like_text(value)) {
            return;
        }
        std::unordered_set<char> chars(value.begin(), value.end());
        if (chars.size() <= 3 && value.size() > 12) {
            return;
        }
        seen.insert(value);
        found.push_back(value);
    };

    std::string run;
    for (const auto byte : raw) {
        if (is_ascii_printable(byte)) {
            run.push_back(static_cast<char>(byte));
        } else {
            if (run.size() >= min_len) {
                add(run);
                if (found.size() >= max_count) {
                    return found;
                }
            }
            run.clear();
        }
    }
    if (run.size() >= min_len) {
        add(run);
    }

    std::string utf16_run;
    for (std::size_t index = 0; index + 1 < raw.size(); index += 2) {
        const auto lo = raw[index];
        const auto hi = raw[index + 1];
        if (hi == 0 && is_ascii_printable(lo)) {
            utf16_run.push_back(static_cast<char>(lo));
        } else {
            if (utf16_run.size() >= min_len) {
                add(utf16_run);
                if (found.size() >= max_count) {
                    return found;
                }
            }
            utf16_run.clear();
        }
    }
    if (utf16_run.size() >= min_len) {
        add(utf16_run);
    }

    if (found.size() > max_count) {
        found.resize(max_count);
    }
    return found;
}

std::string midi_note_name(std::uint16_t pitch) {
    static constexpr std::array<std::string_view, 12> names{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const int octave = static_cast<int>(pitch / 12) - 1;
    return std::string(names[pitch % 12]) + std::to_string(octave);
}

std::vector<std::string> unique_preserve(const std::vector<std::string>& values) {
    std::vector<std::string> result;
    std::unordered_set<std::string> seen;
    for (const auto& value : values) {
        if (!seen.contains(value)) {
            seen.insert(value);
            result.push_back(value);
        }
    }
    return result;
}

std::string narrow_path(const std::filesystem::path& path) {
    return wide_to_utf8(path.wstring());
}

}  // namespace session_atlas::flp
