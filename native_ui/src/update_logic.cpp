#include "update_logic.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>
#include <vector>

namespace session_atlas::updates {

namespace {

std::vector<int> versionParts(const QString& value) {
    std::vector<int> parts;
    static const QRegularExpression number(QStringLiteral("\\d+"));
    auto matches = number.globalMatch(value);
    while (matches.hasNext()) {
        parts.push_back(matches.next().captured().toInt());
    }
    return parts;
}

bool isSha256(const QString& value) {
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
    return hex.match(value).hasMatch();
}

}  // namespace

int compareVersions(const QString& left, const QString& right) {
    const auto leftParts = versionParts(left);
    const auto rightParts = versionParts(right);
    const auto count = std::max(leftParts.size(), rightParts.size());
    for (std::size_t index = 0; index < count; ++index) {
        const int leftPart = index < leftParts.size() ? leftParts[index] : 0;
        const int rightPart = index < rightParts.size() ? rightParts[index] : 0;
        if (leftPart != rightPart) {
            return leftPart < rightPart ? -1 : 1;
        }
    }
    return 0;
}

bool isAllowedUpdateUrl(const QUrl& url) {
    if (!url.isValid() || url.isEmpty()) {
        return false;
    }
    const auto scheme = url.scheme().toLower();
    if (scheme == QStringLiteral("https")) {
        return true;
    }
    const auto host = url.host().toLower();
    return scheme == QStringLiteral("http") && (host == QStringLiteral("127.0.0.1") || host == QStringLiteral("localhost"));
}

bool UpdateInfo::canAutoDownload() const {
    return !installerName.isEmpty() && isSha256(installerSha256) && installerSize > 0 && isAllowedUpdateUrl(installerUrl);
}

std::optional<UpdateInfo> parseUpdateResponse(const QByteArray& json, const QString& currentVersion) {
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::nullopt;
    }
    const auto response = document.object();
    if (!response.value(QStringLiteral("ok")).toBool(false)) {
        return std::nullopt;
    }
    UpdateInfo info;
    info.latestVersion = response.value(QStringLiteral("latest_version")).toString().trimmed();
    if (info.latestVersion.isEmpty() || compareVersions(info.latestVersion, currentVersion) <= 0) {
        return std::nullopt;
    }
    info.installerName = response.value(QStringLiteral("installer_name")).toString().trimmed();
    info.installerSha256 = response.value(QStringLiteral("installer_sha256")).toString().trimmed().toLower();
    info.installerSize = static_cast<qint64>(response.value(QStringLiteral("installer_size")).toDouble(0.0));
    info.installerUrl = QUrl(response.value(QStringLiteral("installer_url")).toString());
    info.requiresLicense = response.value(QStringLiteral("requires_license")).toBool(false);
    info.downloadPageUrl = QUrl(response.value(QStringLiteral("download_page_url")).toString());
    if (!isAllowedUpdateUrl(info.downloadPageUrl)) {
        info.downloadPageUrl = QUrl(response.value(QStringLiteral("download_url")).toString());
    }
    return info;
}

QString installerPath(const QString& folder, const QString& name) {
    if (name.isEmpty() || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) || name.contains(QLatin1Char(':'))
        || name.contains(QStringLiteral("..")) || !name.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) {
        return {};
    }
    return QDir(folder).filePath(name);
}

InstallerState verifyInstaller(const QString& path, qint64 expectedSize, const QString& expectedSha256) {
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) {
        return InstallerState::Missing;
    }
    if (file.size() != expectedSize) {
        return InstallerState::Mismatch;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (!file.atEnd()) {
        hash.addData(file.read(1 << 20));
    }
    const auto actual = QString::fromLatin1(hash.result().toHex());
    return actual.compare(expectedSha256, Qt::CaseInsensitive) == 0 ? InstallerState::Ready : InstallerState::Mismatch;
}

}  // namespace session_atlas::updates
