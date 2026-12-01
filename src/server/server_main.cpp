// orchestrator-server: the backend. Runs the agents, the hub, goals, backlogs… (AppController and
// everything under it) and serves them to the UI (`orchestrator`) over a local socket.
//
// Command line:
//   --socket <path>        where to serve the UI (default $XDG_RUNTIME_DIR/orchestrator/server.sock)
//   --demo                 sample agents/transcripts, nothing saved (implies --no-takeover)
//   --no-takeover          don't take over the sessions of an instance that is already running,
//                          and don't hand ours over later
//   --exit-with-client     quit when the last UI disconnects (private servers of demo/screenshot runs)
//   --listen [addr:]port   remote access for this run (phones / tablets over TCP), see below
//   --remote-access on|off|status
//                          turn remote access on or off for good (setting remote/enabled), print the
//                          pairing details and exit; a running server doesn't notice (use Settings >
//                          Phone in the app, which switches it live)
//   --new-pairing-code     replace the pairing PIN (paired phones have to pair again) and exit
//
// Remote access (off by default; App.remoteAccess, Settings > Phone) serves the Android app over TCP, port 7420 unless remote/port says
// otherwise, and answers LAN discovery probes on the same UDP port. A phone has to know the 6-digit
// pairing PIN (kept in ~/.config/Orchestrator/remote-pairing-code, readable only by you); it proves
// that without sending it, and only has to enter it once. The connection itself is not encrypted: use it on a network you trust,
// or over a VPN such as Tailscale or WireGuard.
//
// It keeps running when the UI closes (agents carry on); the UI's "Quit Orchestrator" stops it.
// Starting it while another instance runs — an older server, or the single-process app of earlier
// versions — takes over that instance's sessions live (Handover.h).
#include "AppController.h"
#include "ClientApi.h"
#include "Handover.h"
#include "ObjectServer.h"
#include "PlatformCompat.h"

#include "RemoteAccess.h"
#include "Wire.h"

#include <QFileInfo>
#include <QCoreApplication>
#include <QDir>
#include <QHostAddress>
#include <QLocalSocket>
#include <QNetworkInterface>
#include <QProcess>
#include <QSettings>
#include <QSocketNotifier>
#include <QTimer>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>

#include <csignal>
#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>

