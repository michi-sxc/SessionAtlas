#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QString>

class QWidget;

namespace session_atlas {

// activation flow: online check -> DPAPI-encrypted local cache -> offline grace period
class LicenseManager {
public:
    LicenseManager();

    bool hasValidActivation() const;
    bool ensureActivated(QWidget* parent);
    bool activateWithCode(const QString& code, QString* errorMessage);
    bool refreshActivation(QString* errorMessage);
    bool unregisterThisMachine(QString* errorMessage);
    void clearLocalActivation();

    QString statusText() const;
    QString licenseEmail() const;
    QString licenseId() const;
    QString licenseCodeSuffix() const;
    QDateTime activatedAt() const;
    QDateTime validatedAt() const;
    QDateTime cachedAt() const;
    QString machineId() const;
    QString cachePath() const;

private:
    bool loadLocalActivation();
    bool saveLocalActivation(const QJsonObject& activation, QString* errorMessage);
    bool activationMatchesThisMachine(const QJsonObject& activation) const;

    QString cache_path_;
    QJsonObject activation_;
};

}  // namespace session_atlas
