#include "flp_repair.h"

#include "flp_utils.h"

#include <algorithm>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <span>
#include <string_view>

namespace session_atlas::flp {
namespace {

constexpr std::size_t kCanonicalHeaderSize = 6;
constexpr std::size_t kContainerSearchLimit = 1024;
constexpr std::size_t kPrefixSearchLimit = 512;

struct Container {
    std::vector<std::uint8_t> header;
    std::size_t data_marker = 0;
    std::uint32_t declared_data_size = 0;
};

bool has_magic(std::span<const std::uint8_t> bytes, std::size_t offset, std::string_view magic) {
    return offset + magic.size() <= bytes.size()
        && std::equal(magic.begin(), magic.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset));
}

void append_u32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        output.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFF));
    }
}

void append_varint(std::vector<std::uint8_t>& output, std::uint64_t value) {
    do {
        auto byte = static_cast<std::uint8_t>(value & 0x7F);
        value >>= 7;
        if (value != 0) {
            byte |= 0x80;
        }
        output.push_back(byte);
    } while (value != 0);
}

bool plausible_header(std::span<const std::uint8_t> header) {
    if (header.size() < kCanonicalHeaderSize) {
        return false;
    }
    const auto format = read_i16(header.subspan(0, 2));
    const auto channels = read_u16(header.subspan(2, 2));
    const auto ppq = read_u16(header.subspan(4, 2));
    return (format == 0 || format == 32 || format == 48 || format == 64)
        && channels <= 4096
        && ppq > 0
        && ppq <= 9600;
}

