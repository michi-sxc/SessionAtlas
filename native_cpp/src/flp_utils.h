#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace session_atlas::flp {

std::uint8_t read_u8(std::span<const std::uint8_t> data);
std::uint16_t read_u16(std::span<const std::uint8_t> data);
std::int16_t read_i16(std::span<const std::uint8_t> data);
std::uint32_t read_u32(std::span<const std::uint8_t> data);
std::int32_t read_i32(std::span<const std::uint8_t> data);
std::uint64_t read_u64(std::span<const std::uint8_t> data);
double read_f32(std::span<const std::uint8_t> data);
double read_f64(std::span<const std::uint8_t> data);

struct VarintResult {
    std::uint64_t value = 0;
    std::size_t next = 0;
    std::vector<std::uint8_t> bytes;
};

std::optional<VarintResult> read_varint(std::span<const std::uint8_t> data, std::size_t pos, std::size_t end);
std::string sha256_hex(std::span<const std::uint8_t> data);
std::string read_file_sha256(const std::filesystem::path& path);
std::vector<std::uint8_t> read_binary_file(const std::filesystem::path& path);
std::string hex_encode(std::span<const std::uint8_t> data);
std::string offset_hex(std::size_t offset);
std::string decode_text(std::span<const std::uint8_t> raw, bool force_ascii = false);
bool looks_like_text(const std::string& text);
bool looks_like_path(const std::string& text);
std::string strip_nuls(std::string text);
std::string truncate_text(const std::string& text, std::size_t limit);
std::string decode_licensee(const std::string& encoded);
std::vector<std::string> extract_printable_strings(std::span<const std::uint8_t> raw, std::size_t min_len = 4, std::size_t max_count = 50);
std::string midi_note_name(std::uint16_t pitch);
std::vector<std::string> unique_preserve(const std::vector<std::string>& values);
std::string narrow_path(const std::filesystem::path& path);

}  // namespace session_atlas::flp
