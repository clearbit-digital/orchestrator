#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QTimer>

#include <algorithm>

#include "client/Backend.h"
#include "client/RemoteClient.h"
#include "RemoteTypes.h"
#include "ui/ClipboardGuard.h"
#include "ui/IconProvider.h"

// The UI. Agents, sessions and everything else run in orchestrator-server, which this window finds
// (or starts) and mirrors; see src/client/Backend.h. Closing the window leaves the server running.
//
// Command line:
//   --demo                 populate sample agents/transcripts (no real agent processes; own private server)
//   --screenshot <png>     grab the window after --delay ms (default 1500), save and exit
//   --view <name>          initial screen: mission | agent | grab | new | settings | settings-appearance | settings-phone | palette |
//                          terminal | rename | remove | inspector-off
//   --agent <name|id>      agent to show (agent view)
//   --size <WxH>           initial window size (default 1440x900, or the saved window geometry)
//   --delay <ms>           screenshot delay
//   --zoom <factor>        UI zoom for this run (screenshots default to 1.0)
//   --theme <name>         colour theme for this run: dark | daylight | mocha (default: the saved setting)
//   --square / --compact   sharp corners / tighter controls for this run (default: the saved settings)
//   --term-cmd <cmd>       open an embedded terminal running `bash -c <cmd>` (terminal testing)
//   --server <socket>      server socket (default $XDG_RUNTIME_DIR/orchestrator/server.sock)
//   --no-takeover          a server we start doesn't take over the sessions of an instance already running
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
    QGuiApplication::setDesktopFileName(QStringLiteral("orchestrator"));
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/assets/app-icon.svg")));
    installClipboardGuard();

    // Typefaces of the Mocha theme (IBM Plex Sans, JetBrains Mono; both OFL).
    for (const char *f : {":/assets/fonts/IBMPlexSans-Variable.ttf", ":/assets/fonts/JetBrainsMono-Variable.ttf"})
        QFontDatabase::addApplicationFont(QString::fromLatin1(f));

    QFont uiFont(QStringLiteral("Adwaita Sans"));
    uiFont.setFamilies({QStringLiteral("Adwaita Sans"), QStringLiteral("Inter"), QStringLiteral("Roboto"),
                        QStringLiteral("DejaVu Sans")});
    uiFont.setPixelSize(13);
    // Text rendering: always distance-field (QtTextRendering). The UI zoom is a scale transform on the
    // content, and the render type is fixed when a Text item is created, so native glyphs (rasterised at
    // 1x, then stretched) would turn blurry as soon as the user zooms in a window opened at 100%.
    // Hinting stays off so glyph shapes don't snap to the 1x pixel grid under that transform.
    uiFont.setHintingPreference(QFont::PreferNoHinting);
    QGuiApplication::setFont(uiFont);
    QQuickWindow::setTextRenderType(QQuickWindow::QtTextRendering);

    const QStringList args = app.arguments();
    // The app font is read by every Text when it is created, so a theme's typeface has to be in place before
    // the QML loads: --theme decides, else what the last run's theme left behind (UiUtil::setAppFont).
    {
        const QString themeArg = argValue(args, QStringLiteral("--theme"));
        const QString family = !themeArg.isEmpty() ? (themeArg == QLatin1String("mocha") ? QStringLiteral("IBM Plex Sans") : QString())
                                                  : QSettings(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Orchestrator"), QStringLiteral("ui-local")).value(QStringLiteral("font")).toString();
        if (!family.isEmpty()) {
            QFont f = QGuiApplication::font();
            f.setFamilies({family, QStringLiteral("Adwaita Sans"), QStringLiteral("Inter"), QStringLiteral("Roboto"),
                           QStringLiteral("DejaVu Sans")});
            QGuiApplication::setFont(f);
        }
    }
    const bool demo = args.contains(QStringLiteral("--demo"));
    const QString shotPath = argValue(args, QStringLiteral("--screenshot"));
    const QString view = argValue(args, QStringLiteral("--view"), QStringLiteral("agent"));
    const QString agentSel = argValue(args, QStringLiteral("--agent"));
    const QString termCmd = argValue(args, QStringLiteral("--term-cmd"));
    const QString size = argValue(args, QStringLiteral("--size"), QStringLiteral("1440x900"));
    const int delay = argValue(args, QStringLiteral("--delay"), QStringLiteral("1500")).toInt();
    // UI zoom override (0 = use the saved setting). Screenshots default to 100%.
    const double zoom = argValue(args, QStringLiteral("--zoom"), shotPath.isEmpty() ? QStringLiteral("0") : QStringLiteral("1")).toDouble();

    const QString theme = argValue(args, QStringLiteral("--theme"));
    const bool square = args.contains(QStringLiteral("--square")), compact = args.contains(QStringLiteral("--compact"));

    int w = 1440, h = 900;
    // Screenshot runs always open at the default size, never at the saved geometry.
    bool sizeGiven = !shotPath.isEmpty();
    if (const QStringList wh = size.split(QLatin1Char('x')); wh.size() == 2) {
        w = qMax(800, wh.at(0).toInt());
        h = qMax(560, wh.at(1).toInt());
        sizeGiven = sizeGiven || w != 1440 || h != 900;
    }

    // The server. Demo runs get a private one (sample data, nothing saved, gone with this window).
    // Screenshot runs look at the running server if there is one, else at a private one; they never
    // start, replace or take over a real one.
    RemoteClient client;
    Backend::Options bo;
    bo.socketPath = argValue(args, QStringLiteral("--server"), Backend::defaultSocketPath());
    if (args.contains(QStringLiteral("--no-takeover")))
        bo.serverArgs << QStringLiteral("--no-takeover");
    bool privateServer = demo;
    if (!shotPath.isEmpty() && !demo) {
        privateServer = !client.connectTo(bo.socketPath, 2000).isEmpty();
        client.disconnectFromServer();
    }
    if (privateServer) {
        bo.privateServer = true;
        bo.socketPath = Backend::runtimeDir() + QStringLiteral("/ui-%1.sock").arg(QCoreApplication::applicationPid());
        bo.serverArgs = {QStringLiteral("--exit-with-client"), QStringLiteral("--no-takeover")};
        if (demo)
            bo.serverArgs << QStringLiteral("--demo");
    } else if (!shotPath.isEmpty()) {
        bo.mayStart = bo.mayReplace = false;
    }
    Backend backend(&client, bo);

    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("icon"), new IconProvider);

    if (const QString err = backend.start(privateServer ? 15000 : 30000); !err.isEmpty()) {
        qWarning("orchestrator: no server: %s", qPrintable(err));
        engine.setInitialProperties({{QStringLiteral("text"), err}});
        engine.loadData(R"(import QtQuick
import QtQuick.Controls
ApplicationWindow {
    id: w
    property string text
    visible: true; width: 560; height: 180; title: "Orchestrator"
    Label { anchors.fill: parent; anchors.margins: 24; wrapMode: Text.Wrap; verticalAlignment: Text.AlignVCenter
            text: "Can't connect to the Orchestrator server.\n\n" + w.text }
})");
        return engine.rootObjects().isEmpty() ? 1 : app.exec();
    }

    // Conversations: the shown one now (QML opens on it), the others in the background, most recent first.
    auto *controller = Remote::singleton<AppController>();
    QList<Agent *> agents;
    for (int i = 0; i < controller->agents()->count(); ++i)
        if (Agent *a = controller->agents()->at(i))
            agents.append(a);
    std::sort(agents.begin(), agents.end(), [](Agent *a, Agent *b) { return a->lastActivity() > b->lastActivity(); });
    QList<RemoteListModel *> order;
    Agent *start = controller->currentAgent();
    for (Agent *a : std::as_const(agents))
        if (!agentSel.isEmpty() && (a->id() == agentSel || a->name() == agentSel))
            start = a;
    if (start && start->transcript())
        start->transcript()->ensureLoaded(true);
    for (Agent *a : std::as_const(agents))
        if (a->transcript())
            order.append(a->transcript());
    client.prefetch(order);

    // The server notifies (desktop notifications) only while no window of it is in front.
    QObject::connect(&app, &QGuiApplication::applicationStateChanged, &client,
                     [&client](Qt::ApplicationState s) { client.setActive(s == Qt::ApplicationActive); });
    QObject::connect(&client, &RemoteClient::connectedChanged, &client, [&client] {
        if (client.isConnected())
            client.setActive(QGuiApplication::applicationState() == Qt::ApplicationActive);
    });
    client.setActive(QGuiApplication::applicationState() == Qt::ApplicationActive);

    engine.setInitialProperties({
        {QStringLiteral("startView"), view},
        {QStringLiteral("startAgent"), agentSel},
        {QStringLiteral("demoMode"), demo},
        {QStringLiteral("startZoom"), zoom},
        {QStringLiteral("startTheme"), theme},
        {QStringLiteral("startSquare"), square},
        {QStringLiteral("startCompact"), compact},
        {QStringLiteral("startTermCmd"), termCmd},
        {QStringLiteral("width"), w},
        {QStringLiteral("height"), h},
        {QStringLiteral("startSizeGiven"), sizeGiven},
    });
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(-1); }, Qt::QueuedConnection);
    engine.loadFromModule("Orchestrator", "Main");

    // A desktop notification was clicked: the server made that agent current; bring the window up.
    QObject::connect(controller, &AppController::focusAgentRequested, &app, [&engine] {
        const auto roots = engine.rootObjects();
        if (auto *win = roots.isEmpty() ? nullptr : qobject_cast<QQuickWindow *>(roots.first())) {
            win->show();
            win->raise();
            win->requestActivate();
        }
    });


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
            else
                qInfo("screenshot: saved %s (%dx%d)", qPrintable(shotPath), img.width(), img.height());
            QCoreApplication::exit(0);
        });
    }
    const int rc = app.exec();
    if (qEnvironmentVariableIsSet("ORCH_REMOTE_STATS"))
        qInfo("remote calls that waited for an answer:\n%s", qPrintable(client.stats()));
    return rc;
}
