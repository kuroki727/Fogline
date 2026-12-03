#include "app/controller.hpp"

#include <QDir>
#include <QGuiApplication>
#include <QLockFile>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QStandardPaths>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (::geteuid() == 0) {
        qCritical("Run Fogline as a regular user.");
        return 1;
    }
    QGuiApplication app(argc, argv);
    app.setApplicationName("fogline");
    app.setApplicationDisplayName(QStringLiteral(FOGLINE_NAME));
    app.setApplicationVersion(QStringLiteral(FOGLINE_VERSION));
    app.setDesktopFileName("fogline");
    app.setQuitOnLastWindowClosed(false);
    QQuickStyle::setStyle("Basic");

    const auto runtime = fogline::runtimeDirectory();
    if (runtime.isEmpty()) {
        qCritical("A private XDG runtime directory is required.");
        return 1;
    }
    QLockFile lock(runtime + "/instance.lock");
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) {
        qCritical("Fogline is already running or could not acquire the session lock.");
        return 1;
    }
    QDir directory(runtime);
    for (const auto &name : directory.entryList({"config.*"}, QDir::Files | QDir::NoSymLinks))
        directory.remove(name);

    fogline::ThemeManager theme;
    fogline::Controller controller(theme);
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{"backend", QVariant::fromValue(&controller)},
                                 {"theme", QVariant::fromValue(&theme)}});
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("Fogline", "Main");
    return app.exec();
}
