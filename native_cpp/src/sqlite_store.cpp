#include "sqlite_store.h"

#include "catalog_builder.h"
#include "catalog_schema.h"
#include "demo_limits.h"
#include "flp_parser.h"
#include "flp_utils.h"
#include "midi_similarity.h"
#include "sample_similarity.h"
#include "text_encoding.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <map>
#include <tuple>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <cwctype>

namespace session_atlas::catalog {
namespace {

constexpr int SQLITE_OK = 0;
constexpr int SQLITE_ROW = 100;
constexpr int SQLITE_DONE = 101;
constexpr int SQLITE_NULL = 5;
constexpr int SQLITE_TRANSIENT_SENTINEL = -1;
constexpr int LATEST_SCHEMA_VERSION = 13;
// Bumped for the FL 26.1 empty event-172 tail fix
constexpr int CATALOG_PROJECTION_VERSION = 5;

struct sqlite3;
struct sqlite3_stmt;
using sqlite_destructor_type = void (*)(void*);

sqlite_destructor_type sqlite_transient() {
    return reinterpret_cast<sqlite_destructor_type>(static_cast<intptr_t>(SQLITE_TRANSIENT_SENTINEL));
}

std::wstring widen(const std::filesystem::path& path) {
    return path.wstring();
}

std::string narrow_utf8(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return std::string(reinterpret_cast<const char*>(value.c_str()), value.size());
}

bool is_flp_path(const std::filesystem::path& path) {
    auto extension = path.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t ch) { return static_cast<wchar_t>(::towlower(ch)); });
    return extension == L".flp";
}

std::wstring utf8_to_wide(const std::string& value) {
    if (value.empty()) {
        return {};
    }
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1, nullptr, 0);
    if (size <= 0) {
        std::wstring fallback;
        fallback.reserve(value.size());
        for (const unsigned char ch : value) {
            fallback.push_back(static_cast<wchar_t>(ch));
        }
        return fallback;
    }
    std::wstring output(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1, output.data(), size);
    if (!output.empty() && output.back() == L'\0') {
        output.pop_back();
    }
    return output;
}

std::string trim_text(std::string value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char ch) { return std::isspace(ch); });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char ch) { return std::isspace(ch); }).base();
    if (first >= last) {
        return {};
    }
    value = std::string(first, last);
    while (!value.empty() && (value.front() == '"' || value.front() == '\'')) {
        value.erase(value.begin());
    }
    while (!value.empty() && (value.back() == '"' || value.back() == '\'')) {
        value.pop_back();
    }
    return value;
}

