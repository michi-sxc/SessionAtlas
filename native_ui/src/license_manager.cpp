#include "license_manager.h"

#include "app_theme.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHostInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStringList>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif

namespace session_atlas {
namespace {

#ifndef SESSION_ATLAS_LICENSE_API_URL
#define SESSION_ATLAS_LICENSE_API_URL "https://session-atlas-delivery.session-atlas.workers.dev/license/activate"
#endif

constexpr int kActivationTimeoutMs = 15000;

QUrl licenseEndpoint(const QString& endpointPath) {
    QUrl url(QStringLiteral(SESSION_ATLAS_LICENSE_API_URL));
    auto path = url.path();
    const auto marker = QStringLiteral("/license/");
    const auto markerIndex = path.indexOf(marker);
    if (markerIndex >= 0) {
        path = path.left(markerIndex);
    }
    if (path.endsWith(QLatin1Char('/'))) {
        path.chop(1);
    }
    url.setPath(path + endpointPath);
    url.setQuery(QString());
    url.setFragment(QString());
    return url;
}

QString defaultCachePath() {
    auto base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty()) {
        base = QDir::home().filePath(QStringLiteral(".session-atlas"));
    }
    return QDir(base).filePath(QStringLiteral("activation.dat"));
}

QByteArray dpapiEntropy() {
    // changing this salt breaks every cached Windows activation - needs to stay that way!!
    return QByteArrayLiteral("SessionAtlas.FullLicense.v1");
}

QByteArray protectBytes(const QByteArray& plain, QString* errorMessage) {
#ifdef Q_OS_WIN
    DATA_BLOB input;
    input.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plain.constData()));
    input.cbData = static_cast<DWORD>(plain.size());

    const auto entropyBytes = dpapiEntropy();
    DATA_BLOB entropy;
    entropy.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(entropyBytes.constData()));
    entropy.cbData = static_cast<DWORD>(entropyBytes.size());

    DATA_BLOB output;
    output.pbData = nullptr;
    output.cbData = 0;

    if (!CryptProtectData(&input, L"Session Atlas activation", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Windows could not protect the activation cache (DPAPI error %1).")
                                .arg(static_cast<unsigned long>(GetLastError()));
        }
        return {};
    }

    QByteArray protectedData(reinterpret_cast<const char*>(output.pbData), static_cast<int>(output.cbData));
    LocalFree(output.pbData);
    return protectedData;
#else
    Q_UNUSED(errorMessage);
    return plain.toBase64();
#endif
}

QByteArray unprotectBytes(const QByteArray& protectedData, QString* errorMessage) {
#ifdef Q_OS_WIN
    DATA_BLOB input;
    input.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(protectedData.constData()));
    input.cbData = static_cast<DWORD>(protectedData.size());

    const auto entropyBytes = dpapiEntropy();
    DATA_BLOB entropy;
    entropy.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(entropyBytes.constData()));
    entropy.cbData = static_cast<DWORD>(entropyBytes.size());

    DATA_BLOB output;
    output.pbData = nullptr;
    output.cbData = 0;

    if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Windows could not read the activation cache (DPAPI error %1).")
                                .arg(static_cast<unsigned long>(GetLastError()));
        }
        return {};
    }

    QByteArray plain(reinterpret_cast<const char*>(output.pbData), static_cast<int>(output.cbData));
    LocalFree(output.pbData);
    return plain;
#else
    Q_UNUSED(errorMessage);
    return QByteArray::fromBase64(protectedData);
#endif
}

