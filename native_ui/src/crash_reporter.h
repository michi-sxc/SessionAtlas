#pragma once

#include <QString>
#include <QStringList>

namespace crash_reporter {

// Win32 only - writes crash reports via raw WriteFile (no Qt allocations, heap may be corrupt)
void install(const QString& appVersion);
QString crashDirectory();
QString latestCrashReportPath();
QStringList crashReportPaths(int limit = 5);

}  // namespace crash_reporter
