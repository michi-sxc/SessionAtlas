#include "catalog_actions.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <filesystem>
#include <cstring>
#include <string>
#include <utility>

namespace session_atlas::catalog {
namespace {

std::string wide_to_utf8(const std::wstring& value) {
    if (value.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string output(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), output.data(), size, nullptr, nullptr);
    return output;
}

std::wstring utf8_to_wide(const std::string& value) {
    if (value.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1, nullptr, 0);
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

std::string path_text(const std::filesystem::path& path) {
    return wide_to_utf8(path.wstring());
}

std::wstring explorer_path() {
    std::wstring buffer(MAX_PATH, L'\0');
    const auto length = GetWindowsDirectoryW(buffer.data(), static_cast<UINT>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return L"explorer.exe";
    }
    buffer.resize(length);
    return buffer + L"\\explorer.exe";
}

FileActionResult shell_open(const std::filesystem::path& path, const std::wstring& parameters, std::string action) {
    FileActionResult result;
    result.action = std::move(action);
    result.target = path_text(path);
    const auto file = path.wstring();
    const auto code = reinterpret_cast<intptr_t>(ShellExecuteW(nullptr, L"open", file.c_str(), parameters.empty() ? nullptr : parameters.c_str(), nullptr, SW_SHOWNORMAL));
    result.ok = code > 32;
    result.message = result.ok ? "Action launched" : "ShellExecute failed with code " + std::to_string(code);
    return result;
}

FileActionResult explorer_select(const std::filesystem::path& target) {
    FileActionResult result;
    result.action = "reveal_path";
    result.target = path_text(target);
    const auto parameter = std::wstring(L"/select,\"") + target.wstring() + L"\"";
    const auto explorer = explorer_path();
    const auto code = reinterpret_cast<intptr_t>(ShellExecuteW(nullptr, L"open", explorer.c_str(), parameter.c_str(), nullptr, SW_SHOWNORMAL));
    result.ok = code > 32;
    result.message = result.ok ? "Action launched" : "Explorer select failed with code " + std::to_string(code);
    return result;
}

}

FileActionResult open_path(const std::filesystem::path& path) {
    FileActionResult result;
    result.action = "open_path";
    result.target = path_text(path);
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        result.message = "Path does not exist";
        return result;
    }
    return shell_open(path, {}, result.action);
}

FileActionResult reveal_path(const std::filesystem::path& path) {
    FileActionResult result;
    result.action = "reveal_path";
    result.target = path_text(path);
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        result.message = "Path does not exist";
        return result;
    }

    auto absolute = std::filesystem::absolute(path, error);
    if (error) {
        absolute = path;
    }
    absolute.make_preferred();

    auto launched = explorer_select(absolute);
    if (launched.ok) {
        return launched;
    }

    PIDLIST_ABSOLUTE item = nullptr;
    SFGAOF attributes = 0;
    const auto parse_result = SHParseDisplayName(absolute.wstring().c_str(), nullptr, &item, 0, &attributes);
    if (SUCCEEDED(parse_result) && item) {
        PIDLIST_ABSOLUTE folder = ILClone(item);
        if (folder && ILRemoveLastID(folder)) {
            const PCUITEMID_CHILD child = ILFindLastID(item);
            PCUITEMID_CHILD children[] = {child};
            const auto select_result = SHOpenFolderAndSelectItems(folder, 1, children, 0);
            ILFree(folder);
            ILFree(item);
            if (SUCCEEDED(select_result)) {
                result.ok = true;
                result.message = "Action launched";
                return result;
            }
        } else {
            if (folder) {
                ILFree(folder);
            }
            ILFree(item);
        }
    } else if (item) {
        ILFree(item);
    }

    return launched;
}

FileActionResult copy_text_to_clipboard(const std::string& text) {
    FileActionResult result;
    result.action = "copy_text";
    result.target = text;
    if (!OpenClipboard(nullptr)) {
        result.message = "Could not open clipboard";
        return result;
    }
    EmptyClipboard();
    const auto wide = utf8_to_wide(text);
    const auto bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) {
        CloseClipboard();
        result.message = "Could not allocate clipboard memory";
        return result;
    }
    void* target = GlobalLock(memory);
    if (!target) {
        GlobalFree(memory);
        CloseClipboard();
        result.message = "Could not lock clipboard memory";
        return result;
    }
    std::memcpy(target, wide.c_str(), bytes);
    GlobalUnlock(memory);
    if (!SetClipboardData(CF_UNICODETEXT, memory)) {
        GlobalFree(memory);
        CloseClipboard();
        result.message = "Could not set clipboard data";
        return result;
    }
    CloseClipboard();
    result.ok = true;
    result.message = "Copied text to clipboard";
    return result;
}

}