std::string lower_text(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

std::string normalize_tags(const std::string& value) {
    // canonical storage keeps filters and menus cheap
    std::vector<std::string> tags;
    std::size_t start = 0;
    while (start <= value.size()) {
        const auto end = value.find(',', start);
        auto tag = trim_text(value.substr(start, end - start));
        const auto key = lower_text(tag);
        if (!tag.empty() && std::none_of(tags.begin(), tags.end(), [&](const auto& existing) {
                return lower_text(existing) == key;
            })) {
            tags.push_back(std::move(tag));
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    std::sort(tags.begin(), tags.end(), [](const auto& left, const auto& right) {
        return lower_text(left) < lower_text(right);
    });
    std::ostringstream output;
    for (std::size_t index = 0; index < tags.size(); ++index) {
        if (index) {
            output << ", ";
        }
        output << tags[index];
    }
    return output.str();
}

std::string normalize_key_text(const std::string& value) {
    std::string normalized;
    bool pending_space = false;
    for (const unsigned char ch : value) {
        if (std::isalnum(ch)) {
            if (pending_space && !normalized.empty()) {
                normalized.push_back(' ');
            }
            normalized.push_back(static_cast<char>(std::tolower(ch)));
            pending_space = false;
        } else {
            pending_space = true;
        }
    }
    return normalized;
}

bool path_attributes_available(const std::filesystem::path& path, bool require_directory = false) {
    if (path.empty()) {
        return false;
    }
    const auto wide = path.wstring();
    if (wide.empty() || wide.size() >= 32760) {
        return false;
    }
    if (wide.size() >= 3 && wide[1] == L':' && (wide[2] == L'\\' || wide[2] == L'/')) {
        const auto drive = static_cast<unsigned>(std::towupper(wide[0]) - L'A');
        // old drive refs are common, skip the slow Windows probe when the drive is gone
        if (drive >= 26 || (GetLogicalDrives() & (1UL << drive)) == 0) {
            return false;
        }
    }
    const DWORD attributes = GetFileAttributesW(wide.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    return !require_directory || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::string env_value(const wchar_t* name) {
    const DWORD size = GetEnvironmentVariableW(name, nullptr, 0);
    if (size == 0) {
        return {};
    }
    std::wstring value(size, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), size);
    value.resize(written);
    return wide_to_utf8(value);
}

std::string expand_environment(std::string value) {
    const auto wide = utf8_to_wide(value);
    const DWORD size = ExpandEnvironmentStringsW(wide.c_str(), nullptr, 0);
    if (size == 0) {
        return value;
    }
    std::wstring expanded(size, L'\0');
    const DWORD written = ExpandEnvironmentStringsW(wide.c_str(), expanded.data(), size);
    if (written == 0) {
        return value;
    }
    expanded.resize(written > 0 ? written - 1 : 0);
    return wide_to_utf8(expanded);
}

std::string user_home() {
    if (auto home = env_value(L"USERPROFILE"); !home.empty()) {
        return home;
    }
    const auto drive = env_value(L"HOMEDRIVE");
    const auto path = env_value(L"HOMEPATH");
    if (!drive.empty() || !path.empty()) {
        return drive + path;
    }
    return {};
}

std::string normalized_disk_path(const std::string& value) {
    auto text = trim_text(value);
    if (text.empty() || text.find('\0') != std::string::npos) {
        return {};
    }
    if ((text == "~" || text.rfind("~/", 0) == 0 || text.rfind("~\\", 0) == 0)) {
        if (const auto home = user_home(); !home.empty()) {
            text = home + text.substr(1);
        }
    }
    return expand_environment(text);
}

std::filesystem::path path_from_text(const std::string& value) {
    return std::filesystem::path(utf8_to_wide(value));
}

std::string path_to_text(const std::filesystem::path& path) {
    return narrow_utf8(path);
}

std::string local_now_filename_stamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_s(&tm, &time);
    std::ostringstream output;
    output << std::put_time(&tm, "%Y%m%d_%H%M%S");
    return output.str();
}

std::string tsv_cell(std::string value) {
    for (auto& ch : value) {
        if (ch == '\t' || ch == '\r' || ch == '\n') {
            ch = ' ';
        }
    }
    return value;
}

std::string timing_ms_text(std::uint64_t microseconds) {
    std::ostringstream output;
    output << std::fixed << std::setprecision(3) << (static_cast<double>(microseconds) / 1000.0);
    return output.str();
}

std::vector<std::filesystem::path> fl_install_roots() {
    std::vector<std::filesystem::path> roots;
    for (const auto* name : {L"FLStudioFactoryData", L"FL_STUDIO_ROOT"}) {
        if (const auto value = env_value(name); !value.empty()) {
            roots.push_back(path_from_text(value));
        }
    }
    for (const auto& base_text : {env_value(L"ProgramFiles").empty() ? std::string("C:\\Program Files") : env_value(L"ProgramFiles"),
                                  env_value(L"ProgramFiles(x86)").empty() ? std::string("C:\\Program Files (x86)") : env_value(L"ProgramFiles(x86)")}) {
        const auto image_line = path_from_text(base_text) / L"Image-Line";
        std::error_code error;
        if (!std::filesystem::exists(image_line, error)) {
            continue;
        }
        for (const auto& item : std::filesystem::directory_iterator(image_line, error)) {
            if (error) {
                break;
            }
            if (!item.is_directory(error)) {
                continue;
            }
            const auto name = lower_text(path_to_text(item.path().filename()));
            if (name.rfind("fl studio", 0) == 0) {
                roots.push_back(item.path());
            }
        }
    }
    std::sort(roots.begin(), roots.end(), [](const auto& left, const auto& right) {
        return lower_text(path_to_text(left.filename())) > lower_text(path_to_text(right.filename()));
    });
    roots.erase(std::unique(roots.begin(), roots.end(), [](const auto& left, const auto& right) {
        return lower_text(path_to_text(left)) == lower_text(path_to_text(right));
    }), roots.end());
    return roots;
}

std::vector<std::filesystem::path> fl_user_data_roots() {
    std::vector<std::filesystem::path> roots;
    if (const auto value = env_value(L"FLStudioUserData"); !value.empty()) {
        roots.push_back(path_from_text(value));
    }
    if (const auto home = user_home(); !home.empty()) {
        roots.push_back(path_from_text(home) / L"Documents" / L"Image-Line" / L"FL Studio");
    }
    return roots;
}

std::vector<std::filesystem::path> fl_download_roots() {
    std::vector<std::filesystem::path> roots;
    if (const auto value = env_value(L"FLStudioDownloadsData"); !value.empty()) {
        roots.push_back(path_from_text(value));
    }
    if (const auto home = user_home(); !home.empty()) {
        roots.push_back(path_from_text(home) / L"Documents" / L"Image-Line" / L"Downloads");
    }
    return roots;
}

const std::vector<std::filesystem::path>& cached_fl_install_roots() {
    static const auto roots = fl_install_roots();
    return roots;
}

const std::vector<std::filesystem::path>& cached_fl_data_roots() {
    static const auto roots = [] {
        std::vector<std::filesystem::path> values;
        for (const auto& root : cached_fl_install_roots()) {
            values.push_back(root / L"Data");
        }
        return values;
    }();
    return roots;
}

const std::vector<std::filesystem::path>& cached_fl_user_data_roots() {
    static const auto roots = fl_user_data_roots();
    return roots;
}

const std::vector<std::filesystem::path>& cached_fl_download_roots() {
    static const auto roots = fl_download_roots();
    return roots;
}

const std::vector<std::filesystem::path>& cached_user_profile_roots() {
    static const auto roots = [] {
        std::vector<std::filesystem::path> values;
        if (const auto home = user_home(); !home.empty()) {
            values.push_back(path_from_text(home));
        }
        return values;
    }();
    return roots;
}

struct AliasCandidates {
    std::vector<std::filesystem::path> paths;
    bool has_alias = false;
};

std::string strip_leading_separators(std::string value) {
    while (!value.empty() && (value.front() == '\\' || value.front() == '/')) {
        value.erase(value.begin());
    }
    return value;
}

AliasCandidates fl_alias_candidates(const std::string& raw_text) {
    const auto lower = lower_text(raw_text);
    const std::array<std::pair<std::string, const std::vector<std::filesystem::path>* (*)()>, 5> aliases{{
        {"%flstudiofactorydata%", [] { return &cached_fl_install_roots(); }},
        {"%flstudiodata%", [] { return &cached_fl_data_roots(); }},
        {"%flstudiouserdata%", [] { return &cached_fl_user_data_roots(); }},
        {"%flstudiodownloadsdata%", [] { return &cached_fl_download_roots(); }},
        {"%userprofile%", [] { return &cached_user_profile_roots(); }},
    }};
    for (const auto& [alias, roots_ptr_fn] : aliases) {
        if (lower.rfind(alias, 0) != 0) {
            continue;
        }
        const auto suffix = strip_leading_separators(raw_text.substr(alias.size()));
        AliasCandidates result;
        result.has_alias = true;
        for (const auto& root : *roots_ptr_fn()) {
            if (!path_to_text(root).empty()) {
                result.paths.push_back(suffix.empty() ? root : root / path_from_text(suffix));
            }
        }
        return result;
    }
    return AliasCandidates{{}, raw_text.find('%') != std::string::npos && raw_text.find('%', raw_text.find('%') + 1) != std::string::npos};
}

bool plugin_path_is_checkable(const std::string& value) {
    const auto text = normalized_disk_path(value);
    if (text.empty()) {
        return false;
    }
    const auto suffix = lower_text(path_to_text(path_from_text(text).extension()));
    return text.find('\\') != std::string::npos || text.find('/') != std::string::npos || text.find(':') != std::string::npos ||
           suffix == ".dll" || suffix == ".vst3" || suffix == ".vst" || suffix == ".fst";
}

std::string path_leaf(const std::string& value) {
    auto text = value;
    std::replace(text.begin(), text.end(), '\\', '/');
    while (!text.empty() && text.back() == '/') {
        text.pop_back();
    }
    const auto pos = text.find_last_of('/');
    return pos == std::string::npos ? text : text.substr(pos + 1);
}

struct ResolvedPath {
    std::string status;
    std::string resolved_path;
    std::string reason;
};

enum class ResolveKind {
    Sample,
    Plugin,
};

struct HealthBuildContext {
    std::unordered_map<std::string, ResolvedPath> resolved_paths;
    std::unordered_map<std::string, std::vector<std::filesystem::path>> sample_files_by_name;
    std::unordered_set<std::string> wanted_sample_names;
    std::vector<std::filesystem::path> sample_search_roots;
    std::function<bool()> cancellation_requested;
    bool check_filesystem = true;
    bool enable_filename_search = false;
    bool enable_path_rebase = true;
    bool sample_index_complete = false;
    bool sample_index_cancelled = false;
};

std::string path_key(const std::filesystem::path& path) {
    return lower_text(path_to_text(path));
}

std::string file_name_key(const std::filesystem::path& path) {
    return lower_text(path_to_text(path.filename()));
}

bool path_contains(const std::filesystem::path& parent, const std::filesystem::path& child) {
    auto parent_it = parent.begin();
    auto child_it = child.begin();
    for (; parent_it != parent.end(); ++parent_it, ++child_it) {
        if (child_it == child.end() || lower_text(path_to_text(*parent_it)) != lower_text(path_to_text(*child_it))) {
            return false;
        }
    }
    return true;
}

std::vector<std::filesystem::path> project_ancestors(const std::filesystem::path& project_path) {
    std::vector<std::filesystem::path> ancestors;
    for (auto current = project_path.parent_path(); !current.empty(); current = current.parent_path()) {
        ancestors.push_back(current);
        if (current == current.root_path()) {
            break;
        }
    }
    return ancestors;
}

std::vector<std::filesystem::path> normalized_search_roots(const std::vector<std::filesystem::path>& configured_roots) {
    std::vector<std::filesystem::path> roots;
    roots.reserve(configured_roots.size());
    for (const auto& root : configured_roots) {
        if (root.empty()) {
            continue;
        }
        std::error_code error;
        const auto absolute = std::filesystem::absolute(root, error);
        const auto candidate = (error ? root : absolute).lexically_normal();
        const auto key = path_key(candidate);
        const auto covered = std::any_of(roots.begin(), roots.end(), [&](const auto& existing) {
            return path_contains(existing, candidate);
        });
        if (!key.empty() && !covered) {
            std::erase_if(roots, [&](const auto& existing) {
                return path_contains(candidate, existing);
            });
            roots.push_back(candidate);
        }
    }
    return roots;
}

bool index_sample_root(HealthBuildContext& context, const std::filesystem::path& root) {
    if (!path_attributes_available(root, true)) {
        return false;
    }
    const auto options = std::filesystem::directory_options::skip_permission_denied;
    std::error_code error;
    std::filesystem::recursive_directory_iterator iterator(root, options, error);
    const std::filesystem::recursive_directory_iterator end;
    if (error) {
        return false;
    }
    std::size_t visited = 0;
    bool complete = true;
    while (iterator != end) {
        if ((++visited & 0x3ffU) == 0 && context.cancellation_requested && context.cancellation_requested()) {
            context.sample_index_cancelled = true;
            return false;
        }
        std::error_code status_error;
        if (iterator->is_regular_file(status_error)) {
            const auto key = file_name_key(iterator->path());
            if (!key.empty() && (context.wanted_sample_names.empty() || context.wanted_sample_names.contains(key))) {
                auto& matches = context.sample_files_by_name[key];
                const auto candidate_key = path_key(iterator->path());
                const auto duplicate = std::any_of(matches.begin(), matches.end(), [&](const auto& existing) {
                    return path_key(existing) == candidate_key;
                });
                if (!duplicate) {
                    matches.push_back(iterator->path());
                }
            }
        } else if (status_error) {
            complete = false;
        }
        iterator.increment(error);
        if (error) {
            complete = false;
            break;
        }
    }
    return complete;
}

bool build_sample_index(HealthBuildContext& context) {
    if (!context.enable_filename_search || context.sample_search_roots.empty()) {
        return false;
    }
    bool complete = true;
    for (const auto& root : context.sample_search_roots) {
        complete = index_sample_root(context, root) && complete;
        if (context.sample_index_cancelled) {
            return false;
        }
    }
    context.sample_index_complete = complete;
    return complete;
}

std::size_t matching_path_suffix_components(const std::filesystem::path& left, const std::filesystem::path& right) {
    auto left_it = left.end();
    auto right_it = right.end();
    std::size_t matched = 0;
    while (left_it != left.begin() && right_it != right.begin()) {
        --left_it;
        --right_it;
        if (lower_text(path_to_text(*left_it)) != lower_text(path_to_text(*right_it))) {
            break;
        }
        ++matched;
    }
    return matched;
}

struct SampleFilenameMatch {
    std::optional<std::filesystem::path> path;
    bool ambiguous = false;
};

SampleFilenameMatch find_sample_by_file_name(const std::filesystem::path& base, HealthBuildContext* context) {
    if (!context || !context->enable_filename_search) {
        return {};
    }
    const auto key = file_name_key(base);
    if (key.empty()) {
        return {};
    }
    const auto found = context->sample_files_by_name.find(key);
    if (found == context->sample_files_by_name.end() || found->second.empty()) {
        return {};
    }
    if (found->second.size() == 1) {
        return {found->second.front(), false};
    }
    std::size_t best_score = 0;
    std::size_t best_count = 0;
    const std::filesystem::path* best = nullptr;
    for (const auto& candidate : found->second) {
        const auto score = matching_path_suffix_components(base, candidate);
        if (score > best_score) {
            best_score = score;
            best_count = 1;
            best = &candidate;
        } else if (score == best_score) {
            ++best_count;
        }
    }
    if (best && best_score > 1 && best_count == 1) {
        return {*best, false};
    }
    return {std::nullopt, true};
}

std::optional<std::filesystem::path> rebase_on_matching_project_ancestor(const std::filesystem::path& base, const std::filesystem::path& project_path) {
    if (!base.is_absolute() || project_path.empty()) {
        return std::nullopt;
    }
    const auto targets = project_ancestors(project_path);
    for (auto source = base.parent_path(); !source.empty() && source != source.root_path(); source = source.parent_path()) {
        const auto source_name = file_name_key(source);
        if (source_name.empty()) {
            continue;
        }
        for (const auto& target : targets) {
            if (file_name_key(target) != source_name) {
                continue;
            }
            const auto suffix = base.lexically_relative(source);
            if (suffix.empty() || path_to_text(suffix).rfind("..", 0) == 0) {
                continue;
            }
            const auto candidate = target / suffix;
            if (path_attributes_available(candidate)) {
                return candidate;
            }
        }
    }
    return std::nullopt;
}

void add_rebased_prefix_candidate(std::vector<std::filesystem::path>& candidates,
                                  const std::string& text,
                                  const std::filesystem::path& from,
                                  const std::filesystem::path& to) {
    const auto from_text = path_to_text(from);
    const auto to_text = path_to_text(to);
    const auto lower_text_value = lower_text(text);
    const auto lower_from = lower_text(from_text);
    if (from_text.empty() || to_text.empty() || lower_text_value.rfind(lower_from, 0) != 0) {
        return;
    }
    auto suffix = text.substr(from_text.size());
    suffix = strip_leading_separators(suffix);
    candidates.push_back(suffix.empty() ? to : to / path_from_text(suffix));
}

std::vector<std::filesystem::path> plugin_rebase_candidates(const std::string& text) {
    std::vector<std::filesystem::path> candidates;
    const auto program_files = path_from_text(env_value(L"ProgramFiles").empty() ? std::string("C:\\Program Files") : env_value(L"ProgramFiles"));
    const auto program_files_x86 = path_from_text(env_value(L"ProgramFiles(x86)").empty() ? std::string("C:\\Program Files (x86)") : env_value(L"ProgramFiles(x86)"));
    add_rebased_prefix_candidate(candidates, text, program_files_x86 / L"Common Files" / L"VST3", program_files / L"Common Files" / L"VST3");
    add_rebased_prefix_candidate(candidates, text, program_files_x86 / L"VstPlugins", program_files / L"VstPlugins");
    add_rebased_prefix_candidate(candidates, text, program_files_x86 / L"VST Plugins", program_files / L"VST Plugins");
    add_rebased_prefix_candidate(candidates, text, program_files_x86 / L"Steinberg" / L"VstPlugins", program_files / L"Steinberg" / L"VSTPlugins");
    return candidates;
}

bool image_line_builtin_plugin(const PluginRecord& plugin) {
    const auto name = lower_text(plugin.plugin_name);
    const auto path = lower_text(plugin.plugin_path);
    if (path.find("image-line") == std::string::npos || path.find("fl studio") == std::string::npos) {
        return false;
    }
    return name.rfind("fruity ", 0) == 0 || name == "3x osc" || name == "edison" || name == "gross beat" ||
           name == "harmor" || name == "harmless" || name == "maximus" || name == "newtime" ||
           name == "newtone" || name == "patcher" || name == "sakura" || name == "slicex" ||
           name == "soundgoodizer" || name == "sytrus" || name == "vocodex" || name == "wave candy";
}

std::string resolve_cache_key(ResolveKind kind, const std::string& raw_text, const AliasCandidates& aliases, const std::filesystem::path& base, const std::filesystem::path& project_path) {
    auto key = std::string(kind == ResolveKind::Sample ? "sample\n" : "plugin\n") + lower_text(raw_text);
    if (aliases.paths.empty() && !aliases.has_alias && !base.is_absolute()) {
        key += "\n";
        key += lower_text(path_to_text(project_path.parent_path()));
    }
    return key;
}

ResolvedPath resolve_disk_path(const std::string& value, const std::filesystem::path& project_path, ResolveKind kind, HealthBuildContext* context = nullptr) {
    const auto raw_text = trim_text(value);
    if (raw_text.empty() || raw_text.find('\0') != std::string::npos) {
        return {"unresolved", "", "Empty or invalid path reference"};
    }
    const auto aliases = fl_alias_candidates(raw_text);
    const auto text = normalized_disk_path(raw_text);
    const auto base = path_from_text(text);
    std::optional<std::string> cache_key;
    if (context) {
        cache_key = resolve_cache_key(kind, raw_text, aliases, base, project_path);
        if (const auto found = context->resolved_paths.find(*cache_key); found != context->resolved_paths.end()) {
            return found->second;
        }
    }
    auto finish = [&](ResolvedPath result) {
        if (context && cache_key) {
            context->resolved_paths.emplace(*cache_key, result);
        }
        return result;
    };
    std::vector<std::filesystem::path> candidates = aliases.paths.empty() ? std::vector<std::filesystem::path>{base} : aliases.paths;
    if (aliases.paths.empty() && !base.is_absolute() && !project_path.empty()) {
        candidates.insert(candidates.begin(), project_path.parent_path() / base);
    }
    if (context && !context->check_filesystem) {
        const auto deferred_path = !aliases.paths.empty() ? path_to_text(aliases.paths.front()) : path_to_text(candidates.front());
        return finish({"deferred", deferred_path, "Disk verification deferred during scan; run Refresh Health to verify this reference"});
    }
    for (const auto& candidate : candidates) {
        if (context && context->cancellation_requested && context->cancellation_requested()) {
            return finish({"cancelled", path_to_text(candidate), "Health refresh cancelled"});
        }
        if (path_attributes_available(candidate)) {
            return finish({"found", path_to_text(candidate), "Found on disk"});
        }
    }
    const bool allow_rebase = !context || context->enable_path_rebase;
    if (kind == ResolveKind::Sample) {
        if (allow_rebase) {
            if (auto rebased = rebase_on_matching_project_ancestor(base, project_path)) {
                return finish({"found", path_to_text(*rebased), "Found after rebasing saved path to the current project library"});
            }
        }
        const auto filename_match = find_sample_by_file_name(base, context);
        if (filename_match.path) {
            return finish({"found", path_to_text(*filename_match.path), "Found in a configured sample search folder"});
        }
        if (filename_match.ambiguous) {
            return finish({"unresolved", path_to_text(base), "Multiple files match this sample path; narrow the configured sample search folders"});
        }
        if (context && context->enable_filename_search && context->sample_index_complete) {
            return finish({"missing", path_to_text(base), "Not found at the saved path or in any configured sample search folder"});
        }
    } else {
        if (allow_rebase) {
            for (const auto& candidate : plugin_rebase_candidates(text)) {
                if (context && context->cancellation_requested && context->cancellation_requested()) {
                    return finish({"cancelled", path_to_text(candidate), "Health refresh cancelled"});
                }
                if (path_attributes_available(candidate)) {
                    return finish({"found", path_to_text(candidate), "Found after rebasing old plugin folder"});
                }
            }
        }
    }
    if (!aliases.paths.empty()) {
        return finish({"unresolved", path_to_text(aliases.paths.front()), "Known FL Studio alias resolved, but this file was not found in the checked install"});
    }
    if (aliases.has_alias) {
        return finish({"unresolved", raw_text, "Path alias is not configured in this environment"});
    }
    if (base.is_absolute()) {
        return finish({"unresolved", path_to_text(base), "Saved absolute path was not found; FL Studio search paths may still resolve it"});
    }
    if (raw_text.find('\\') != std::string::npos || raw_text.find('/') != std::string::npos) {
        return finish({"unresolved", path_to_text(candidates.front()), "Relative path may depend on FL Studio browser/search folders"});
    }
    return finish({"unresolved", raw_text, "Filename-only reference may depend on FL Studio browser/search folders"});
}

struct BuiltHealth {
    HealthRecord health;
    std::vector<HealthItemRecord> items;
    bool cancelled = false;
};

BuiltHealth build_health(const ProjectCatalogEntry& entry, HealthBuildContext* context = nullptr) {
    BuiltHealth result;
    result.health.checked_at = utc_now_iso();
    auto cancelled = [&]() {
        return context && context->cancellation_requested && context->cancellation_requested();
    };
    const auto project_path = path_from_text(entry.project.path);
    std::unordered_set<std::string> checked_sample_refs;
    std::unordered_set<std::string> checked_plugin_refs;
    for (const auto& sample : entry.samples) {
        if (cancelled()) {
            result.cancelled = true;
            return result;
        }
        if (sample.sample_path.empty()) {
            continue;
        }
        const auto sample_key = lower_text(trim_text(sample.sample_path));
        if (sample_key.empty() || !checked_sample_refs.insert(sample_key).second) {
            continue;
        }
        const auto resolved = resolve_disk_path(sample.sample_path, project_path, ResolveKind::Sample, context);
        if (resolved.status != "deferred") {
            ++result.health.checked_sample_count;
            result.health.missing_sample_count += resolved.status == "missing" ? 1 : 0;
            result.health.unresolved_sample_count += resolved.status == "unresolved" ? 1 : 0;
            result.items.push_back(HealthItemRecord{"sample", path_leaf(sample.sample_path), sample.sample_path, resolved.status == "found", resolved.resolved_path, resolved.status, resolved.reason});
        } else {
            ++result.health.deferred_sample_count;
        }
    }
    for (const auto& plugin : entry.plugins) {
        if (cancelled()) {
            result.cancelled = true;
            return result;
        }
        if (!plugin_path_is_checkable(plugin.plugin_path) || image_line_builtin_plugin(plugin)) {
            continue;
        }
        const auto plugin_key = lower_text(trim_text(plugin.plugin_path));
        if (plugin_key.empty() || !checked_plugin_refs.insert(plugin_key).second) {
            continue;
        }
        const auto resolved = resolve_disk_path(plugin.plugin_path, project_path, ResolveKind::Plugin, context);
        if (resolved.status != "deferred") {
            ++result.health.checked_plugin_path_count;
            result.health.missing_plugin_path_count += resolved.status == "missing" ? 1 : 0;
            result.health.unresolved_plugin_path_count += resolved.status == "unresolved" ? 1 : 0;
            result.items.push_back(HealthItemRecord{"plugin", plugin.plugin_name, plugin.plugin_path, resolved.status == "found", resolved.resolved_path, resolved.status, resolved.reason});
        } else {
            ++result.health.deferred_plugin_path_count;
        }
    }
    return result;
}

struct BoundParam {
    enum class Kind { Text, Int64, Double };
    Kind kind = Kind::Text;
    std::string text;
    long long integer = 0;
    double real = 0.0;

    static BoundParam text_value(std::string value) {
        BoundParam param;
        param.kind = Kind::Text;
        param.text = std::move(value);
        return param;
    }

    static BoundParam int_value(long long value) {
        BoundParam param;
        param.kind = Kind::Int64;
        param.integer = value;
        return param;
    }

    static BoundParam double_value(double value) {
        BoundParam param;
        param.kind = Kind::Double;
        param.real = value;
        return param;
    }
};

std::string like_text(const std::string& value) {
    return "%" + value + "%";
}

std::vector<std::string> search_tokens(const std::string& value) {
    constexpr std::size_t kMaxSearchTokens = 6;
    std::vector<std::string> tokens;
    std::string current;
    for (const auto ch : value) {
        if (std::isspace(static_cast<unsigned char>(ch))) {
            if (!current.empty()) {
                tokens.push_back(current);
                if (tokens.size() >= kMaxSearchTokens) {
                    return tokens;
                }
                current.clear();
            }
        } else {
            current.push_back(ch);
        }
    }
    if (!current.empty()) {
        tokens.push_back(current);
    }
    return tokens;
}

}  // namespace

struct CatalogStore::Impl {
    using sqlite3_open16_fn = int (__cdecl*)(const void*, sqlite3**);
    using sqlite3_close_fn = int (__cdecl*)(sqlite3*);
    using sqlite3_exec_fn = int (__cdecl*)(sqlite3*, const char*, int (*)(void*, int, char**, char**), void*, char**);
    using sqlite3_free_fn = void (__cdecl*)(void*);
    using sqlite3_errmsg_fn = const char* (__cdecl*)(sqlite3*);
    using sqlite3_prepare_v2_fn = int (__cdecl*)(sqlite3*, const char*, int, sqlite3_stmt**, const char**);
    using sqlite3_step_fn = int (__cdecl*)(sqlite3_stmt*);
    using sqlite3_finalize_fn = int (__cdecl*)(sqlite3_stmt*);
    using sqlite3_bind_text_fn = int (__cdecl*)(sqlite3_stmt*, int, const char*, int, sqlite_destructor_type);
    using sqlite3_bind_blob_fn = int (__cdecl*)(sqlite3_stmt*, int, const void*, int, sqlite_destructor_type);
    using sqlite3_bind_int64_fn = int (__cdecl*)(sqlite3_stmt*, int, long long);
    using sqlite3_bind_double_fn = int (__cdecl*)(sqlite3_stmt*, int, double);
    using sqlite3_bind_null_fn = int (__cdecl*)(sqlite3_stmt*, int);
    using sqlite3_last_insert_rowid_fn = long long (__cdecl*)(sqlite3*);
    using sqlite3_column_int64_fn = long long (__cdecl*)(sqlite3_stmt*, int);
    using sqlite3_column_double_fn = double (__cdecl*)(sqlite3_stmt*, int);
    using sqlite3_column_text_fn = const unsigned char* (__cdecl*)(sqlite3_stmt*, int);
    using sqlite3_column_blob_fn = const void* (__cdecl*)(sqlite3_stmt*, int);
    using sqlite3_column_bytes_fn = int (__cdecl*)(sqlite3_stmt*, int);
    using sqlite3_column_type_fn = int (__cdecl*)(sqlite3_stmt*, int);
    using sqlite3_initialize_fn = int (__cdecl*)();
    using sqlite3_shutdown_fn = int (__cdecl*)();
    using sqlite3_busy_timeout_fn = int (__cdecl*)(sqlite3*, int);

    HMODULE module = nullptr;
    sqlite3* db = nullptr;
    std::filesystem::path database_path;
    std::vector<std::filesystem::path> sample_search_roots;
    sqlite3_open16_fn sqlite3_open16 = nullptr;
    sqlite3_close_fn sqlite3_close = nullptr;
    sqlite3_exec_fn sqlite3_exec = nullptr;
    sqlite3_free_fn sqlite3_free = nullptr;
    sqlite3_errmsg_fn sqlite3_errmsg = nullptr;
    sqlite3_prepare_v2_fn sqlite3_prepare_v2 = nullptr;
    sqlite3_step_fn sqlite3_step = nullptr;
    sqlite3_finalize_fn sqlite3_finalize = nullptr;
    sqlite3_bind_text_fn sqlite3_bind_text = nullptr;
    sqlite3_bind_blob_fn sqlite3_bind_blob = nullptr;
    sqlite3_bind_int64_fn sqlite3_bind_int64 = nullptr;
    sqlite3_bind_double_fn sqlite3_bind_double = nullptr;
    sqlite3_bind_null_fn sqlite3_bind_null = nullptr;
    sqlite3_last_insert_rowid_fn sqlite3_last_insert_rowid = nullptr;
    sqlite3_column_int64_fn sqlite3_column_int64 = nullptr;
    sqlite3_column_double_fn sqlite3_column_double = nullptr;
    sqlite3_column_text_fn sqlite3_column_text = nullptr;
    sqlite3_column_blob_fn sqlite3_column_blob = nullptr;
    sqlite3_column_bytes_fn sqlite3_column_bytes = nullptr;
    sqlite3_column_type_fn sqlite3_column_type = nullptr;
    sqlite3_initialize_fn sqlite3_initialize = nullptr;
    sqlite3_shutdown_fn sqlite3_shutdown = nullptr;
    sqlite3_busy_timeout_fn sqlite3_busy_timeout = nullptr;

    explicit Impl(const std::filesystem::path& dll_path) {
        load(dll_path);
    }

    ~Impl() {
        if (db) {
            sqlite3_close(db);
        }
        if (module) {
            FreeLibrary(module);
        }
    }

    template <typename T>
    void load_symbol(T& target, const char* name) {
        const auto symbol = GetProcAddress(module, name);
        if (!symbol) {
            throw std::runtime_error(std::string("sqlite3.dll is missing symbol ") + name);
        }
        static_assert(sizeof(T) == sizeof(FARPROC), "unexpected sqlite function pointer size");
        std::memcpy(&target, &symbol, sizeof(target));
    }

    void load(const std::filesystem::path& dll_path) {
        if (!dll_path.empty()) {
            std::error_code error;
            const auto absolute_path = std::filesystem::absolute(dll_path, error);
            const auto wide_path = widen(error ? dll_path : absolute_path);
            module = LoadLibraryExW(wide_path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        } else {
            module = LoadLibraryExW(L"sqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);
        }
        if (!module) {
            throw std::runtime_error("could not load sqlite3.dll; pass --sqlite-dll or place sqlite3.dll next to the app");
        }
        load_symbol(sqlite3_open16, "sqlite3_open16");
        load_symbol(sqlite3_close, "sqlite3_close");
        load_symbol(sqlite3_exec, "sqlite3_exec");
        load_symbol(sqlite3_free, "sqlite3_free");
        load_symbol(sqlite3_errmsg, "sqlite3_errmsg");
        load_symbol(sqlite3_prepare_v2, "sqlite3_prepare_v2");
        load_symbol(sqlite3_step, "sqlite3_step");
        load_symbol(sqlite3_finalize, "sqlite3_finalize");
        load_symbol(sqlite3_bind_text, "sqlite3_bind_text");
        load_symbol(sqlite3_bind_blob, "sqlite3_bind_blob");
        load_symbol(sqlite3_bind_int64, "sqlite3_bind_int64");
        load_symbol(sqlite3_bind_double, "sqlite3_bind_double");
        load_symbol(sqlite3_bind_null, "sqlite3_bind_null");
        load_symbol(sqlite3_last_insert_rowid, "sqlite3_last_insert_rowid");
        load_symbol(sqlite3_column_int64, "sqlite3_column_int64");
        load_symbol(sqlite3_column_double, "sqlite3_column_double");
        load_symbol(sqlite3_column_text, "sqlite3_column_text");
        load_symbol(sqlite3_column_blob, "sqlite3_column_blob");
        load_symbol(sqlite3_column_bytes, "sqlite3_column_bytes");
        load_symbol(sqlite3_column_type, "sqlite3_column_type");
        load_symbol(sqlite3_initialize, "sqlite3_initialize");
        load_symbol(sqlite3_shutdown, "sqlite3_shutdown");
        load_symbol(sqlite3_busy_timeout, "sqlite3_busy_timeout");
    }

    std::string error_message() const {
        if (!db || !sqlite3_errmsg) {
            return "sqlite error";
        }
        return sqlite3_errmsg(db);
    }

    void check(int code, const std::string& action) const {
        if (code != SQLITE_OK) {
            throw std::runtime_error(action + ": " + error_message());
        }
    }

    void exec(const std::string& sql) {
        char* error = nullptr;
        const int code = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &error);
        if (code != SQLITE_OK) {
            std::string message = error ? error : error_message();
            if (error) {
                sqlite3_free(error);
            }
            throw std::runtime_error("sqlite exec failed: " + message);
        }
    }

    struct Statement {
        Impl& impl;
        sqlite3_stmt* stmt = nullptr;

        Statement(Impl& owner, const char* sql) : impl(owner) {
            impl.check(impl.sqlite3_prepare_v2(impl.db, sql, -1, &stmt, nullptr), "sqlite prepare failed");
        }

        Statement(Impl& owner, const std::string& sql) : impl(owner) {
            impl.check(impl.sqlite3_prepare_v2(impl.db, sql.c_str(), -1, &stmt, nullptr), "sqlite prepare failed");
        }

        ~Statement() {
            if (stmt) {
                impl.sqlite3_finalize(stmt);
            }
        }

        Statement(const Statement&) = delete;
        Statement& operator=(const Statement&) = delete;

        void bind_text(int index, const std::string& value) {
            impl.check(impl.sqlite3_bind_text(stmt, index, value.c_str(), -1, sqlite_transient()), "sqlite bind text failed");
        }

        void bind_blob(int index, const std::vector<std::uint8_t>& value) {
            if (value.empty()) {
                bind_null(index);
                return;
            }
            impl.check(impl.sqlite3_bind_blob(stmt,
                                              index,
                                              value.data(),
                                              static_cast<int>(value.size()),
                                              sqlite_transient()),
                       "sqlite bind blob failed");
        }

        void bind_int64(int index, long long value) {
            impl.check(impl.sqlite3_bind_int64(stmt, index, value), "sqlite bind int failed");
        }

        void bind_size(int index, std::size_t value) {
            bind_int64(index, static_cast<long long>(value));
        }

        void bind_double(int index, double value) {
            impl.check(impl.sqlite3_bind_double(stmt, index, value), "sqlite bind double failed");
        }

        void bind_null(int index) {
            impl.check(impl.sqlite3_bind_null(stmt, index), "sqlite bind null failed");
        }

        template <typename T>
        void bind_optional_int(int index, const std::optional<T>& value) {
            if (value) {
                bind_int64(index, static_cast<long long>(*value));
            } else {
                bind_null(index);
            }
        }

        void bind_optional_double(int index, const std::optional<double>& value) {
            if (value) {
                bind_double(index, *value);
            } else {
                bind_null(index);
            }
        }

        void bind_param(int index, const BoundParam& param) {
            if (param.kind == BoundParam::Kind::Text) {
                bind_text(index, param.text);
            } else if (param.kind == BoundParam::Kind::Int64) {
                bind_int64(index, param.integer);
            } else {
                bind_double(index, param.real);
            }
        }

        void bind_params(const std::vector<BoundParam>& params) {
            for (std::size_t index = 0; index < params.size(); ++index) {
                bind_param(static_cast<int>(index + 1), params[index]);
            }
        }

        bool step_row() {
            const int code = impl.sqlite3_step(stmt);
            if (code == SQLITE_ROW) {
                return true;
            }
            if (code == SQLITE_DONE) {
                return false;
            }
            throw std::runtime_error("sqlite step failed: " + impl.error_message());
        }

        void step_done() {
            const int code = impl.sqlite3_step(stmt);
            if (code != SQLITE_DONE) {
                throw std::runtime_error("sqlite step failed: " + impl.error_message());
            }
        }

        long long column_int64(int index) {
            return impl.sqlite3_column_int64(stmt, index);
        }

        std::size_t column_size(int index) {
            return static_cast<std::size_t>(std::max<long long>(0, column_int64(index)));
        }

        std::string column_text(int index) {
            const auto* text = impl.sqlite3_column_text(stmt, index);
            if (!text) {
                return {};
            }
            return reinterpret_cast<const char*>(text);
        }

        std::vector<std::uint8_t> column_blob(int index) {
            const auto* data = static_cast<const std::uint8_t*>(impl.sqlite3_column_blob(stmt, index));
            const auto size = impl.sqlite3_column_bytes(stmt, index);
            if (!data || size <= 0) {
                return {};
            }
            return {data, data + size};
        }

        std::optional<double> column_optional_double(int index) {
            if (impl.sqlite3_column_type(stmt, index) == SQLITE_NULL) {
                return std::nullopt;
            }
            return impl.sqlite3_column_double(stmt, index);
        }

        std::optional<std::uint32_t> column_optional_u32(int index) {
            if (impl.sqlite3_column_type(stmt, index) == SQLITE_NULL) {
                return std::nullopt;
            }
            return static_cast<std::uint32_t>(std::max<long long>(0, column_int64(index)));
        }

        std::optional<std::uint16_t> column_optional_u16(int index) {
            if (impl.sqlite3_column_type(stmt, index) == SQLITE_NULL) {
                return std::nullopt;
            }
            return static_cast<std::uint16_t>(std::max<long long>(0, column_int64(index)));
        }
    };

    void open(const std::filesystem::path& database_file_path) {
        if (db) {
            sqlite3_close(db);
            db = nullptr;
        }
        check(sqlite3_initialize(), "sqlite initialize failed");
        const auto wide = widen(database_file_path);
        const int code = sqlite3_open16(wide.c_str(), &db);
        if (code != SQLITE_OK) {
            throw std::runtime_error("could not open sqlite database: " + error_message());
        }
        database_path = database_file_path;
        check(sqlite3_busy_timeout(db, 5000), "sqlite busy timeout failed");
        exec("PRAGMA foreign_keys = ON;");
        // WAL keeps UI reads responsive during scan batches
        exec("PRAGMA journal_mode = WAL;");
        exec("PRAGMA synchronous = NORMAL;");
        exec("PRAGMA temp_store = MEMORY;");
    }

    long long project_id_for_path(const std::string& path) {
        Statement statement(*this, "SELECT id FROM projects WHERE path = ?");
        statement.bind_text(1, path);
        if (statement.step_row()) {
            return statement.column_int64(0);
        }
        return 0;
    }

    void clear_scan_error_for_path(const std::filesystem::path& path) {
        Statement statement(*this, "DELETE FROM scan_errors WHERE path = ?");
        statement.bind_text(1, path_to_text(path));
        statement.step_done();
    }

    // Partial parses stay cataloged but are listed with the scan errors
    void sync_scan_warning(const std::filesystem::path& path, const std::vector<std::string>& parse_warnings) {
        if (parse_warnings.empty()) {
            clear_scan_error_for_path(path);
            return;
        }
        record_scan_error(path, "Partially parsed: " + parse_warnings.front());
    }

    void record_scan_error(const std::filesystem::path& path, const std::string& message) {
        const auto path_text = path_to_text(path);
        {
            Statement statement(*this, "DELETE FROM scan_errors WHERE path = ?");
            statement.bind_text(1, path_text);
            statement.step_done();
        }
        {
            Statement statement(*this, "INSERT INTO scan_errors(created_at, path, message) VALUES (?, ?, ?)");
            statement.bind_text(1, utc_now_iso());
            statement.bind_text(2, path_text);
            statement.bind_text(3, message.empty() ? "Unknown scan error" : message);
            statement.step_done();
        }
    }

    bool table_column_exists(const std::string& table_name, const std::string& column_name) {
        Statement statement(*this, "PRAGMA table_info(" + table_name + ")");
        while (statement.step_row()) {
            if (statement.column_text(1) == column_name) {
                return true;
            }
        }
        return false;
    }

    bool schema_migration_applied(int version) {
        Statement statement(*this, "SELECT 1 FROM catalog_schema_migrations WHERE version = ? LIMIT 1");
        statement.bind_int64(1, version);
        return statement.step_row();
    }

    void record_schema_migration(int version, const std::string& name) {
        Statement statement(*this, R"SQL(
INSERT OR IGNORE INTO catalog_schema_migrations(version, name, applied_at)
VALUES (?, ?, ?)
)SQL");
        statement.bind_int64(1, version);
        statement.bind_text(2, name);
        statement.bind_text(3, utc_now_iso());
        statement.step_done();
    }

    void add_column_if_missing(const std::string& table_name, const std::string& column_name, const std::string& sql) {
        if (!table_column_exists(table_name, column_name)) {
            exec(sql);
        }
    }

    void apply_schema_migrations() {
        exec(R"SQL(
CREATE TABLE IF NOT EXISTS catalog_schema_migrations (
    version INTEGER PRIMARY KEY,
    name TEXT NOT NULL,
    applied_at TEXT NOT NULL
);
)SQL");
        // All migrations commit together; partial schemas are hard to recover from
        exec("BEGIN IMMEDIATE;");
        try {
            if (!schema_migration_applied(1)) {
                record_schema_migration(1, "baseline catalog schema");
            }
            if (!schema_migration_applied(2)) {
                add_column_if_missing("projects", "created_fs", "ALTER TABLE projects ADD COLUMN created_fs TEXT;");
                add_column_if_missing("projects", "duplicate_reason", "ALTER TABLE projects ADD COLUMN duplicate_reason TEXT;");
                add_column_if_missing("projects", "created_on", "ALTER TABLE projects ADD COLUMN created_on TEXT;");
                add_column_if_missing("projects", "time_spent_seconds", "ALTER TABLE projects ADD COLUMN time_spent_seconds REAL;");
                add_column_if_missing("project_health", "unresolved_sample_count", "ALTER TABLE project_health ADD COLUMN unresolved_sample_count INTEGER NOT NULL DEFAULT 0;");
                add_column_if_missing("project_health", "unresolved_plugin_path_count", "ALTER TABLE project_health ADD COLUMN unresolved_plugin_path_count INTEGER NOT NULL DEFAULT 0;");
                add_column_if_missing("project_health_items", "status", "ALTER TABLE project_health_items ADD COLUMN status TEXT NOT NULL DEFAULT 'missing';");
                add_column_if_missing("project_health_items", "reason", "ALTER TABLE project_health_items ADD COLUMN reason TEXT;");
                exec("CREATE INDEX IF NOT EXISTS idx_projects_created_on ON projects(created_on);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_health_items_project_id ON project_health_items(project_id);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_health_items_kind_exists ON project_health_items(kind, exists_on_disk);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_user_state_flags ON project_user_state(favorite, ignored);");
                exec("CREATE INDEX IF NOT EXISTS idx_scan_errors_created_at ON scan_errors(created_at);");
                exec("CREATE INDEX IF NOT EXISTS idx_scan_errors_path ON scan_errors(path);");
                record_schema_migration(2, "catalog health user state and scan error extensions");
            }
            if (!schema_migration_applied(3)) {
                exec("CREATE INDEX IF NOT EXISTS idx_projects_parse_modified_size ON projects(parse_error, modified, size);");
                exec("CREATE INDEX IF NOT EXISTS idx_projects_activity_year ON projects(parse_error, strftime('%Y', COALESCE(created_on, modified, created_fs)));");
                exec("CREATE INDEX IF NOT EXISTS idx_project_plugins_name_nocase_project ON project_plugins(plugin_name COLLATE NOCASE, project_id);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_plugins_vendor_nocase_project ON project_plugins(vendor COLLATE NOCASE, project_id);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_samples_path_nocase_project ON project_samples(sample_path COLLATE NOCASE, project_id);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_samples_sample_key_project ON project_samples(lower(trim(sample_path)), project_id);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_health_items_status_kind_project ON project_health_items(status, kind, project_id);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_health_items_kind_path_nocase ON project_health_items(kind, path COLLATE NOCASE);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_health_items_kind_sample_key ON project_health_items(kind, lower(trim(path)));");
                exec("CREATE INDEX IF NOT EXISTS idx_project_midi_patterns_key_notes_tempo ON project_midi_patterns(key_signature, note_count, tempo_bpm);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_midi_patterns_project_pattern ON project_midi_patterns(project_id, pattern_id);");
                record_schema_migration(3, "catalog query performance indexes");
            }
            if (!schema_migration_applied(4)) {
                exec(R"SQL(
UPDATE project_health_items
SET status = 'deferred'
WHERE status = 'unresolved'
  AND reason LIKE 'Disk verification deferred during scan%'
)SQL");
                exec(R"SQL(
UPDATE project_health
SET
    checked_sample_count = (
        SELECT COUNT(*)
        FROM project_health_items
        WHERE project_health_items.project_id = project_health.project_id
          AND project_health_items.kind = 'sample'
          AND project_health_items.status <> 'deferred'
    ),
    missing_sample_count = (
        SELECT COUNT(*)
        FROM project_health_items
        WHERE project_health_items.project_id = project_health.project_id
          AND project_health_items.kind = 'sample'
          AND project_health_items.status = 'missing'
    ),
    unresolved_sample_count = (
        SELECT COUNT(*)
        FROM project_health_items
        WHERE project_health_items.project_id = project_health.project_id
          AND project_health_items.kind = 'sample'
          AND project_health_items.status = 'unresolved'
    ),
    checked_plugin_path_count = (
        SELECT COUNT(*)
        FROM project_health_items
        WHERE project_health_items.project_id = project_health.project_id
          AND project_health_items.kind = 'plugin'
          AND project_health_items.status <> 'deferred'
    ),
    missing_plugin_path_count = (
        SELECT COUNT(*)
        FROM project_health_items
        WHERE project_health_items.project_id = project_health.project_id
          AND project_health_items.kind = 'plugin'
          AND project_health_items.status = 'missing'
    ),
    unresolved_plugin_path_count = (
        SELECT COUNT(*)
        FROM project_health_items
        WHERE project_health_items.project_id = project_health.project_id
          AND project_health_items.kind = 'plugin'
          AND project_health_items.status = 'unresolved'
    )
WHERE EXISTS (
    SELECT 1
    FROM project_health_items
    WHERE project_health_items.project_id = project_health.project_id
)
)SQL");
                record_schema_migration(4, "deferred health verification state");
            }
            if (!schema_migration_applied(5)) {
                add_column_if_missing("project_health", "deferred_sample_count", "ALTER TABLE project_health ADD COLUMN deferred_sample_count INTEGER NOT NULL DEFAULT 0;");
                add_column_if_missing("project_health", "deferred_plugin_path_count", "ALTER TABLE project_health ADD COLUMN deferred_plugin_path_count INTEGER NOT NULL DEFAULT 0;");
                exec(R"SQL(
UPDATE project_health_items
SET status = 'deferred'
WHERE status = 'unresolved'
  AND reason LIKE 'Disk verification deferred during scan%'
)SQL");
                exec(R"SQL(
UPDATE project_health
SET
    deferred_sample_count = (
        SELECT COUNT(*)
        FROM project_health_items
        WHERE project_health_items.project_id = project_health.project_id
          AND project_health_items.kind = 'sample'
          AND project_health_items.status = 'deferred'
    ),
    deferred_plugin_path_count = (
        SELECT COUNT(*)
        FROM project_health_items
        WHERE project_health_items.project_id = project_health.project_id
          AND project_health_items.kind = 'plugin'
          AND project_health_items.status = 'deferred'
    ),
    checked_sample_count = (
        SELECT COUNT(*)
        FROM project_health_items
        WHERE project_health_items.project_id = project_health.project_id
          AND project_health_items.kind = 'sample'
          AND project_health_items.status <> 'deferred'
    ),
    checked_plugin_path_count = (
        SELECT COUNT(*)
        FROM project_health_items
        WHERE project_health_items.project_id = project_health.project_id
          AND project_health_items.kind = 'plugin'
          AND project_health_items.status <> 'deferred'
    )
WHERE EXISTS (
    SELECT 1
    FROM project_health_items
    WHERE project_health_items.project_id = project_health.project_id
)
)SQL");
                exec("DELETE FROM project_health_items WHERE status = 'deferred' OR reason LIKE 'Disk verification deferred during scan%';");
                exec("UPDATE project_midi_patterns SET notes_json = '[]' WHERE notes_json <> '[]';");
                record_schema_migration(5, "compact deferred health and lazy midi notes");
            }
            if (!schema_migration_applied(6)) {
                exec("CREATE INDEX IF NOT EXISTS idx_project_samples_project_sample_key ON project_samples(project_id, lower(trim(sample_path)));");
                exec("CREATE INDEX IF NOT EXISTS idx_project_midi_patterns_project_key_notes ON project_midi_patterns(project_id, key_signature, note_count);");
                record_schema_migration(6, "sample musical context query indexes");
            }
            if (!schema_migration_applied(7)) {
                add_column_if_missing("projects", "key_signature", "ALTER TABLE projects ADD COLUMN key_signature TEXT;");
                add_column_if_missing("projects", "time_signature_summary", "ALTER TABLE projects ADD COLUMN time_signature_summary TEXT NOT NULL DEFAULT '4/4';");
                exec("CREATE INDEX IF NOT EXISTS idx_projects_key_signature ON projects(key_signature);");
                exec(R"SQL(
CREATE TABLE IF NOT EXISTS project_time_signatures (
    project_id INTEGER NOT NULL,
    signature TEXT NOT NULL,
    sort_index INTEGER NOT NULL DEFAULT 0,
    UNIQUE(project_id, signature),
    FOREIGN KEY(project_id) REFERENCES projects(id) ON DELETE CASCADE
);
)SQL");
                exec("CREATE INDEX IF NOT EXISTS idx_project_time_signatures_project_id ON project_time_signatures(project_id);");
                exec("CREATE INDEX IF NOT EXISTS idx_project_time_signatures_signature_project ON project_time_signatures(signature, project_id);");
                exec(R"SQL(
UPDATE projects
SET key_signature = COALESCE((
    SELECT midi.key_signature
    FROM project_midi_patterns midi
    WHERE midi.project_id = projects.id
      AND TRIM(COALESCE(midi.key_signature, '')) <> ''
      AND midi.key_signature <> 'Unknown'
    GROUP BY midi.key_signature
    ORDER BY COUNT(*) DESC, COALESCE(SUM(midi.note_count), 0) DESC, midi.key_signature COLLATE NOCASE ASC
    LIMIT 1
), '')
WHERE TRIM(COALESCE(key_signature, '')) = '';
)SQL");
                exec(R"SQL(
INSERT OR IGNORE INTO project_time_signatures(project_id, signature, sort_index)
SELECT id, '4/4', 0
FROM projects
WHERE parse_error IS NULL;
)SQL");
                exec("UPDATE projects SET time_signature_summary = '4/4' WHERE TRIM(COALESCE(time_signature_summary, '')) = '';");
                record_schema_migration(7, "project key and time signature catalog metadata");
            }
            if (!schema_migration_applied(8)) {
                add_column_if_missing("project_samples", "tempo_min_bpm", "ALTER TABLE project_samples ADD COLUMN tempo_min_bpm REAL;");
                add_column_if_missing("project_samples", "tempo_max_bpm", "ALTER TABLE project_samples ADD COLUMN tempo_max_bpm REAL;");
                exec("CREATE INDEX IF NOT EXISTS idx_project_samples_tempo_sample_key ON project_samples(tempo_min_bpm, tempo_max_bpm, lower(trim(sample_path)));");
                exec(R"SQL(
CREATE TABLE IF NOT EXISTS project_sample_keys (
    project_id INTEGER NOT NULL,
    sample_path TEXT NOT NULL,
    key_signature TEXT NOT NULL,
    UNIQUE(project_id, sample_path, key_signature),
    FOREIGN KEY(project_id) REFERENCES projects(id) ON DELETE CASCADE
);
)SQL");
                exec("CREATE INDEX IF NOT EXISTS idx_project_sample_keys_project_sample ON project_sample_keys(project_id, lower(trim(sample_path)));");
                exec("CREATE INDEX IF NOT EXISTS idx_project_sample_keys_key_sample ON project_sample_keys(key_signature, lower(trim(sample_path)), project_id);");
                exec(R"SQL(
UPDATE project_samples
SET
    tempo_min_bpm = COALESCE(tempo_min_bpm, (SELECT projects.tempo_bpm FROM projects WHERE projects.id = project_samples.project_id)),
    tempo_max_bpm = COALESCE(tempo_max_bpm, (SELECT projects.tempo_bpm FROM projects WHERE projects.id = project_samples.project_id))
WHERE tempo_min_bpm IS NULL OR tempo_max_bpm IS NULL;
)SQL");
                exec(R"SQL(
INSERT OR IGNORE INTO project_sample_keys(project_id, sample_path, key_signature)
SELECT project_samples.project_id, project_samples.sample_path, projects.key_signature
FROM project_samples
JOIN projects ON projects.id = project_samples.project_id
WHERE TRIM(COALESCE(projects.key_signature, '')) <> '';
)SQL");
                record_schema_migration(8, "corrected sample tempo and key catalog context");
            }
            if (!schema_migration_applied(9)) {
                add_column_if_missing("project_midi_patterns", "feature_version", "ALTER TABLE project_midi_patterns ADD COLUMN feature_version INTEGER NOT NULL DEFAULT 0;");
                add_column_if_missing("project_midi_patterns", "feature_blob", "ALTER TABLE project_midi_patterns ADD COLUMN feature_blob BLOB;");
                record_schema_migration(9, "versioned midi similarity descriptors");
            }
            if (!schema_migration_applied(10)) {
                exec(R"SQL(
CREATE TABLE IF NOT EXISTS sample_features (
    sample_key TEXT PRIMARY KEY,
    resolved_path TEXT NOT NULL,
    file_size INTEGER NOT NULL DEFAULT 0,
    modified TEXT,
    feature_version INTEGER NOT NULL DEFAULT 0,
    feature_blob BLOB,
    updated_at TEXT NOT NULL
);
)SQL");
                exec("CREATE INDEX IF NOT EXISTS idx_sample_features_version ON sample_features(feature_version);");
                record_schema_migration(10, "versioned sample acoustic similarity descriptors");
            }
            if (!schema_migration_applied(11)) {
                // force one parse so old family rows get rebuilt
                exec("UPDATE projects SET modified = '', sha256 = '' WHERE parse_error IS NULL;");
                record_schema_migration(11, "family projection rebuild");
            }
            if (!schema_migration_applied(12)) {
                exec(R"SQL(
CREATE TABLE IF NOT EXISTS project_snapshots (
    sha256 TEXT NOT NULL,
    parser_schema_version INTEGER NOT NULL,
    snapshot_blob BLOB NOT NULL,
    updated_at TEXT NOT NULL,
    PRIMARY KEY(sha256, parser_schema_version)
);
CREATE TABLE IF NOT EXISTS project_diffs (
    left_sha256 TEXT NOT NULL,
    right_sha256 TEXT NOT NULL,
    diff_schema_version INTEGER NOT NULL,
    diff_blob BLOB NOT NULL,
    updated_at TEXT NOT NULL,
    PRIMARY KEY(left_sha256, right_sha256, diff_schema_version)
);
CREATE INDEX IF NOT EXISTS idx_project_snapshots_updated ON project_snapshots(updated_at);
CREATE INDEX IF NOT EXISTS idx_project_diffs_updated ON project_diffs(updated_at);
)SQL");
                record_schema_migration(12, "project history snapshot and diff caches");
            }
            if (!schema_migration_applied(13)) {
                add_column_if_missing("projects", "catalog_version", "ALTER TABLE projects ADD COLUMN catalog_version INTEGER NOT NULL DEFAULT 0;");
                // force one parse so cached plugin aliases get rebuilt
                exec("UPDATE projects SET catalog_version = 0 WHERE parse_error IS NULL;");
                record_schema_migration(13, "versioned catalog projection rows");
            }
            if (!schema_migration_applied(15)) {
                exec(R"SQL(
CREATE TABLE IF NOT EXISTS catalog_roots (
    path TEXT PRIMARY KEY COLLATE NOCASE,
    recursive INTEGER NOT NULL,
    added_at TEXT NOT NULL
);
)SQL");
                seed_catalog_roots();
                record_schema_migration(15, "folders the catalog keeps up to date");
            }
            exec("COMMIT;");
        } catch (...) {
            exec("ROLLBACK;");
            throw;
        }
    }

    static bool path_covers(const std::string& parent, const std::string& child) {
        const auto lower_parent = lower_text(parent);
        const auto lower_child = lower_text(child);
        if (lower_child.rfind(lower_parent, 0) != 0) {
            return false;
        }
        return lower_child.size() == lower_parent.size() || lower_parent.back() == '\\' || lower_child[lower_parent.size()] == '\\';
    }

    std::vector<CatalogRoot> load_catalog_roots() {
        std::vector<CatalogRoot> roots;
        Statement statement(*this, "SELECT path, recursive FROM catalog_roots ORDER BY path");
        while (statement.step_row()) {
            roots.push_back({path_from_text(statement.column_text(0)), statement.column_int64(1) != 0});
        }
        return roots;
    }

    void insert_catalog_root(const std::string& path, bool recursive) {
        Statement statement(*this, "INSERT OR REPLACE INTO catalog_roots(path, recursive, added_at) VALUES (?, ?, ?)");
        statement.bind_text(1, path);
        statement.bind_int64(2, recursive ? 1 : 0);
        statement.bind_text(3, utc_now_iso());
        statement.step_done();
    }

    // Keeps the set minimal, so one folder is never walked twice
    void record_catalog_root(const std::string& path, bool recursive) {
        for (const auto& root : load_catalog_roots()) {
            const auto existing = path_to_text(root.path);
            if (root.recursive && path_covers(existing, path)) {
                return;
            }
            if (!recursive && lower_text(existing) == lower_text(path)) {
                return;
            }
            if (recursive && path_covers(path, existing)) {
                Statement statement(*this, "DELETE FROM catalog_roots WHERE path = ?");
                statement.bind_text(1, existing);
                statement.step_done();
            }
        }
        insert_catalog_root(path, recursive);
    }

    // Older catalogs never stored what was scanned, only where projects ended up. A top folder with
    // cataloged subfolders was scanned with them; one without may hold subfolders nobody asked for.
    void seed_catalog_roots() {
        std::vector<std::string> folders;
        {
            Statement statement(*this, "SELECT DISTINCT folder FROM projects WHERE folder IS NOT NULL AND folder <> ''");
            while (statement.step_row()) {
                folders.push_back(canonical_project_path(statement.column_text(0)));
            }
        }
        std::sort(folders.begin(), folders.end(), [](const std::string& left, const std::string& right) {
            return left.size() < right.size();
        });
        std::vector<std::pair<std::string, bool>> tops;
        for (const auto& folder : folders) {
            const auto covering = std::find_if(tops.begin(), tops.end(), [&](const auto& top) {
                return path_covers(top.first, folder);
            });
            if (covering == tops.end()) {
                tops.emplace_back(folder, false);
            } else if (lower_text(covering->first) != lower_text(folder)) {
                covering->second = true;
            }
        }
        for (const auto& [folder, recursive] : tops) {
            insert_catalog_root(folder, recursive);
        }
    }

    // One file, one spelling: native separators, upper-case drive letter
    static std::string canonical_project_path(const std::string& text) {
        auto canonical = path_to_text(path_from_text(text).lexically_normal().make_preferred());
        if (canonical.size() >= 2 && canonical[1] == ':') {
            canonical[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(canonical[0])));
        }
        return canonical;
    }

    // 1.5.0 began normalizing scan folders, so catalogs scanned before it hold each file twice:
    // "D:/Music/Projects\a.flp" and "D:\Music\Projects\a.flp". Keep the best row of each file.
    void merge_duplicate_project_paths() {
        struct Row {
            long long id = 0;
            std::string path;
            std::string canonical;
            bool parse_error = false;
            long long catalog_version = 0;
            std::string parsed_at;
        };
        std::map<std::string, std::vector<Row>> by_file;
        bool needs_work = false;
        {
            Statement statement(*this, "SELECT id, path, parse_error IS NOT NULL, catalog_version, COALESCE(parsed_at, '') FROM projects");
            while (statement.step_row()) {
                Row row;
                row.id = statement.column_int64(0);
                row.path = statement.column_text(1);
                row.parse_error = statement.column_int64(2) != 0;
                row.catalog_version = statement.column_int64(3);
                row.parsed_at = statement.column_text(4);
                row.canonical = canonical_project_path(row.path);
                needs_work = needs_work || row.canonical != row.path;
                auto& rows = by_file[lower_text(row.canonical)];
                needs_work = needs_work || !rows.empty();
                rows.push_back(std::move(row));
            }
        }
        if (!needs_work) {
            return;
        }
        exec("BEGIN IMMEDIATE;");
        try {
            for (auto& [key, rows] : by_file) {
                const auto keeper = std::max_element(rows.begin(), rows.end(), [](const Row& left, const Row& right) {
                    return std::tie(right.parse_error, left.catalog_version, left.parsed_at, left.id)
                           < std::tie(left.parse_error, right.catalog_version, right.parsed_at, right.id);
                });
                for (const auto& row : rows) {
                    if (row.id != keeper->id) {
                        Statement remove(*this, "DELETE FROM projects WHERE id = ?");
                        remove.bind_int64(1, row.id);
                        remove.step_done();
                    }
                }
                if (keeper->path != keeper->canonical) {
                    Statement update(*this, "UPDATE projects SET path = ?, folder = ? WHERE id = ?");
                    update.bind_text(1, keeper->canonical);
                    update.bind_text(2, path_to_text(path_from_text(keeper->canonical).parent_path()));
                    update.bind_int64(3, keeper->id);
                    update.step_done();
                }
                for (const auto& row : rows) {
                    if (row.path != keeper->canonical) {
                        Statement errors(*this, "UPDATE scan_errors SET path = ? WHERE path = ?");
                        errors.bind_text(1, keeper->canonical);
                        errors.bind_text(2, row.path);
                        errors.step_done();
                    }
                }
            }
            exec("DELETE FROM scan_errors WHERE id NOT IN (SELECT MAX(id) FROM scan_errors GROUP BY path);");
            exec("COMMIT;");
        } catch (...) {
            exec("ROLLBACK;");
            throw;
        }
    }

    // Stored times written under the old conversion read an hour off for half the year
    void correct_stored_file_times() {
        if (schema_migration_applied(14)) {
            return;
        }
        struct Row {
            long long id = 0;
            std::string path;
            std::string modified;
            std::string created;
        };
        std::vector<Row> rows;
        {
            Statement statement(*this, "SELECT id, path, COALESCE(modified, ''), COALESCE(created_fs, '') FROM projects");
            while (statement.step_row()) {
                rows.push_back({statement.column_int64(0), statement.column_text(1), statement.column_text(2), statement.column_text(3)});
            }
        }
        exec("BEGIN IMMEDIATE;");
        try {
            for (const auto& row : rows) {
                const auto path = path_from_text(row.path);
                const auto modified = file_time_iso(path);
                const auto created = file_created_iso(path);
                const bool fix_modified = modified != row.modified && same_file_time(modified, row.modified);
                const bool fix_created = created != row.created && same_file_time(created, row.created);
                if (fix_modified || fix_created) {
                    Statement update(*this, "UPDATE projects SET modified = ?, created_fs = ? WHERE id = ?");
                    update.bind_text(1, fix_modified ? modified : row.modified);
                    update.bind_text(2, fix_created ? created : row.created);
                    update.bind_int64(3, row.id);
                    update.step_done();
                }
            }
            record_schema_migration(14, "file times use the offset of their own date");
            exec("COMMIT;");
        } catch (...) {
            exec("ROLLBACK;");
            throw;
        }
    }

    std::vector<SchemaMigrationRecord> load_schema_migrations() {
        Statement statement(*this, R"SQL(
SELECT version, name, applied_at
FROM catalog_schema_migrations
ORDER BY version ASC
)SQL");
        std::vector<SchemaMigrationRecord> migrations;
        while (statement.step_row()) {
            SchemaMigrationRecord record;
            record.version = static_cast<int>(statement.column_int64(0));
            record.name = statement.column_text(1);
            record.applied_at = statement.column_text(2);
            migrations.push_back(std::move(record));
        }
        return migrations;
    }

    int load_schema_version() {
        Statement statement(*this, "SELECT COALESCE(MAX(version), 0) FROM catalog_schema_migrations");
        if (statement.step_row()) {
            return static_cast<int>(statement.column_int64(0));
        }
        return 0;
    }

    struct CatalogedProjectFile {
        long long id = 0;
        std::string path;
        std::uintmax_t size = 0;
        std::string modified;
        int catalog_version = 0;
    };

    std::vector<CatalogedProjectFile> load_cataloged_project_files() {
        Statement statement(*this, R"SQL(
SELECT id, path, size, modified, catalog_version
FROM projects
ORDER BY id
)SQL");
        std::vector<CatalogedProjectFile> files;
        while (statement.step_row()) {
            CatalogedProjectFile file;
            file.id = statement.column_int64(0);
            file.path = statement.column_text(1);
            file.size = static_cast<std::uintmax_t>(std::max<long long>(0, statement.column_int64(2)));
            file.modified = statement.column_text(3);
            file.catalog_version = static_cast<int>(statement.column_int64(4));
            files.push_back(std::move(file));
        }
        return files;
    }

    bool cataloged_project_missing(const CatalogedProjectFile& file) {
        std::error_code error;
        return !std::filesystem::exists(path_from_text(file.path), error);
    }

    bool cataloged_project_changed(const CatalogedProjectFile& file) {
        const auto path = path_from_text(file.path);
        std::error_code error;
        if (!std::filesystem::exists(path, error)) {
            return false;
        }
        if (file.catalog_version != CATALOG_PROJECTION_VERSION) {
            return true;
        }
        const auto disk_size = std::filesystem::file_size(path, error);
        if (!error && disk_size != file.size) {
            return true;
        }
        const auto modified = file_time_iso(path);
        return !modified.empty() && !file.modified.empty() && !same_file_time(modified, file.modified);
    }

    bool cataloged_project_current(const std::filesystem::path& path) {
        std::error_code error;
        const auto disk_size = std::filesystem::file_size(path, error);
        if (error) {
            return false;
        }
        const auto modified = file_time_iso(path);
        if (modified.empty()) {
            return false;
        }

        Statement statement(*this, "SELECT size, modified, sha256, catalog_version FROM projects WHERE path = ? AND parse_error IS NULL");
        statement.bind_text(1, path_to_text(path));
        if (!statement.step_row()) {
            return false;
        }
        if (statement.column_int64(3) != CATALOG_PROJECTION_VERSION) {
            return false;
        }
        if (statement.column_size(0) != static_cast<std::size_t>(disk_size)) {
            return false;
        }
        if (same_file_time(statement.column_text(1), modified)) {
            return true;
        }

        const auto cached_hash = statement.column_text(2);
        return !cached_hash.empty() && cached_hash == flp::read_file_sha256(path);
    }

    bool cataloged_failure_unchanged(const std::filesystem::path& path) {
        std::error_code error;
        const auto disk_size = std::filesystem::file_size(path, error);
        if (error) {
            return false;
        }
        Statement statement(*this, "SELECT size, modified FROM projects WHERE path = ? AND parse_error IS NOT NULL LIMIT 1");
        statement.bind_text(1, path_to_text(path));
        return statement.step_row()
            && statement.column_size(0) == static_cast<std::size_t>(disk_size)
            && same_file_time(statement.column_text(1), file_time_iso(path));
    }

    std::string group_key_for_path(const std::string& path) {
        Statement statement(*this, "SELECT group_key FROM projects WHERE path = ? LIMIT 1");
        statement.bind_text(1, path);
        return statement.step_row() ? statement.column_text(0) : std::string{};
    }

    void merge_family_user_state(const std::string& old_key, const std::string& new_key) {
        if (old_key.empty() || new_key.empty() || old_key == new_key) {
            return;
        }
        const auto old_state = load_user_state(old_key);
        const bool has_old_state = old_state.favorite || old_state.ignored || !old_state.tags.empty()
                                   || !old_state.notes.empty() || !old_state.updated_at.empty();
        if (has_old_state) {
            auto merged = load_user_state(new_key);
            merged.favorite = merged.favorite || old_state.favorite;
            merged.ignored = merged.ignored || old_state.ignored;
            merged.tags = normalize_tags(merged.tags + "," + old_state.tags);
            if (merged.notes.empty()) {
                merged.notes = old_state.notes;
            } else if (!old_state.notes.empty() && merged.notes.find(old_state.notes) == std::string::npos) {
                merged.notes += "\n\n" + old_state.notes;
            }
            merged.updated_at = std::max(merged.updated_at, old_state.updated_at);
            save_user_state(merged);
        }

        Statement remaining(*this, "SELECT 1 FROM projects WHERE group_key = ? LIMIT 1");
        remaining.bind_text(1, old_key);
        if (!remaining.step_row()) {
            Statement remove(*this, "DELETE FROM project_user_state WHERE group_key = ?");
            remove.bind_text(1, old_key);
            remove.step_done();
        }
    }

    void canonicalize_family_name(const std::string& group_key) {
        if (group_key.empty()) {
            return;
        }
        Statement best(*this, R"SQL(
SELECT group_name
FROM projects
WHERE group_key = ? AND TRIM(COALESCE(group_name, '')) <> ''
ORDER BY
    CASE WHEN TRIM(COALESCE(title, '')) <> '' THEN 0 ELSE 1 END,
    LENGTH(TRIM(group_name)),
    group_name COLLATE NOCASE
LIMIT 1
)SQL");
        best.bind_text(1, group_key);
        if (!best.step_row()) {
            return;
        }
        Statement update(*this, "UPDATE projects SET group_name = ? WHERE group_key = ?");
        update.bind_text(1, best.column_text(0));
        update.bind_text(2, group_key);
        update.step_done();
    }

    long long upsert_project_row(const ProjectRecord& project) {
        const auto old_group_key = group_key_for_path(project.path);
        Statement statement(*this, R"SQL(
INSERT INTO projects(
    path, file_name, folder, size, modified, created_fs, sha256, group_key, group_name, duplicate_reason, parsed_at, parse_error,
    fl_version, fl_build, title, comments, genre, artists, created_on, time_spent_seconds, tempo_bpm, key_signature, time_signature_summary, channel_count, ppq,
    plugin_count, sample_count, plugin_path_count, text_event_count, event_count, unique_event_ids, metadata_json, catalog_version
)
VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
ON CONFLICT(path) DO UPDATE SET
    file_name = excluded.file_name,
    folder = excluded.folder,
    size = excluded.size,
    modified = excluded.modified,
    created_fs = excluded.created_fs,
    sha256 = excluded.sha256,
    group_key = excluded.group_key,
    group_name = excluded.group_name,
    duplicate_reason = excluded.duplicate_reason,
    parsed_at = excluded.parsed_at,
    parse_error = excluded.parse_error,
    fl_version = excluded.fl_version,
    fl_build = excluded.fl_build,
    title = excluded.title,
    comments = excluded.comments,
    genre = excluded.genre,
    artists = excluded.artists,
    created_on = excluded.created_on,
    time_spent_seconds = excluded.time_spent_seconds,
    tempo_bpm = excluded.tempo_bpm,
    key_signature = excluded.key_signature,
    time_signature_summary = excluded.time_signature_summary,
    channel_count = excluded.channel_count,
    ppq = excluded.ppq,
    plugin_count = excluded.plugin_count,
    sample_count = excluded.sample_count,
    plugin_path_count = excluded.plugin_path_count,
    text_event_count = excluded.text_event_count,
    event_count = excluded.event_count,
    unique_event_ids = excluded.unique_event_ids,
    metadata_json = excluded.metadata_json,
    catalog_version = excluded.catalog_version
)SQL");
        int index = 1;
        statement.bind_text(index++, project.path);
        statement.bind_text(index++, project.file_name);
        statement.bind_text(index++, project.folder);
        statement.bind_int64(index++, static_cast<long long>(project.size));
        statement.bind_text(index++, project.modified);
        statement.bind_text(index++, project.created_fs);
        statement.bind_text(index++, project.sha256);
        statement.bind_text(index++, project.group_key);
        statement.bind_text(index++, project.group_name);
        statement.bind_text(index++, project.duplicate_reason);
        statement.bind_text(index++, project.parsed_at);
        if (project.parse_error.empty()) { statement.bind_null(index++); } else { statement.bind_text(index++, project.parse_error); }
        statement.bind_text(index++, project.fl_version);
        statement.bind_optional_int(index++, project.fl_build);
        statement.bind_text(index++, project.title);
        statement.bind_text(index++, project.comments);
        statement.bind_text(index++, project.genre);
        statement.bind_text(index++, project.artists);
        statement.bind_text(index++, project.created_on);
        statement.bind_optional_double(index++, project.time_spent_seconds);
        statement.bind_optional_double(index++, project.tempo_bpm);
        statement.bind_text(index++, project.key_signature);
        statement.bind_text(index++, project.time_signature_summary.empty() ? "4/4" : project.time_signature_summary);
        statement.bind_int64(index++, project.channel_count);
        statement.bind_int64(index++, project.ppq);
        statement.bind_size(index++, project.plugin_count);
        statement.bind_size(index++, project.sample_count);
        statement.bind_size(index++, project.plugin_path_count);
        statement.bind_size(index++, project.text_event_count);
        statement.bind_size(index++, project.event_count);
        statement.bind_size(index++, project.unique_event_ids);
        statement.bind_text(index++, project.metadata_json);
        statement.bind_int64(index++, CATALOG_PROJECTION_VERSION);
        statement.step_done();
        merge_family_user_state(old_group_key, project.group_key);
        canonicalize_family_name(project.group_key);

        if (const auto existing = project_id_for_path(project.path); existing != 0) {
            return existing;
        }
        return sqlite3_last_insert_rowid(db);
    }

    void clear_project_side_tables(long long project_id) {
        {
            Statement statement(*this, "DELETE FROM project_plugins WHERE project_id = ?");
            statement.bind_int64(1, project_id);
            statement.step_done();
        }
        {
            Statement statement(*this, "DELETE FROM project_samples WHERE project_id = ?");
            statement.bind_int64(1, project_id);
            statement.step_done();
        }
        {
            Statement statement(*this, "DELETE FROM project_sample_keys WHERE project_id = ?");
            statement.bind_int64(1, project_id);
            statement.step_done();
        }
        {
            Statement statement(*this, "DELETE FROM project_time_signatures WHERE project_id = ?");
            statement.bind_int64(1, project_id);
            statement.step_done();
        }
        {
            Statement statement(*this, "DELETE FROM project_midi_patterns WHERE project_id = ?");
            statement.bind_int64(1, project_id);
            statement.step_done();
        }
        {
            Statement statement(*this, "DELETE FROM project_health WHERE project_id = ?");
            statement.bind_int64(1, project_id);
            statement.step_done();
        }
        {
            Statement statement(*this, "DELETE FROM project_health_items WHERE project_id = ?");
            statement.bind_int64(1, project_id);
            statement.step_done();
        }
    }

    void mark_project_parse_error(const std::filesystem::path& path, const std::string& message) {
        ProjectRecord project;
        project.path = path_to_text(path);
        project.file_name = path_to_text(path.filename());
        project.folder = path_to_text(path.parent_path());
        {
            std::error_code error;
            const auto size = std::filesystem::file_size(path, error);
            if (!error) {
                project.size = size;
            }
        }
        project.modified = file_time_iso(path);
        project.created_fs = file_created_iso(path);
        project.group_name = path_to_text(path.stem());
        if (project.group_name.empty()) {
            project.group_name = project.file_name.empty() ? project.path : project.file_name;
        }
        project.group_key = normalize_key_text(project.group_name);
        if (project.group_key.empty()) {
            project.group_key = lower_text(project.path);
        }
        if (project.group_key.empty()) {
            project.group_key = "parse error";
        }
        project.duplicate_reason = "parse error";
        project.parsed_at = utc_now_iso();
        project.parse_error = message.empty() ? "Unknown scan error" : message;
        project.metadata_json = "{}";

        const auto project_id = upsert_project_row(project);
        clear_project_side_tables(project_id);
    }

    void replace_side_tables(long long project_id, const ProjectCatalogEntry& entry, const BuiltHealth* prebuilt_health = nullptr) {
        clear_project_side_tables(project_id);

        for (const auto& plugin : entry.plugins) {
            Statement statement(*this, "INSERT INTO project_plugins(project_id, plugin_name, plugin_path, vendor) VALUES (?, ?, ?, ?)");
            statement.bind_int64(1, project_id);
            statement.bind_text(2, plugin.plugin_name);
            statement.bind_text(3, plugin.plugin_path);
            statement.bind_text(4, plugin.vendor);
            statement.step_done();
        }
        for (const auto& sample : entry.samples) {
            Statement statement(*this, "INSERT INTO project_samples(project_id, sample_path, tempo_min_bpm, tempo_max_bpm) VALUES (?, ?, ?, ?)");
            statement.bind_int64(1, project_id);
            statement.bind_text(2, sample.sample_path);
            statement.bind_optional_double(3, sample.tempo_min_bpm);
            statement.bind_optional_double(4, sample.tempo_max_bpm);
            statement.step_done();
        }
        for (const auto& key : entry.sample_keys) {
            Statement statement(*this, "INSERT OR IGNORE INTO project_sample_keys(project_id, sample_path, key_signature) VALUES (?, ?, ?)");
            statement.bind_int64(1, project_id);
            statement.bind_text(2, key.sample_path);
            statement.bind_text(3, key.key_signature);
            statement.step_done();
        }
        for (std::size_t index = 0; index < entry.time_signatures.size(); ++index) {
            Statement statement(*this, "INSERT OR IGNORE INTO project_time_signatures(project_id, signature, sort_index) VALUES (?, ?, ?)");
            statement.bind_int64(1, project_id);
            statement.bind_text(2, entry.time_signatures[index].signature);
            statement.bind_size(3, index);
            statement.step_done();
        }
        for (const auto& pattern : entry.midi_patterns) {
            Statement statement(*this, R"SQL(
INSERT INTO project_midi_patterns(
    project_id, pattern_id, pattern_name, tempo_bpm, ppq, key_signature, key_root, key_mode, key_confidence,
    note_count, channel_count, duration_ticks, duration_beats, pitch_min, pitch_max, notes_json, channels_json,
    feature_version, feature_blob, updated_at
)
VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, datetime('now'))
)SQL");
            int index = 1;
            statement.bind_int64(index++, project_id);
            statement.bind_int64(index++, pattern.pattern_id);
            statement.bind_text(index++, pattern.pattern_name);
            statement.bind_optional_double(index++, pattern.tempo_bpm);
            statement.bind_int64(index++, pattern.ppq);
            statement.bind_text(index++, pattern.key_signature);
            statement.bind_text(index++, pattern.key_root);
            statement.bind_text(index++, pattern.key_mode);
            statement.bind_double(index++, pattern.key_confidence);
            statement.bind_size(index++, pattern.note_count);
            statement.bind_size(index++, pattern.channel_count);
            statement.bind_int64(index++, pattern.duration_ticks);
            statement.bind_double(index++, pattern.duration_beats);
            statement.bind_optional_int(index++, pattern.pitch_min);
            statement.bind_optional_int(index++, pattern.pitch_max);
            statement.bind_text(index++, pattern.notes_json);
            statement.bind_text(index++, pattern.channels_json);
            statement.bind_int64(index++, pattern.feature_version);
            statement.bind_blob(index++, pattern.feature_blob);
            statement.step_done();
        }
        std::optional<BuiltHealth> built_health;
        if (!prebuilt_health) {
            built_health = build_health(entry);
            prebuilt_health = &*built_health;
        }
        const auto& health = *prebuilt_health;
        {
            Statement statement(*this, R"SQL(
INSERT INTO project_health(
    project_id, checked_at, checked_sample_count, missing_sample_count, unresolved_sample_count, deferred_sample_count,
    checked_plugin_path_count, missing_plugin_path_count, unresolved_plugin_path_count, deferred_plugin_path_count
)
VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
)SQL");
            statement.bind_int64(1, project_id);
            statement.bind_text(2, health.health.checked_at);
            statement.bind_size(3, health.health.checked_sample_count);
            statement.bind_size(4, health.health.missing_sample_count);
            statement.bind_size(5, health.health.unresolved_sample_count);
            statement.bind_size(6, health.health.deferred_sample_count);
            statement.bind_size(7, health.health.checked_plugin_path_count);
            statement.bind_size(8, health.health.missing_plugin_path_count);
            statement.bind_size(9, health.health.unresolved_plugin_path_count);
            statement.bind_size(10, health.health.deferred_plugin_path_count);
            statement.step_done();
        }
        for (const auto& item : health.items) {
            Statement statement(*this, R"SQL(
INSERT INTO project_health_items(project_id, kind, label, path, exists_on_disk, resolved_path, status, reason)
VALUES (?, ?, ?, ?, ?, ?, ?, ?)
)SQL");
            statement.bind_int64(1, project_id);
            statement.bind_text(2, item.kind);
            statement.bind_text(3, item.label);
            statement.bind_text(4, item.path);
            statement.bind_int64(5, item.exists_on_disk ? 1 : 0);
            statement.bind_text(6, item.resolved_path);
            statement.bind_text(7, item.status);
            statement.bind_text(8, item.reason);
            statement.step_done();
        }
    }

    std::optional<ProjectCatalogEntry> load_health_entry(long long project_id) {
        ProjectCatalogEntry entry;
        {
            Statement statement(*this, R"SQL(
SELECT path
FROM projects
WHERE id = ? AND parse_error IS NULL
)SQL");
            statement.bind_int64(1, project_id);
            if (!statement.step_row()) {
                return std::nullopt;
            }
            entry.project.path = statement.column_text(0);
        }
        {
            Statement statement(*this, R"SQL(
SELECT plugin_name, plugin_path, vendor
FROM project_plugins
WHERE project_id = ?
)SQL");
            statement.bind_int64(1, project_id);
            while (statement.step_row()) {
                entry.plugins.push_back(PluginRecord{statement.column_text(0), statement.column_text(1), statement.column_text(2)});
            }
        }
        {
            Statement statement(*this, R"SQL(
SELECT sample_path
FROM project_samples
WHERE project_id = ?
)SQL");
            statement.bind_int64(1, project_id);
            while (statement.step_row()) {
                entry.samples.push_back(SampleRecord{statement.column_text(0), {}, {}});
            }
        }
        return entry;
    }

    void replace_health(long long project_id, const BuiltHealth& health) {
        {
            Statement statement(*this, "DELETE FROM project_health WHERE project_id = ?");
            statement.bind_int64(1, project_id);
            statement.step_done();
        }
        {
            Statement statement(*this, "DELETE FROM project_health_items WHERE project_id = ?");
            statement.bind_int64(1, project_id);
            statement.step_done();
        }
        {
            Statement statement(*this, R"SQL(
INSERT INTO project_health(
    project_id, checked_at, checked_sample_count, missing_sample_count, unresolved_sample_count, deferred_sample_count,
    checked_plugin_path_count, missing_plugin_path_count, unresolved_plugin_path_count, deferred_plugin_path_count
)
VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
)SQL");
            statement.bind_int64(1, project_id);
            statement.bind_text(2, health.health.checked_at);
            statement.bind_size(3, health.health.checked_sample_count);
            statement.bind_size(4, health.health.missing_sample_count);
            statement.bind_size(5, health.health.unresolved_sample_count);
            statement.bind_size(6, health.health.deferred_sample_count);
            statement.bind_size(7, health.health.checked_plugin_path_count);
            statement.bind_size(8, health.health.missing_plugin_path_count);
            statement.bind_size(9, health.health.unresolved_plugin_path_count);
            statement.bind_size(10, health.health.deferred_plugin_path_count);
            statement.step_done();
        }
        for (const auto& item : health.items) {
            Statement statement(*this, R"SQL(
INSERT INTO project_health_items(project_id, kind, label, path, exists_on_disk, resolved_path, status, reason)
VALUES (?, ?, ?, ?, ?, ?, ?, ?)
)SQL");
            statement.bind_int64(1, project_id);
            statement.bind_text(2, item.kind);
            statement.bind_text(3, item.label);
            statement.bind_text(4, item.path);
            statement.bind_int64(5, item.exists_on_disk ? 1 : 0);
            statement.bind_text(6, item.resolved_path);
            statement.bind_text(7, item.status);
            statement.bind_text(8, item.reason);
            statement.step_done();
        }
    }

    void append_refresh_result(HealthRefreshResult& result, const BuiltHealth& health) {
        ++result.projects_checked;
        result.checked_samples += health.health.checked_sample_count;
        result.missing_samples += health.health.missing_sample_count;
        result.unresolved_samples += health.health.unresolved_sample_count;
        result.deferred_samples += health.health.deferred_sample_count;
        result.checked_plugin_paths += health.health.checked_plugin_path_count;
        result.missing_plugin_paths += health.health.missing_plugin_path_count;
        result.unresolved_plugin_paths += health.health.unresolved_plugin_path_count;
        result.deferred_plugin_paths += health.health.deferred_plugin_path_count;
    }

    HealthRefreshResult refresh_health_for_project(long long project_id, ScanProgressCallback progress_callback = {}) {
        return refresh_health_for_project_ids({project_id}, std::move(progress_callback));
    }

    std::vector<long long> project_ids_for_group(const std::string& group_key) {
        Statement statement(*this, R"SQL(
SELECT id
FROM projects
WHERE parse_error IS NULL AND group_key = ?
ORDER BY datetime(COALESCE(modified, '1970-01-01')) DESC, size DESC
)SQL");
        statement.bind_text(1, group_key);
        std::vector<long long> ids;
        while (statement.step_row()) {
            ids.push_back(statement.column_int64(0));
        }
        return ids;
    }

    std::vector<long long> all_project_ids() {
        Statement statement(*this, R"SQL(
SELECT id
FROM projects
WHERE parse_error IS NULL
ORDER BY id
)SQL");
        std::vector<long long> ids;
        while (statement.step_row()) {
            ids.push_back(statement.column_int64(0));
        }
        return ids;
    }

    std::unordered_set<std::string> sample_names_for_projects(const std::vector<long long>& project_ids) {
        std::unordered_set<std::string> names;
        auto add_name = [&](const std::string& sample_path) {
            const auto key = file_name_key(path_from_text(normalized_disk_path(sample_path)));
            if (!key.empty()) {
                names.insert(key);
            }
        };
        if (project_ids.size() <= 32) {
            for (const auto project_id : project_ids) {
                Statement statement(*this, "SELECT sample_path FROM project_samples WHERE project_id = ?");
                statement.bind_int64(1, project_id);
                while (statement.step_row()) {
                    add_name(statement.column_text(0));
                }
            }
            return names;
        }
        const std::unordered_set<long long> selected(project_ids.begin(), project_ids.end());
        Statement statement(*this, "SELECT project_id, sample_path FROM project_samples");
        while (statement.step_row()) {
            if (selected.contains(statement.column_int64(0))) {
                add_name(statement.column_text(1));
            }
        }
        return names;
    }

    HealthRefreshResult refresh_health_for_project_ids(const std::vector<long long>& project_ids, ScanProgressCallback progress_callback = {}) {
        HealthRefreshResult result;
        HealthBuildContext context;
        context.enable_path_rebase = false;
        context.sample_search_roots = sample_search_roots;
        context.enable_filename_search = !context.sample_search_roots.empty();
        const auto total = project_ids.size();
        std::filesystem::path current_path;
        std::string current_phase = "refreshing_health";
        std::size_t cancellation_probe_counter = 0;
        auto emit_progress = [&](std::size_t seen, const std::string& phase, const std::filesystem::path& path = {}, const std::string& message = {}) {
            if (!progress_callback) {
                return true;
            }
            ScanProgress progress;
            progress.total_files = total;
            progress.files_seen = seen;
            progress.projects_upserted = result.projects_checked;
            progress.projects_skipped = result.missing_samples + result.missing_plugin_paths;
            progress.parse_errors = result.unresolved_samples + result.unresolved_plugin_paths;
            progress.current_path = path;
            progress.phase = phase;
            progress.message = message;
            return progress_callback(progress);
        };
        context.cancellation_requested = [&]() {
            if (!progress_callback) {
                return false;
            }
            ++cancellation_probe_counter;
            // more frequent progress updates during sample indexing so the UI shows activity
            const auto batch = (current_phase == "indexing_samples") ? 4 : 32;
            if (cancellation_probe_counter % batch != 0) {
                return false;
            }
            return !emit_progress(result.projects_checked, current_phase, current_path);
        };
        if (!emit_progress(0, "refreshing_health")) {
            result.cancelled = true;
            return result;
        }
        if (context.enable_filename_search) {
            context.wanted_sample_names = sample_names_for_projects(project_ids);
            context.enable_filename_search = !context.wanted_sample_names.empty();
        }
        if (context.enable_filename_search) {
            current_phase = "indexing_samples";
            current_path = context.sample_search_roots.front();
            if (!emit_progress(0, current_phase, current_path, "Indexing configured sample search folders")) {
                result.cancelled = true;
                return result;
            }
            build_sample_index(context);
            if (context.sample_index_cancelled) {
                result.cancelled = true;
                emit_progress(0, "cancelled", current_path);
                return result;
            }
        }
        std::size_t seen = 0;
        for (const auto project_id : project_ids) {
            const auto entry = load_health_entry(project_id);
            if (!entry) {
                ++seen;
                if (!emit_progress(seen, "refreshing_health")) {
                    result.cancelled = true;
                    break;
                }
                continue;
            }
            current_path = path_from_text(entry->project.path);
            current_phase = "checking_health";
            if (!emit_progress(seen, "checking_health", current_path)) {
                result.cancelled = true;
                break;
            }
            cancellation_probe_counter = 0;
            const auto health = build_health(*entry, &context);
            if (health.cancelled) {
                result.cancelled = true;
                break;
            }
            exec("BEGIN IMMEDIATE;");
            try {
                replace_health(project_id, health);
                exec("COMMIT;");
            } catch (...) {
                exec("ROLLBACK;");
                throw;
            }
            append_refresh_result(result, health);
            ++seen;
            if (!emit_progress(seen, "refreshing_health", current_path)) {
                result.cancelled = true;
                break;
            }
        }
        emit_progress(seen, result.cancelled ? "cancelled" : "complete");
        return result;
    }

    struct FilterSql {
        std::string sql;
        std::vector<BoundParam> params;
    };

    FilterSql build_filters(const CatalogQueryOptions& options) const {
        FilterSql result;
        auto add = [&](const std::string& sql) {
            result.sql += "\nAND " + sql;
        };
        for (const auto& token : search_tokens(options.search)) {
            const auto like = like_text(token);
            add(R"SQL((
    projects.group_name LIKE ?
    OR projects.file_name LIKE ?
    OR projects.folder LIKE ?
    OR projects.title LIKE ?
    OR projects.comments LIKE ?
    OR projects.key_signature LIKE ?
    OR EXISTS (
        SELECT 1
        FROM project_plugins pp_search
        WHERE pp_search.project_id = projects.id
          AND (pp_search.plugin_name LIKE ? OR pp_search.vendor LIKE ? OR pp_search.plugin_path LIKE ?)
    )
    OR EXISTS (
        SELECT 1
        FROM project_samples ps_search
        WHERE ps_search.project_id = projects.id
          AND ps_search.sample_path LIKE ?
    )
    OR EXISTS (
        SELECT 1
        FROM project_time_signatures ts_search
        WHERE ts_search.project_id = projects.id
          AND ts_search.signature LIKE ?
    )
    OR EXISTS (
        SELECT 1
        FROM project_user_state tag_search
        WHERE tag_search.group_key = projects.group_key
          AND tag_search.tags LIKE ?
    )
))SQL");
            for (int index = 0; index < 12; ++index) {
                result.params.push_back(BoundParam::text_value(like));
            }
        }
        for (const auto& token : search_tokens(options.plugin)) {
            add(R"SQL(EXISTS (
    SELECT 1
    FROM project_plugins pp_filter
    WHERE pp_filter.project_id = projects.id
      AND pp_filter.plugin_name LIKE ? COLLATE NOCASE
))SQL");
            result.params.push_back(BoundParam::text_value(like_text(token)));
        }
        for (const auto& token : search_tokens(options.vendor)) {
            add(R"SQL(EXISTS (
    SELECT 1
    FROM project_plugins vendor_filter
    WHERE vendor_filter.project_id = projects.id
      AND vendor_filter.vendor LIKE ? COLLATE NOCASE
))SQL");
            result.params.push_back(BoundParam::text_value(like_text(token)));
        }
        for (const auto& token : search_tokens(options.key_signature)) {
            add("projects.key_signature LIKE ? COLLATE NOCASE");
            result.params.push_back(BoundParam::text_value(like_text(token)));
        }
        const auto time_signature_tokens = search_tokens(options.time_signature);
        if (!time_signature_tokens.empty()) {
            add(R"SQL(EXISTS (
    SELECT 1
    FROM project_time_signatures ts_filter
    WHERE ts_filter.project_id = projects.id)SQL");
            for (const auto& token : time_signature_tokens) {
                result.sql += "\n      AND ts_filter.signature LIKE ? COLLATE NOCASE";
                result.params.push_back(BoundParam::text_value(like_text(token)));
            }
            result.sql += "\n)";
        }
        if (const auto tag = normalize_tags(options.tag); !tag.empty()) {
            // exact match, mix shouldnt hit mixdown
            add(R"SQL(EXISTS (
    SELECT 1
    FROM project_user_state tag_filter
    WHERE tag_filter.group_key = projects.group_key
      AND instr(',' || lower(replace(tag_filter.tags, ', ', ',')) || ',', ',' || lower(?) || ',') > 0
))SQL");
            result.params.push_back(BoundParam::text_value(tag));
        }
        if (options.fl_major) {
            add("CAST(COALESCE(projects.fl_version, '0') AS INTEGER) = ?");
            result.params.push_back(BoundParam::int_value(*options.fl_major));
        }
        if (options.year) {
            add("strftime('%Y', COALESCE(projects.created_on, projects.modified, projects.created_fs)) = ?");
            result.params.push_back(BoundParam::text_value(std::to_string(*options.year)));
        }
        if (options.tempo_min) {
            add("projects.tempo_bpm >= ?");
            result.params.push_back(BoundParam::double_value(*options.tempo_min));
        }
        if (options.tempo_max) {
            add("projects.tempo_bpm <= ?");
            result.params.push_back(BoundParam::double_value(*options.tempo_max));
        }
        if (options.has_comments) {
            add("TRIM(COALESCE(projects.comments, '')) <> ''");
        }
        if (options.has_missing_samples) {
            add(R"SQL(EXISTS (
    SELECT 1
    FROM project_health health_filter
    WHERE health_filter.project_id = projects.id
      AND (
          health_filter.missing_sample_count > 0
          OR health_filter.unresolved_sample_count > 0
          OR health_filter.deferred_sample_count > 0
          OR health_filter.missing_plugin_path_count > 0
          OR health_filter.unresolved_plugin_path_count > 0
          OR health_filter.deferred_plugin_path_count > 0
      )
))SQL");
        }
        if (options.hide_ignored) {
            add(R"SQL(NOT EXISTS (
    SELECT 1
    FROM project_user_state state_filter
    WHERE state_filter.group_key = projects.group_key
      AND state_filter.ignored = 1
))SQL");
        }
        if (options.favorite_only) {
            add(R"SQL(EXISTS (
    SELECT 1
    FROM project_user_state favorite_filter
    WHERE favorite_filter.group_key = projects.group_key
      AND favorite_filter.favorite = 1
))SQL");
        }
        if (options.ignored_only) {
            add(R"SQL(EXISTS (
    SELECT 1
    FROM project_user_state ignored_filter
    WHERE ignored_filter.group_key = projects.group_key
      AND ignored_filter.ignored = 1
))SQL");
        }
        if (options.has_midi) {
            add(R"SQL(EXISTS (
    SELECT 1
    FROM project_midi_patterns midi_filter
    WHERE midi_filter.project_id = projects.id
))SQL");
        }
        return result;
    }

    std::string sort_order(const CatalogQueryOptions& options) const {
        std::string column = "datetime(COALESCE(ranked.modified, '1970-01-01'))";
        if (options.sort == "project") {
            column = "ranked.group_name COLLATE NOCASE";
        } else if (options.sort == "latest_file") {
            column = "ranked.file_name COLLATE NOCASE";
        } else if (options.sort == "files") {
            column = "COALESCE(ranked.file_count, 0)";
        } else if (options.sort == "variants") {
            column = "COALESCE(ranked.distinct_hash_count, 0)";
        } else if (options.sort == "fl_version") {
            column = "COALESCE(ranked.fl_version, '') COLLATE NOCASE";
        } else if (options.sort == "channels") {
            column = "COALESCE(ranked.channel_count, -1)";
        } else if (options.sort == "ppq") {
            column = "COALESCE(ranked.ppq, -1)";
        } else if (options.sort == "tempo") {
            column = "COALESCE(ranked.tempo_bpm, -1)";
        } else if (options.sort == "time_spent") {
            column = "COALESCE(ranked.time_spent_seconds, -1)";
        } else if (options.sort == "samples") {
            column = "COALESCE(ranked.sample_count, 0)";
        } else if (options.sort == "plugins") {
            column = "COALESCE(ranked.plugin_count, 0)";
        } else if (options.sort == "size") {
            column = "COALESCE(ranked.size, 0)";
        } else if (options.sort == "tags") {
            column = "COALESCE(project_user_state.tags, '') COLLATE NOCASE";
        } else if (options.sort == "favorite") {
            column = "COALESCE(project_user_state.favorite, 0)";
        } else if (options.sort == "ignored") {
            column = "COALESCE(project_user_state.ignored, 0)";
        } else if (options.sort == "midi") {
            column = "(SELECT COUNT(*) FROM project_midi_patterns sort_midi WHERE sort_midi.project_id = ranked.id)";
        } else if (options.sort == "health") {
            column = R"SQL(
COALESCE(project_health.missing_sample_count, 0) + COALESCE(project_health.missing_plugin_path_count, 0)
  + COALESCE(project_health.unresolved_sample_count, 0) + COALESCE(project_health.unresolved_plugin_path_count, 0)
  + COALESCE(project_health.deferred_sample_count, 0) + COALESCE(project_health.deferred_plugin_path_count, 0))SQL";
        }
        return column + (options.descending ? " DESC" : " ASC") + ", ranked.group_name COLLATE NOCASE ASC";
    }

    std::size_t count_groups(const CatalogQueryOptions& options) {
        const auto filters = build_filters(options);
        Statement statement(*this, "SELECT COUNT(DISTINCT projects.group_key) FROM projects WHERE projects.parse_error IS NULL " + filters.sql);
        statement.bind_params(filters.params);
        if (statement.step_row()) {
            return statement.column_size(0);
        }
        return 0;
    }

    GroupRow read_group_row(Statement& statement) {
        GroupRow row;
        row.project_id = statement.column_int64(0);
        row.path = statement.column_text(1);
        row.folder = statement.column_text(2);
        row.file_name = statement.column_text(3);
        row.group_key = statement.column_text(4);
        row.group_name = statement.column_text(5);
        row.modified = statement.column_text(6);
        row.created_on = statement.column_text(7);
        row.fl_version = statement.column_text(8);
        row.tempo_bpm = statement.column_optional_double(9);
        row.key_signature = statement.column_text(10);
        row.time_signature_summary = statement.column_text(11);
        row.time_spent_seconds = statement.column_optional_double(12);
        row.channel_count = static_cast<std::uint16_t>(std::max<long long>(0, statement.column_int64(13)));
        row.ppq = static_cast<std::uint16_t>(std::max<long long>(0, statement.column_int64(14)));
        row.sample_count = statement.column_size(15);
        row.plugin_count = statement.column_size(16);
        row.file_count = statement.column_size(17);
        row.distinct_hash_count = statement.column_size(18);
        row.size = static_cast<std::uintmax_t>(std::max<long long>(0, statement.column_int64(19)));
        row.health.checked_at = statement.column_text(20);
        row.health.checked_sample_count = statement.column_size(21);
        row.health.missing_sample_count = statement.column_size(22);
        row.health.unresolved_sample_count = statement.column_size(23);
        row.health.deferred_sample_count = statement.column_size(24);
        row.health.checked_plugin_path_count = statement.column_size(25);
        row.health.missing_plugin_path_count = statement.column_size(26);
        row.health.unresolved_plugin_path_count = statement.column_size(27);
        row.health.deferred_plugin_path_count = statement.column_size(28);
        row.user_state.group_key = row.group_key;
        row.user_state.favorite = statement.column_int64(29) != 0;
        row.user_state.ignored = statement.column_int64(30) != 0;
        row.user_state.tags = statement.column_text(31);
        row.user_state.notes = statement.column_text(32);
        row.user_state.updated_at = statement.column_text(33);
        return row;
    }

    GroupQueryResult query_groups(const CatalogQueryOptions& options) {
        GroupQueryResult result;
        const std::size_t page_size = demo::limit_projects(demo::requested_page_size(options.page_size, 50));
        const std::size_t offset = options.page * page_size;
        result.total_groups = demo::limit_projects(count_groups(options));
        result.page_count = std::max<std::size_t>(1, (result.total_groups + page_size - 1) / page_size);
        if (offset >= result.total_groups) {
            return result;
        }
        auto filters = build_filters(options);
        std::ostringstream sql;
        sql << R"SQL(
WITH filtered AS (
    SELECT
        projects.id, projects.path, projects.file_name, projects.folder, projects.size, projects.modified,
        projects.sha256, projects.group_key, projects.group_name, projects.created_on, projects.fl_version, projects.tempo_bpm, projects.key_signature, projects.time_signature_summary, projects.time_spent_seconds,
        projects.channel_count, projects.ppq, projects.plugin_count, projects.sample_count
    FROM projects
    WHERE projects.parse_error IS NULL
)SQL" << filters.sql << R"SQL(
),
group_stats AS (
    SELECT
        group_key,
        COUNT(*) AS file_count,
        COUNT(DISTINCT sha256) AS distinct_hash_count
    FROM filtered
    GROUP BY group_key
),
ranked AS (
    SELECT
        filtered.*,
        group_stats.file_count,
        group_stats.distinct_hash_count,
        ROW_NUMBER() OVER (
            PARTITION BY filtered.group_key
            ORDER BY datetime(COALESCE(filtered.modified, '1970-01-01')) DESC, filtered.size DESC
        ) AS rn
    FROM filtered
    JOIN group_stats ON group_stats.group_key = filtered.group_key
)
SELECT
    ranked.id,
    ranked.path,
    ranked.folder,
    ranked.file_name,
    ranked.group_key,
    ranked.group_name,
    ranked.modified,
    ranked.created_on,
    ranked.fl_version,
    ranked.tempo_bpm,
    ranked.key_signature,
    ranked.time_signature_summary,
    ranked.time_spent_seconds,
    ranked.channel_count,
    ranked.ppq,
    ranked.sample_count,
    ranked.plugin_count,
    ranked.file_count,
    ranked.distinct_hash_count,
    ranked.size,
    project_health.checked_at,
    COALESCE(project_health.checked_sample_count, 0),
    COALESCE(project_health.missing_sample_count, 0),
    COALESCE(project_health.unresolved_sample_count, 0),
    COALESCE(project_health.deferred_sample_count, 0),
    COALESCE(project_health.checked_plugin_path_count, 0),
    COALESCE(project_health.missing_plugin_path_count, 0),
    COALESCE(project_health.unresolved_plugin_path_count, 0),
    COALESCE(project_health.deferred_plugin_path_count, 0),
    COALESCE(project_user_state.favorite, 0),
    COALESCE(project_user_state.ignored, 0),
    COALESCE(project_user_state.tags, ''),
    COALESCE(project_user_state.notes, ''),
    COALESCE(project_user_state.updated_at, '')
FROM ranked
LEFT JOIN project_health ON project_health.project_id = ranked.id
LEFT JOIN project_user_state ON project_user_state.group_key = ranked.group_key
WHERE rn = 1
ORDER BY )SQL" << sort_order(options) << "\nLIMIT ? OFFSET ?";
        filters.params.push_back(BoundParam::int_value(static_cast<long long>(page_size)));
        filters.params.push_back(BoundParam::int_value(static_cast<long long>(offset)));
        Statement statement(*this, sql.str());
        statement.bind_params(filters.params);
        while (statement.step_row()) {
            result.rows.push_back(read_group_row(statement));
        }
        return result;
    }

    std::string representative_ranked_select() const {
        return R"SQL(
SELECT
    projects.id,
    projects.group_key,
    projects.size,
    projects.modified,
    projects.created_fs,
    projects.created_on,
    projects.fl_version,
    projects.tempo_bpm,
    projects.key_signature,
    projects.sample_count,
    projects.plugin_count,
    projects.time_spent_seconds,
    ROW_NUMBER() OVER (
        PARTITION BY projects.group_key
        ORDER BY datetime(COALESCE(projects.modified, '1970-01-01')) DESC, projects.size DESC
    ) AS rn
FROM projects
WHERE projects.parse_error IS NULL
)SQL";
    }

    std::string representative_cte() const {
        return std::string("\nWITH ranked AS (\n") + representative_ranked_select() + "\n)\n";
    }

    void rebuild_analytics_ranked_table() {
        exec("DROP TABLE IF EXISTS temp.analytics_ranked");
        exec(std::string("CREATE TEMP TABLE analytics_ranked AS\n") + representative_ranked_select());
        exec("CREATE INDEX temp.idx_analytics_ranked_rn_id ON analytics_ranked(rn, id)");
        exec("CREATE INDEX temp.idx_analytics_ranked_rn_group ON analytics_ranked(rn, group_key)");
    }

    std::vector<UsageRecord> load_usage_records(const std::string& sql, std::size_t limit) {
        Statement statement(*this, sql);
        statement.bind_size(1, std::max<std::size_t>(1, limit));
        std::vector<UsageRecord> records;
        records.reserve(std::max<std::size_t>(1, limit));
        while (statement.step_row()) {
            UsageRecord record;
            record.name = statement.column_text(0);
            record.count = statement.column_size(1);
            records.push_back(std::move(record));
        }
        return records;
    }

    std::vector<IntegerUsageRecord> load_integer_usage_records(const std::string& sql, std::size_t limit) {
        Statement statement(*this, sql);
        statement.bind_size(1, std::max<std::size_t>(1, limit));
        std::vector<IntegerUsageRecord> records;
        records.reserve(std::max<std::size_t>(1, limit));
        while (statement.step_row()) {
            IntegerUsageRecord record;
            record.value = static_cast<int>(statement.column_int64(0));
            record.count = statement.column_size(1);
            records.push_back(std::move(record));
        }
        return records;
    }

    CatalogStats load_stats() {
        CatalogStats stats;
        {
            Statement statement(*this, R"SQL(
SELECT
    COUNT(*) AS files,
    COALESCE(SUM(size), 0) AS physical_size,
    COUNT(DISTINCT group_key) AS groups
FROM projects
WHERE parse_error IS NULL
)SQL");
            if (statement.step_row()) {
                stats.files = statement.column_size(0);
                stats.physical_size = static_cast<std::uintmax_t>(std::max<long long>(0, statement.column_int64(1)));
                stats.groups = statement.column_size(2);
                stats.variant_files = stats.files > stats.groups ? stats.files - stats.groups : 0;
            }
        }
        {
            Statement statement(*this, R"SQL(
SELECT COUNT(*)
FROM (
    SELECT group_key
    FROM projects
    WHERE parse_error IS NULL
    GROUP BY group_key
    HAVING COUNT(*) > 1
)
)SQL");
            if (statement.step_row()) {
                stats.duplicates = statement.column_size(0);
            }
        }
        {
            Statement statement(*this, R"SQL(
SELECT COALESCE(SUM(file_count - 1), 0)
FROM (
    SELECT sha256, COUNT(*) AS file_count
    FROM projects
    WHERE parse_error IS NULL AND TRIM(COALESCE(sha256, '')) <> ''
    GROUP BY sha256
    HAVING COUNT(*) > 1
)
)SQL");
            if (statement.step_row()) {
                stats.exact_duplicate_files = statement.column_size(0);
            }
        }
        {
            Statement statement(*this, representative_cte() + R"SQL(
SELECT
    COALESCE(SUM(sample_count), 0),
    COALESCE(SUM(plugin_count), 0),
    COALESCE(SUM(size), 0),
    COALESCE(SUM(time_spent_seconds), 0),
    COUNT(DISTINCT NULLIF(fl_version, '')),
    COUNT(NULLIF(COALESCE(time_spent_seconds, 0), 0)),
    COALESCE(AVG(NULLIF(time_spent_seconds, 0)), 0),
    COALESCE(MAX(time_spent_seconds), 0)
FROM ranked
WHERE rn = 1
)SQL");
            if (statement.step_row()) {
                stats.sample_refs = statement.column_size(0);
                stats.plugin_instances = statement.column_size(1);
                stats.canonical_size = static_cast<std::uintmax_t>(std::max<long long>(0, statement.column_int64(2)));
                stats.canonical_time_seconds = statement.column_optional_double(3).value_or(0.0);
                stats.versions = statement.column_size(4);
                stats.timed_projects = statement.column_size(5);
                stats.avg_time_seconds = statement.column_optional_double(6).value_or(0.0);
                stats.max_time_seconds = statement.column_optional_double(7).value_or(0.0);
            }
        }
        {
            Statement statement(*this, representative_cte() + R"SQL(
SELECT COUNT(DISTINCT project_samples.sample_path)
FROM ranked
JOIN project_samples ON project_samples.project_id = ranked.id
WHERE rn = 1
)SQL");
            if (statement.step_row()) {
                stats.samples = statement.column_size(0);
            }
        }
        {
            Statement statement(*this, representative_cte() + R"SQL(
SELECT
    COUNT(DISTINCT NULLIF(project_plugins.plugin_name, '')),
    COUNT(DISTINCT NULLIF(project_plugins.plugin_path, ''))
FROM ranked
JOIN project_plugins ON project_plugins.project_id = ranked.id
WHERE rn = 1
)SQL");
            if (statement.step_row()) {
                stats.plugin_names = statement.column_size(0);
                stats.plugin_paths = statement.column_size(1);
            }
        }
        {
            Statement statement(*this, representative_cte() + R"SQL(
SELECT
    COUNT(project_midi_patterns.id),
    COUNT(DISTINCT ranked.group_key),
    COALESCE(SUM(project_midi_patterns.note_count), 0)
FROM ranked
JOIN project_midi_patterns ON project_midi_patterns.project_id = ranked.id
WHERE rn = 1
)SQL");
            if (statement.step_row()) {
                stats.midi_patterns = statement.column_size(0);
                stats.midi_projects = statement.column_size(1);
                stats.midi_notes = statement.column_size(2);
            }
        }
        {
            Statement statement(*this, "SELECT COUNT(*) FROM scan_errors");
            if (statement.step_row()) {
                stats.errors = statement.column_size(0);
            }
        }
        if (stats.groups) {
            stats.avg_plugins = static_cast<double>(stats.plugin_instances) / static_cast<double>(stats.groups);
            stats.avg_samples = static_cast<double>(stats.sample_refs) / static_cast<double>(stats.groups);
        }
        return stats;
    }

    CatalogLookups load_lookups(std::size_t limit) {
        CatalogLookups lookups;
        const auto cte = representative_cte();
        lookups.plugins = load_usage_records(cte + R"SQL(
SELECT TRIM(project_plugins.plugin_name), COUNT(DISTINCT ranked.group_key)
FROM ranked
JOIN project_plugins ON project_plugins.project_id = ranked.id
WHERE rn = 1 AND TRIM(COALESCE(project_plugins.plugin_name, '')) <> ''
GROUP BY TRIM(project_plugins.plugin_name)
ORDER BY COUNT(DISTINCT ranked.group_key) DESC, lower(TRIM(project_plugins.plugin_name)) ASC
LIMIT ?
)SQL", limit);
        lookups.vendors = load_usage_records(cte + R"SQL(
SELECT TRIM(project_plugins.vendor), COUNT(DISTINCT ranked.group_key)
FROM ranked
JOIN project_plugins ON project_plugins.project_id = ranked.id
WHERE rn = 1 AND TRIM(COALESCE(project_plugins.vendor, '')) <> ''
GROUP BY TRIM(project_plugins.vendor)
ORDER BY COUNT(DISTINCT ranked.group_key) DESC, lower(TRIM(project_plugins.vendor)) ASC
LIMIT ?
)SQL", limit);
        lookups.samples = load_usage_records(cte + R"SQL(
SELECT project_samples.sample_path, COUNT(DISTINCT ranked.group_key)
FROM ranked
JOIN project_samples ON project_samples.project_id = ranked.id
WHERE rn = 1 AND TRIM(COALESCE(project_samples.sample_path, '')) <> ''
GROUP BY project_samples.sample_path
ORDER BY COUNT(DISTINCT ranked.group_key) DESC, lower(project_samples.sample_path) ASC
LIMIT ?
)SQL", limit);
        lookups.versions = load_usage_records(cte + R"SQL(
SELECT COALESCE(NULLIF(fl_version, ''), 'Unknown'), COUNT(*)
FROM ranked
WHERE rn = 1
GROUP BY COALESCE(NULLIF(fl_version, ''), 'Unknown')
ORDER BY COUNT(*) DESC, COALESCE(NULLIF(fl_version, ''), 'Unknown') ASC
LIMIT ?
)SQL", limit);
        lookups.keys = load_usage_records(cte + R"SQL(
SELECT TRIM(key_signature), COUNT(*)
FROM ranked
WHERE rn = 1 AND TRIM(COALESCE(key_signature, '')) <> ''
GROUP BY TRIM(key_signature)
ORDER BY COUNT(*) DESC, lower(TRIM(key_signature)) ASC
LIMIT ?
)SQL", limit);
        lookups.time_signatures = load_usage_records(cte + R"SQL(
SELECT project_time_signatures.signature, COUNT(DISTINCT ranked.group_key)
FROM ranked
JOIN project_time_signatures ON project_time_signatures.project_id = ranked.id
WHERE rn = 1 AND TRIM(COALESCE(project_time_signatures.signature, '')) <> ''
GROUP BY project_time_signatures.signature
ORDER BY COUNT(DISTINCT ranked.group_key) DESC, project_time_signatures.signature COLLATE NOCASE ASC
LIMIT ?
)SQL", limit);
        lookups.tags = load_usage_records(R"SQL(
WITH RECURSIVE tag_parts(group_key, tag, rest) AS (
    SELECT group_key, '', COALESCE(tags, '') || ','
    FROM project_user_state
    UNION ALL
    SELECT group_key, TRIM(substr(rest, 1, instr(rest, ',') - 1)), substr(rest, instr(rest, ',') + 1)
    FROM tag_parts
    WHERE rest <> ''
)
SELECT tag, COUNT(DISTINCT group_key)
FROM tag_parts
WHERE tag <> ''
GROUP BY tag COLLATE NOCASE
ORDER BY COUNT(DISTINCT group_key) DESC, tag COLLATE NOCASE ASC
LIMIT ?
)SQL", limit);
        lookups.fl_majors = load_integer_usage_records(cte + R"SQL(
SELECT CAST(COALESCE(fl_version, '0') AS INTEGER), COUNT(*)
FROM ranked
WHERE rn = 1 AND CAST(COALESCE(fl_version, '0') AS INTEGER) > 0
GROUP BY CAST(COALESCE(fl_version, '0') AS INTEGER)
ORDER BY CAST(COALESCE(fl_version, '0') AS INTEGER) DESC
LIMIT ?
)SQL", limit);
        lookups.years = load_integer_usage_records(cte + R"SQL(
SELECT CAST(strftime('%Y', COALESCE(created_on, modified, created_fs)) AS INTEGER), COUNT(*)
FROM ranked
WHERE rn = 1 AND strftime('%Y', COALESCE(created_on, modified, created_fs)) IS NOT NULL
GROUP BY CAST(strftime('%Y', COALESCE(created_on, modified, created_fs)) AS INTEGER)
ORDER BY CAST(strftime('%Y', COALESCE(created_on, modified, created_fs)) AS INTEGER) DESC
LIMIT ?
)SQL", limit);
        return lookups;
    }

    HealthSummary load_health_summary() {
        HealthSummary summary;
        {
            Statement statement(*this, "SELECT COUNT(*) FROM projects WHERE parse_error IS NULL");
            if (statement.step_row()) {
                summary.projects = statement.column_size(0);
            }
        }
        {
            Statement statement(*this, R"SQL(
SELECT
    COUNT(*),
    COALESCE(SUM(checked_sample_count), 0),
    COALESCE(SUM(missing_sample_count), 0),
    COALESCE(SUM(unresolved_sample_count), 0),
    COALESCE(SUM(deferred_sample_count), 0),
    COALESCE(SUM(checked_plugin_path_count), 0),
    COALESCE(SUM(missing_plugin_path_count), 0),
    COALESCE(SUM(unresolved_plugin_path_count), 0),
    COALESCE(SUM(deferred_plugin_path_count), 0),
    COALESCE(MAX(checked_at), '')
FROM project_health
)SQL");
            if (statement.step_row()) {
                summary.checked = statement.column_size(0);
                summary.checked_samples = statement.column_size(1);
                summary.missing_samples = statement.column_size(2);
                summary.unresolved_samples = statement.column_size(3);
                summary.deferred_samples = statement.column_size(4);
                summary.checked_plugin_paths = statement.column_size(5);
                summary.missing_plugin_paths = statement.column_size(6);
                summary.unresolved_plugin_paths = statement.column_size(7);
                summary.deferred_plugin_paths = statement.column_size(8);
                summary.checked_at = statement.column_text(9);
            }
        }
        return summary;
    }

    CatalogAnalytics load_analytics(std::size_t limit, double tempo_bucket_size) {
        CatalogAnalytics analytics;
        const auto safe_limit = std::max<std::size_t>(1, limit);
        const auto bucket_size = tempo_bucket_size > 0.0 ? tempo_bucket_size : 5.0;
        rebuild_analytics_ranked_table();
        struct TempAnalyticsCleanup {
            Impl* impl = nullptr;
            ~TempAnalyticsCleanup() {
                try {
                    if (impl) {
                        impl->exec("DROP TABLE IF EXISTS temp.analytics_ranked");
                    }
                } catch (...) {
                }
            }
        } cleanup{this};

        analytics.plugins = load_usage_records(R"SQL(
SELECT TRIM(project_plugins.plugin_name), COUNT(DISTINCT ranked.group_key)
FROM analytics_ranked AS ranked
JOIN project_plugins ON project_plugins.project_id = ranked.id
WHERE rn = 1 AND TRIM(COALESCE(project_plugins.plugin_name, '')) <> ''
GROUP BY TRIM(project_plugins.plugin_name)
ORDER BY COUNT(DISTINCT ranked.group_key) DESC, lower(TRIM(project_plugins.plugin_name)) ASC
LIMIT ?
)SQL", safe_limit);
        analytics.vendors = load_usage_records(R"SQL(
SELECT TRIM(project_plugins.vendor), COUNT(DISTINCT ranked.group_key)
FROM analytics_ranked AS ranked
JOIN project_plugins ON project_plugins.project_id = ranked.id
WHERE rn = 1 AND TRIM(COALESCE(project_plugins.vendor, '')) <> ''
GROUP BY TRIM(project_plugins.vendor)
ORDER BY COUNT(DISTINCT ranked.group_key) DESC, lower(TRIM(project_plugins.vendor)) ASC
LIMIT ?
)SQL", safe_limit);
        analytics.samples = load_usage_records(R"SQL(
SELECT project_samples.sample_path, COUNT(DISTINCT ranked.group_key)
FROM analytics_ranked AS ranked
JOIN project_samples ON project_samples.project_id = ranked.id
WHERE rn = 1 AND TRIM(COALESCE(project_samples.sample_path, '')) <> ''
GROUP BY project_samples.sample_path
ORDER BY COUNT(DISTINCT ranked.group_key) DESC, lower(project_samples.sample_path) ASC
LIMIT ?
)SQL", safe_limit);
        analytics.versions = load_usage_records(R"SQL(
SELECT COALESCE(NULLIF(fl_version, ''), 'Unknown'), COUNT(*)
FROM analytics_ranked AS ranked
WHERE rn = 1
GROUP BY COALESCE(NULLIF(fl_version, ''), 'Unknown')
ORDER BY COUNT(*) DESC, COALESCE(NULLIF(fl_version, ''), 'Unknown') ASC
LIMIT ?
)SQL", safe_limit);
        analytics.yearly_activity = load_integer_usage_records(R"SQL(
SELECT year, count
FROM (
    SELECT
        CAST(strftime('%Y', COALESCE(created_on, modified, created_fs)) AS INTEGER) AS year,
        COUNT(*) AS count
    FROM analytics_ranked AS ranked
    WHERE rn = 1 AND strftime('%Y', COALESCE(created_on, modified, created_fs)) IS NOT NULL
    GROUP BY year
    ORDER BY year DESC
    LIMIT ?
)
ORDER BY year ASC
)SQL", safe_limit);
        analytics.time_projects = load_usage_records(R"SQL(
SELECT COALESCE(NULLIF(projects.group_name, ''), ranked.group_key), CAST(COALESCE(ranked.time_spent_seconds, 0) AS INTEGER)
FROM analytics_ranked AS ranked
JOIN projects ON projects.id = ranked.id
WHERE rn = 1 AND COALESCE(ranked.time_spent_seconds, 0) > 0
ORDER BY ranked.time_spent_seconds DESC, projects.group_name COLLATE NOCASE ASC
LIMIT ?
)SQL", safe_limit);
        analytics.time_years = load_usage_records(R"SQL(
SELECT CAST(year AS TEXT), CAST(total_seconds AS INTEGER)
FROM (
    SELECT
        CAST(strftime('%Y', COALESCE(created_on, modified, created_fs)) AS INTEGER) AS year,
        COALESCE(SUM(time_spent_seconds), 0) AS total_seconds
    FROM analytics_ranked AS ranked
    WHERE rn = 1
      AND COALESCE(time_spent_seconds, 0) > 0
      AND strftime('%Y', COALESCE(created_on, modified, created_fs)) IS NOT NULL
    GROUP BY year
    ORDER BY year DESC
    LIMIT ?
)
ORDER BY year ASC
)SQL", safe_limit);
        {
            Statement statement(*this, R"SQL(
SELECT start_bpm, start_bpm + ?, count
FROM (
    SELECT
        CAST(tempo_bpm / ? AS INTEGER) * ? AS start_bpm,
        COUNT(*) AS count
    FROM analytics_ranked AS ranked
    WHERE rn = 1 AND tempo_bpm IS NOT NULL
    GROUP BY start_bpm
    ORDER BY start_bpm ASC
)
LIMIT ?
)SQL");
            statement.bind_double(1, bucket_size);
            statement.bind_double(2, bucket_size);
            statement.bind_double(3, bucket_size);
            statement.bind_size(4, safe_limit);
            while (statement.step_row()) {
                DoubleBucketRecord record;
                record.start = statement.column_optional_double(0).value_or(0.0);
                record.end = statement.column_optional_double(1).value_or(record.start + bucket_size);
                record.count = statement.column_size(2);
                analytics.tempo_histogram.push_back(std::move(record));
            }
        }
        analytics.health = load_health_summary();
        return analytics;
    }

    FilterSql build_sample_filters(const SampleQueryOptions& options) const {
        FilterSql result;
        result.sql = "projects.parse_error IS NULL AND TRIM(COALESCE(project_samples.sample_path, '')) <> ''";
        for (const auto& token : search_tokens(options.search)) {
            const auto like = like_text(token);
            result.sql += R"SQL( AND (
    project_samples.sample_path LIKE ?
    OR projects.group_name LIKE ?
    OR projects.file_name LIKE ?
    OR EXISTS (
        SELECT 1
        FROM project_sample_keys sample_key_search INDEXED BY idx_project_sample_keys_project_sample
        WHERE sample_key_search.project_id = project_samples.project_id
          AND lower(trim(sample_key_search.sample_path)) = lower(trim(project_samples.sample_path))
          AND sample_key_search.key_signature LIKE ?
    )
))SQL";
            for (int index = 0; index < 4; ++index) {
                result.params.push_back(BoundParam::text_value(like));
            }
        }
        if (!options.extension.empty()) {
            auto extension = lower_text(options.extension);
            if (extension == "unknown") {
                result.sql += " AND project_samples.sample_path NOT LIKE '%.%'";
            } else {
                if (!extension.empty() && extension.front() != '.') {
                    extension.insert(extension.begin(), '.');
                }
                result.sql += " AND lower(project_samples.sample_path) LIKE ?";
                result.params.push_back(BoundParam::text_value("%" + extension));
            }
        }
        for (const auto& token : search_tokens(options.key_signature)) {
            result.sql += R"SQL( AND EXISTS (
    SELECT 1
    FROM project_sample_keys sample_key_filter
    WHERE sample_key_filter.project_id = project_samples.project_id
      AND lower(trim(sample_key_filter.sample_path)) = lower(trim(project_samples.sample_path))
      AND sample_key_filter.key_signature LIKE ? COLLATE NOCASE
))SQL";
            result.params.push_back(BoundParam::text_value(like_text(token)));
        }
        if (options.tempo_min) {
            result.sql += " AND project_samples.tempo_max_bpm >= ?";
            result.params.push_back(BoundParam::double_value(*options.tempo_min));
        }
        if (options.tempo_max) {
            result.sql += " AND project_samples.tempo_min_bpm <= ?";
            result.params.push_back(BoundParam::double_value(*options.tempo_max));
        }
        return result;
    }

    FilterSql build_sample_group_query(const SampleQueryOptions& options) const {
        auto filters = build_sample_filters(options);
        std::vector<std::string> outer_filters;
        if (options.min_projects) {
            outer_filters.push_back("refs.project_families >= ?");
            filters.params.push_back(BoundParam::int_value(static_cast<long long>(*options.min_projects)));
        }
        if (options.status == "found") {
            outer_filters.push_back("COALESCE(health.found_count, 0) > 0");
        } else if (options.status == "missing") {
            outer_filters.push_back("COALESCE(health.found_count, 0) = 0 AND COALESCE(health.missing_count, 0) > 0");
        } else if (options.status == "unresolved") {
            outer_filters.push_back("COALESCE(health.found_count, 0) = 0 AND COALESCE(health.missing_count, 0) = 0 AND COALESCE(health.unresolved_count, 0) > 0");
        } else if (options.status == "unchecked") {
            outer_filters.push_back("COALESCE(health.found_count, 0) = 0 AND COALESCE(health.missing_count, 0) = 0 AND COALESCE(health.unresolved_count, 0) = 0");
        }

        std::ostringstream sql;
        sql << R"SQL(
WITH refs AS (
    SELECT
        lower(trim(project_samples.sample_path)) AS sample_key,
        MIN(project_samples.sample_path) AS sample_path,
        COUNT(*) AS reference_count,
        COUNT(DISTINCT projects.id) AS project_files,
        COUNT(DISTINCT projects.group_key) AS project_families,
        MAX(datetime(COALESCE(projects.modified, '1970-01-01'))) AS latest_modified,
        MIN(project_samples.tempo_min_bpm) AS tempo_min_bpm,
        MAX(project_samples.tempo_max_bpm) AS tempo_max_bpm
    FROM project_samples
    JOIN projects ON projects.id = project_samples.project_id
    WHERE )SQL" << filters.sql << R"SQL(
    GROUP BY lower(trim(project_samples.sample_path))
),
keys AS (
    SELECT
        sample_key,
        GROUP_CONCAT(key_signature, ', ') AS key_signatures
    FROM (
        SELECT DISTINCT
            lower(trim(sample_path)) AS sample_key,
            key_signature
        FROM project_sample_keys
        WHERE TRIM(COALESCE(key_signature, '')) <> ''
    ) distinct_sample_keys
    GROUP BY sample_key
),
health AS (
    SELECT
        lower(trim(path)) AS sample_key,
        SUM(CASE WHEN status = 'found' THEN 1 ELSE 0 END) AS found_count,
        SUM(CASE WHEN status = 'missing' THEN 1 ELSE 0 END) AS missing_count,
        SUM(CASE WHEN status = 'unresolved' THEN 1 ELSE 0 END) AS unresolved_count,
        MAX(CASE WHEN status = 'found' THEN resolved_path ELSE '' END) AS resolved_path
    FROM project_health_items
    WHERE kind = 'sample'
    GROUP BY lower(trim(path))
)
SELECT
    refs.sample_key,
    refs.sample_path,
    refs.reference_count,
    refs.project_files,
    refs.project_families,
    refs.latest_modified,
    COALESCE(keys.key_signatures, '') AS key_signatures,
    refs.tempo_min_bpm,
    refs.tempo_max_bpm,
    COALESCE(health.found_count, 0) AS found_count,
    COALESCE(health.missing_count, 0) AS missing_count,
    COALESCE(health.unresolved_count, 0) AS unresolved_count,
    COALESCE(health.resolved_path, '') AS resolved_path
FROM refs
LEFT JOIN keys ON keys.sample_key = refs.sample_key
LEFT JOIN health ON health.sample_key = refs.sample_key
)SQL";
        if (!outer_filters.empty()) {
            sql << "WHERE ";
            for (std::size_t index = 0; index < outer_filters.size(); ++index) {
                if (index) {
                    sql << " AND ";
                }
                sql << outer_filters[index];
            }
            sql << "\n";
        }
        filters.sql = sql.str();
        return filters;
    }

    std::string sample_sort_order(const SampleQueryOptions& options) const {
        std::string column = "datetime(COALESCE(latest_modified, '1970-01-01'))";
        if (options.sort == "path") {
            column = "lower(sample_path)";
        } else if (options.sort == "references") {
            column = "reference_count";
        } else if (options.sort == "projects") {
            column = "project_families";
        } else if (options.sort == "files") {
            column = "project_files";
        } else if (options.sort == "key") {
            column = "lower(key_signatures)";
        } else if (options.sort == "status") {
            column = "CASE WHEN found_count > 0 THEN 0 WHEN missing_count > 0 THEN 1 WHEN unresolved_count > 0 THEN 2 ELSE 3 END";
        } else if (options.sort == "tempo") {
            column = "COALESCE(tempo_min_bpm, -1)";
        } else if (options.sort == "found") {
            column = "found_count";
        } else if (options.sort == "missing") {
            column = "missing_count";
        } else if (options.sort == "unverified") {
            column = "unresolved_count";
        } else if (options.sort == "resolved") {
            column = "lower(resolved_path)";
        }
        return column + (options.descending ? " DESC" : " ASC") + ", lower(sample_path) ASC";
    }

    SampleRow read_sample_row(Statement& statement) {
        SampleRow row;
        row.sample_key = statement.column_text(0);
        row.sample_path = statement.column_text(1);
        row.reference_count = statement.column_size(2);
        row.project_files = statement.column_size(3);
        row.project_families = statement.column_size(4);
        row.latest_modified = statement.column_text(5);
        row.key_signatures = statement.column_text(6);
        row.tempo_min_bpm = statement.column_optional_double(7);
        row.tempo_max_bpm = statement.column_optional_double(8);
        row.found_count = statement.column_size(9);
        row.missing_count = statement.column_size(10);
        row.unresolved_count = statement.column_size(11);
        row.resolved_path = statement.column_text(12);
        return row;
    }

    SampleLibraryStats load_sample_library_stats() {
        SampleLibraryStats stats;
        {
            Statement statement(*this, R"SQL(
SELECT
    COUNT(*),
    COUNT(DISTINCT lower(trim(project_samples.sample_path))),
    COUNT(DISTINCT projects.id),
    COUNT(DISTINCT projects.group_key)
FROM project_samples
JOIN projects ON projects.id = project_samples.project_id
WHERE projects.parse_error IS NULL
  AND TRIM(COALESCE(project_samples.sample_path, '')) <> ''
)SQL");
            if (statement.step_row()) {
                stats.references = statement.column_size(0);
                stats.samples = statement.column_size(1);
                stats.project_files = statement.column_size(2);
                stats.project_families = statement.column_size(3);
            }
        }
        {
            Statement statement(*this, R"SQL(
SELECT COUNT(DISTINCT lower(trim(path)))
FROM project_health_items
WHERE kind = 'sample' AND status = 'found'
)SQL");
            if (statement.step_row()) {
                stats.found = statement.column_size(0);
            }
        }
        return stats;
    }

    void hydrate_sample_rows_on_demand(std::vector<SampleRow>& rows, std::function<bool()> cancellation_requested = {}) {
        std::vector<SampleRow*> pending;
        pending.reserve(rows.size());

        HealthBuildContext context;
        context.check_filesystem = true;
        context.sample_search_roots = sample_search_roots;
        context.enable_filename_search = !context.sample_search_roots.empty();
        context.cancellation_requested = std::move(cancellation_requested);

        for (auto& row : rows) {
            if (context.cancellation_requested && context.cancellation_requested()) {
                return;
            }
            if (row.found_count > 0 || !row.resolved_path.empty() || trim_text(row.sample_path).empty()) {
                continue;
            }
            pending.push_back(&row);
            if (context.enable_filename_search) {
                const auto key = file_name_key(path_from_text(normalized_disk_path(row.sample_path)));
                if (!key.empty()) {
                    context.wanted_sample_names.insert(key);
                }
            }
        }
        if (pending.empty()) {
            return;
        }

        if (context.enable_filename_search) {
            context.enable_filename_search = !context.wanted_sample_names.empty();
            if (context.enable_filename_search) {
                // one page, one index build
                build_sample_index(context);
                if (context.sample_index_cancelled) {
                    return;
                }
            }
        }

        for (auto* row : pending) {
            if (context.cancellation_requested && context.cancellation_requested()) {
                return;
            }
            Statement statement(*this, R"SQL(
SELECT DISTINCT projects.id, projects.path
FROM project_samples
JOIN projects ON projects.id = project_samples.project_id
WHERE projects.parse_error IS NULL
  AND lower(trim(project_samples.sample_path)) = lower(trim(?))
ORDER BY datetime(COALESCE(projects.modified, '1970-01-01')) DESC, projects.size DESC
)SQL");
            statement.bind_text(1, row->sample_path);

            std::size_t found = 0;
            std::string resolved_path;
            while (statement.step_row()) {
                if (context.cancellation_requested && context.cancellation_requested()) {
                    return;
                }
                const auto resolution = resolve_disk_path(row->sample_path,
                                                          path_from_text(statement.column_text(1)),
                                                          ResolveKind::Sample,
                                                          &context);
                if (resolution.status != "found" || resolution.resolved_path.empty()) {
                    continue;
                }
                ++found;
                if (resolved_path.empty()) {
                    resolved_path = resolution.resolved_path;
                }
            }
            if (found == 0) {
                continue;
            }
            row->found_count = std::max(row->found_count, found);
            row->resolved_path = std::move(resolved_path);
        }
    }

    SampleQueryResult query_samples(const SampleQueryOptions& options) {
        SampleQueryResult result;
        const std::size_t page_size = demo::limit_samples(demo::requested_page_size(options.page_size, 50));
        const std::size_t offset = options.page * page_size;
        auto filters = build_sample_group_query(options);
        if (offset == 0) {
            filters.params.push_back(BoundParam::int_value(static_cast<long long>(page_size)));
            filters.params.push_back(BoundParam::int_value(0));
            Statement statement(*this,
                                "SELECT sample_page.*, COUNT(*) OVER() AS total_samples\nFROM ("
                                    + filters.sql
                                    + ") sample_page\nORDER BY "
                                    + sample_sort_order(options)
                                    + "\nLIMIT ? OFFSET ?");
            statement.bind_params(filters.params);
            while (statement.step_row()) {
                if (result.rows.empty()) {
                    result.total_samples = demo::limit_samples(statement.column_size(13));
                }
                result.rows.push_back(read_sample_row(statement));
            }
            result.page_count = std::max<std::size_t>(1, (result.total_samples + page_size - 1) / page_size);
            return result;
        }
        {
            Statement statement(*this, "SELECT COUNT(*) FROM (" + filters.sql + ")");
            statement.bind_params(filters.params);
            if (statement.step_row()) {
                result.total_samples = demo::limit_samples(statement.column_size(0));
            }
        }
        result.page_count = std::max<std::size_t>(1, (result.total_samples + page_size - 1) / page_size);
        if (offset >= result.total_samples) {
            return result;
        }
        filters.params.push_back(BoundParam::int_value(static_cast<long long>(page_size)));
        filters.params.push_back(BoundParam::int_value(static_cast<long long>(offset)));
        Statement statement(*this, filters.sql + "ORDER BY " + sample_sort_order(options) + "\nLIMIT ? OFFSET ?");
        statement.bind_params(filters.params);
        while (statement.step_row()) {
            result.rows.push_back(read_sample_row(statement));
        }
        return result;
    }

    struct PendingSampleAcousticFeature {
        std::string sample_key;
        std::filesystem::path path;
        std::optional<sample::AcousticDescriptor> descriptor;
    };

    std::filesystem::path sample_acoustic_path(const SampleRow& row) {
        const auto path_text = !row.resolved_path.empty() ? row.resolved_path : normalized_disk_path(row.sample_path);
        const auto path = path_from_text(path_text);
        if (path.empty() || !sample::can_analyze_audio(path) || !path_attributes_available(path)) {
            return {};
        }
        return path;
    }

    void store_sample_acoustic_feature(const PendingSampleAcousticFeature& feature) {
        std::error_code error;
        const auto size = std::filesystem::file_size(feature.path, error);
        Statement statement(*this, R"SQL(
INSERT INTO sample_features(sample_key, resolved_path, file_size, modified, feature_version, feature_blob, updated_at)
VALUES (?, ?, ?, ?, ?, ?, datetime('now'))
ON CONFLICT(sample_key) DO UPDATE SET
    resolved_path = excluded.resolved_path,
    file_size = excluded.file_size,
    modified = excluded.modified,
    feature_version = excluded.feature_version,
    feature_blob = excluded.feature_blob,
    updated_at = excluded.updated_at
)SQL");
        statement.bind_text(1, feature.sample_key);
        statement.bind_text(2, path_to_text(feature.path));
        statement.bind_int64(3, error ? 0 : static_cast<long long>(size));
        statement.bind_text(4, file_time_iso(feature.path));
        statement.bind_int64(5, sample::acoustic_feature_version);
        if (feature.descriptor) {
            statement.bind_blob(6, sample::encode_acoustic_descriptor(*feature.descriptor));
        } else {
            statement.bind_null(6);
        }
        statement.step_done();
    }

    std::optional<sample::AcousticDescriptor> analyze_sample_acoustic_feature(
        const SampleRow& row,
        std::vector<PendingSampleAcousticFeature>* pending = nullptr) {
        const auto path = sample_acoustic_path(row);
        auto descriptor = path.empty() ? std::optional<sample::AcousticDescriptor>{} : sample::analyze_audio_file(path);
        PendingSampleAcousticFeature feature{row.sample_key, path, descriptor};
        if (pending) {
            pending->push_back(std::move(feature));
        } else {
            store_sample_acoustic_feature(feature);
        }
        return descriptor;
    }

    std::unordered_map<std::string, sample::AcousticDescriptor> load_sample_acoustic_features(std::unordered_set<std::string>& unavailable) {
        std::unordered_map<std::string, sample::AcousticDescriptor> features;
        Statement statement(*this, R"SQL(
SELECT sample_key, feature_blob
FROM sample_features
        WHERE feature_version = ?
)SQL");
        statement.bind_int64(1, sample::acoustic_feature_version);
        while (statement.step_row()) {
            if (auto descriptor = sample::decode_acoustic_descriptor(statement.column_blob(1))) {
                features.emplace(statement.column_text(0), std::move(*descriptor));
            } else {
                unavailable.emplace(statement.column_text(0));
            }
        }
        return features;
    }

    SampleSimilarityResult find_similar_samples(const SampleSimilarityOptions& options) {
        SampleSimilarityResult result;
        if (trim_text(options.sample_key).empty()) {
            return result;
        }

        const auto load_sample_row = [this](const std::string& sample_key) -> std::optional<SampleRow> {
            Statement statement(*this, R"SQL(
WITH refs AS (
    SELECT
        lower(trim(project_samples.sample_path)) AS sample_key,
        MIN(project_samples.sample_path) AS sample_path,
        COUNT(*) AS reference_count,
        COUNT(DISTINCT projects.id) AS project_files,
        COUNT(DISTINCT projects.group_key) AS project_families,
        MAX(datetime(COALESCE(projects.modified, '1970-01-01'))) AS latest_modified,
        MIN(project_samples.tempo_min_bpm) AS tempo_min_bpm,
        MAX(project_samples.tempo_max_bpm) AS tempo_max_bpm
    FROM project_samples
    JOIN projects ON projects.id = project_samples.project_id
    WHERE projects.parse_error IS NULL
      AND lower(trim(project_samples.sample_path)) = lower(trim(?))
    GROUP BY lower(trim(project_samples.sample_path))
),
keys AS (
    SELECT lower(trim(sample_path)) AS sample_key, REPLACE(GROUP_CONCAT(DISTINCT key_signature), ',', ', ') AS key_signatures
    FROM project_sample_keys
    WHERE lower(trim(sample_path)) = lower(trim(?))
      AND TRIM(COALESCE(key_signature, '')) <> ''
    GROUP BY lower(trim(sample_path))
),
health AS (
    SELECT
        lower(trim(path)) AS sample_key,
        SUM(CASE WHEN status = 'found' THEN 1 ELSE 0 END) AS found_count,
        SUM(CASE WHEN status = 'missing' THEN 1 ELSE 0 END) AS missing_count,
        SUM(CASE WHEN status = 'unresolved' THEN 1 ELSE 0 END) AS unresolved_count,
        MAX(CASE WHEN status = 'found' THEN resolved_path ELSE '' END) AS resolved_path
    FROM project_health_items
    WHERE kind = 'sample' AND lower(trim(path)) = lower(trim(?))
    GROUP BY lower(trim(path))
)
SELECT
    refs.sample_key,
    refs.sample_path,
    refs.reference_count,
    refs.project_files,
    refs.project_families,
    refs.latest_modified,
    COALESCE(keys.key_signatures, '') AS key_signatures,
    refs.tempo_min_bpm,
    refs.tempo_max_bpm,
    COALESCE(health.found_count, 0) AS found_count,
    COALESCE(health.missing_count, 0) AS missing_count,
    COALESCE(health.unresolved_count, 0) AS unresolved_count,
    COALESCE(health.resolved_path, '') AS resolved_path
FROM refs
LEFT JOIN keys ON keys.sample_key = refs.sample_key
LEFT JOIN health ON health.sample_key = refs.sample_key
)SQL");
            statement.bind_text(1, sample_key);
            statement.bind_text(2, sample_key);
            statement.bind_text(3, sample_key);
            if (statement.step_row()) {
                return read_sample_row(statement);
            }
            return std::nullopt;
        };
        const auto source = load_sample_row(options.sample_key);
        if (!source) {
            return result;
        }
        result.source_available = true;
        const auto source_descriptor = sample::describe_metadata(source->sample_path,
                                                                 source->key_signatures,
                                                                 source->tempo_min_bpm,
                                                                 source->tempo_max_bpm,
                                                                 source->project_families);
        std::unordered_set<std::string> unavailable_acoustic_features;
        auto acoustic_features = load_sample_acoustic_features(unavailable_acoustic_features);
        std::optional<sample::AcousticDescriptor> source_acoustic;
        if (const auto existing = acoustic_features.find(source->sample_key); existing != acoustic_features.end()) {
            source_acoustic = existing->second;
        } else if (!unavailable_acoustic_features.contains(source->sample_key)) {
            source_acoustic = analyze_sample_acoustic_feature(*source);
            if (source_acoustic) {
                acoustic_features.emplace(source->sample_key, *source_acoustic);
                ++result.acoustic_features_analyzed;
            } else {
                unavailable_acoustic_features.emplace(source->sample_key);
            }
        }

        sample::AcousticScale acoustic_scale;
        for (const auto& [key, feature] : acoustic_features) {
            acoustic_scale.add(feature);
        }
        acoustic_scale.finish();

        std::unordered_map<std::string, std::size_t> cooccurrence_projects;
        {
            Statement statement(*this, R"SQL(
WITH source_families AS (
    SELECT DISTINCT projects.group_key
    FROM project_samples
    JOIN projects ON projects.id = project_samples.project_id
    WHERE projects.parse_error IS NULL
      AND lower(trim(project_samples.sample_path)) = lower(trim(?))
)
SELECT
    lower(trim(project_samples.sample_path)) AS sample_key,
    COUNT(DISTINCT projects.group_key) AS cooccurrence_projects
FROM project_samples
JOIN projects ON projects.id = project_samples.project_id
JOIN source_families ON source_families.group_key = projects.group_key
WHERE projects.parse_error IS NULL
  AND lower(trim(project_samples.sample_path)) <> lower(trim(?))
GROUP BY lower(trim(project_samples.sample_path))
)SQL");
            statement.bind_text(1, source->sample_key);
            statement.bind_text(2, source->sample_key);
            while (statement.step_row()) {
                cooccurrence_projects.emplace(statement.column_text(0), statement.column_size(1));
            }
        }

        Statement statement(*this, R"SQL(
SELECT
    lower(trim(project_samples.sample_path)) AS sample_key,
    MIN(project_samples.sample_path) AS sample_path,
    COUNT(*) AS reference_count,
    COUNT(DISTINCT projects.id) AS project_files,
    COUNT(DISTINCT projects.group_key) AS project_families,
    MAX(datetime(COALESCE(projects.modified, '1970-01-01'))) AS latest_modified,
    MIN(project_samples.tempo_min_bpm) AS tempo_min_bpm,
    MAX(project_samples.tempo_max_bpm) AS tempo_max_bpm
FROM project_samples
JOIN projects ON projects.id = project_samples.project_id
WHERE projects.parse_error IS NULL
  AND TRIM(COALESCE(project_samples.sample_path, '')) <> ''
  AND lower(trim(project_samples.sample_path)) <> lower(trim(?))
GROUP BY lower(trim(project_samples.sample_path))
)SQL");
        statement.bind_text(1, source->sample_key);
        const auto minimum_score = std::clamp(options.minimum_score, 0.0, 100.0);
        const auto requested_limit = demo::limit_samples(std::clamp<std::size_t>(options.limit, 1, 250));
        std::vector<SampleSimilarityRow> shortlist;
        while (statement.step_row()) {
            SampleRow row;
            row.sample_key = statement.column_text(0);
            row.sample_path = statement.column_text(1);
            row.reference_count = statement.column_size(2);
            row.project_files = statement.column_size(3);
            row.project_families = statement.column_size(4);
            row.latest_modified = statement.column_text(5);
            row.tempo_min_bpm = statement.column_optional_double(6);
            row.tempo_max_bpm = statement.column_optional_double(7);
            const auto cooccurrence = cooccurrence_projects.find(row.sample_key);
            const auto together = cooccurrence == cooccurrence_projects.end() ? 0 : cooccurrence->second;
            const auto descriptor = sample::describe_metadata(row.sample_path,
                                                              {},
                                                              row.tempo_min_bpm,
                                                              row.tempo_max_bpm,
                                                              row.project_families);
            const auto metadata_score = sample::score_metadata_similarity(source_descriptor, descriptor, together);
            std::optional<double> acoustic_score;
            if (source_acoustic) {
                if (const auto feature = acoustic_features.find(row.sample_key); feature != acoustic_features.end()) {
                    acoustic_score = sample::score_acoustic_similarity(*source_acoustic, feature->second, acoustic_scale);
                }
            }
            const auto score = sample::blend_similarity_scores(metadata_score, acoustic_score, source_acoustic.has_value(), source_descriptor, descriptor);
            ++result.candidates_scored;
            // Keep near-threshold rows: deferred acoustic analysis may move the score
            if (score + 3.0 >= minimum_score) {
                shortlist.push_back(SampleSimilarityRow{std::move(row), score, together, acoustic_score});
            }
        }

        const auto compare = [](const SampleSimilarityRow& left, const SampleSimilarityRow& right) {
            if (left.score != right.score) {
                return left.score > right.score;
            }
            if (left.cooccurrence_projects != right.cooccurrence_projects) {
                return left.cooccurrence_projects > right.cooccurrence_projects;
            }
            return left.row.sample_key < right.row.sample_key;
        };
        const auto shortlist_limit = std::min<std::size_t>(500, std::max<std::size_t>(96, requested_limit * 4));
        if (shortlist.size() > shortlist_limit) {
            std::nth_element(shortlist.begin(), shortlist.begin() + shortlist_limit, shortlist.end(), compare);
            shortlist.resize(shortlist_limit);
        }

        std::ostringstream hydrate_sql;
        hydrate_sql << "WITH selected(sample_key) AS (VALUES ";
        for (std::size_t index = 0; index < shortlist.size(); ++index) {
            if (index) {
                hydrate_sql << ",";
            }
            hydrate_sql << "(?)";
        }
        hydrate_sql << R"SQL(
),
refs AS (
    SELECT
        lower(trim(project_samples.sample_path)) AS sample_key,
        MIN(project_samples.sample_path) AS sample_path,
        COUNT(*) AS reference_count,
        COUNT(DISTINCT projects.id) AS project_files,
        COUNT(DISTINCT projects.group_key) AS project_families,
        MAX(datetime(COALESCE(projects.modified, '1970-01-01'))) AS latest_modified,
        MIN(project_samples.tempo_min_bpm) AS tempo_min_bpm,
        MAX(project_samples.tempo_max_bpm) AS tempo_max_bpm
    FROM project_samples
    JOIN projects ON projects.id = project_samples.project_id
    JOIN selected ON selected.sample_key = lower(trim(project_samples.sample_path))
    WHERE projects.parse_error IS NULL
    GROUP BY lower(trim(project_samples.sample_path))
),
keys AS (
    SELECT lower(trim(project_sample_keys.sample_path)) AS sample_key, REPLACE(GROUP_CONCAT(DISTINCT key_signature), ',', ', ') AS key_signatures
    FROM project_sample_keys
    JOIN selected ON selected.sample_key = lower(trim(project_sample_keys.sample_path))
    WHERE TRIM(COALESCE(key_signature, '')) <> ''
    GROUP BY lower(trim(project_sample_keys.sample_path))
),
health AS (
    SELECT
        lower(trim(project_health_items.path)) AS sample_key,
        SUM(CASE WHEN status = 'found' THEN 1 ELSE 0 END) AS found_count,
        SUM(CASE WHEN status = 'missing' THEN 1 ELSE 0 END) AS missing_count,
        SUM(CASE WHEN status = 'unresolved' THEN 1 ELSE 0 END) AS unresolved_count,
        MAX(CASE WHEN status = 'found' THEN resolved_path ELSE '' END) AS resolved_path
    FROM project_health_items
    JOIN selected ON selected.sample_key = lower(trim(project_health_items.path))
    WHERE kind = 'sample'
    GROUP BY lower(trim(project_health_items.path))
)
SELECT
    refs.sample_key,
    refs.sample_path,
    refs.reference_count,
    refs.project_files,
    refs.project_families,
    refs.latest_modified,
    COALESCE(keys.key_signatures, '') AS key_signatures,
    refs.tempo_min_bpm,
    refs.tempo_max_bpm,
    COALESCE(health.found_count, 0) AS found_count,
    COALESCE(health.missing_count, 0) AS missing_count,
    COALESCE(health.unresolved_count, 0) AS unresolved_count,
    COALESCE(health.resolved_path, '') AS resolved_path
