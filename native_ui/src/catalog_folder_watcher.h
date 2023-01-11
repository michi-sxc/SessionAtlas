#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <thread>
#include <vector>

// Tells when a project file appears or changes under the given folders, including in-place saves
// and subfolders. Other files don't count: the catalog itself often lives in a watched folder.
class CatalogFolderWatcher : public QObject {
    Q_OBJECT

public:
    struct Folder {
        QString path;
        bool recursive = true;
    };

    explicit CatalogFolderWatcher(QObject* parent = nullptr);
    ~CatalogFolderWatcher() override;

    void setFolders(const std::vector<Folder>& folders);

signals:
    void projectsChanged();

private:
    void stop();
    void run(std::vector<Folder> folders);

    std::thread thread_;
    void* stop_event_ = nullptr;
};
