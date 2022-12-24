#pragma once

#include <QSettings>
#include <QString>
#include <QtGlobal>

#include <memory>

namespace app_settings {

// SESSION_ATLAS_SETTINGS_FILE redirects settings to an INI file for portable or dev runs
inline std::unique_ptr<QSettings> open() {
    const auto file = qEnvironmentVariable("SESSION_ATLAS_SETTINGS_FILE");
    if (!file.isEmpty()) {
        return std::make_unique<QSettings>(file, QSettings::IniFormat);
    }
    return std::make_unique<QSettings>(QStringLiteral("SessionAtlas"), QStringLiteral("SessionAtlas"));
}

}  // namespace app_settings
