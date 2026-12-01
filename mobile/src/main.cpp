#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QGuiApplication>
#include <QIcon>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>

#include "IconProvider.h"
#include "Link.h"
#include "RemoteClient.h"

// Orchestrator for phones and tablets: mirrors orchestrator-server on the desktop over the network
// (remote access, see Link.h), or shows sample data (demo mode).
// Desktop preview / testing command line:
//   --demo               sample data, no server
//   --server <host[:port]> --code <6-digit PIN>
//                        pair with this server (remembered, like pairing in the app)
//   --size <WxH>         window size in dp (default 412x915, a typical phone)
//   --tab <name>         start tab: inbox | agents | comms | more
//   --agent <id>         open this agent's chat (demo: a1 … a11)
//   --sheet <name>       open a sheet: project | new | menu | details | team | usage | mode | model | attach
//   --page <name>        push a page: goals | backlogs | settings | grab | recent | workflows | experts | products
//   --screenshot <png>   grab the window after --delay ms (default 1200), save and exit
//   --script <qml>       load a test harness (root object with a `win` property) that drives the UI
namespace {
QString argValue(const QStringList &args, const QString &name, const QString &def = {})
{
    const int i = int(args.indexOf(name));
    return (i >= 0 && i + 1 < args.size()) ? args.at(i + 1) : def;
}
} // namespace

int main(int argc, char *argv[])
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("Orchestrator"));
    QGuiApplication::setOrganizationName(QStringLiteral("Orchestrator"));
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/assets/app-icon.svg")));

#ifndef Q_OS_ANDROID
    // Android keeps its system font (Roboto); the desktop preview uses Roboto too, to look like the phone.
    QFont uiFont(QStringLiteral("Roboto"));
    uiFont.setFamilies({QStringLiteral("Roboto"), QStringLiteral("Adwaita Sans"), QStringLiteral("DejaVu Sans")});
    QGuiApplication::setFont(uiFont);
#endif

    const QStringList args = app.arguments();
    const QString shotPath = argValue(args, QStringLiteral("--screenshot"));
    const int delay = argValue(args, QStringLiteral("--delay"), QStringLiteral("1200")).toInt();
    int w = 412, h = 915;
    if (const QStringList wh = argValue(args, QStringLiteral("--size")).split(QLatin1Char('x')); wh.size() == 2) {
        w = qMax(320, wh.at(0).toInt());
        h = qMax(480, wh.at(1).toInt());
    }

    // The server connection: Link (QML singleton) drives the RemoteClient that mirrors the server.
    RemoteClient client;
    Link link(&client);
    if (args.contains(QStringLiteral("--demo"))) {
        link.setDemo(true);
    } else if (const QString server = argValue(args, QStringLiteral("--server")); !server.isEmpty()) {
        const int colon = int(server.lastIndexOf(QLatin1Char(':')));
        const bool hasPort = colon > 0 && !server.mid(colon + 1).contains(QLatin1Char(']'));
        link.pair(hasPort ? server.left(colon) : server, hasPort ? server.mid(colon + 1).toInt() : 0,
                  argValue(args, QStringLiteral("--code")));
    } else {
        link.start();
    }

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("icon"), new IconProvider);
    engine.setInitialProperties({
        {QStringLiteral("startTab"), argValue(args, QStringLiteral("--tab"))},
        {QStringLiteral("startAgent"), argValue(args, QStringLiteral("--agent"))},
        {QStringLiteral("startSheet"), argValue(args, QStringLiteral("--sheet"))},
        {QStringLiteral("startPage"), argValue(args, QStringLiteral("--page"))},
#ifndef Q_OS_ANDROID
        {QStringLiteral("width"), w},
        {QStringLiteral("height"), h},
#endif
    });
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(-1); }, Qt::QueuedConnection);
    engine.loadFromModule("OrchestratorMobile", "Main");

    if (const QString script = argValue(args, QStringLiteral("--script")); !script.isEmpty() && !engine.rootObjects().isEmpty()) {
        auto *comp = new QQmlComponent(&engine, QUrl::fromLocalFile(script), &app);
        QObject *harness = comp->createWithInitialProperties({{QStringLiteral("win"), QVariant::fromValue(engine.rootObjects().first())}});
        if (!harness)
            qWarning("script: %s", qPrintable(comp->errorString()));
    }

    if (!shotPath.isEmpty()) {
        QTimer::singleShot(delay, &app, [&engine, shotPath] {
            const auto roots = engine.rootObjects();
            auto *win = roots.isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(roots.first());
            if (!win) {
                qWarning("screenshot: no window");
                QCoreApplication::exit(2);
                return;
            }
            const QImage img = win->grabWindow();
            QDir().mkpath(QFileInfo(shotPath).absolutePath());
            if (!img.save(shotPath))
                qWarning("screenshot: could not save %s", qPrintable(shotPath));
            QCoreApplication::exit(0);
        });
    }
    return app.exec();
}