std::optional<Container> locate_container(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 8 + kCanonicalHeaderSize + 8) {
        return std::nullopt;
    }
    if (has_magic(bytes, 0, "FLhd")) {
        const auto header_size = static_cast<std::size_t>(read_u32(bytes.subspan(4, 4)));
        const auto marker = 8 + header_size;
        if (header_size >= kCanonicalHeaderSize
            && marker + 8 <= bytes.size()
            && plausible_header(bytes.subspan(8, header_size))
            && (has_magic(bytes, marker, "FLdt") || header_size == kCanonicalHeaderSize)) {
            return Container{
                std::vector<std::uint8_t>(bytes.begin() + 8, bytes.begin() + static_cast<std::ptrdiff_t>(marker)),
                marker,
                read_u32(bytes.subspan(marker + 4, 4)),
            };
        }
    }

    // Stay near the front: payload bytes can contain fake FLdt matches
    const auto search_end = std::min(bytes.size() - 8, kContainerSearchLimit);
    for (std::size_t marker = kCanonicalHeaderSize; marker <= search_end; ++marker) {
        if (!has_magic(bytes, marker, "FLdt")) {
            continue;
        }
        const auto header = bytes.subspan(marker - kCanonicalHeaderSize, kCanonicalHeaderSize);
        if (plausible_header(header)) {
            return Container{
                std::vector<std::uint8_t>(header.begin(), header.end()),
                marker,
                read_u32(bytes.subspan(marker + 4, 4)),
            };
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> version_tail_size(std::span<const std::uint8_t> data, std::size_t offset) {
    const auto size = read_varint(data, offset, data.size());
    if (!size || size->value > 512 || size->value > data.size() - size->next || size->value % 2 != 0) {
        return std::nullopt;
    }
    // FL 26.1 writes a second 172 whose tail is empty
    if (size->value == 0) {
        return size->next - offset;
    }
    const auto text = strip_nuls(decode_text(data.subspan(size->next, static_cast<std::size_t>(size->value))));
    if (text.rfind("FL Studio ", 0) != 0) {
        return std::nullopt;
    }
    return size->next + static_cast<std::size_t>(size->value) - offset;
}

bool valid_event_stream(std::span<const std::uint8_t> data) {
    std::size_t offset = 0;
    std::size_t events = 0;
    while (offset < data.size()) {
        const auto id = data[offset++];
        std::uint64_t size = 0;
        if (id < 64) {
            size = 1;
        } else if (id < 128) {
            size = 2;
        } else if (id < 192) {
            size = 4;
        } else {
            const auto varint = read_varint(data, offset, data.size());
            if (!varint) {
                return false;
            }
            size = varint->value;
            offset = varint->next;
        }
        if (size > data.size() - offset) {
            return false;
        }
        offset += static_cast<std::size_t>(size);
        if (id == 172) {
            if (const auto tail = version_tail_size(data, offset)) {
                offset += *tail;
            }
        }
        ++events;
    }
    return events != 0;
}

bool has_modern_project_prefix(std::span<const std::uint8_t> data, std::size_t offset) {
    return offset + 17 <= data.size()
        && data[offset] == 159
        && data[offset + 5] == 169
        && data[offset + 10] == 28
        && data[offset + 12] == 172;
}

bool has_project_prefix(std::span<const std::uint8_t> data, std::size_t offset) {
    return has_modern_project_prefix(data, offset)
        || (offset + 14 <= data.size() && data[offset] == 159 && data[offset + 5] == 169 && data[offset + 10] == 28 && data[offset + 12] == 37)
        || (offset + 9 <= data.size() && data[offset] == 159 && data[offset + 5] == 28 && data[offset + 7] == 37)
        || (offset + 3 <= data.size() && data[offset] == 28 && data[offset + 2] == 200);
}

std::optional<std::size_t> find_project_prefix(std::span<const std::uint8_t> data, std::size_t start) {
    const auto end = std::min(data.size(), start + kPrefixSearchLimit);
    for (std::size_t offset = start; offset < end; ++offset) {
        if (has_project_prefix(data, offset)) {
            return offset;
        }
    }
    return std::nullopt;
}

bool valid_version(std::string_view version) {
    int dots = 0;
    int major = 0;
    bool segment_has_digit = false;
    for (const char ch : version) {
        if (ch >= '0' && ch <= '9') {
            if (dots == 0) {
                major = major * 10 + ch - '0';
            }
            segment_has_digit = true;
        } else if (ch == '.' && segment_has_digit) {
            ++dots;
            segment_has_digit = false;
        } else {
            return false;
        }
    }
    return segment_has_digit && dots >= 2 && major > 0 && major <= 99;
}

bool has_valid_leading_version(std::span<const std::uint8_t> data) {
    if (data.empty() || data.front() != 199) {
        return true;
    }
    const auto size = read_varint(data, 1, data.size());
    if (!size || size->value == 0 || size->value > data.size() - size->next) {
        return false;
    }
    const auto raw = data.subspan(size->next, static_cast<std::size_t>(size->value));
    return raw.back() == 0 && valid_version(std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size() - 1));
}

std::optional<std::string> recover_version(std::span<const std::uint8_t> data,
                                           const VarintResult& size,
                                           std::size_t prefix) {
    if (has_modern_project_prefix(data, prefix)) {
        const auto tail_varint = read_varint(data, prefix + 17, data.size());
        if (tail_varint
            && tail_varint->value <= data.size() - tail_varint->next) {
            auto version = strip_nuls(decode_text(data.subspan(tail_varint->next, static_cast<std::size_t>(tail_varint->value))));
            if (version.rfind("FL Studio ", 0) == 0) {
                version.erase(0, std::string_view("FL Studio ").size());
                const auto build_suffix = "." + std::to_string(read_u32(data.subspan(prefix + 1, 4)));
                if (version.ends_with(build_suffix)) {
                    version.resize(version.size() - build_suffix.size());
                }
                if (version.size() + 1 == size.value && valid_version(version)) {
                    return version;
                }
            }
        }
    }

    const auto actual = data.subspan(size.next, prefix - size.next);
    if (actual.size() <= size.value || actual.size() - size.value > 128) {
        return std::nullopt;
    }
    const auto inserted = actual.size() - static_cast<std::size_t>(size.value);
    std::set<std::string> candidates;
    for (std::size_t erase = 0; erase + inserted <= actual.size(); ++erase) {
        std::string version;
        version.reserve(static_cast<std::size_t>(size.value));
        for (std::size_t index = 0; index < actual.size(); ++index) {
            if (index < erase || index >= erase + inserted) {
                version.push_back(static_cast<char>(actual[index]));
            }
        }
        if (version.size() != size.value || version.empty() || version.back() != '\0') {
            continue;
        }
        version.pop_back();
        if (valid_version(version)) {
            candidates.insert(std::move(version));
        }
    }
    return candidates.size() == 1 ? std::optional<std::string>(*candidates.begin()) : std::nullopt;
}

std::optional<std::vector<std::uint8_t>> repair_project_version_prefix(std::span<const std::uint8_t> data) {
    if (data.empty() || data.front() != 199) {
        return std::nullopt;
    }
    const auto size = read_varint(data, 1, data.size());
    if (!size || size->value > data.size() - size->next) {
        return std::nullopt;
    }
    const auto expected_prefix = size->next + static_cast<std::size_t>(size->value);
    if (has_project_prefix(data, expected_prefix) && has_valid_leading_version(data)) {
        return std::nullopt;
    }

    const auto prefix = has_project_prefix(data, expected_prefix)
        ? std::optional<std::size_t>(expected_prefix)
        : find_project_prefix(data, size->next);
    if (!prefix) {
        return std::nullopt;
    }
    // Rewrite only with one unambiguous recovered version
    const auto version = recover_version(data, *size, *prefix);
    if (!version) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> repaired;
    repaired.reserve(data.size());
    repaired.push_back(199);
    append_varint(repaired, version->size() + 1);
    repaired.insert(repaired.end(), version->begin(), version->end());
    repaired.push_back(0);
    repaired.insert(repaired.end(), data.begin() + static_cast<std::ptrdiff_t>(*prefix), data.end());
    return repaired;
}

bool has_misaligned_project_prefix(std::span<const std::uint8_t> data) {
    if (data.empty() || data.front() != 199) {
        return false;
    }
    const auto size = read_varint(data, 1, data.size());
    return size
        && size->value <= data.size() - size->next
        && !has_project_prefix(data, size->next + static_cast<std::size_t>(size->value))
        && find_project_prefix(data, size->next).has_value();
}

void append_magic(std::vector<std::uint8_t>& output, std::string_view magic) {
    output.insert(output.end(), magic.begin(), magic.end());
}

std::vector<std::uint8_t> canonical_file(std::span<const std::uint8_t> header, std::span<const std::uint8_t> data) {
    std::vector<std::uint8_t> output;
    output.reserve(16 + header.size() + data.size());
    append_magic(output, "FLhd");
    append_u32(output, static_cast<std::uint32_t>(header.size()));
    output.insert(output.end(), header.begin(), header.end());
    append_magic(output, "FLdt");
    append_u32(output, static_cast<std::uint32_t>(data.size()));
    output.insert(output.end(), data.begin(), data.end());
    return output;
}

bool write_binary_file(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    std::ofstream output(path, std::ios::binary);
    if (!output) {
        return false;
    }
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(output);
}

}  // namespace