QString sha256Hex(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QDateTime dateFromActivation(const QJsonObject& activation, const QString& key) {
    auto value = activation.value(key).toString();
    auto parsed = QDateTime::fromString(value, Qt::ISODateWithMs);
    if (!parsed.isValid()) {
        parsed = QDateTime::fromString(value, Qt::ISODate);
    }
    return parsed;
}

QJsonObject postLicenseJson(const QUrl& url, const QJsonObject& payload, QString* errorMessage) {
    if (!url.isValid() || url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("License endpoint must use HTTPS.");
        }
        return {};
    }

    QNetworkAccessManager manager;
    QNetworkRequest request{url};
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "application/json");

    auto* reply = manager.post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
    QTimer timeout;
    timeout.setSingleShot(true);

    // local event loop blocks the UI thread - the dialog is modal so this is fine
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(kActivationTimeoutMs);
    loop.exec();

    // isActive() false means the timer already fired = the server timed out
    if (!timeout.isActive()) {
        reply->abort();
        reply->deleteLater();
        if (errorMessage) {
            *errorMessage = QStringLiteral("The license server did not respond. Check your internet connection and try again.");
        }
        return {};
    }

    const auto networkError = reply->error();
    const auto networkErrorText = reply->errorString();
    const auto responseBody = reply->readAll();
    reply->deleteLater();

    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(responseBody, &parseError);
    const auto response = document.object();

    if (networkError != QNetworkReply::NoError) {
        const auto serverMessage = response.value(QStringLiteral("error")).toString();
        if (errorMessage) {
            *errorMessage = serverMessage.isEmpty()
                                ? QStringLiteral("License server request failed: %1").arg(networkErrorText)
                                : QStringLiteral("License server request failed: %1").arg(serverMessage);
        }
        return {};
    }

    if (parseError.error != QJsonParseError::NoError || !response.value(QStringLiteral("ok")).toBool(false)) {
        if (errorMessage) {
            *errorMessage = response.value(QStringLiteral("error")).toString(QStringLiteral("The license server rejected the request."));
        }
        return {};
    }

    return response;
}

QString normalizeCodeForDisplay(QString code) {
    code = code.toUpper().remove(QRegularExpression(QStringLiteral("[^A-Z0-9]")));
    if (code.startsWith(QStringLiteral("SA")) && code.size() > 2) {
        QStringList groups;
        groups << QStringLiteral("SA");
        const auto body = code.mid(2);
        for (qsizetype index = 0; index < body.size(); index += 4) {
            groups << body.mid(index, 4);
        }
        return groups.join(QLatin1Char('-'));
    }

    QStringList groups;
    for (qsizetype index = 0; index < code.size(); index += 4) {
        groups << code.mid(index, 4);
    }
    return groups.join(QLatin1Char('-'));
}

}  // namespace

LicenseManager::LicenseManager() : cache_path_(defaultCachePath()) {
    loadLocalActivation();
}

bool LicenseManager::hasValidActivation() const {
    return activationMatchesThisMachine(activation_);
}

bool LicenseManager::ensureActivated(QWidget* parent) {
    if (hasValidActivation()) {
        return true;
    }

    app_theme::LiquidGlassDialog dialog(parent);
    dialog.setTitle(QStringLiteral("Activate Session Atlas"));
    dialog.setModal(true);
    dialog.setMinimumWidth(460);

    auto* layout = dialog.contentLayout();
    layout->setContentsMargins(22, 22, 22, 22);
    layout->setSpacing(14);

    auto* title = new QLabel(QStringLiteral("Activate Session Atlas"), &dialog);
    title->setStyleSheet(QStringLiteral("font-size: 20px; font-weight: 800;"));
    layout->addWidget(title);

    auto* detail = new QLabel(
        QStringLiteral("Enter the license activation code from your private download page. Once activated, this computer stays activated while offline."),
        &dialog);
    detail->setWordWrap(true);
    layout->addWidget(detail);

    auto* form = new QFormLayout();
    auto* codeEdit = new QLineEdit(&dialog);
    codeEdit->setPlaceholderText(QStringLiteral("SA-XXXX-XXXX-XXXX-XXXX-XXXX"));
    codeEdit->setMinimumHeight(36);
    form->addRow(QStringLiteral("License code"), codeEdit);
    layout->addLayout(form);

    auto* status = new QLabel(&dialog);
    status->setWordWrap(true);
    status->setStyleSheet(QStringLiteral("color: #b8c7b8;"));
    layout->addWidget(status);

    auto* buttons = new QWidget(&dialog);
    auto* buttonLayout = new QHBoxLayout(buttons);
    buttonLayout->setContentsMargins(0, 6, 0, 0);
    buttonLayout->addStretch();
    auto* cancel = new QPushButton(QStringLiteral("Quit"), buttons);
    auto* activate = new QPushButton(QStringLiteral("Activate"), buttons);
    activate->setDefault(true);
    buttonLayout->addWidget(cancel);
    buttonLayout->addWidget(activate);
    layout->addWidget(buttons);

    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(codeEdit, &QLineEdit::textChanged, codeEdit, [codeEdit](const QString& text) {
        const auto formatted = normalizeCodeForDisplay(text);
        if (formatted != text) {
            const QSignalBlocker blocker(codeEdit);
            codeEdit->setText(formatted);
            codeEdit->setCursorPosition(formatted.size());
        }
    });
    QObject::connect(activate, &QPushButton::clicked, &dialog, [this, codeEdit, status, activate, cancel, &dialog]() {
        activate->setEnabled(false);
        cancel->setEnabled(false);
        status->setText(QStringLiteral("Contacting license server..."));
        QString error;
        if (activateWithCode(codeEdit->text(), &error)) {
            status->setText(QStringLiteral("Activated. Offline cache saved."));
            dialog.accept();
            return;
        }
        status->setText(error.isEmpty() ? QStringLiteral("Activation failed.") : error);
        activate->setEnabled(true);
        cancel->setEnabled(true);
    });

    return dialog.exec() == QDialog::Accepted && hasValidActivation();
}

