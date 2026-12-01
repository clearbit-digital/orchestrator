// orch-rtest: a headless client of orchestrator-server, built from the same proxies as the UI.
// For live tests of the client/server split (use cheap models; isolate XDG_RUNTIME_DIR / _DATA_HOME /
// _CONFIG_HOME from your real instance).
//
//   orch-rtest status   [--server <socket>]                       agents, their state and transcripts
//   orch-rtest approve  [--server <socket>]                       allow every pending permission prompt
//   orch-rtest wait     [--server <socket>] [--timeout <s>]       until no agent is busy (approving prompts)
//   orch-rtest create   <engine> <model> <cwd> <prompt> [--server <socket>]
//   orch-rtest send     <agent name|id> <text> [--server <socket>]
//   orch-rtest interrupt <agent name|id> [--server <socket>]
//   orch-rtest goal     <engine> <model> <cwd> <objective> [--parallel] [--mode <permission mode>] [--server <socket>]
//   orch-rtest goals    [--server <socket>]                       goals: status, turns, reason, todos
//   orch-rtest resume-all [--server <socket>]                     as the "Resume all" banner
//   orch-rtest setting  <key> [--server <socket>]                 print a setting as the UI sees it
//   orch-rtest set      <key> <value> [--server <socket>]         change a setting; prints App.settingsRev before/after
//   orch-rtest shot     <image path> <max edge> [--server <socket>]  Workspace.screenshotPreview: size of the data URL it returns
//   orch-rtest remote   on|off|status|new-code [--server <socket>]  remote access (App.remoteAccess), as Settings > Phone
//   orch-rtest quit     [--server <socket>]                       stop the server
#include "Backend.h"
#include "RemoteClient.h"
#include "RemoteTypes.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QJSEngine>
#include <QTimer>

#include <cstdio>

namespace {
QString argValue(const QStringList &args, const QString &name, const QString &def = {})
{
    const int i = int(args.indexOf(name));
    return (i >= 0 && i + 1 < args.size()) ? args.at(i + 1) : def;
}

void out(const QString &line)
{
    std::printf("%s\n", qPrintable(line));
    std::fflush(stdout);
}

QList<Agent *> agentsOf(AppController *app)
{
    QList<Agent *> list;
    for (int i = 0; i < app->agents()->count(); ++i)
        if (Agent *a = app->agents()->at(i))
            list.append(a);
    return list;
}

void printStatus(AppController *app)
{
    for (Agent *a : agentsOf(app)) {
        TranscriptModel *t = a->transcript();
        t->ensureLoaded(true);
        // digest of the mirrored conversation: compare a client that watched it stream with a fresh one
        QCryptographicHash h(QCryptographicHash::Sha1);
        for (int i = 0; i < t->count(); ++i) {
            const QVariantMap it = t->get(i);
            h.addData(it.value(QStringLiteral("kind")).toString().toUtf8());
            h.addData(it.value(QStringLiteral("text")).toString().toUtf8());
            h.addData(it.value(QStringLiteral("toolOutput")).toString().toUtf8());
        }
        out(QStringLiteral("agent %1 (%2) %3 %4 · %5 · %6 items · %7 pending prompt(s) · session %8 · transcript %9")
                .arg(a->name(), a->id(), a->engine(), a->status(), a->statusText())
                .arg(t->count()).arg(a->pendingPermissions()).arg(a->sessionId(), QString::fromLatin1(h.result().toHex().left(12))));
    }
}

int approveAll(AppController *app)
{
    int n = 0;
    for (Agent *a : agentsOf(app)) {
        for (const QVariant &p : a->pendingPermissionList()) {
            const QString rid = p.toMap().value(QStringLiteral("requestId")).toString();
            out(QStringLiteral("approve %1 %2 (%3)").arg(a->name(), rid, p.toMap().value(QStringLiteral("toolName")).toString()));
            a->respondPermission(rid, QStringLiteral("allow"));
            ++n;
        }
    }
    return n;
}
} // namespace