namespace {
int s_sigPipe[2] = {-1, -1};

void onTerminate(int)
{
    const char c = 1;
    [[maybe_unused]] const auto n = ::write(s_sigPipe[1], &c, 1);
}

// Every agent's pipes, its hub connection, each box's API requests and tunnels (two descriptors each): at busy times more
// than the usual soft limit of 1024 open files. Running out fails more than the one call: the gateway's name lookups
// ("Host not found" for the API) and Qt's local servers, which stop listening. Up to the hard limit (at most 65536;
// programs we start inherit it).
void raiseOpenFileLimit()
{
    rlimit rl{};
    if (::getrlimit(RLIMIT_NOFILE, &rl) != 0)
        return;
    const rlim_t want = rl.rlim_max == RLIM_INFINITY ? rlim_t(65536) : std::min<rlim_t>(rl.rlim_max, 65536);
    if (rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur < want) {
        rl.rlim_cur = want;
        if (::setrlimit(RLIMIT_NOFILE, &rl) != 0)
            qWarning("orchestrator-server: cannot raise the open file limit to %llu: %s", (unsigned long long)want, std::strerror(errno));
    }
}

QString argValue(const QStringList &args, const QString &name, const QString &def = {})
{
    const int i = int(args.indexOf(name));
    return (i >= 0 && i + 1 < args.size()) ? args.at(i + 1) : def;
}

// ---- remote access ----------------------------------------------------------------------

// "7420", "0.0.0.0:7420", "[::]:7420" -> address, port
bool parseListen(const QString &spec, QHostAddress *address, quint16 *port)
{
    QString host;
    QString portText = spec;
    if (const int colon = int(spec.lastIndexOf(QLatin1Char(':'))); colon >= 0) {
        host = spec.left(colon);
        portText = spec.mid(colon + 1);
        if (host.startsWith(QLatin1Char('[')) && host.endsWith(QLatin1Char(']')))
            host = host.mid(1, host.size() - 2);
    }
    bool ok = false;
    const uint p = portText.toUInt(&ok);
    if (!ok || p == 0 || p > 65535)
        return false;
    *port = quint16(p);
    *address = host.isEmpty() ? QHostAddress(QHostAddress::Any) : QHostAddress(host);
    return !address->isNull();
}

void printPairing(quint16 port)
{
    QStringList hosts;
    for (const QHostAddress &a : QNetworkInterface::allAddresses())
        if (!a.isLoopback() && a.protocol() == QAbstractSocket::IPv4Protocol)
            hosts << a.toString();
    std::printf("Pair the Orchestrator app on your phone with:\n"
                "  server:  %s (or pick it under \"On this network\")\n"
                "  port:    %u\n"
                "  PIN:     %s\n",
                hosts.isEmpty() ? "this computer's address" : qPrintable(hosts.join(QStringLiteral(", "))), port,
                qPrintable(RemoteAccess::loadPairingCode()));
}

// The CLI options that configure remote access and exit. Returns -1 when there are none.
int remoteAccessCommand(const QStringList &args)
{
    QSettings settings;
    if (args.contains(QStringLiteral("--new-pairing-code"))) {
        RemoteAccess::loadPairingCode(true);
        std::printf("New pairing PIN. Phones paired before have to pair again.\n");
        printPairing(RemoteAccess::configuredPort());
        std::printf("A running Orchestrator keeps the old one until it restarts (Settings > Phone can renew it live).\n");
        return 0;
    }
    const int i = int(args.indexOf(QStringLiteral("--remote-access")));
    if (i < 0)
        return -1;
    const QString what = args.value(i + 1, QStringLiteral("status"));
    const bool wasOn = settings.value(QStringLiteral("remote/enabled"), false).toBool();
    if (what == QLatin1String("on") || what == QLatin1String("off")) {
        settings.setValue(QStringLiteral("remote/enabled"), what == QLatin1String("on"));
        settings.sync();
    } else if (what != QLatin1String("status")) {
        std::fprintf(stderr, "usage: orchestrator-server --remote-access on|off|status\n");
        return 2;
    }
    const bool on = settings.value(QStringLiteral("remote/enabled"), false).toBool();
    QLocalSocket probe;
    probe.connectToServer(ObjectServer::defaultSocketPath());
    const bool running = probe.waitForConnected(500);
    std::printf("Remote access is %s%s.\n", on ? "on" : "off", on ? "" : " (--listen turns it on for one run)");
    printPairing(RemoteAccess::configuredPort());
    if (running && on != wasOn)
        std::printf("The running Orchestrator doesn't see this: switch it in Settings > Phone instead, or restart it.\n");
    return 0;
}
} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    // Same identity as the single-process app had: the same settings file and data directory.
    QCoreApplication::setApplicationName(QStringLiteral("Orchestrator"));
    QCoreApplication::setOrganizationName(QStringLiteral("Orchestrator"));

    const QStringList args = app.arguments();
    if (const int rc = remoteAccessCommand(args); rc >= 0)
        return rc;
    const bool demo = args.contains(QStringLiteral("--demo"));
    const bool takeover = !demo && !args.contains(QStringLiteral("--no-takeover"));
    const bool exitWithClient = args.contains(QStringLiteral("--exit-with-client"));
    const QString socketPath = argValue(args, QStringLiteral("--socket"), ObjectServer::defaultSocketPath());

    // SIGTERM / SIGINT (logout, `kill`): quit cleanly — save, stop the agents (resumable next time).
    if (platform::pipe(s_sigPipe) == 0) {
        std::signal(SIGTERM, onTerminate);
        std::signal(SIGINT, onTerminate);
        auto *sn = new QSocketNotifier(s_sigPipe[0], QSocketNotifier::Read, &app);
        QObject::connect(sn, &QSocketNotifier::activated, &app, [] { QCoreApplication::quit(); });
    }
    std::signal(SIGPIPE, SIG_IGN);
    raiseOpenFileLimit();

    // An instance already running (an older server or the previous single-process app)? Take its
    // sessions over live before anything starts.
    if (takeover)
        Handover::setIncoming(Handover::takeOver());

    AppController *controller = AppController::instance();
    if (demo)
        controller->loadDemoData();

    bool replaced = false;
    Handover::Server handoverServer([controller](QList<int> *fds) { return controller->buildHandover(fds); },
                                    [&replaced] { replaced = true; QCoreApplication::quit(); });
    if (takeover)
        handoverServer.listen();

    ObjectServer server(controller);
    if (!server.listen(socketPath))
        return 1;
    qInfo("orchestrator-server: serving %s (pid %lld)", qPrintable(socketPath), qint64(::getpid()));
    // The client API (../heoagent/PROTOCOL.md) for programs on the host; boxes get theirs with their hub sockets. Not for
    // demo or private servers: client programs find the user's real server.
    if (!demo && !exitWithClient) {
        controller->hub()->clientApi()->listen(ClientApi::defaultSocketPath());
        // A directory shared with other app sandboxes (heoagent@default): ORCH_SHARED_DIR, else /mnt/orch-link if mounted.
        QString shared = qEnvironmentVariable("ORCH_SHARED_DIR");
        if (shared.isEmpty() && QFileInfo(QStringLiteral("/mnt/orch-link")).isDir())
            shared = QStringLiteral("/mnt/orch-link");
        if (!shared.isEmpty())
            controller->hub()->clientApi()->listenShared(shared + QStringLiteral("/client.sock"));
    }

    // Remote access (phones, tablets): served while App.remoteAccess is enabled — the remote/enabled
    // setting, switched live from the UI, or --listen for this run. Never for demo or private servers.
    if (!demo && !exitWithClient) {
        RemoteAccess *remote = controller->remoteAccess();
        QHostAddress address(QHostAddress::Any);
        quint16 port = RemoteAccess::configuredPort();
        if (const QString a = QSettings().value(QStringLiteral("remote/address")).toString(); !a.isEmpty())
            address = QHostAddress(a);
        if (const QString spec = argValue(args, QStringLiteral("--listen")); !spec.isEmpty()) {
            if (parseListen(spec, &address, &port))
                remote->enableForThisRun();
            else
                qWarning("orchestrator-server: --listen %s: expected [address:]port", qPrintable(spec));
        }
        const auto apply = [&server, remote, address, port] {
            if (!remote->enabled()) {
                if (server.tcpPort() != 0)
                    qInfo("orchestrator-server: remote access off");
                server.stopTcp();
                remote->setStatus(false, port, {});
                return;
            }
            const bool ok = server.listenTcp(address, port, remote->pairingCode());
            remote->setStatus(ok, ok ? server.tcpPort() : port, server.tcpError());
            if (ok)
                qInfo("orchestrator-server: remote access on %s port %u (pairing PIN in %s)", qPrintable(address.toString()),
                      server.tcpPort(), qPrintable(RemoteAccess::pairingCodePath()));
        };
        remote->setAvailable(true);
        QObject::connect(remote, &RemoteAccess::reconfigure, &server, apply);
        QObject::connect(&server, &ObjectServer::clientsChanged, remote, [&server, remote] { remote->setDevices(server.remoteDevices()); });
        apply();
    }

    QObject::connect(&server, &ObjectServer::quitRequested, &app, [] { QCoreApplication::quit(); });
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &server, [&server, &replaced] {
        server.shutdown(replaced ? QStringLiteral("replaced") : QStringLiteral("quit"));
    });
    if (exitWithClient) {
        // private server of one UI: gone with it (a UI that never shows up doesn't keep it either)
        auto *idle = new QTimer(&app);
        idle->setSingleShot(true);
        idle->setInterval(30000);
        QObject::connect(idle, &QTimer::timeout, &app, [&server] { if (server.clientCount() == 0) QCoreApplication::quit(); });
        idle->start();
        QObject::connect(&server, &ObjectServer::clientsChanged, &app, [&server, idle] {
            if (server.clientCount() == 0)
                idle->start(500);
        });
    }
    // A desktop notification clicked while no UI is open: open one on that agent.
    if (!demo) {
        QObject::connect(controller, &AppController::focusAgentRequested, &app, [&server](const QString &agentId) {
            if (server.clientCount() > 0)
                return;
            const QString ui = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("orchestrator"));
            QProcess::startDetached(ui, {QStringLiteral("--agent"), agentId});
        });
    }
    return app.exec();
}