bool LicenseManager::activateWithCode(const QString& code, QString* errorMessage) {
    const auto trimmed = code.trimmed();
    if (trimmed.isEmpty()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Enter your license activation code.");
        }
        return false;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("license_code"), trimmed);
    payload.insert(QStringLiteral("machine_id"), machineId());
    payload.insert(QStringLiteral("app_version"), QCoreApplication::applicationVersion());
    payload.insert(QStringLiteral("edition"), QStringLiteral("full"));

    const auto response = postLicenseJson(licenseEndpoint(QStringLiteral("/license/activate")), payload, errorMessage);
    if (response.isEmpty()) {
        return false;
    }

    auto activation = response.value(QStringLiteral("activation")).toObject();
    activation.insert(QStringLiteral("machine_id"), machineId());
    activation.insert(QStringLiteral("cached_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    activation.insert(QStringLiteral("app_version"), QCoreApplication::applicationVersion());

    if (!activationMatchesThisMachine(activation)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Activation response did not match this computer.");
        }
        return false;
    }

    if (!saveLocalActivation(activation, errorMessage)) {
        return false;
    }

    activation_ = activation;
    return true;
}

bool LicenseManager::refreshActivation(QString* errorMessage) {
    if (!hasValidActivation()) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("This installation is not activated.");
        }
        return false;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("license_id"), licenseId());
    payload.insert(QStringLiteral("machine_id"), machineId());
    payload.insert(QStringLiteral("app_version"), QCoreApplication::applicationVersion());
    payload.insert(QStringLiteral("edition"), QStringLiteral("full"));

    const auto response = postLicenseJson(licenseEndpoint(QStringLiteral("/license/refresh")), payload, errorMessage);
    if (response.isEmpty()) {
        return false;
    }

    // merge refreshed fields into existing activation rather than replacing wholesale
    // this preserves local-only fields like cached_at that the server doesn't return
    auto activation = activation_;
    const auto refreshed = response.value(QStringLiteral("activation")).toObject();
    for (auto it = refreshed.begin(); it != refreshed.end(); ++it) {
        if (it.value().isNull() || it.value().isUndefined()) {
            continue;
        }
        activation.insert(it.key(), it.value());
    }
    activation.insert(QStringLiteral("machine_id"), machineId());
    activation.insert(QStringLiteral("cached_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    activation.insert(QStringLiteral("app_version"), QCoreApplication::applicationVersion());

    if (!activationMatchesThisMachine(activation)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("License refresh did not match this computer.");
        }
        return false;
    }

    if (!saveLocalActivation(activation, errorMessage)) {
        return false;
    }

    activation_ = activation;
    return true;
}