FROM refs
LEFT JOIN keys ON keys.sample_key = refs.sample_key
LEFT JOIN health ON health.sample_key = refs.sample_key
)SQL";
        std::unordered_map<std::string, SampleRow> hydrated_rows;
        hydrated_rows.reserve(shortlist.size());
        if (!shortlist.empty()) {
            Statement hydrate_statement(*this, hydrate_sql.str());
            for (std::size_t index = 0; index < shortlist.size(); ++index) {
                hydrate_statement.bind_text(static_cast<int>(index + 1), shortlist[index].row.sample_key);
            }
            while (hydrate_statement.step_row()) {
                auto row = read_sample_row(hydrate_statement);
                hydrated_rows.emplace(row.sample_key, std::move(row));
            }
        }

        result.rows.reserve(std::min(requested_limit, shortlist.size()));
        std::vector<PendingSampleAcousticFeature> pending_acoustic_features;
        for (const auto& candidate : shortlist) {
            auto row = hydrated_rows.find(candidate.row.sample_key);
            if (row == hydrated_rows.end()) {
                continue;
            }
            const auto descriptor = sample::describe_metadata(row->second.sample_path,
                                                              row->second.key_signatures,
                                                              row->second.tempo_min_bpm,
                                                              row->second.tempo_max_bpm,
                                                              row->second.project_families);
            const auto metadata_score = sample::score_metadata_similarity(source_descriptor, descriptor, candidate.cooccurrence_projects);
            std::optional<double> acoustic_score;
            if (source_acoustic) {
                auto feature = acoustic_features.find(row->first);
                if (feature == acoustic_features.end() && !unavailable_acoustic_features.contains(row->first)) {
                    if (auto analyzed = analyze_sample_acoustic_feature(row->second, &pending_acoustic_features)) {
                        feature = acoustic_features.emplace(row->first, std::move(*analyzed)).first;
                        ++result.acoustic_features_analyzed;
                    } else {
                        unavailable_acoustic_features.emplace(row->first);
                    }
                }
                if (feature != acoustic_features.end()) {
                    // The same recording under another path is not a new idea
                    if (sample::same_recording(*source_acoustic, feature->second, acoustic_scale)) {
                        continue;
                    }
                    acoustic_score = sample::score_acoustic_similarity(*source_acoustic, feature->second, acoustic_scale);
                    ++result.acoustic_candidates_scored;
                }
            }
            const auto score = sample::blend_similarity_scores(metadata_score, acoustic_score, source_acoustic.has_value(), source_descriptor, descriptor);
            if (score >= minimum_score) {
                result.rows.push_back(SampleSimilarityRow{std::move(row->second), score, candidate.cooccurrence_projects, acoustic_score});
            }
        }
        if (!pending_acoustic_features.empty()) {
            exec("BEGIN IMMEDIATE;");
            try {
                for (const auto& feature : pending_acoustic_features) {
                    store_sample_acoustic_feature(feature);
                }
                exec("COMMIT;");
            } catch (...) {
                exec("ROLLBACK;");
                throw;
            }
        }
        std::stable_sort(result.rows.begin(), result.rows.end(), compare);
        // One copy of each recording; the best-scored one is already first
        std::vector<SampleSimilarityRow> distinct_rows;
        std::vector<const sample::AcousticDescriptor*> kept_sounds;
        for (auto& row : result.rows) {
            if (distinct_rows.size() >= requested_limit) {
                break;
            }
            const auto feature = acoustic_features.find(row.row.sample_key);
            if (feature != acoustic_features.end()) {
                const bool repeated = std::any_of(kept_sounds.begin(), kept_sounds.end(), [&](const auto* kept) {
                    return sample::same_recording(*kept, feature->second, acoustic_scale);
                });
                if (repeated) {
                    continue;
                }
                kept_sounds.push_back(&feature->second);
            }
            distinct_rows.push_back(std::move(row));
        }
        result.rows = std::move(distinct_rows);
        return result;
    }

    std::vector<SampleSourceProject> load_sample_source_projects(const std::string& sample_path, std::size_t limit) {
        Statement statement(*this, R"SQL(
WITH sample_projects AS (
    SELECT projects.*
    FROM project_samples
    JOIN projects ON projects.id = project_samples.project_id
    WHERE projects.parse_error IS NULL
      AND lower(trim(project_samples.sample_path)) = lower(trim(?))
),
group_refs AS (
    SELECT
        group_key,
        COUNT(*) AS reference_count,
        COUNT(DISTINCT id) AS file_count,
        MAX(datetime(COALESCE(modified, '1970-01-01'))) AS latest_modified
    FROM sample_projects
    GROUP BY group_key
),
ranked AS (
    SELECT
        sample_projects.*,
        group_refs.reference_count,
        group_refs.file_count,
        group_refs.latest_modified,
        ROW_NUMBER() OVER (
            PARTITION BY sample_projects.group_key
            ORDER BY datetime(COALESCE(sample_projects.modified, '1970-01-01')) DESC, sample_projects.size DESC
        ) AS rn
    FROM sample_projects
    JOIN group_refs ON group_refs.group_key = sample_projects.group_key
)
SELECT group_key, group_name, file_name, path, folder, modified, fl_version, tempo_bpm, file_count, reference_count
FROM ranked
WHERE rn = 1
ORDER BY latest_modified DESC, group_name COLLATE NOCASE ASC
LIMIT ?
)SQL");
        statement.bind_text(1, sample_path);
        statement.bind_size(2, std::max<std::size_t>(1, limit));
        std::vector<SampleSourceProject> projects;
        while (statement.step_row()) {
            SampleSourceProject project;
            project.group_key = statement.column_text(0);
            project.group_name = statement.column_text(1);
            project.file_name = statement.column_text(2);
            project.path = statement.column_text(3);
            project.folder = statement.column_text(4);
            project.modified = statement.column_text(5);
            project.fl_version = statement.column_text(6);
            project.tempo_bpm = statement.column_optional_double(7);
            project.file_count = statement.column_size(8);
            project.reference_count = statement.column_size(9);
            projects.push_back(std::move(project));
        }
        return projects;
    }

    SampleResolution resolve_sample_reference_on_demand(const std::string& sample_path,
                                                        HealthBuildContext* shared_context = nullptr) {
        SampleResolution resolution;
        resolution.sample_path = sample_path;
        // A shared, pre-built index lets callers resolve many samples without
        // re-scanning the configured sample search folders for each one.
        HealthBuildContext local_context;
        HealthBuildContext* context = shared_context;
        if (!context) {
            local_context.check_filesystem = true;
            local_context.sample_search_roots = sample_search_roots;
            local_context.enable_filename_search = !local_context.sample_search_roots.empty();
            const auto wanted_name = file_name_key(path_from_text(normalized_disk_path(sample_path)));
            if (!wanted_name.empty()) {
                local_context.wanted_sample_names.insert(wanted_name);
            } else {
                local_context.enable_filename_search = false;
            }
            build_sample_index(local_context);
            context = &local_context;
        }
        std::optional<ResolvedPath> best_unresolved;
        Statement statement(*this, R"SQL(
SELECT projects.path
FROM project_samples
JOIN projects ON projects.id = project_samples.project_id
WHERE projects.parse_error IS NULL
  AND lower(trim(project_samples.sample_path)) = lower(trim(?))
ORDER BY datetime(COALESCE(projects.modified, '1970-01-01')) DESC, projects.size DESC
LIMIT 12
)SQL");
        statement.bind_text(1, sample_path);
        while (statement.step_row()) {
            const auto project_path = path_from_text(statement.column_text(0));
            const auto resolved = resolve_disk_path(sample_path, project_path, ResolveKind::Sample, context);
            if (resolved.status == "found") {
                resolution.status = resolved.status;
                resolution.exists_on_disk = true;
                resolution.resolved_path = resolved.resolved_path;
                resolution.reason = resolved.reason;
                return resolution;
            }
            if (!best_unresolved) {
                best_unresolved = resolved;
            }
        }
        if (!best_unresolved) {
            best_unresolved = resolve_disk_path(sample_path, {}, ResolveKind::Sample, context);
        }
        resolution.status = best_unresolved->status.empty() ? "unchecked" : best_unresolved->status;
        resolution.exists_on_disk = best_unresolved->status == "found";
        resolution.resolved_path = best_unresolved->resolved_path;
        resolution.reason = best_unresolved->reason;
        return resolution;
    }

    bool should_resolve_sample_row_on_demand(const SampleRow& row) const {
        if (!row.resolved_path.empty()) {
            return false;
        }
        const auto raw_text = trim_text(row.sample_path);
        if (raw_text.empty()) {
            return false;
        }
        const auto aliases = fl_alias_candidates(raw_text);
        if (aliases.has_alias) {
            return true;
        }
        const auto disk_path = path_from_text(normalized_disk_path(raw_text));
        return !disk_path.is_absolute() && (raw_text.find('\\') != std::string::npos || raw_text.find('/') != std::string::npos);
    }

    SampleResolution load_sample_resolution(const std::string& sample_path,
                                            HealthBuildContext* shared_context = nullptr) {
        SampleResolution stored;
        stored.sample_path = sample_path;
        Statement statement(*this, R"SQL(
SELECT status, exists_on_disk, resolved_path, reason
FROM project_health_items
WHERE kind = 'sample'
  AND lower(trim(path)) = lower(trim(?))
ORDER BY
    CASE status WHEN 'found' THEN 0 WHEN 'missing' THEN 1 WHEN 'unresolved' THEN 2 ELSE 3 END,
    lower(resolved_path)
LIMIT 1
)SQL");
        statement.bind_text(1, sample_path);
        if (statement.step_row()) {
            stored.status = statement.column_text(0);
            stored.exists_on_disk = statement.column_int64(1) != 0;
            stored.resolved_path = statement.column_text(2);
            stored.reason = statement.column_text(3);
            if ((stored.status == "found" && !stored.resolved_path.empty())
                || stored.status == "missing"
                || stored.reason.rfind("Multiple files match", 0) == 0) {
                return stored;
            }
        }
        auto resolved = resolve_sample_reference_on_demand(sample_path, shared_context);
        if (resolved.status == "found" && !resolved.resolved_path.empty()) {
            return resolved;
        }
        if (stored.status != "unchecked") {
            return stored;
        }
        return resolved;
    }

    FilterSql build_midi_filters(const MidiPatternQueryOptions& options) const {
        FilterSql result;
        for (const auto& token : search_tokens(options.search)) {
            const auto like = like_text(token);
            result.sql += R"SQL(
AND (
    project_midi_patterns.pattern_name LIKE ?
    OR project_midi_patterns.key_signature LIKE ?
    OR project_midi_patterns.channels_json LIKE ?
    OR projects.group_name LIKE ?
    OR projects.file_name LIKE ?
    OR projects.path LIKE ?
))SQL";
            for (int index = 0; index < 6; ++index) {
                result.params.push_back(BoundParam::text_value(like));
            }
        }
        for (const auto& token : search_tokens(options.key_signature)) {
            result.sql += "\nAND project_midi_patterns.key_signature LIKE ?";
            result.params.push_back(BoundParam::text_value(like_text(token)));
        }
        if (options.tempo_min) {
            result.sql += "\nAND project_midi_patterns.tempo_bpm >= ?";
            result.params.push_back(BoundParam::double_value(*options.tempo_min));
        }
        if (options.tempo_max) {
            result.sql += "\nAND project_midi_patterns.tempo_bpm <= ?";
            result.params.push_back(BoundParam::double_value(*options.tempo_max));
        }
        if (options.min_notes) {
            result.sql += "\nAND project_midi_patterns.note_count >= ?";
            result.params.push_back(BoundParam::int_value(static_cast<long long>(*options.min_notes)));
        }
        return result;
    }

    std::string midi_sort_order(const MidiPatternQueryOptions& options) const {
        std::string column = "datetime(COALESCE(projects.modified, '1970-01-01'))";
        if (options.sort == "project") {
            column = "projects.group_name COLLATE NOCASE";
        } else if (options.sort == "pattern") {
            column = "project_midi_patterns.pattern_name COLLATE NOCASE";
        } else if (options.sort == "key") {
            column = "project_midi_patterns.key_signature COLLATE NOCASE";
        } else if (options.sort == "tempo") {
            column = "COALESCE(project_midi_patterns.tempo_bpm, -1)";
        } else if (options.sort == "notes") {
            column = "project_midi_patterns.note_count";
        } else if (options.sort == "duration") {
            column = "project_midi_patterns.duration_beats";
        } else if (options.sort == "updated") {
            column = "datetime(COALESCE(project_midi_patterns.updated_at, '1970-01-01'))";
        }
        return column + (options.descending ? " DESC" : " ASC") + ", projects.group_name COLLATE NOCASE ASC, project_midi_patterns.pattern_id ASC";
    }

    MidiPatternRow read_midi_pattern_row(Statement& statement) {
        MidiPatternRow row;
        int index = 0;
        row.id = statement.column_int64(index++);
        row.project_id = statement.column_int64(index++);
        row.pattern.pattern_id = static_cast<std::uint32_t>(std::max<long long>(0, statement.column_int64(index++)));
        row.pattern.pattern_name = statement.column_text(index++);
        row.pattern.tempo_bpm = statement.column_optional_double(index++);
        row.pattern.ppq = static_cast<std::uint16_t>(std::max<long long>(0, statement.column_int64(index++)));
        row.pattern.key_signature = statement.column_text(index++);
        row.pattern.key_root = statement.column_text(index++);
        row.pattern.key_mode = statement.column_text(index++);
        row.pattern.key_confidence = statement.column_optional_double(index++).value_or(0.0);
        row.pattern.note_count = statement.column_size(index++);
        row.pattern.channel_count = statement.column_size(index++);
        row.pattern.duration_ticks = static_cast<std::uint32_t>(std::max<long long>(0, statement.column_int64(index++)));
        row.pattern.duration_beats = statement.column_optional_double(index++).value_or(0.0);
        row.pattern.pitch_min = statement.column_optional_u16(index++);
        row.pattern.pitch_max = statement.column_optional_u16(index++);
        row.pattern.notes_json = statement.column_text(index++);
        row.pattern.channels_json = statement.column_text(index++);
        row.updated_at = statement.column_text(index++);
        row.group_key = statement.column_text(index++);
        row.group_name = statement.column_text(index++);
        row.file_name = statement.column_text(index++);
        row.path = statement.column_text(index++);
        row.modified = statement.column_text(index++);
        row.fl_version = statement.column_text(index++);
        return row;
    }

    std::string midi_pattern_select_sql(const std::string& where_sql) const {
        return R"SQL(
SELECT
    project_midi_patterns.id,
    project_midi_patterns.project_id,
    project_midi_patterns.pattern_id,
    project_midi_patterns.pattern_name,
    project_midi_patterns.tempo_bpm,
    project_midi_patterns.ppq,
    project_midi_patterns.key_signature,
    project_midi_patterns.key_root,
    project_midi_patterns.key_mode,
    project_midi_patterns.key_confidence,
    project_midi_patterns.note_count,
    project_midi_patterns.channel_count,
    project_midi_patterns.duration_ticks,
    project_midi_patterns.duration_beats,
    project_midi_patterns.pitch_min,
    project_midi_patterns.pitch_max,
    project_midi_patterns.notes_json,
    project_midi_patterns.channels_json,
    project_midi_patterns.updated_at,
    projects.group_key,
    projects.group_name,
    projects.file_name,
    projects.path,
    projects.modified,
    projects.fl_version
FROM project_midi_patterns
JOIN projects ON projects.id = project_midi_patterns.project_id
WHERE projects.parse_error IS NULL
)SQL" + where_sql;
    }

    MidiLibraryStats load_midi_library_stats() {
        MidiLibraryStats stats;
        Statement statement(*this, R"SQL(
SELECT
    COUNT(project_midi_patterns.id),
    COUNT(DISTINCT projects.id),
    COALESCE(SUM(project_midi_patterns.note_count), 0),
    COUNT(DISTINCT NULLIF(project_midi_patterns.key_signature, 'Unknown')),
    SUM(CASE WHEN project_midi_patterns.feature_version = ? AND project_midi_patterns.feature_blob IS NOT NULL THEN 1 ELSE 0 END)
FROM project_midi_patterns
JOIN projects ON projects.id = project_midi_patterns.project_id
WHERE projects.parse_error IS NULL
)SQL");
        statement.bind_int64(1, midi::similarity_feature_version);
        if (statement.step_row()) {
            stats.patterns = statement.column_size(0);
            stats.projects = statement.column_size(1);
            stats.notes = statement.column_size(2);
            stats.keys = statement.column_size(3);
            stats.similarity_features = statement.column_size(4);
        }
        return stats;
    }

    MidiSimilarityResult find_similar_midi_patterns(const MidiSimilarityOptions& options) {
        MidiSimilarityResult result;
        if (options.pattern_row_id <= 0) {
            return result;
        }
        {
            Statement statement(*this, R"SQL(
SELECT COUNT(*)
FROM project_midi_patterns
JOIN projects ON projects.id = project_midi_patterns.project_id
WHERE projects.parse_error IS NULL
  AND (project_midi_patterns.feature_version <> ? OR project_midi_patterns.feature_blob IS NULL)
)SQL");
            statement.bind_int64(1, midi::similarity_feature_version);
            if (statement.step_row()) {
                result.unavailable_patterns = statement.column_size(0);
            }
        }

        std::optional<midi::SimilarityDescriptor> source;
        {
            Statement statement(*this, R"SQL(
SELECT feature_version, feature_blob
FROM project_midi_patterns
WHERE id = ?
LIMIT 1
)SQL");
            statement.bind_int64(1, options.pattern_row_id);
            if (statement.step_row()
                && statement.column_int64(0) == midi::similarity_feature_version) {
                source = midi::decode_descriptor(statement.column_blob(1));
            }
        }
        if (!source) {
            return result;
        }
        result.source_features_available = true;

        struct ScoredPatternId {
            std::int64_t id = 0;
            double score = 0.0;
            int semitone_shift = 0;
            std::string family;
        };
        std::vector<ScoredPatternId> scored;
        std::unordered_set<std::uint64_t> seen_content{source->content_hash};
        Statement statement(*this, R"SQL(
SELECT project_midi_patterns.id, project_midi_patterns.feature_blob, projects.group_key
FROM project_midi_patterns
JOIN projects ON projects.id = project_midi_patterns.project_id
WHERE projects.parse_error IS NULL
  AND project_midi_patterns.feature_version = ?
  AND project_midi_patterns.feature_blob IS NOT NULL
  AND project_midi_patterns.id <> ?
)SQL");
        statement.bind_int64(1, midi::similarity_feature_version);
        statement.bind_int64(2, options.pattern_row_id);
        while (statement.step_row()) {
            const auto descriptor = midi::decode_descriptor(statement.column_blob(1));
            // The same notes saved in every project version are one pattern
            if (!descriptor || !seen_content.insert(descriptor->content_hash).second) {
                continue;
            }
            const auto score = midi::score_similarity(*source, *descriptor, options.ignore_key);
            scored.push_back(ScoredPatternId{statement.column_int64(0), score.score, score.semitone_shift, statement.column_text(2)});
            ++result.candidates_scored;
        }

        const auto requested_limit = demo::limit_midi_patterns(std::clamp<std::size_t>(options.limit, 1, 250));
        const auto compare = [](const ScoredPatternId& left, const ScoredPatternId& right) {
            if (left.score != right.score) {
                return left.score > right.score;
            }
            return left.id < right.id;
        };
        std::stable_sort(scored.begin(), scored.end(), compare);
        // Takes of one project resemble each other most: leave room for other projects
        constexpr std::size_t kMaxPerProject = 3;
        std::unordered_map<std::string, std::size_t> per_project;
        result.rows.reserve(requested_limit);
        for (const auto& candidate : scored) {
            if (result.rows.size() >= requested_limit) {
                break;
            }
            if (++per_project[candidate.family] > kMaxPerProject) {
                continue;
            }
            if (auto row = load_midi_pattern_detail(candidate.id)) {
                result.rows.push_back(MidiSimilarityRow{std::move(*row), candidate.score, candidate.semitone_shift});
            }
        }
        return result;
    }

    MidiPatternQueryResult query_midi_patterns(const MidiPatternQueryOptions& options) {
        MidiPatternQueryResult result;
        const std::size_t page_size = demo::limit_midi_patterns(demo::requested_page_size(options.page_size, 50));
        const std::size_t offset = options.page * page_size;
        auto filters = build_midi_filters(options);
        {
            Statement statement(*this, R"SQL(
SELECT COUNT(*)
FROM project_midi_patterns
JOIN projects ON projects.id = project_midi_patterns.project_id
WHERE projects.parse_error IS NULL
)SQL" + filters.sql);
            statement.bind_params(filters.params);
            if (statement.step_row()) {
                result.total_patterns = demo::limit_midi_patterns(statement.column_size(0));
            }
        }
        result.page_count = std::max<std::size_t>(1, (result.total_patterns + page_size - 1) / page_size);
        if (offset >= result.total_patterns) {
            return result;
        }
        filters.params.push_back(BoundParam::int_value(static_cast<long long>(page_size)));
        filters.params.push_back(BoundParam::int_value(static_cast<long long>(offset)));
        Statement statement(*this, midi_pattern_select_sql(filters.sql) + "\nORDER BY " + midi_sort_order(options) + "\nLIMIT ? OFFSET ?");
        statement.bind_params(filters.params);
        while (statement.step_row()) {
            result.rows.push_back(read_midi_pattern_row(statement));
        }
        return result;
    }

    std::optional<MidiPatternRow> load_midi_pattern_detail(std::int64_t pattern_row_id) {
        Statement statement(*this, midi_pattern_select_sql("\nAND project_midi_patterns.id = ?") + "\nLIMIT 1");
        statement.bind_int64(1, pattern_row_id);
        if (statement.step_row()) {
            return read_midi_pattern_row(statement);
        }
        return std::nullopt;
    }

    FilterSql build_health_issue_filters(const HealthIssueQueryOptions& options) const {
        FilterSql result;
        if (options.status == "issues" || options.status.empty()) {
            result.sql += "\nAND project_health_items.status IN ('missing', 'unresolved')";
        } else if (options.status != "all") {
            result.sql += "\nAND project_health_items.status = ?";
            result.params.push_back(BoundParam::text_value(options.status));
        }
        if (!options.kind.empty() && options.kind != "all") {
            result.sql += "\nAND project_health_items.kind = ?";
            result.params.push_back(BoundParam::text_value(options.kind));
        }
        for (const auto& token : search_tokens(options.search)) {
            const auto like = like_text(token);
            result.sql += R"SQL(
AND (
    projects.group_name LIKE ?
    OR projects.file_name LIKE ?
    OR project_health_items.label LIKE ?
    OR project_health_items.path LIKE ?
    OR project_health_items.resolved_path LIKE ?
    OR project_health_items.reason LIKE ?
))SQL";
            for (int index = 0; index < 6; ++index) {
                result.params.push_back(BoundParam::text_value(like));
            }
        }
        return result;
    }

    HealthIssueRow read_health_issue_row(Statement& statement) {
        HealthIssueRow row;
        row.project_id = statement.column_int64(0);
        row.group_key = statement.column_text(1);
        row.group_name = statement.column_text(2);
        row.file_name = statement.column_text(3);
        row.kind = statement.column_text(4);
        row.label = statement.column_text(5);
        row.path = statement.column_text(6);
        row.exists_on_disk = statement.column_int64(7) != 0;
        row.resolved_path = statement.column_text(8);
        row.status = statement.column_text(9);
        row.reason = statement.column_text(10);
        return row;
    }

    HealthIssueQueryResult query_health_issues(const HealthIssueQueryOptions& options) {
        HealthIssueQueryResult result;
        const std::size_t page_size = std::max<std::size_t>(1, options.page_size);
        const std::size_t offset = options.page * page_size;
        auto filters = build_health_issue_filters(options);
        {
            Statement statement(*this, R"SQL(
SELECT COUNT(*)
FROM project_health_items
JOIN projects ON projects.id = project_health_items.project_id
WHERE projects.parse_error IS NULL
)SQL" + filters.sql);
            statement.bind_params(filters.params);
            if (statement.step_row()) {
                result.total_issues = statement.column_size(0);
            }
        }
        result.page_count = std::max<std::size_t>(1, (result.total_issues + page_size - 1) / page_size);
        filters.params.push_back(BoundParam::int_value(static_cast<long long>(page_size)));
        filters.params.push_back(BoundParam::int_value(static_cast<long long>(offset)));
        Statement statement(*this, R"SQL(
SELECT
    projects.id,
    projects.group_key,
    projects.group_name,
    projects.file_name,
    project_health_items.kind,
    project_health_items.label,
    project_health_items.path,
    project_health_items.exists_on_disk,
    project_health_items.resolved_path,
    project_health_items.status,
    project_health_items.reason
FROM project_health_items
JOIN projects ON projects.id = project_health_items.project_id
WHERE projects.parse_error IS NULL
)SQL" + filters.sql + R"SQL(
ORDER BY
    CASE project_health_items.status WHEN 'missing' THEN 0 WHEN 'unresolved' THEN 1 WHEN 'deferred' THEN 2 WHEN 'found' THEN 3 ELSE 4 END,
    project_health_items.kind COLLATE NOCASE ASC,
    projects.group_name COLLATE NOCASE ASC,
    lower(project_health_items.path) ASC
LIMIT ? OFFSET ?
)SQL");
        statement.bind_params(filters.params);
        while (statement.step_row()) {
            result.rows.push_back(read_health_issue_row(statement));
        }
        return result;
    }

    CatalogMaintenanceStatus load_maintenance_status() {
        CatalogMaintenanceStatus status;
        status.schema_version = load_schema_version();
        status.latest_schema_version = LATEST_SCHEMA_VERSION;
        status.migrations = load_schema_migrations();
        const auto files = load_cataloged_project_files();
        status.projects = files.size();
        for (const auto& file : files) {
            if (cataloged_project_missing(file)) {
                ++status.missing_files;
            } else if (cataloged_project_changed(file)) {
                ++status.changed_files;
            }
        }
        return status;
    }

    CatalogMaintenanceResult optimize_database() {
        CatalogMaintenanceResult result;
        result.action = "optimize";
        exec("PRAGMA optimize;");
        result.message = "Database optimization completed";
        return result;
    }

    CatalogMaintenanceResult vacuum_database() {
        CatalogMaintenanceResult result;
        result.action = "vacuum";
        exec("VACUUM;");
        result.message = "Database vacuum completed";
        return result;
    }

    CatalogMaintenanceResult prune_deleted_projects() {
        CatalogMaintenanceResult result;
        result.action = "prune_deleted_projects";
        const auto files = load_cataloged_project_files();
        result.projects_checked = files.size();
        exec("BEGIN IMMEDIATE;");
        try {
            for (const auto& file : files) {
                if (!cataloged_project_missing(file)) {
                    continue;
                }
                {
                    Statement statement(*this, "DELETE FROM projects WHERE id = ?");
                    statement.bind_int64(1, file.id);
                    statement.step_done();
                }
                {
                    Statement statement(*this, "DELETE FROM scan_errors WHERE path = ?");
                    statement.bind_text(1, file.path);
                    statement.step_done();
                }
                ++result.projects_pruned;
            }
            exec("COMMIT;");
        } catch (...) {
            exec("ROLLBACK;");
            throw;
        }
        result.message = "Deleted catalog rows for missing project files";
        return result;
    }

    CatalogMaintenanceResult rescan_changed_projects(ScanProgressCallback progress_callback) {
        CatalogMaintenanceResult result;
        result.action = "rescan_changed_projects";
        const auto files = load_cataloged_project_files();
        result.projects_checked = files.size();
        flp::ParseOptions options;
        options.keep_events = false;
        options.include_text_events = false;
        options.include_embedded_strings = false;
        options.include_plugin_details = false;
        options.include_note_names = false;
        bool cancelled = false;
        std::size_t checked = 0;
        // Same as a scan: disk verification stays with Refresh Health
        HealthBuildContext health_context;
        health_context.check_filesystem = false;
        auto emit_progress = [&](const std::filesystem::path& path, std::string phase, std::string message = {}) {
            if (!progress_callback || cancelled) {
                return;
            }
            ScanProgress progress;
            progress.total_files = result.projects_checked;
            progress.files_seen = checked;
            progress.projects_upserted = result.projects_rescanned;
            progress.projects_skipped = checked >= result.changed_files ? checked - result.changed_files : 0;
            progress.parse_errors = result.parse_errors;
            progress.current_path = path;
            progress.phase = std::move(phase);
            progress.message = std::move(message);
            if (!progress_callback(progress)) {
                cancelled = true;
                result.cancelled = true;
                result.ok = false;
            }
        };
        for (const auto& file : files) {
            if (cancelled) {
                break;
            }
            ++checked;
            const auto path = path_from_text(file.path);
            if (!cataloged_project_changed(file)) {
                emit_progress(path, "checked");
                continue;
            }
            ++result.changed_files;
            emit_progress(path, "parsing");
            if (cancelled) {
                break;
            }
            try {
                const auto metadata = flp::parse_file(path, options);
                BuildEntryOptions build_options;
                const auto entry = build_entry(metadata, build_options);
                const auto health = build_health(entry, &health_context);
                emit_progress(path, "upserting");
                if (cancelled) {
                    break;
                }
                exec("BEGIN IMMEDIATE;");
                try {
                    const auto project_id = upsert_project_row(entry.project);
                    replace_side_tables(project_id, entry, &health);
                    sync_scan_warning(path, metadata.data_chunk.warnings);
                    exec("COMMIT;");
                } catch (...) {
                    exec("ROLLBACK;");
                    throw;
                }
                ++result.projects_rescanned;
                emit_progress(path, "upserted");
            } catch (const std::exception& error) {
                ++result.parse_errors;
                exec("BEGIN IMMEDIATE;");
                try {
                    record_scan_error(path, error.what());
                    mark_project_parse_error(path, error.what());
                    exec("COMMIT;");
                } catch (...) {
                    exec("ROLLBACK;");
                    throw;
                }
                emit_progress(path, "error", error.what());
            } catch (...) {
                ++result.parse_errors;
                exec("BEGIN IMMEDIATE;");
                try {
                    record_scan_error(path, "Unknown scan error");
                    mark_project_parse_error(path, "Unknown scan error");
                    exec("COMMIT;");
                } catch (...) {
                    exec("ROLLBACK;");
                    throw;
                }
                emit_progress(path, "error", "Unknown scan error");
            }
        }
        emit_progress({}, cancelled ? "cancelled" : "complete");
        result.message = cancelled ? "Changed-project rescan cancelled" : "Changed-project rescan completed";
        return result;
    }

    CatalogMaintenanceResult build_midi_features(ScanProgressCallback progress_callback) {
        CatalogMaintenanceResult result;
        result.action = "build_midi_features";
        std::vector<std::pair<long long, std::string>> projects;
        {
            Statement statement(*this, R"SQL(
SELECT DISTINCT projects.id, projects.path
FROM project_midi_patterns
JOIN projects ON projects.id = project_midi_patterns.project_id
WHERE projects.parse_error IS NULL
  AND (project_midi_patterns.feature_version <> ? OR project_midi_patterns.feature_blob IS NULL)
ORDER BY projects.id
)SQL");
            statement.bind_int64(1, midi::similarity_feature_version);
            while (statement.step_row()) {
                projects.emplace_back(statement.column_int64(0), statement.column_text(1));
            }
        }

        flp::ParseOptions options;
        options.keep_events = false;
        options.include_text_events = false;
        options.include_embedded_strings = false;
        options.include_plugin_details = false;
        options.include_note_names = false;
        bool cancelled = false;
        const auto emit_progress = [&](const std::filesystem::path& path, std::string phase, std::string message = {}) {
            if (!progress_callback || cancelled) {
                return !cancelled;
            }
            ScanProgress progress;
            progress.total_files = projects.size();
            progress.files_seen = result.projects_checked;
            progress.projects_upserted = result.projects_rescanned;
            progress.parse_errors = result.parse_errors;
            progress.current_path = path;
            progress.phase = std::move(phase);
            progress.message = std::move(message);
            if (!progress_callback(progress)) {
                cancelled = true;
                result.cancelled = true;
                result.ok = false;
            }
            return !cancelled;
        };

        for (const auto& [project_id, path_text] : projects) {
            const auto path = path_from_text(path_text);
            if (!emit_progress(path, "parsing_midi_features")) {
                break;
            }
            try {
                const auto metadata = flp::parse_file(path, options);
                std::size_t patterns_updated = 0;
                exec("BEGIN IMMEDIATE;");
                try {
                    for (const auto& pattern : metadata.midi_patterns) {
                        const auto blob = midi::encode_descriptor(midi::describe_pattern(pattern, metadata.header.ppq));
                        Statement statement(*this, R"SQL(
UPDATE project_midi_patterns
SET feature_version = ?, feature_blob = ?, updated_at = datetime('now')
WHERE project_id = ? AND pattern_id = ?
)SQL");
                        statement.bind_int64(1, midi::similarity_feature_version);
                        statement.bind_blob(2, blob);
                        statement.bind_int64(3, project_id);
                        statement.bind_int64(4, pattern.pattern_id);
                        statement.step_done();
                        ++patterns_updated;
                    }
                    exec("COMMIT;");
                } catch (...) {
                    exec("ROLLBACK;");
                    throw;
                }
                result.patterns_updated += patterns_updated;
                ++result.projects_rescanned;
            } catch (const std::exception& error) {
                ++result.parse_errors;
                emit_progress(path, "midi_feature_error", error.what());
            } catch (...) {
                ++result.parse_errors;
                emit_progress(path, "midi_feature_error", "Unknown MIDI feature error");
            }
            ++result.projects_checked;
            if (!emit_progress(path, "midi_features_updated")) {
                break;
            }
        }
        emit_progress({}, cancelled ? "cancelled" : "complete");
        result.message = cancelled ? "MIDI similarity index build cancelled" : "MIDI similarity index build completed";
        return result;
    }

    CatalogMaintenanceResult build_sample_features(ScanProgressCallback progress_callback) {
        CatalogMaintenanceResult result;
        result.action = "build_sample_features";
        std::vector<SampleRow> samples;
        {
            Statement statement(*this, R"SQL(
WITH refs AS (
    SELECT lower(trim(project_samples.sample_path)) AS sample_key, MIN(project_samples.sample_path) AS sample_path
    FROM project_samples
    JOIN projects ON projects.id = project_samples.project_id
    WHERE projects.parse_error IS NULL
      AND TRIM(COALESCE(project_samples.sample_path, '')) <> ''
    GROUP BY lower(trim(project_samples.sample_path))
),
health AS (
    SELECT lower(trim(path)) AS sample_key, MAX(CASE WHEN status = 'found' THEN resolved_path ELSE '' END) AS resolved_path
    FROM project_health_items
    WHERE kind = 'sample'
    GROUP BY lower(trim(path))
)
SELECT refs.sample_key, refs.sample_path, COALESCE(health.resolved_path, '')
FROM refs
LEFT JOIN health ON health.sample_key = refs.sample_key
LEFT JOIN sample_features ON sample_features.sample_key = refs.sample_key
WHERE sample_features.sample_key IS NULL OR sample_features.feature_version <> ?
ORDER BY refs.sample_key
)SQL");
            statement.bind_int64(1, sample::acoustic_feature_version);
            while (statement.step_row()) {
                SampleRow row;
                row.sample_key = statement.column_text(0);
                row.sample_path = statement.column_text(1);
                row.resolved_path = statement.column_text(2);
                samples.push_back(std::move(row));
            }
        }

        bool cancelled = false;
        const auto emit_progress = [&](const std::filesystem::path& path, std::string phase, std::string message = {}) {
            if (!progress_callback || cancelled) {
                return !cancelled;
            }
            ScanProgress progress;
            progress.total_files = samples.size();
            progress.files_seen = result.samples_checked;
            progress.projects_upserted = result.samples_updated;
            progress.parse_errors = result.parse_errors;
            progress.current_path = path;
            progress.phase = std::move(phase);
            progress.message = std::move(message);
            if (!progress_callback(progress)) {
                cancelled = true;
                result.cancelled = true;
                result.ok = false;
            }
            return !cancelled;
        };

        std::vector<PendingSampleAcousticFeature> pending;
        pending.reserve(64);
        const auto commit_pending = [&]() {
            if (pending.empty()) {
                return;
            }
            exec("BEGIN IMMEDIATE;");
            try {
                for (const auto& feature : pending) {
                    store_sample_acoustic_feature(feature);
                }
                exec("COMMIT;");
                result.samples_updated += static_cast<std::size_t>(std::count_if(pending.begin(), pending.end(), [](const auto& feature) {
                    return feature.descriptor.has_value();
                }));
                pending.clear();
            } catch (...) {
                exec("ROLLBACK;");
                throw;
            }
        };

        // Decoding reads the disk and little else, so it scales; the priority keeps it out of FL's way
        const std::size_t workers = std::clamp<std::size_t>(std::thread::hardware_concurrency() / 2, 1, 6);
        const auto worker_priority = GetThreadPriority(GetCurrentThread());
        std::size_t next_sample = 0;
        while (!cancelled && next_sample < samples.size()) {
            const auto batch_size = std::min<std::size_t>(workers * 4, samples.size() - next_sample);
            std::vector<PendingSampleAcousticFeature> batch(batch_size);
            for (std::size_t index = 0; index < batch_size; ++index) {
                batch[index].sample_key = samples[next_sample + index].sample_key;
                batch[index].path = sample_acoustic_path(samples[next_sample + index]);
            }
            emit_progress(batch.front().path, "analyzing_sample_features");
            std::atomic<std::size_t> claimed{0};
            std::atomic<std::size_t> failed{0};
            const auto analyze_batch = [&]() {
                SetThreadPriority(GetCurrentThread(), worker_priority);
                for (auto index = claimed++; index < batch_size; index = claimed++) {
                    try {
                        if (!batch[index].path.empty()) {
                            batch[index].descriptor = sample::analyze_audio_file(batch[index].path);
                        }
                    } catch (...) {
                        ++failed;
                    }
                }
            };
            std::vector<std::thread> threads;
            for (std::size_t worker = 1; worker < workers; ++worker) {
                threads.emplace_back(analyze_batch);
            }
            analyze_batch();
            for (auto& thread : threads) {
                thread.join();
            }
            result.parse_errors += failed.load();
            for (auto& feature : batch) {
                pending.push_back(std::move(feature));
            }
            if (pending.size() >= 64) {
                commit_pending();
            }
            next_sample += batch_size;
            result.samples_checked += batch_size;
            emit_progress(samples[next_sample - 1].resolved_path.empty() ? std::filesystem::path{} : path_from_text(samples[next_sample - 1].resolved_path), "sample_features_updated");
        }
        commit_pending();
        emit_progress({}, cancelled ? "cancelled" : "complete");
        result.message = cancelled ? "Sample acoustic index build cancelled" : "Sample acoustic index build completed";
        return result;
    }

    ProjectRecord read_project_record(Statement& statement, int start_index = 0) {
        ProjectRecord record;
        int index = start_index;
        record.path = statement.column_text(index++);
        record.file_name = statement.column_text(index++);
        record.folder = statement.column_text(index++);
        record.size = static_cast<std::uintmax_t>(std::max<long long>(0, statement.column_int64(index++)));
        record.modified = statement.column_text(index++);
        record.created_fs = statement.column_text(index++);
        record.sha256 = statement.column_text(index++);
        record.group_key = statement.column_text(index++);
        record.group_name = statement.column_text(index++);
        record.duplicate_reason = statement.column_text(index++);
        record.parsed_at = statement.column_text(index++);
        record.parse_error = statement.column_text(index++);
        record.fl_version = statement.column_text(index++);
        record.fl_build = statement.column_optional_u32(index++);
        record.title = statement.column_text(index++);
        record.comments = statement.column_text(index++);
        record.genre = statement.column_text(index++);
        record.artists = statement.column_text(index++);
        record.created_on = statement.column_text(index++);
        record.time_spent_seconds = statement.column_optional_double(index++);
        record.tempo_bpm = statement.column_optional_double(index++);
        record.key_signature = statement.column_text(index++);
        record.time_signature_summary = statement.column_text(index++);
        record.channel_count = static_cast<std::uint16_t>(std::max<long long>(0, statement.column_int64(index++)));
        record.ppq = static_cast<std::uint16_t>(std::max<long long>(0, statement.column_int64(index++)));
        record.plugin_count = statement.column_size(index++);
        record.sample_count = statement.column_size(index++);
        record.plugin_path_count = statement.column_size(index++);
        record.text_event_count = statement.column_size(index++);
        record.event_count = statement.column_size(index++);
        record.unique_event_ids = statement.column_size(index++);
        record.metadata_json = statement.column_text(index++);
        return record;
    }

    ProjectHistory load_project_history(const std::string& group_key) {
        std::vector<ProjectVersionFile> files;
        Statement statement(*this, R"SQL(
SELECT
    id, path, file_name, folder, size, modified, created_fs, sha256, group_key, group_name, duplicate_reason, parsed_at, parse_error,
    fl_version, fl_build, title, comments, genre, artists, created_on, time_spent_seconds, tempo_bpm, key_signature, time_signature_summary, channel_count, ppq,
    plugin_count, sample_count, plugin_path_count, text_event_count, event_count, unique_event_ids, metadata_json
FROM projects
WHERE group_key = ? AND parse_error IS NULL
ORDER BY datetime(COALESCE(modified, '1970-01-01')) ASC, id ASC
)SQL");
        statement.bind_text(1, group_key);
        while (statement.step_row()) {
            files.push_back(ProjectVersionFile{statement.column_int64(0), read_project_record(statement, 1)});
        }
        return infer_project_history(group_key, std::move(files));
    }

    std::optional<ProjectSnapshot> load_project_snapshot_source(std::int64_t project_id) {
        ProjectSnapshot snapshot;
        snapshot.project_id = project_id;
        {
            Statement statement(*this, R"SQL(
SELECT
    path, file_name, folder, size, modified, created_fs, sha256, group_key, group_name, duplicate_reason, parsed_at, parse_error,
    fl_version, fl_build, title, comments, genre, artists, created_on, time_spent_seconds, tempo_bpm, key_signature, time_signature_summary, channel_count, ppq,
    plugin_count, sample_count, plugin_path_count, text_event_count, event_count, unique_event_ids, metadata_json
FROM projects
WHERE id = ? AND parse_error IS NULL
)SQL");
            statement.bind_int64(1, project_id);
            if (!statement.step_row()) {
                return std::nullopt;
            }
            snapshot.project = read_project_record(statement);
        }
        {
            Statement statement(*this, R"SQL(
SELECT plugin_name, plugin_path, vendor
FROM project_plugins
WHERE project_id = ?
ORDER BY lower(plugin_name), lower(plugin_path), lower(vendor)
)SQL");
            statement.bind_int64(1, project_id);
            while (statement.step_row()) {
                snapshot.plugins.push_back(PluginRecord{
                    statement.column_text(0),
                    statement.column_text(1),
                    statement.column_text(2),
                });
            }
        }
        {
            Statement statement(*this, R"SQL(
SELECT sample_path, tempo_min_bpm, tempo_max_bpm
FROM project_samples
WHERE project_id = ?
ORDER BY lower(sample_path)
)SQL");
            statement.bind_int64(1, project_id);
            while (statement.step_row()) {
                snapshot.samples.push_back(SampleRecord{
                    statement.column_text(0),
                    statement.column_optional_double(1),
                    statement.column_optional_double(2),
                });
            }
        }
        return snapshot;
    }

    std::optional<std::string> load_project_snapshot_cache(const std::string& sha256, int parser_schema_version) {
        Statement statement(*this, R"SQL(
SELECT snapshot_blob
FROM project_snapshots
WHERE sha256 = ? AND parser_schema_version = ?
)SQL");
        statement.bind_text(1, sha256);
        statement.bind_int64(2, parser_schema_version);
        if (!statement.step_row()) {
            return std::nullopt;
        }
        const auto bytes = statement.column_blob(0);
        return std::string(bytes.begin(), bytes.end());
    }

    std::optional<std::string> load_project_diff_cache(const std::string& left_sha256,
                                                       const std::string& right_sha256,
                                                       int diff_schema_version) {
        Statement statement(*this, R"SQL(
SELECT diff_blob
FROM project_diffs
WHERE left_sha256 = ? AND right_sha256 = ? AND diff_schema_version = ?
)SQL");
        statement.bind_text(1, left_sha256);
        statement.bind_text(2, right_sha256);
        statement.bind_int64(3, diff_schema_version);
        if (!statement.step_row()) {
            return std::nullopt;
        }
        const auto bytes = statement.column_blob(0);
        return std::string(bytes.begin(), bytes.end());
    }

    void save_project_snapshot_cache(const std::string& sha256, int parser_schema_version, const std::string& payload) {
        if (sha256.empty() || payload.empty()) {
            return;
        }
        Statement statement(*this, R"SQL(
INSERT INTO project_snapshots(sha256, parser_schema_version, snapshot_blob, updated_at)
VALUES (?, ?, ?, ?)
ON CONFLICT(sha256, parser_schema_version) DO UPDATE SET
    snapshot_blob = excluded.snapshot_blob,
    updated_at = excluded.updated_at
)SQL");
        statement.bind_text(1, sha256);
        statement.bind_int64(2, parser_schema_version);
        statement.bind_blob(3, std::vector<std::uint8_t>(payload.begin(), payload.end()));
        statement.bind_text(4, utc_now_iso());
        statement.step_done();
        exec("DELETE FROM project_snapshots WHERE rowid IN (SELECT rowid FROM project_snapshots ORDER BY updated_at DESC LIMIT -1 OFFSET 128);");
    }

    void save_project_diff_cache(const std::string& left_sha256,
                                 const std::string& right_sha256,
                                 int diff_schema_version,
                                 const std::string& payload) {
        if (left_sha256.empty() || right_sha256.empty() || payload.empty()) {
            return;
        }
        Statement statement(*this, R"SQL(
INSERT INTO project_diffs(left_sha256, right_sha256, diff_schema_version, diff_blob, updated_at)
VALUES (?, ?, ?, ?, ?)
ON CONFLICT(left_sha256, right_sha256, diff_schema_version) DO UPDATE SET
    diff_blob = excluded.diff_blob,
    updated_at = excluded.updated_at
)SQL");
        statement.bind_text(1, left_sha256);
        statement.bind_text(2, right_sha256);
        statement.bind_int64(3, diff_schema_version);
        statement.bind_blob(4, std::vector<std::uint8_t>(payload.begin(), payload.end()));
        statement.bind_text(5, utc_now_iso());
        statement.step_done();
        exec("DELETE FROM project_diffs WHERE rowid IN (SELECT rowid FROM project_diffs ORDER BY updated_at DESC LIMIT -1 OFFSET 256);");
    }

    std::optional<GroupDetail> load_group_detail(const std::string& group_key) {
        GroupDetail detail;
        detail.group_key = group_key;
        std::vector<long long> project_ids;
        Statement projects(*this, R"SQL(
SELECT
    id, path, file_name, folder, size, modified, created_fs, sha256, group_key, group_name, duplicate_reason, parsed_at, parse_error,
    fl_version, fl_build, title, comments, genre, artists, created_on, time_spent_seconds, tempo_bpm, key_signature, time_signature_summary, channel_count, ppq,
    plugin_count, sample_count, plugin_path_count, text_event_count, event_count, unique_event_ids, metadata_json
FROM projects
WHERE group_key = ? AND parse_error IS NULL
ORDER BY datetime(COALESCE(modified, '1970-01-01')) DESC, size DESC
)SQL");
        projects.bind_text(1, group_key);
        while (projects.step_row()) {
            project_ids.push_back(projects.column_int64(0));
            detail.files.push_back(read_project_record(projects, 1));
        }
        if (detail.files.empty()) {
            return std::nullopt;
        }
        detail.representative_project_id = project_ids.front();
        detail.representative = detail.files.front();
        detail.user_state = load_user_state(group_key);

        {
            Statement statement(*this, R"SQL(
SELECT
    checked_at, checked_sample_count, missing_sample_count, unresolved_sample_count, deferred_sample_count,
    checked_plugin_path_count, missing_plugin_path_count, unresolved_plugin_path_count, deferred_plugin_path_count
FROM project_health
WHERE project_id = ?
)SQL");
            statement.bind_int64(1, detail.representative_project_id);
            if (statement.step_row()) {
                detail.health.checked_at = statement.column_text(0);
                detail.health.checked_sample_count = statement.column_size(1);
                detail.health.missing_sample_count = statement.column_size(2);
                detail.health.unresolved_sample_count = statement.column_size(3);
                detail.health.deferred_sample_count = statement.column_size(4);
                detail.health.checked_plugin_path_count = statement.column_size(5);
                detail.health.missing_plugin_path_count = statement.column_size(6);
                detail.health.unresolved_plugin_path_count = statement.column_size(7);
                detail.health.deferred_plugin_path_count = statement.column_size(8);
            }
        }
        {
            Statement statement(*this, R"SQL(
SELECT kind, label, path, exists_on_disk, resolved_path, status, reason
FROM project_health_items
WHERE project_id = ?
ORDER BY kind, status, lower(path)
)SQL");
            statement.bind_int64(1, detail.representative_project_id);
            while (statement.step_row()) {
                detail.health_items.push_back(HealthItemRecord{
                    statement.column_text(0),
                    statement.column_text(1),
                    statement.column_text(2),
                    statement.column_int64(3) != 0,
                    statement.column_text(4),
                    statement.column_text(5),
                    statement.column_text(6),
                });
            }
        }
        {
            Statement statement(*this, "SELECT plugin_name, plugin_path, vendor FROM project_plugins WHERE project_id = ? ORDER BY lower(plugin_name), lower(vendor)");
            statement.bind_int64(1, detail.representative_project_id);
            while (statement.step_row()) {
                detail.plugins.push_back(PluginRecord{statement.column_text(0), statement.column_text(1), statement.column_text(2)});
            }
        }
        {
            Statement statement(*this, "SELECT sample_path FROM project_samples WHERE project_id = ? ORDER BY lower(sample_path)");
            statement.bind_int64(1, detail.representative_project_id);
            while (statement.step_row()) {
                detail.samples.push_back(SampleRecord{statement.column_text(0), {}, {}});
            }
        }
        {
            // Go through and sort out any samples that were put on hold during the scan.
            // Build the sample search index ONCE and reuse it; otherwise big session with many
            // unresolved samples would rescan every configured search folder per
            // sample, pegging the CPU and stalling the project view load..
            std::unordered_set<std::string> resolved_health_sample_paths;
            for (const auto& item : detail.health_items) {
                if (item.kind == "sample") {
                    resolved_health_sample_paths.insert(item.path);
                }
            }
            std::vector<std::string> pending_samples;
            pending_samples.reserve(detail.samples.size());
            for (const auto& sample : detail.samples) {
                if (!resolved_health_sample_paths.contains(sample.sample_path)) {
                    pending_samples.push_back(sample.sample_path);
                }
            }
            if (!pending_samples.empty()) {
                HealthBuildContext context;
                context.check_filesystem = true;
                context.sample_search_roots = sample_search_roots;
                context.enable_filename_search = !context.sample_search_roots.empty();
                if (context.enable_filename_search) {
                    for (const auto& sample_path : pending_samples) {
                        const auto key = file_name_key(path_from_text(normalized_disk_path(sample_path)));
                        if (!key.empty()) {
                            context.wanted_sample_names.insert(key);
                        }
                    }
                    context.enable_filename_search = !context.wanted_sample_names.empty();
                }
                build_sample_index(context);
                for (const auto& sample_path : pending_samples) {
                    const auto resolution = load_sample_resolution(sample_path, &context);
                    if (resolution.status != "found" || resolution.resolved_path.empty()) {
                        continue;
                    }
                    detail.health_items.push_back(HealthItemRecord{
                        "sample",
                        path_leaf(sample_path),
                        sample_path,
                        true,
                        resolution.resolved_path,
                        resolution.status,
                        resolution.reason,
                    });
                }
            }
        }
        {
            Statement statement(*this, R"SQL(
SELECT
    pattern_id, pattern_name, tempo_bpm, ppq, key_signature, key_root, key_mode, key_confidence,
    note_count, channel_count, duration_ticks, duration_beats, pitch_min, pitch_max, notes_json, channels_json
FROM project_midi_patterns
WHERE project_id = ?
ORDER BY pattern_id
)SQL");
            statement.bind_int64(1, detail.representative_project_id);
            while (statement.step_row()) {
                MidiPatternRecord pattern;
                int index = 0;
                pattern.pattern_id = static_cast<std::uint32_t>(std::max<long long>(0, statement.column_int64(index++)));
                pattern.pattern_name = statement.column_text(index++);
                pattern.tempo_bpm = statement.column_optional_double(index++);
                pattern.ppq = static_cast<std::uint16_t>(std::max<long long>(0, statement.column_int64(index++)));
                pattern.key_signature = statement.column_text(index++);
                pattern.key_root = statement.column_text(index++);
                pattern.key_mode = statement.column_text(index++);
                pattern.key_confidence = statement.column_optional_double(index++).value_or(0.0);
                pattern.note_count = statement.column_size(index++);
                pattern.channel_count = statement.column_size(index++);
                pattern.duration_ticks = static_cast<std::uint32_t>(std::max<long long>(0, statement.column_int64(index++)));
                pattern.duration_beats = statement.column_optional_double(index++).value_or(0.0);
                pattern.pitch_min = statement.column_optional_u16(index++);
                pattern.pitch_max = statement.column_optional_u16(index++);
                pattern.notes_json = statement.column_text(index++);
                pattern.channels_json = statement.column_text(index++);
                detail.midi_patterns.push_back(std::move(pattern));
            }
        }
        return detail;
    }

    std::optional<PlaylistPreviewContext> load_playlist_preview_context(const std::string& group_key) {
        PlaylistPreviewContext ctx;
        std::int64_t representative_id = 0;
        {
            Statement statement(*this, R"SQL(
SELECT id, path
FROM projects
WHERE group_key = ? AND parse_error IS NULL
ORDER BY datetime(COALESCE(modified, '1970-01-01')) DESC, size DESC
LIMIT 1
)SQL");
            statement.bind_text(1, group_key);
            if (statement.step_row()) {
                representative_id = statement.column_int64(0);
                ctx.representative_path = statement.column_text(1);
            }
        }
        if (representative_id == 0) {
            return std::nullopt;
        }
        {
            Statement statement(*this, R"SQL(
SELECT kind, label, path, exists_on_disk, resolved_path, status, reason
FROM project_health_items
WHERE project_id = ? AND kind = 'sample'
ORDER BY status, lower(path)
)SQL");
            statement.bind_int64(1, representative_id);
            while (statement.step_row()) {
                ctx.health_items.push_back(HealthItemRecord{
                    statement.column_text(0),
                    statement.column_text(1),
                    statement.column_text(2),
                    statement.column_int64(3) != 0,
                    statement.column_text(4),
                    statement.column_text(5),
                    statement.column_text(6),
                });
            }
        }
        return ctx;
    }

    std::vector<ScanErrorRecord> load_scan_errors(std::size_t limit) {
        Statement statement(*this, R"SQL(
SELECT id, created_at, path, message
FROM scan_errors
ORDER BY datetime(created_at) DESC, id DESC
LIMIT ?
)SQL");
        statement.bind_size(1, limit);
        std::vector<ScanErrorRecord> errors;
        while (statement.step_row()) {
            ScanErrorRecord record;
            record.id = statement.column_int64(0);
            record.created_at = statement.column_text(1);
            record.path = statement.column_text(2);
            record.message = statement.column_text(3);
            errors.push_back(std::move(record));
        }
        return errors;
    }

    UserStateRecord load_user_state(const std::string& group_key) {
        UserStateRecord state;
        state.group_key = group_key;
        Statement statement(*this, R"SQL(
SELECT favorite, ignored, tags, notes, updated_at
FROM project_user_state
WHERE group_key = ?
)SQL");
        statement.bind_text(1, group_key);
        if (statement.step_row()) {
            state.favorite = statement.column_int64(0) != 0;
            state.ignored = statement.column_int64(1) != 0;
            state.tags = statement.column_text(2);
            state.notes = statement.column_text(3);
            state.updated_at = statement.column_text(4);
        }
        return state;
    }

    void save_user_state(const UserStateRecord& state) {
        if (state.group_key.empty()) {
            throw std::runtime_error("user state group key is empty");
        }
        Statement statement(*this, R"SQL(
INSERT INTO project_user_state(group_key, favorite, ignored, tags, notes, updated_at)
VALUES (?, ?, ?, ?, ?, ?)
ON CONFLICT(group_key) DO UPDATE SET
    favorite = excluded.favorite,
    ignored = excluded.ignored,
    tags = excluded.tags,
    notes = excluded.notes,
    updated_at = excluded.updated_at
)SQL");
        statement.bind_text(1, state.group_key);
        statement.bind_int64(2, state.favorite ? 1 : 0);
        statement.bind_int64(3, state.ignored ? 1 : 0);
        statement.bind_text(4, normalize_tags(state.tags));
        statement.bind_text(5, state.notes);
        statement.bind_text(6, state.updated_at.empty() ? utc_now_iso() : state.updated_at);
        statement.step_done();
    }
};