RepairResult repair_file(const std::filesystem::path& source, const std::filesystem::path& output) {
    RepairResult result;
    result.output_path = output;
    if (source.empty() || output.empty()) {
        result.message = "Source and output paths are required";
        return result;
    }
    if (std::filesystem::absolute(source) == std::filesystem::absolute(output)) {
        result.message = "Refusing to overwrite the source FLP; choose a new output path";
        return result;
    }
    std::error_code error;
    if (std::filesystem::exists(output, error)) {
        result.message = "Output file already exists; choose a new output path";
        return result;
    }

    const auto bytes = read_binary_file(source);
    const auto container = locate_container(bytes);
    if (!container) {
        result.message = "Could not infer a valid FLP header and data boundary";
        return result;
    }

    const auto data_offset = container->data_marker + 8;
    std::vector<std::uint8_t> data(bytes.begin() + static_cast<std::ptrdiff_t>(data_offset), bytes.end());
    const bool damaged_version_prefix = has_misaligned_project_prefix(data);
    const bool damaged_leading_version = !has_valid_leading_version(data);
    if (auto repaired = repair_project_version_prefix(data)) {
        data = std::move(*repaired);
        result.changes.emplace_back("reconstructed the leading FL Studio version event");
    } else if (damaged_version_prefix || damaged_leading_version) {
        result.message = "The leading FL Studio version event is damaged and has no unique conservative repair";
        return result;
    }
    // Trailing junk is removable only when the declared prefix is valid
    if (!valid_event_stream(data)) {
        if (container->declared_data_size < data.size()
            && valid_event_stream(std::span<const std::uint8_t>(data).first(container->declared_data_size))) {
            data.resize(container->declared_data_size);
            result.changes.emplace_back("removed trailing bytes outside the declared FLdt event stream");
        } else {
            result.message = "The FLdt event stream is damaged beyond a conservative repair";
            return result;
        }
    }
    if (data.size() > std::numeric_limits<std::uint32_t>::max()) {
        result.message = "FLdt event stream is too large to write";
        return result;
    }

    const auto repaired = canonical_file(container->header, data);
    if (repaired == bytes) {
        result.ok = true;
        result.message = "FLP is already structurally valid; no repair was needed";
        return result;
    }
    if (!has_magic(bytes, 0, "FLhd")
        || container->data_marker != 8 + container->header.size()
        || !has_magic(bytes, container->data_marker, "FLdt")) {
        result.changes.emplace_back("rebuilt the FLhd and FLdt container envelope");
    }
    if (container->declared_data_size != data.size()) {
        result.changes.emplace_back("recalculated the FLdt payload size");
    }
    if (!output.parent_path().empty()) {
        std::filesystem::create_directories(output.parent_path());
    }
    if (!write_binary_file(output, repaired)) {
        result.message = "Could not write the repaired FLP";
        return result;
    }
    result.ok = true;
    result.changed = true;
    result.bytes_written = repaired.size();
    result.message = "Wrote repaired FLP";
    return result;
}

}  // namespace session_atlas::flp
