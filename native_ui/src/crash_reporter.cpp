#include "crash_reporter.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfoList>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#include <windows.h>
#include <DbgHelp.h>
#include <strsafe.h>
#endif

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

namespace crash_reporter {
namespace {

QString writableRoot() {
    auto root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (root.isEmpty()) {
        root = QDir::home().filePath(QStringLiteral(".session-atlas"));
    }
    QDir().mkpath(root);
    return root;
}

QString makeCrashDirectory() {
    const auto path = QDir(writableRoot()).filePath(QStringLiteral("crashes"));
    QDir().mkpath(path);
    return path;
}

#ifdef Q_OS_WIN
std::wstring g_crash_dir;
std::string g_app_version;

// Win32 only - no Qt allocations here! the heap may be corrupt after an unhandled exception
void writeBytes(HANDLE file, const char* text) {
    if (!file || file == INVALID_HANDLE_VALUE || !text) {
        return;
    }
    DWORD written = 0;
    WriteFile(file, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
}

LONG WINAPI writeUnhandledCrashReport(EXCEPTION_POINTERS* info) {
    if (g_crash_dir.empty()) {
        return EXCEPTION_EXECUTE_HANDLER;
    }

    SYSTEMTIME time{};
    GetLocalTime(&time);
    // 128 chars fits timestamp + PID, PID avoids collision if two crashes happen same second
    wchar_t file_name[128]{};
    StringCchPrintfW(file_name,
                     ARRAYSIZE(file_name),
                     L"session_atlas_crash_%04u%02u%02u_%02u%02u%02u_%lu.txt",
                     time.wYear,
                     time.wMonth,
                     time.wDay,
                     time.wHour,
                     time.wMinute,
                     time.wSecond,
                     GetCurrentProcessId());

    wchar_t report_path[MAX_PATH]{};
    StringCchPrintfW(report_path, ARRAYSIZE(report_path), L"%ls\\%ls", g_crash_dir.c_str(), file_name);
    HANDLE file = CreateFileW(report_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return EXCEPTION_EXECUTE_HANDLER;
    }

    char line[512]{};
    writeBytes(file, "Session Atlas crash report\r\n");
    writeBytes(file, "==========================\r\n");
    StringCchPrintfA(line, ARRAYSIZE(line), "version=%s\r\n", g_app_version.empty() ? "unknown" : g_app_version.c_str());
    writeBytes(file, line);
    StringCchPrintfA(line,
                     ARRAYSIZE(line),
                     "timestamp=%04u-%02u-%02u %02u:%02u:%02u\r\n",
                     time.wYear,
                     time.wMonth,
                     time.wDay,
                     time.wHour,
                     time.wMinute,
                     time.wSecond);
    writeBytes(file, line);
    StringCchPrintfA(line, ARRAYSIZE(line), "process_id=%lu\r\nthread_id=%lu\r\n", GetCurrentProcessId(), GetCurrentThreadId());
    writeBytes(file, line);
    if (info && info->ExceptionRecord) {
        HMODULE fault_module = nullptr;
        const auto exception_address = reinterpret_cast<std::uintptr_t>(info->ExceptionRecord->ExceptionAddress);
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(info->ExceptionRecord->ExceptionAddress),
                           &fault_module);
        wchar_t fault_module_path[MAX_PATH]{};
        char fault_module_utf8[MAX_PATH * 3]{};
        if (fault_module) {
            GetModuleFileNameW(fault_module, fault_module_path, ARRAYSIZE(fault_module_path));
            WideCharToMultiByte(CP_UTF8,
                                0,
                                fault_module_path,
                                -1,
                                fault_module_utf8,
                                static_cast<int>(ARRAYSIZE(fault_module_utf8)),
                                nullptr,
                                nullptr);
        }
        const auto fault_module_base = reinterpret_cast<std::uintptr_t>(fault_module);
        StringCchPrintfA(line,
                         ARRAYSIZE(line),
                         "exception_code=0x%08lX\r\nexception_address=0x%p\r\n"
                         "fault_module=%s\r\nfault_module_base=0x%p\r\nfault_offset=0x%llX\r\n",
                         info->ExceptionRecord->ExceptionCode,
                         info->ExceptionRecord->ExceptionAddress,
                         fault_module_utf8[0] ? fault_module_utf8 : "unknown",
                         fault_module,
                         static_cast<unsigned long long>(fault_module ? exception_address - fault_module_base : 0));
        writeBytes(file, line);
    }
    wchar_t dump_path[MAX_PATH]{};
    StringCchCopyW(dump_path, ARRAYSIZE(dump_path), report_path);
    if (auto* extension = wcsrchr(dump_path, L'.')) {
        StringCchCopyW(extension,
                       ARRAYSIZE(dump_path) - static_cast<std::size_t>(extension - dump_path),
                       L".dmp");
    }
    HANDLE dump = CreateFileW(dump_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    BOOL dump_written = FALSE;
    DWORD dump_error = ERROR_SUCCESS;
    if (dump != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION exception_info{GetCurrentThreadId(), info, FALSE};
        constexpr auto dump_type = static_cast<MINIDUMP_TYPE>(
            MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory);
        dump_written = MiniDumpWriteDump(GetCurrentProcess(),
                                         GetCurrentProcessId(),
                                         dump,
                                         dump_type,
                                         info ? &exception_info : nullptr,
                                         nullptr,
                                         nullptr);
        if (!dump_written) {
            dump_error = GetLastError();
        }
        CloseHandle(dump);
    } else {
        dump_error = GetLastError();
    }
    StringCchPrintfA(line,
                     ARRAYSIZE(line),
                     "minidump=%s\r\nminidump_error=%lu\r\n",
                     dump_written ? "written" : "failed",
                     dump_error);
    writeBytes(file, line);
    writeBytes(file, "\r\nThis file is written after an unexpected native crash. Include it with diagnostics when reporting the issue.\r\n");
    CloseHandle(file);
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

}  // namespace

void install(const QString& appVersion) {
    const auto dir = makeCrashDirectory();
#ifdef Q_OS_WIN
    g_crash_dir = QDir::toNativeSeparators(dir).toStdWString();
    g_app_version = appVersion.toUtf8().toStdString();
    SetUnhandledExceptionFilter(writeUnhandledCrashReport);
#else
    Q_UNUSED(appVersion);
#endif
}

QString crashDirectory() {
    return makeCrashDirectory();
}

QStringList crashReportPaths(int limit) {
    QDir dir(crashDirectory());
    const auto entries = dir.entryInfoList(QStringList{QStringLiteral("session_atlas_crash_*.txt")},
                                           QDir::Files | QDir::Readable,
                                           QDir::Time);
    QStringList paths;
    const int count = std::min(limit, static_cast<int>(entries.size()));
    for (int index = 0; index < count; ++index) {
        paths.push_back(entries[index].absoluteFilePath());
    }
    return paths;
}

QString latestCrashReportPath() {
    const auto reports = crashReportPaths(1);
    return reports.isEmpty() ? QString() : reports.front();
}

}  // namespace crash_reporter
