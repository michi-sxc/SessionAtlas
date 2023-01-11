#include "app_theme.h"
#include "crash_reporter.h"
#include "license_manager.h"
#include "main_window.h"

#include "demo_limits.h"

#include <QApplication>
#include <QIcon>
#include <QSize>

#include <windows.h>

#include <chrono>
#include <thread>

#ifndef SESSION_ATLAS_VERSION
#error "SESSION_ATLAS_VERSION must come from CMake"
#endif

namespace {

QIcon applicationIcon() {
    QIcon icon;
    // multiple sizes needed or Windows scales a single icon badly on taskbar / title bar
    icon.addFile(QStringLiteral(":/app/logo_16.ico"), QSize(16, 16));
    icon.addFile(QStringLiteral(":/app/logo_32.ico"), QSize(32, 32));
    icon.addFile(QStringLiteral(":/app/logo_48.ico"), QSize(48, 48));
    icon.addFile(QStringLiteral(":/app/logo_64.ico"), QSize(64, 64));
    return icon;
}

}  // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    const auto app_name = session_atlas::demo::enabled ? QStringLiteral("Session Atlas Demo") : QStringLiteral("Session Atlas");
    QApplication::setApplicationName(app_name);
    QApplication::setApplicationDisplayName(app_name);
    QApplication::setApplicationVersion(QStringLiteral(SESSION_ATLAS_VERSION));
    QApplication::setOrganizationName("Session Atlas");
    QApplication::setWindowIcon(applicationIcon());
    crash_reporter::install(QApplication::applicationVersion());
    app_theme::apply(app);

#if !defined(SESSION_ATLAS_DEMO_BUILD) || !SESSION_ATLAS_DEMO_BUILD
    session_atlas::LicenseManager license_manager;
    if (!license_manager.ensureActivated(nullptr)) {
        return 0;
    }
#endif

    MainWindow window;
    window.setWindowIcon(QApplication::windowIcon());
    window.resize(1180, 720);
    window.show();

    const int result = app.exec();
    // Shutdown joins workers; one stuck on a dead drive must not leave a hidden process holding the
    // catalog open. SQLite recovers an interrupted write on the next open.
    std::thread([]() {
        std::this_thread::sleep_for(std::chrono::seconds(10));
        TerminateProcess(GetCurrentProcess(), 0);
    }).detach();
    return result;
}
