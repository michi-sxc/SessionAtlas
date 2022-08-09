#pragma once

#include <string>

namespace session_atlas::cli {

#ifdef _WIN32
inline std::wstring widen_arg(const char* value) {
    std::wstring wide;
    while (*value) {
        wide.push_back(static_cast<wchar_t>(*value));
        ++value;
    }
    return wide;
}

inline bool equals_arg(const std::wstring& arg, const char* value) {
    return arg == widen_arg(value);
}

inline std::string narrow_arg(const std::wstring& value) {
    std::string text;
    text.reserve(value.size());
    for (const auto ch : value) {
        text.push_back(static_cast<char>(ch));
    }
    return text;
}
#else
inline bool equals_arg(const std::string& arg, const char* value) {
    return arg == value;
}

inline std::string narrow_arg(const std::string& value) {
    return value;
}
#endif

}  // namespace session_atlas::cli