int main(int argc, char *argv[])
{
    QGuiApplication qapp(argc, argv); // the proxies' local answers use the clipboard
    QCoreApplication::setApplicationName(QStringLiteral("Orchestrator"));
    QCoreApplication::setOrganizationName(QStringLiteral("Orchestrator"));
    const QStringList args = qapp.arguments();
    const QString cmd = args.value(1);
    const QString socket = argValue(args, QStringLiteral("--server"), Backend::defaultSocketPath());

    RemoteClient client;
    QVariantMap info;
    if (const QString err = client.connectTo(socket, 10000, &info); !err.isEmpty()) {
        out(QStringLiteral("cannot connect to %1: %2").arg(socket, err));
        return 2;
    }
    out(QStringLiteral("connected to server pid %1 (%2)").arg(info.value(QStringLiteral("pid")).toLongLong()).arg(info.value(QStringLiteral("exe")).toString()));
    auto *app = Remote::singleton<AppController>();

    if (cmd == QLatin1String("status")) {
        printStatus(app);
        return 0;
    }
    if (cmd == QLatin1String("approve")) {
        out(QStringLiteral("approved %1").arg(approveAll(app)));
        QTimer::singleShot(500, &qapp, &QCoreApplication::quit); // let the answers go out
        return qapp.exec();
    }
    if (cmd == QLatin1String("setting")) {
        out(QStringLiteral("%1 = %2").arg(args.value(2), app->setting(args.value(2)).toString()));
        return 0;
    }
    if (cmd == QLatin1String("set")) {
        out(QStringLiteral("settingsRev %1").arg(app->settingsRev()));
        QObject::connect(app, &AppController::settingsChanged, &qapp, [app, &qapp] {
            out(QStringLiteral("settingsChanged → settingsRev %1").arg(app->settingsRev()));
            QCoreApplication::exit(0);
        });
        app->setSetting(args.value(2), args.value(3));
        QTimer::singleShot(3000, &qapp, [] { out(QStringLiteral("no settingsChanged (value unchanged?)")); QCoreApplication::exit(1); });
        return qapp.exec();
    }
    if (cmd == QLatin1String("shot")) {
        QJSEngine engine;
        QJSEngine::setObjectOwnership(app, QJSEngine::CppOwnership);
        engine.newQObject(app); // the client runs callbacks in the engine that wraps its root, as in the UI
        engine.evaluate(QStringLiteral("var result = null; function done(url) { result = url }"));
        app->workspace()->screenshotPreview(args.value(2), args.value(3).toInt(), engine.globalObject().property(QStringLiteral("done")));
        auto *tick = new QTimer(&qapp);
        QObject::connect(tick, &QTimer::timeout, &qapp, [&engine] {
            const QJSValue r = engine.globalObject().property(QStringLiteral("result"));
            if (r.isNull())
                return;
            const QString url = r.toString();
            out(url.isEmpty() ? QStringLiteral("empty (not an image in the gallery)") : QStringLiteral("%1 … %2 bytes").arg(url.left(30)).arg(url.size()));
            QCoreApplication::exit(url.isEmpty() ? 1 : 0);
        });
        tick->start(100);
        QTimer::singleShot(15000, &qapp, [] { out(QStringLiteral("timed out")); QCoreApplication::exit(3); });
        return qapp.exec();
    }
    if (cmd == QLatin1String("remote")) {
        RemoteAccess *ra = app->remoteAccess();
        const QString what = args.value(2, QStringLiteral("status"));
        const auto print = [ra] {
            out(QStringLiteral("available=%1 enabled=%2 listening=%3 port=%4 code=%5 devices=[%6] error=%7")
                    .arg(ra->available()).arg(ra->enabled()).arg(ra->listening()).arg(ra->port())
                    .arg(ra->pairingCode(), ra->devices().join(QStringLiteral(", ")), ra->error()));
        };
        if (what == QLatin1String("on") || what == QLatin1String("off"))
            ra->setEnabled(what == QLatin1String("on"));
        else if (what == QLatin1String("new-code"))
            ra->newPairingCode();
        if (what == QLatin1String("status")) {
            print();
            return 0;
        }
        // the server's answer (listening, port, error) comes back as a property change
        QTimer::singleShot(1000, &qapp, [&] { print(); QCoreApplication::quit(); });
        return qapp.exec();
    }
    if (cmd == QLatin1String("quit")) {
        client.quitServer();
        QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
        return qapp.exec();
    }
    if (cmd == QLatin1String("create")) {
        Agent *a = app->createAgent({{QStringLiteral("engine"), args.value(2)}, {QStringLiteral("model"), args.value(3)},
                                     {QStringLiteral("cwd"), args.value(4)}, {QStringLiteral("prompt"), args.value(5)}});
        out(a ? QStringLiteral("created %1 (%2)").arg(a->name(), a->id()) : QStringLiteral("create failed"));
        QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
        return a ? qapp.exec() : 1;
    }
    if (cmd == QLatin1String("interrupt")) {
        for (Agent *a : agentsOf(app)) {
            if (a->name() == args.value(2) || a->id() == args.value(2)) {
                a->interrupt();
                out(QStringLiteral("interrupted %1").arg(a->name()));
                QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
                return qapp.exec();
            }
        }
        out(QStringLiteral("no agent %1").arg(args.value(2)));
        return 1;
    }
    if (cmd == QLatin1String("goal")) {
        QVariantMap opts{{QStringLiteral("engine"), args.value(2)}, {QStringLiteral("model"), args.value(3)},
                         {QStringLiteral("cwd"), args.value(4)}, {QStringLiteral("objective"), args.value(5)},
                         {QStringLiteral("parallel"), args.contains(QStringLiteral("--parallel"))}};
        if (const QString mode = argValue(args, QStringLiteral("--mode")); !mode.isEmpty())
            opts.insert(QStringLiteral("permissionMode"), mode);
        const QString id = app->goals()->startGoal(opts);
        out(id.isEmpty() ? QStringLiteral("goal failed") : QStringLiteral("goal %1").arg(id));
        QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
        return id.isEmpty() ? 1 : qapp.exec();
    }
    if (cmd == QLatin1String("goals")) {
        for (const QVariant &v : app->goals()->goals()) {
            const QVariantMap g = v.toMap();
            out(QStringLiteral("goal %1 %2 · turn %3/%4 · %5").arg(g.value(QStringLiteral("id")).toString(), g.value(QStringLiteral("status")).toString())
                    .arg(g.value(QStringLiteral("turns")).toInt()).arg(g.value(QStringLiteral("maxTurns")).toInt()).arg(g.value(QStringLiteral("statusReason")).toString()));
            for (const QVariant &t : g.value(QStringLiteral("todos")).toList()) {
                const QVariantMap m = t.toMap();
                out(QStringLiteral("  [%1] %2 · block %3 · %4 · %5").arg(m.value(QStringLiteral("id")).toString(), m.value(QStringLiteral("status")).toString())
                        .arg(m.value(QStringLiteral("block")).toInt()).arg(m.value(QStringLiteral("agentId")).toString(), m.value(QStringLiteral("text")).toString().left(60)));
            }
        }
        return 0;
    }
    if (cmd == QLatin1String("resume-all")) {
        app->resumeAll();
        out(QStringLiteral("resumed"));
        QTimer::singleShot(1000, &qapp, &QCoreApplication::quit);
        return qapp.exec();
    }
    if (cmd == QLatin1String("send")) {
        for (Agent *a : agentsOf(app)) {
            if (a->name() == args.value(2) || a->id() == args.value(2)) {
                a->send(args.value(3));
                out(QStringLiteral("sent to %1").arg(a->name()));
                QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
                return qapp.exec();
            }
        }
        out(QStringLiteral("no agent %1").arg(args.value(2)));
        return 1;
    }
    if (cmd == QLatin1String("wait")) {
        const int timeout = argValue(args, QStringLiteral("--timeout"), QStringLiteral("300")).toInt();
        for (Agent *a : agentsOf(app)) // follow the conversations as they stream (as the UI does)
            a->transcript()->ensureLoaded(true);
        auto *tick = new QTimer(&qapp);
        QObject::connect(tick, &QTimer::timeout, &qapp, [app] {
            approveAll(app);
            bool busy = false;
            for (Agent *a : agentsOf(app))
                busy |= a->isBusy();
            if (!busy) {
                printStatus(app);
                QCoreApplication::exit(0);
            }
        });
        tick->start(1000);
        QTimer::singleShot(timeout * 1000, &qapp, [app] {
            out(QStringLiteral("timed out"));
            printStatus(app);
            QCoreApplication::exit(3);
        });
        QObject::connect(&client, &RemoteClient::connectedChanged, &qapp, [&client] {
            if (!client.isConnected()) {
                out(QStringLiteral("disconnected"));
                QCoreApplication::exit(4);
            }
        });
        return qapp.exec();
    }
    out(QStringLiteral("unknown command %1").arg(cmd));
    return 1;
}
