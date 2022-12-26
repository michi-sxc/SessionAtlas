#include "update_manager.h"

#include "app_settings.h"
#include "demo_limits.h"
#include "license_manager.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QUrlQuery>

#include <algorithm>

#ifndef SESSION_ATLAS_UPDATE_API_URL
#define SESSION_ATLAS_UPDATE_API_URL "https://session-atlas-delivery.session-atlas.workers.dev/update/latest"
#endif

namespace updates = session_atlas::updates;

namespace {

const QString kAutoDownloadKey = QStringLiteral("updates/autoDownload");
const QString kDownloadFolderKey = QStringLiteral("updates/downloadFolder");

// A test server can stand in for the worker; anything else uses the built-in endpoint
QUrl updateApiUrl() {
    const QUrl overrideUrl(qEnvironmentVariable("SESSION_ATLAS_UPDATE_URL"));
    if (updates::isAllowedUpdateUrl(overrideUrl)) {
        return overrideUrl;
    }
    return QUrl(QStringLiteral(SESSION_ATLAS_UPDATE_API_URL));
}

QNetworkRequest jsonRequest(const QUrl& url) {
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", QStringLiteral("SessionAtlas/%1").arg(QCoreApplication::applicationVersion()).toUtf8());
    request.setRawHeader("Accept", "application/json");
    return request;
}

}  // namespace

UpdateManager::UpdateManager(QObject* parent) : QObject(parent), network_(new QNetworkAccessManager(this)) {}

// Closing mid-download: drop the partial file without signalling a window that is going away
UpdateManager::~UpdateManager() {
    for (QNetworkReply* reply : {check_.data(), download_.data()}) {
        if (reply) {
            reply->disconnect(this);
            reply->abort();
        }
    }
    dropPartialDownload();
}

bool UpdateManager::autoDownload() const {
    return app_settings::open()->value(kAutoDownloadKey, true).toBool();
}

void UpdateManager::setAutoDownload(bool enabled) {
    app_settings::open()->setValue(kAutoDownloadKey, enabled);
}

QString UpdateManager::downloadFolder() const {
    const auto stored = app_settings::open()->value(kDownloadFolderKey).toString();
    return stored.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) : stored;
}

void UpdateManager::setDownloadFolder(const QString& folder) {
    app_settings::open()->setValue(kDownloadFolderKey, folder);
}

void UpdateManager::checkForUpdates(bool userInitiated) {
    if (check_ || download_) {
        return;
    }
    QUrl url = updateApiUrl();
    if (!updates::isAllowedUpdateUrl(url)) {
        return;
    }
    QUrlQuery query(url);
    query.addQueryItem(QStringLiteral("version"), QCoreApplication::applicationVersion());
    query.addQueryItem(QStringLiteral("edition"), session_atlas::demo::enabled ? QStringLiteral("demo") : QStringLiteral("full"));
    url.setQuery(query);
    check_ = network_->get(jsonRequest(url));
    connect(check_, &QNetworkReply::finished, this, [this, reply = check_.data(), userInitiated]() {
        handleCheckReply(reply, userInitiated);
    });
}

void UpdateManager::handleCheckReply(QNetworkReply* reply, bool userInitiated) {
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
        if (userInitiated) {
            emit checkFailed();
        }
        return;
    }
    const auto body = reply->readAll();
    const auto info = updates::parseUpdateResponse(body, QCoreApplication::applicationVersion());
    if (!info) {
        if (userInitiated) {
            const auto document = QJsonDocument::fromJson(body);
            const bool answered = document.isObject() && document.object().value(QStringLiteral("ok")).toBool(false);
            if (answered) {
                emit upToDate();
            } else {
                emit checkFailed();
            }
        }
        return;
    }

    emit updateAvailable(*info);
    if (!autoDownload() || !info->canAutoDownload()) {
        return;
    }
    if (info->requiresLicense && !session_atlas::LicenseManager().hasValidActivation()) {
        return;
    }
    const auto finalPath = updates::installerPath(downloadFolder(), info->installerName);
    if (finalPath.isEmpty()) {
        return;
    }
    if (updates::verifyInstaller(finalPath, info->installerSize, info->installerSha256) == updates::InstallerState::Ready) {
        emit installerReady(info->latestVersion, finalPath);
        return;
    }
    startDownload(*info, finalPath);
}

void UpdateManager::startDownload(const updates::UpdateInfo& info, const QString& finalPath) {
    if (!QDir().mkpath(QFileInfo(finalPath).absolutePath())) {
        return;
    }
    pending_ = info;
    final_path_ = finalPath;
    written_ = 0;
    const auto partPath = finalPath + QStringLiteral(".part");
    QFile::remove(partPath);
    part_file_ = std::make_unique<QFile>(partPath);
    if (!part_file_->open(QIODevice::WriteOnly)) {
        part_file_.reset();
        return;
    }

    QNetworkRequest request = jsonRequest(info.installerUrl);
    if (info.requiresLicense) {
        const session_atlas::LicenseManager license;
        QJsonObject payload;
        payload.insert(QStringLiteral("license_id"), license.licenseId());
        payload.insert(QStringLiteral("machine_id"), license.machineId());
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        download_ = network_->post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    } else {
        download_ = network_->get(request);
    }

    connect(download_, &QNetworkReply::readyRead, this, [this]() {
        if (!download_ || !part_file_) {
            return;
        }
        const auto chunk = download_->readAll();
        written_ += chunk.size();
        // More bytes than the release has means it isn't the release
        if (written_ > pending_.installerSize || part_file_->write(chunk) != chunk.size()) {
            download_->abort();
        }
    });
    connect(download_, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64) {
        const int percent = static_cast<int>(std::clamp<qint64>(received * 100 / std::max<qint64>(1, pending_.installerSize), 0, 100));
        emit downloadProgress(pending_.latestVersion, percent);
    });
    connect(download_, &QNetworkReply::finished, this, &UpdateManager::finishDownload);
    emit downloadProgress(info.latestVersion, 0);
}

void UpdateManager::finishDownload() {
    QNetworkReply* reply = download_.data();
    download_ = nullptr;
    if (!reply || !part_file_) {
        return;
    }
    reply->deleteLater();
    if (reply->error() == QNetworkReply::NoError) {
        const auto rest = reply->readAll();
        written_ += rest.size();
        if (written_ <= pending_.installerSize) {
            part_file_->write(rest);
        }
    }
    const auto partPath = part_file_->fileName();
    part_file_->close();
    part_file_.reset();

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool received = reply->error() == QNetworkReply::NoError && status == 200
                          && updates::verifyInstaller(partPath, pending_.installerSize, pending_.installerSha256) == updates::InstallerState::Ready;
    if (!received) {
        QFile::remove(partPath);
        emit downloadFailed(pending_.latestVersion);
        return;
    }
    // A same-named file that failed verification gives way to the verified download
    QFile::remove(final_path_);
    if (!QFile::rename(partPath, final_path_)) {
        QFile::remove(partPath);
        emit downloadFailed(pending_.latestVersion);
        return;
    }
    emit installerReady(pending_.latestVersion, final_path_);
}

void UpdateManager::dropPartialDownload() {
    if (!part_file_) {
        return;
    }
    const auto partPath = part_file_->fileName();
    part_file_->close();
    part_file_.reset();
    QFile::remove(partPath);
}
