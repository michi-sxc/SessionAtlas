#include "catalog_folder_watcher.h"

#include <QMetaObject>

#include <windows.h>

#include <cwctype>
#include <memory>
#include <string>

namespace {

constexpr DWORD kChangeBufferBytes = 64 * 1024;  // Larger reads fail on network shares
constexpr DWORD kChangeFilter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;

struct WatchedDirectory {
    HANDLE directory = INVALID_HANDLE_VALUE;
    HANDLE event = nullptr;
    OVERLAPPED overlapped{};
    std::wstring path;
    bool recursive = true;
    bool pending = false;
    std::unique_ptr<DWORD[]> buffer;

    ~WatchedDirectory() {
        if (pending) {
            CancelIoEx(directory, &overlapped);
            DWORD ignored = 0;
            GetOverlappedResult(directory, &overlapped, &ignored, TRUE);
        }
        if (directory != INVALID_HANDLE_VALUE) {
            CloseHandle(directory);
        }
        if (event) {
            CloseHandle(event);
        }
    }

    bool beginRead() {
        ResetEvent(event);
        DWORD ignored = 0;
        pending = ReadDirectoryChangesW(directory, buffer.get(), kChangeBufferBytes, recursive ? TRUE : FALSE, kChangeFilter, &ignored, &overlapped, nullptr) != FALSE;
        return pending;
    }
};

bool isProjectFile(const std::wstring& name) {
    constexpr wchar_t kExtension[] = L".flp";
    constexpr std::size_t kLength = 4;
    if (name.size() < kLength) {
        return false;
    }
    for (std::size_t index = 0; index < kLength; ++index) {
        if (std::towlower(name[name.size() - kLength + index]) != kExtension[index]) {
            return false;
        }
    }
    return true;
}

bool changesProjects(const WatchedDirectory& watched, DWORD bytes) {
    // Too much happened for the buffer: whatever it was, look
    if (bytes == 0) {
        return true;
    }
    const auto* cursor = reinterpret_cast<const char*>(watched.buffer.get());
    while (true) {
        const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(cursor);
        const std::wstring name(info->FileName, info->FileNameLength / sizeof(wchar_t));
        if (isProjectFile(name)) {
            return true;
        }
        // A folder moved in brings its projects without a notice for each
        if (info->Action == FILE_ACTION_ADDED || info->Action == FILE_ACTION_RENAMED_NEW_NAME) {
            const auto attributes = GetFileAttributesW((watched.path + L"\\" + name).c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
                return true;
            }
        }
        if (info->NextEntryOffset == 0) {
            return false;
        }
        cursor += info->NextEntryOffset;
    }
}

}  // namespace

CatalogFolderWatcher::CatalogFolderWatcher(QObject* parent) : QObject(parent) {
}

CatalogFolderWatcher::~CatalogFolderWatcher() {
    stop();
}

void CatalogFolderWatcher::stop() {
    if (!thread_.joinable()) {
        return;
    }
    SetEvent(stop_event_);
    thread_.join();
    CloseHandle(stop_event_);
    stop_event_ = nullptr;
}

void CatalogFolderWatcher::setFolders(const std::vector<Folder>& folders) {
    stop();
    if (folders.empty()) {
        return;
    }
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_event_) {
        return;
    }
    thread_ = std::thread(&CatalogFolderWatcher::run, this, folders);
}

void CatalogFolderWatcher::run(std::vector<Folder> folders) {
    std::vector<std::unique_ptr<WatchedDirectory>> watched;
    for (const auto& folder : folders) {
        // One wait slot goes to the stop event
        if (watched.size() + 1 >= MAXIMUM_WAIT_OBJECTS) {
            break;
        }
        auto entry = std::make_unique<WatchedDirectory>();
        entry->path = folder.path.toStdWString();
        entry->recursive = folder.recursive;
        entry->directory = CreateFileW(entry->path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        entry->event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (entry->directory == INVALID_HANDLE_VALUE || !entry->event) {
            continue;
        }
        entry->overlapped.hEvent = entry->event;
        entry->buffer = std::make_unique<DWORD[]>(kChangeBufferBytes / sizeof(DWORD));
        if (entry->beginRead()) {
            watched.push_back(std::move(entry));
        }
    }

    while (true) {
        std::vector<HANDLE> handles{stop_event_};
        for (const auto& entry : watched) {
            handles.push_back(entry->event);
        }
        const auto signaled = WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, INFINITE);
        if (signaled <= WAIT_OBJECT_0 || signaled >= WAIT_OBJECT_0 + handles.size()) {
            return;
        }
        const std::size_t index = signaled - WAIT_OBJECT_0 - 1;
        auto& entry = *watched[index];
        DWORD bytes = 0;
        const bool completed = GetOverlappedResult(entry.directory, &entry.overlapped, &bytes, FALSE) != FALSE;
        entry.pending = false;
        if (completed && changesProjects(entry, bytes)) {
            QMetaObject::invokeMethod(this, &CatalogFolderWatcher::projectsChanged, Qt::QueuedConnection);
        }
        // The folder is gone or unreachable: the next open picks it up again
        if (!completed || !entry.beginRead()) {
            watched.erase(watched.begin() + static_cast<std::ptrdiff_t>(index));
        }
    }
}