CatalogStore::CatalogStore(std::filesystem::path sqlite_dll_path) : impl_(new Impl(sqlite_dll_path)) {}

CatalogStore::~CatalogStore() {
    delete impl_;
}

void CatalogStore::open(const std::filesystem::path& database_path) {
    impl_->open(database_path);
}

void CatalogStore::close() {
    if (impl_->db) {
        impl_->sqlite3_close(impl_->db);
        impl_->db = nullptr;
    }
}

void CatalogStore::set_sample_search_roots(std::vector<std::filesystem::path> roots) {
    impl_->sample_search_roots = normalized_search_roots(roots);
}

void CatalogStore::ensure_schema() {
    impl_->exec(std::string(schema_sql()));
    impl_->apply_schema_migrations();
    impl_->merge_duplicate_project_paths();
    impl_->correct_stored_file_times();
}

void CatalogStore::upsert_project(const ProjectCatalogEntry& entry) {
    impl_->exec("BEGIN IMMEDIATE;");
    try {
        const auto project_id = impl_->upsert_project_row(entry.project);
        impl_->replace_side_tables(project_id, entry);
        impl_->exec("COMMIT;");
    } catch (...) {
        impl_->exec("ROLLBACK;");
        throw;
    }
}

std::vector<CatalogRoot> CatalogStore::catalog_roots() {
    return impl_->load_catalog_roots();
}

