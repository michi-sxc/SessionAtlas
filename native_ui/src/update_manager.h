#pragma once

#include "update_logic.h"

#include <QObject>
#include <QPointer>

#include <memory>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

// Checks the delivery worker for a newer release and, when allowed, downloads the installer
// into the user's update folder. Installing stays the user's step.
class UpdateManager final : public QObject {
    Q_OBJECT

public:
    explicit UpdateManager(QObject* parent = nullptr);
    ~UpdateManager() override;

    void checkForUpdates(bool userInitiated);

    bool autoDownload() const;
    void setAutoDownload(bool enabled);
    QString downloadFolder() const;
    void setDownloadFolder(const QString& folder);

signals:
    void updateAvailable(const session_atlas::updates::UpdateInfo& info);
    void downloadProgress(const QString& version, int percent);
    void installerReady(const QString& version, const QString& path);
    void downloadFailed(const QString& version);
    void upToDate();
    void checkFailed();

private:
    void handleCheckReply(QNetworkReply* reply, bool userInitiated);
    void startDownload(const session_atlas::updates::UpdateInfo& info, const QString& finalPath);
    void finishDownload();
    void dropPartialDownload();

    QNetworkAccessManager* network_ = nullptr;
    QPointer<QNetworkReply> check_;
    QPointer<QNetworkReply> download_;
    std::unique_ptr<QFile> part_file_;
    session_atlas::updates::UpdateInfo pending_;
    QString final_path_;
    qint64 written_ = 0;
};
