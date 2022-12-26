#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

#include <optional>

// Decisions the updater makes without touching the network: which release is newer,
// whether it can be fetched unattended, where it may be written and whether a file is intact
namespace session_atlas::updates {

int compareVersions(const QString& left, const QString& right);

// https everywhere; plain http only for a local test server
bool isAllowedUpdateUrl(const QUrl& url);

struct UpdateInfo {
    QString latestVersion;
    QString installerName;
    QString installerSha256;
    qint64 installerSize = 0;
    QUrl installerUrl;
    QUrl downloadPageUrl;
    bool requiresLicense = false;

    bool canAutoDownload() const;
};

// A release newer than currentVersion, or nothing
std::optional<UpdateInfo> parseUpdateResponse(const QByteArray& json, const QString& currentVersion);

// Empty when the server-supplied name could escape the folder or isn't an installer
QString installerPath(const QString& folder, const QString& name);

enum class InstallerState { Missing, Ready, Mismatch };

InstallerState verifyInstaller(const QString& path, qint64 expectedSize, const QString& expectedSha256);

}  // namespace session_atlas::updates