ScanStats CatalogStore::sync_catalog_roots(ScanProgressCallback progress_callback) {
    ScanFolderOptions options;
    options.write_log = false;
    options.retry_failed = false;
    options.record_root = false;
    ScanStats total;
    // Runs while FL may be playing
    const auto thread_priority = GetThreadPriority(GetCurrentThread());
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    struct PriorityGuard {
        int priority;
        ~PriorityGuard() { SetThreadPriority(GetCurrentThread(), priority); }
    } restore_priority{thread_priority};
    for (const auto& root : impl_->load_catalog_roots()) {
        // An unplugged drive is not a deleted folder
        std::error_code error;
        if (!std::filesystem::is_directory(root.path, error)) {
            continue;
        }
        const auto stats = scan_folder(root.path, root.recursive, progress_callback, options);
        total.files_seen += stats.files_seen;
        total.projects_upserted += stats.projects_upserted;
        total.projects_skipped += stats.projects_skipped;
        total.parse_errors += stats.parse_errors;
        total.timing.total_us += stats.timing.total_us;
        if (stats.cancelled) {
            total.cancelled = true;
            break;
        }
    }
    // Similarity works without being asked to prepare, including after an update changes how it measures
    if (!total.cancelled) {
        total.cancelled = impl_->build_midi_features(progress_callback).cancelled
            || impl_->build_sample_features(progress_callback).cancelled;
    }
    return total;
}

