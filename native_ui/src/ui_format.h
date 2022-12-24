#pragma once

#include <QString>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace session_atlas::ui {

// header-only helpers: std::string -> QString, filename extract, optional tempo formatting
inline QString text(const std::string& value) {
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

inline QString fileNameHint(const QString& value) {
    const auto slash = std::max(value.lastIndexOf(QLatin1Char('/')), value.lastIndexOf(QLatin1Char('\\')));
    return slash >= 0 ? value.mid(slash + 1).trimmed() : value.trimmed();
}

inline QString tempoText(const std::optional<double>& value) {
    if (!value) {
        return {};
    }
    return QString::number(*value, 'f', 1);
}

// "2026-10-14 00:00:45" -> "2026-10-14 00:00"; seconds only add noise in tables
inline QString compactDateTime(const QString& value) {
    if (value.size() >= 16 && value.at(4) == QLatin1Char('-') && value.at(7) == QLatin1Char('-')
        && (value.at(10) == QLatin1Char(' ') || value.at(10) == QLatin1Char('T')) && value.at(13) == QLatin1Char(':')) {
        return value.left(10) + QLatin1Char(' ') + value.mid(11, 5);
    }
    return value;
}

inline QString compactDateTime(const std::string& value) {
    return compactDateTime(text(value));
}

// One format for every length column so digits line up: m:ss.mmm
inline QString durationText(const std::optional<double>& durationMs) {
    if (!durationMs || !std::isfinite(*durationMs) || *durationMs <= 0.0) {
        return {};
    }
    const auto totalMs = static_cast<qlonglong>(std::llround(*durationMs));
    return QStringLiteral("%1:%2.%3")
        .arg(totalMs / 60000)
        .arg((totalMs / 1000) % 60, 2, 10, QLatin1Char('0'))
        .arg(totalMs % 1000, 3, 10, QLatin1Char('0'));
}

// The parser's file errors become what happened and what to do
inline QString readableError(const QString& message) {
    if (message == QStringLiteral("could not open file")) {
        return QStringLiteral("Couldn't open the project file. Rescan its folder if it was moved.");
    }
    return message;
}

inline QString countText(std::uint64_t count, const QString& singular, const QString& plural) {
    return QStringLiteral("%1 %2").arg(static_cast<qulonglong>(count)).arg(count == 1 ? singular : plural);
}

}  // namespace session_atlas::ui