bool LicenseManager::unregisterThisMachine(QString* errorMessage) {
    if (!hasValidActivation()) {
        clearLocalActivation();
        return true;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("license_id"), licenseId());
    payload.insert(QStringLiteral("machine_id"), machineId());
    payload.insert(QStringLiteral("app_version"), QCoreApplication::applicationVersion());
    payload.insert(QStringLiteral("edition"), QStringLiteral("full"));

    const auto response = postLicenseJson(licenseEndpoint(QStringLiteral("/license/deactivate")), payload, errorMessage);
    if (response.isEmpty()) {
        return false;
    }

    clearLocalActivation();
    return true;
}

void LicenseManager::clearLocalActivation() {
    activation_ = {};
    QFile::remove(cache_path_);
}

QString LicenseManager::statusText() const {
    if (!hasValidActivation()) {
        return QStringLiteral("Not activated");
    }
    const auto email = activation_.value(QStringLiteral("email")).toString();
    const auto suffix = activation_.value(QStringLiteral("license_code_suffix")).toString();
    if (!email.isEmpty()) {
        return QStringLiteral("Activated for %1").arg(email);
    }
    if (!suffix.isEmpty()) {
        return QStringLiteral("Activated (license ending %1)").arg(suffix);
    }
    return QStringLiteral("Activated");
}

QString LicenseManager::licenseEmail() const {
    return activation_.value(QStringLiteral("email")).toString();
}

QString LicenseManager::licenseId() const {
    return activation_.value(QStringLiteral("license_id")).toString();
}

QString LicenseManager::licenseCodeSuffix() const {
    return activation_.value(QStringLiteral("license_code_suffix")).toString();
}

QDateTime LicenseManager::activatedAt() const {
    return dateFromActivation(activation_, QStringLiteral("activated_at"));
}

QDateTime LicenseManager::validatedAt() const {
    return dateFromActivation(activation_, QStringLiteral("validated_at"));
}

QDateTime LicenseManager::cachedAt() const {
    return dateFromActivation(activation_, QStringLiteral("cached_at"));
}

QString LicenseManager::machineId() const {
    auto raw = QSysInfo::machineUniqueId();
    // fallback needed on some VMs and older Qt builds where machineUniqueId is empty
    if (raw.isEmpty()) {
        raw = QHostInfo::localHostName().toUtf8();
    }
    raw += QByteArrayLiteral("|SessionAtlas|");
    raw += QDir::homePath().toUtf8();
    return sha256Hex(raw);
}

QString LicenseManager::cachePath() const {
    return cache_path_;
}

bool LicenseManager::loadLocalActivation() {
    QFile file(cache_path_);
    if (!file.open(QIODevice::ReadOnly)) {
        activation_ = {};
        return false;
    }

    QString error;
    const auto plain = unprotectBytes(file.readAll(), &error);
    if (plain.isEmpty()) {
        activation_ = {};
        return false;
    }

    const auto document = QJsonDocument::fromJson(plain);
    const auto object = document.object();
    if (!activationMatchesThisMachine(object)) {
        activation_ = {};
        return false;
    }

    activation_ = object;
    return true;
}

bool LicenseManager::saveLocalActivation(const QJsonObject& activation, QString* errorMessage) {
    const auto folder = QFileInfo(cache_path_).absolutePath();
    if (!QDir().mkpath(folder)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Could not create activation folder: %1").arg(folder);
        }
        return false;
    }

    const auto plain = QJsonDocument(activation).toJson(QJsonDocument::Compact);
    const auto protectedData = protectBytes(plain, errorMessage);
    if (protectedData.isEmpty()) {
        return false;
    }

    QFile file(cache_path_);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (errorMessage) {
            *errorMessage = QStringLiteral("Could not write activation cache: %1").arg(cache_path_);
        }
        return false;
    }
    file.write(protectedData);
    return true;
}

bool LicenseManager::activationMatchesThisMachine(const QJsonObject& activation) const {
    if (activation.isEmpty()) {
        return false;
    }
    if (activation.value(QStringLiteral("product")).toString() != QStringLiteral("full")) {
        return false;
    }
    if (activation.value(QStringLiteral("machine_id")).toString() != machineId()) {
        return false;
    }
    if (activation.value(QStringLiteral("license_id")).toString().isEmpty()) {
        return false;
    }
    return true;
}

}  // namespace session_atlas