ScanStats CatalogStore::scan_folder(const std::filesystem::path& requested_folder, bool recursive, ScanProgressCallback progress_callback, ScanFolderOptions scan_options) {
    // Catalog paths must survive a different working directory
    std::error_code absolute_error;
    auto folder = std::filesystem::absolute(requested_folder, absolute_error).lexically_normal();
    if (absolute_error) {
        folder = requested_folder;
    }
    folder = path_from_text(Impl::canonical_project_path(path_to_text(folder)));
    if (scan_options.record_root) {
        impl_->record_catalog_root(path_to_text(folder), recursive);
    }
    ScanStats stats;
    const auto scan_start = std::chrono::steady_clock::now();
    auto elapsed_us = [](const auto& start) {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
    };
    flp::ParseOptions options;
    options.keep_events = false;
    options.include_text_events = false;
    options.include_embedded_strings = false;
    options.include_plugin_details = false;
    options.include_note_names = false;
    bool cancelled = false;
    std::size_t total_files = 0;
    constexpr std::size_t batch_size = 50;
    HealthBuildContext health_context;
    // Initial scan records deferred health; full disk search stays explicit
    health_context.check_filesystem = false;
    std::ofstream scan_log;

    auto absolute_path_quietly = [](const std::filesystem::path& path) {
        std::error_code error;
        const auto absolute = std::filesystem::absolute(path, error);
        return error ? path : absolute;
    };

    auto open_scan_log_at = [&](const std::filesystem::path& path) {
        const auto absolute = absolute_path_quietly(path);
        std::error_code directory_error;
        const auto parent = absolute.parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, directory_error);
        }
        scan_log.open(absolute, std::ios::out | std::ios::trunc);
        if (!scan_log) {
            scan_log.clear();
            return false;
        }
        stats.log_path = absolute;
        return true;
    };

    if (scan_options.write_log) {
        const auto log_name = std::string("session_atlas_scan_") + local_now_filename_stamp() + ".txt";
        auto log_base = impl_->database_path.parent_path();
        if (log_base.empty()) {
            log_base = folder;
        }
        if (!open_scan_log_at(log_base / log_name) && log_base != folder) {
            open_scan_log_at(folder / log_name);
        }
    } else {
        scan_log.setstate(std::ios::failbit);
    }

    auto flush_log = [&]() {
        if (scan_log) {
            scan_log.flush();
        }
    };

    auto write_log_comment = [&](const std::string& line) {
        if (!scan_log) {
            return;
        }
        scan_log << "# " << line << "\n";
        flush_log();
    };

    auto write_log_summary = [&]() {
        if (!scan_log) {
            return;
        }
        scan_log << "# summary"
                 << " files_seen=" << stats.files_seen
                 << " projects_upserted=" << stats.projects_upserted
                 << " projects_skipped=" << stats.projects_skipped
                 << " parse_errors=" << stats.parse_errors
                 << " cancelled=" << (stats.cancelled ? 1 : 0)
                 << " total_ms=" << timing_ms_text(stats.timing.total_us)
                 << " discover_ms=" << timing_ms_text(stats.timing.discover_us)
                 << " cache_check_ms=" << timing_ms_text(stats.timing.cache_check_us)
                 << " parse_ms=" << timing_ms_text(stats.timing.parse_us)
                 << " build_entry_ms=" << timing_ms_text(stats.timing.build_entry_us)
                 << " health_ms=" << timing_ms_text(stats.timing.health_us)
                 << " db_write_ms=" << timing_ms_text(stats.timing.db_write_us)
                 << " error_write_ms=" << timing_ms_text(stats.timing.error_write_us)
                 << "\n";
        flush_log();
    };

    auto write_project_log_row = [&](const std::filesystem::path& path,
                                     const std::string& status,
                                     const ScanTimingStats& timing,
                                     std::uint64_t total_us,
                                     std::uintmax_t size_bytes,
                                     const ProjectCatalogEntry* entry,
                                     const std::string& message) {
        if (!scan_log) {
            return;
        }
        std::size_t event_count = 0;
        std::size_t plugin_count = 0;
        std::size_t sample_count = 0;
        std::size_t midi_pattern_count = 0;
        std::size_t midi_note_count = 0;
        if (entry) {
            event_count = entry->project.event_count;
            plugin_count = entry->plugins.size();
            sample_count = entry->samples.size();
            midi_pattern_count = entry->midi_patterns.size();
            for (const auto& pattern : entry->midi_patterns) {
                midi_note_count += pattern.note_count;
            }
        }
        scan_log << stats.files_seen << "\t"
                 << total_files << "\t"
                 << tsv_cell(status) << "\t"
                 << timing_ms_text(total_us) << "\t"
                 << timing_ms_text(timing.cache_check_us) << "\t"
                 << timing_ms_text(timing.parse_us) << "\t"
                 << timing_ms_text(timing.build_entry_us) << "\t"
                 << timing_ms_text(timing.health_us) << "\t"
                 << timing_ms_text(timing.db_write_us) << "\t"
                 << timing_ms_text(timing.error_write_us) << "\t"
                 << size_bytes << "\t"
                 << event_count << "\t"
                 << plugin_count << "\t"
                 << sample_count << "\t"
                 << midi_pattern_count << "\t"
                 << midi_note_count << "\t"
                 << tsv_cell(path_to_text(path)) << "\t"
                 << tsv_cell(message) << "\n";
        flush_log();
    };

    write_log_comment("Session Atlas scan log");
    write_log_comment("started_utc=" + utc_now_iso());
    write_log_comment("folder=" + path_to_text(folder));
    write_log_comment(std::string("recursive=") + (recursive ? "1" : "0"));
    if (!stats.log_path.empty()) {
        write_log_comment("log_path=" + path_to_text(stats.log_path));
    }
    if (scan_log) {
        scan_log << "index\ttotal_files\tstatus\ttotal_ms\tcache_check_ms\tparse_ms\tbuild_entry_ms\thealth_ms\tdb_write_ms\terror_write_ms\tsize_bytes\tevents\tplugins\tsamples\tmidi_patterns\tmidi_notes\tpath\tmessage\n";
        flush_log();
    }

    auto emit_progress = [&](const std::filesystem::path& path, std::string phase, std::string message = {}) {
        if (!progress_callback || cancelled) {
            return;
        }
        ScanProgress progress;
        progress.total_files = total_files;
        progress.files_seen = stats.files_seen;
        progress.projects_upserted = stats.projects_upserted;
        progress.projects_skipped = stats.projects_skipped;
        progress.parse_errors = stats.parse_errors;
        progress.current_path = path;
        progress.phase = std::move(phase);
        progress.message = std::move(message);
        if (!progress_callback(progress)) {
            cancelled = true;
            stats.cancelled = true;
        }
    };

    auto collect_files = [&]() {
        std::vector<std::filesystem::path> files;
        const auto options = std::filesystem::directory_options::skip_permission_denied;
        std::error_code error;
        if (recursive) {
            std::filesystem::recursive_directory_iterator iterator(folder, options, error);
            const std::filesystem::recursive_directory_iterator end;
            while (!cancelled && iterator != end) {
                if (error) {
                    error.clear();
                    iterator.increment(error);
                    continue;
                }
                std::error_code status_error;
                if (iterator->is_regular_file(status_error) && is_flp_path(iterator->path())) {
                    files.push_back(iterator->path());
                }
                iterator.increment(error);
            }
        } else {
            std::filesystem::directory_iterator iterator(folder, options, error);
            const std::filesystem::directory_iterator end;
            while (!cancelled && iterator != end) {
                if (error) {
                    error.clear();
                    iterator.increment(error);
                    continue;
                }
                std::error_code status_error;
                if (iterator->is_regular_file(status_error) && is_flp_path(iterator->path())) {
                    files.push_back(iterator->path());
                }
                iterator.increment(error);
            }
        }
        std::sort(files.begin(), files.end(), [](const auto& left, const auto& right) {
            return lower_text(path_to_text(left)) < lower_text(path_to_text(right));
        });
        return files;
    };

    bool batch_open = false;
    std::size_t batch_writes = 0;
    auto begin_batch = [&]() {
        if (!batch_open) {
            impl_->exec("BEGIN IMMEDIATE;");
            batch_open = true;
            batch_writes = 0;
        }
    };
    auto commit_batch = [&]() {
        if (batch_open) {
            impl_->exec("COMMIT;");
            batch_open = false;
            batch_writes = 0;
        }
    };
    auto rollback_batch = [&]() {
        if (batch_open) {
            impl_->exec("ROLLBACK;");
            batch_open = false;
            batch_writes = 0;
        }
    };
    auto rollback_batch_quietly = [&]() {
        try {
            rollback_batch();
        } catch (...) {
            batch_open = false;
            batch_writes = 0;
        }
    };
    auto mark_batch_write = [&]() {
        ++batch_writes;
        if (batch_writes >= batch_size) {
            commit_batch();
        }
    };

    auto run_project_write = [&](const ProjectCatalogEntry& entry,
                                 const std::vector<std::string>& parse_warnings,
                                 const std::filesystem::path& path,
                                 ScanTimingStats* file_timing) {
        write_log_comment("phase=health_start path=" + path_to_text(path));
        const auto health_start = std::chrono::steady_clock::now();
        const auto health = build_health(entry, &health_context);
        const auto health_us = elapsed_us(health_start);
        write_log_comment("phase=health_done ms=" + timing_ms_text(health_us) + " path=" + path_to_text(path));
        stats.timing.health_us += health_us;
        if (file_timing) {
            file_timing->health_us += health_us;
        }
        emit_progress(path, "upserting");

        write_log_comment("phase=db_write_start path=" + path_to_text(path));
        const auto write_start = std::chrono::steady_clock::now();
        // Batch transaction for speed, per-project savepoint for isolated failures
        begin_batch();
        impl_->exec("SAVEPOINT scan_project;");
        try {
            const auto project_id = impl_->upsert_project_row(entry.project);
            impl_->replace_side_tables(project_id, entry, &health);
            impl_->sync_scan_warning(path, parse_warnings);
            impl_->exec("RELEASE scan_project;");
            mark_batch_write();
            const auto db_write_us = elapsed_us(write_start);
            stats.timing.db_write_us += db_write_us;
            if (file_timing) {
                file_timing->db_write_us += db_write_us;
            }
            write_log_comment("phase=db_write_done ms=" + timing_ms_text(db_write_us) + " path=" + path_to_text(path));
        } catch (...) {
            const auto db_write_us = elapsed_us(write_start);
            stats.timing.db_write_us += db_write_us;
            if (file_timing) {
                file_timing->db_write_us += db_write_us;
            }
            write_log_comment("phase=db_write_error ms=" + timing_ms_text(db_write_us) + " path=" + path_to_text(path));
            try {
                impl_->exec("ROLLBACK TO scan_project;");
                impl_->exec("RELEASE scan_project;");
            } catch (...) {
                rollback_batch_quietly();
            }
            throw;
        }
    };

    auto record_scan_error = [&](const std::filesystem::path& path, const std::string& message, ScanTimingStats* file_timing) {
        const auto error_write_start = std::chrono::steady_clock::now();
        begin_batch();
        impl_->record_scan_error(path, message);
        impl_->mark_project_parse_error(path, message);
        mark_batch_write();
        const auto error_write_us = elapsed_us(error_write_start);
        stats.timing.error_write_us += error_write_us;
        if (file_timing) {
            file_timing->error_write_us += error_write_us;
        }
    };

    emit_progress({}, "discovering");
    const auto discover_start = std::chrono::steady_clock::now();
    auto files = collect_files();
    stats.timing.discover_us += elapsed_us(discover_start);
    const auto discovered_files = files.size();
    if (demo::enabled && files.size() > demo::project_limit) {
        files.resize(demo::project_limit);
        write_log_comment("demo_project_file_limit=" + std::to_string(demo::project_limit)
                          + " discovered_files=" + std::to_string(discovered_files));
    }
    total_files = files.size();
    emit_progress({}, cancelled ? "cancelled" : "discovered");
    if (cancelled) {
        rollback_batch_quietly();
        emit_progress({}, "cancelled");
        stats.timing.total_us = elapsed_us(scan_start);
        write_log_summary();
        return stats;
    }

    auto process = [&](const std::filesystem::path& path) {
        if (cancelled) {
            return;
        }
        ++stats.files_seen;
        write_log_comment("current_path=" + path_to_text(path));
        ScanTimingStats file_timing;
        const auto file_start = std::chrono::steady_clock::now();
        std::uintmax_t size_bytes = 0;
        {
            std::error_code size_error;
            const auto measured_size = std::filesystem::file_size(path, size_error);
            if (!size_error) {
                size_bytes = measured_size;
            }
        }
        const auto cache_check_start = std::chrono::steady_clock::now();
        const auto current = impl_->cataloged_project_current(path)
            || (!scan_options.retry_failed && impl_->cataloged_failure_unchanged(path));
        const auto cache_check_us = elapsed_us(cache_check_start);
        stats.timing.cache_check_us += cache_check_us;
        file_timing.cache_check_us += cache_check_us;
        if (current) {
            ++stats.projects_skipped;
            write_project_log_row(path, "skipped", file_timing, elapsed_us(file_start), size_bytes, nullptr, "unchanged");
            emit_progress(path, "skipped");
            return;
        }
        emit_progress(path, "parsing");
        if (cancelled) {
            write_project_log_row(path, "cancelled", file_timing, elapsed_us(file_start), size_bytes, nullptr, "cancelled before parse");
            return;
        }
        try {
            write_log_comment("phase=parse_start path=" + path_to_text(path));
            const auto parse_start = std::chrono::steady_clock::now();
            const auto metadata = flp::parse_file(path, options);
            const auto parse_us = elapsed_us(parse_start);
            write_log_comment("phase=parse_done ms=" + timing_ms_text(parse_us) + " path=" + path_to_text(path));
            stats.timing.parse_us += parse_us;
            file_timing.parse_us += parse_us;
            write_log_comment("phase=build_entry_start path=" + path_to_text(path));
            const auto build_start = std::chrono::steady_clock::now();
            BuildEntryOptions build_options;
            const auto entry = build_entry(metadata, build_options);
            const auto build_entry_us = elapsed_us(build_start);
            write_log_comment("phase=build_entry_done ms=" + timing_ms_text(build_entry_us) + " path=" + path_to_text(path));
            stats.timing.build_entry_us += build_entry_us;
            file_timing.build_entry_us += build_entry_us;
            emit_progress(path, "checking_health");
            if (cancelled) {
                write_project_log_row(path, "cancelled", file_timing, elapsed_us(file_start), size_bytes, &entry, "cancelled before database write");
                return;
            }
            run_project_write(entry, metadata.data_chunk.warnings, path, &file_timing);
            ++stats.projects_upserted;
            write_project_log_row(path, "upserted", file_timing, elapsed_us(file_start), size_bytes, &entry, {});
            emit_progress(path, "upserted");
        } catch (const std::exception& error) {
            ++stats.parse_errors;
            record_scan_error(path, error.what(), &file_timing);
            write_project_log_row(path, "error", file_timing, elapsed_us(file_start), size_bytes, nullptr, error.what());
            emit_progress(path, "error", error.what());
        } catch (...) {
            ++stats.parse_errors;
            record_scan_error(path, "Unknown scan error", &file_timing);
            write_project_log_row(path, "error", file_timing, elapsed_us(file_start), size_bytes, nullptr, "Unknown scan error");
            emit_progress(path, "error", "Unknown scan error");
        }
    };

    try {
        for (const auto& path : files) {
            if (cancelled) {
                break;
            }
            process(path);
        }
        commit_batch();
    } catch (...) {
        rollback_batch_quietly();
        throw;
    }
    stats.timing.total_us = elapsed_us(scan_start);
    emit_progress({}, cancelled ? "cancelled" : "complete");
    write_log_summary();
    return stats;
}

GroupQueryResult CatalogStore::query_groups(const CatalogQueryOptions& options) {
    return impl_->query_groups(options);
}

CatalogStats CatalogStore::load_stats() {
    return impl_->load_stats();
}

CatalogLookups CatalogStore::load_lookups(std::size_t limit) {
    return impl_->load_lookups(limit);
}

CatalogAnalytics CatalogStore::load_analytics(std::size_t limit, double tempo_bucket_size) {
    return impl_->load_analytics(limit, tempo_bucket_size);
}

SampleLibraryStats CatalogStore::load_sample_library_stats() {
    return impl_->load_sample_library_stats();
}

SampleQueryResult CatalogStore::query_samples(const SampleQueryOptions& options) {
    return impl_->query_samples(options);
}

std::vector<SampleRow> CatalogStore::hydrate_sample_rows(std::vector<SampleRow> rows, std::function<bool()> cancellation_requested) {
    impl_->hydrate_sample_rows_on_demand(rows, std::move(cancellation_requested));
    return rows;
}

SampleSimilarityResult CatalogStore::find_similar_samples(const SampleSimilarityOptions& options) {
    return impl_->find_similar_samples(options);
}

std::vector<SampleSourceProject> CatalogStore::load_sample_source_projects(const std::string& sample_path, std::size_t limit) {
    return impl_->load_sample_source_projects(sample_path, limit);
}

SampleResolution CatalogStore::load_sample_resolution(const std::string& sample_path) {
    return impl_->load_sample_resolution(sample_path);
}

MidiLibraryStats CatalogStore::load_midi_library_stats() {
    return impl_->load_midi_library_stats();
}

MidiPatternQueryResult CatalogStore::query_midi_patterns(const MidiPatternQueryOptions& options) {
    return impl_->query_midi_patterns(options);
}

MidiSimilarityResult CatalogStore::find_similar_midi_patterns(const MidiSimilarityOptions& options) {
    return impl_->find_similar_midi_patterns(options);
}

std::optional<MidiPatternRow> CatalogStore::load_midi_pattern_detail(std::int64_t pattern_row_id) {
    return impl_->load_midi_pattern_detail(pattern_row_id);
}

HealthIssueQueryResult CatalogStore::query_health_issues(const HealthIssueQueryOptions& options) {
    return impl_->query_health_issues(options);
}

HealthRefreshResult CatalogStore::refresh_health_for_project(std::int64_t project_id, ScanProgressCallback progress_callback) {
    if (project_id <= 0) {
        return {};
    }
    return impl_->refresh_health_for_project_ids({project_id}, std::move(progress_callback));
}

HealthRefreshResult CatalogStore::refresh_health_for_group(const std::string& group_key, ScanProgressCallback progress_callback) {
    if (group_key.empty()) {
        return {};
    }
    return impl_->refresh_health_for_project_ids(impl_->project_ids_for_group(group_key), std::move(progress_callback));
}

HealthRefreshResult CatalogStore::refresh_health_for_all(ScanProgressCallback progress_callback) {
    return impl_->refresh_health_for_project_ids(impl_->all_project_ids(), std::move(progress_callback));
}

CatalogMaintenanceStatus CatalogStore::load_maintenance_status() {
    return impl_->load_maintenance_status();
}

CatalogMaintenanceResult CatalogStore::optimize_database() {
    return impl_->optimize_database();
}

CatalogMaintenanceResult CatalogStore::vacuum_database() {
    return impl_->vacuum_database();
}

CatalogMaintenanceResult CatalogStore::prune_deleted_projects() {
    return impl_->prune_deleted_projects();
}

CatalogMaintenanceResult CatalogStore::rescan_changed_projects(ScanProgressCallback progress_callback) {
    return impl_->rescan_changed_projects(std::move(progress_callback));
}

CatalogMaintenanceResult CatalogStore::build_midi_features(ScanProgressCallback progress_callback) {
    return impl_->build_midi_features(std::move(progress_callback));
}

CatalogMaintenanceResult CatalogStore::build_sample_features(ScanProgressCallback progress_callback) {
    return impl_->build_sample_features(std::move(progress_callback));
}

std::optional<GroupDetail> CatalogStore::load_group_detail(const std::string& group_key) {
    return impl_->load_group_detail(group_key);
}

std::optional<PlaylistPreviewContext> CatalogStore::load_playlist_preview_context(const std::string& group_key) {
    return impl_->load_playlist_preview_context(group_key);
}

ProjectHistory CatalogStore::load_project_history(const std::string& group_key) {
    return impl_->load_project_history(group_key);
}

std::optional<ProjectSnapshot> CatalogStore::load_project_snapshot_source(std::int64_t project_id) {
    return impl_->load_project_snapshot_source(project_id);
}

std::optional<std::string> CatalogStore::load_project_snapshot_cache(const std::string& sha256, int parser_schema_version) {
    return impl_->load_project_snapshot_cache(sha256, parser_schema_version);
}

std::optional<std::string> CatalogStore::load_project_diff_cache(const std::string& left_sha256,
                                                                 const std::string& right_sha256,
                                                                 int diff_schema_version) {
    return impl_->load_project_diff_cache(left_sha256, right_sha256, diff_schema_version);
}

void CatalogStore::save_project_snapshot_cache(const std::string& sha256, int parser_schema_version, const std::string& payload) {
    impl_->save_project_snapshot_cache(sha256, parser_schema_version, payload);
}

void CatalogStore::save_project_diff_cache(const std::string& left_sha256,
                                           const std::string& right_sha256,
                                           int diff_schema_version,
                                           const std::string& payload) {
    impl_->save_project_diff_cache(left_sha256, right_sha256, diff_schema_version, payload);
}

std::vector<ScanErrorRecord> CatalogStore::load_scan_errors(std::size_t limit) {
    return impl_->load_scan_errors(limit);
}

UserStateRecord CatalogStore::load_user_state(const std::string& group_key) {
    return impl_->load_user_state(group_key);
}

void CatalogStore::save_user_state(const UserStateRecord& state) {
    impl_->save_user_state(state);
}

}  // namespace session_atlas::catalog
