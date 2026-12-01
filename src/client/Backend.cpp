#include "Backend.h"

#include "RemoteClient.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJSEngine>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>

#include <sys/stat.h>
#include <unistd.h>

namespace {
Backend *s_instance = nullptr;
}

Backend::Backend(RemoteClient *client, const Options &opts, QObject *parent)
    : QObject(parent)
    , m_client(client)
    , m_opts(opts)
    , m_exeMtime(QFileInfo(QCoreApplication::applicationFilePath()).lastModified())
{
    s_instance = this;
    m_reconnect.setInterval(250);
    connect(&m_reconnect, &QTimer::timeout, this, &Backend::reconnectTick);
    connect(m_client, &RemoteClient::connectedChanged, this, &Backend::onConnectedChanged);
    connect(m_client, &RemoteClient::shutdownReceived, this, [this](const QString &reason) {
        if (reason == QLatin1String("quit")) { // the user quit Orchestrator (here or in another window)
            m_quitting = true;
            QCoreApplication::quit();
        }
    });
}

Backend *Backend::instance()
{
    return s_instance;
}

Backend *Backend::create(QQmlEngine *, QJSEngine *)
{
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

QString Backend::runtimeDir()
{
    // as AgentUtil::runtimeDir() on the server side: where its sockets are
    const QString base = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    const QString dir = base.isEmpty() ? QDir::tempPath() + QStringLiteral("/orchestrator-%1").arg(::getuid())
                                       : base + QStringLiteral("/orchestrator");
    const QByteArray d = QFile::encodeName(dir);
    ::mkdir(d.constData(), 0700);
    return dir;
}

QString Backend::defaultSocketPath()
{
    return runtimeDir() + QStringLiteral("/server.sock");
}

QString Backend::serverExecutable()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("orchestrator-server"));
}

bool Backend::connected() const
{
    return m_client->isConnected();
}

qint64 Backend::serverPid() const
{
    return m_client->serverInfo().value(QStringLiteral("pid")).toLongLong();
}

void Backend::setState(const QString &state, const QString &message)
{
    if (state == m_state && message == m_message)
        return;
    m_state = state;
    m_message = message;
    emit stateChanged();
}

bool Backend::spawnServer()
{
    const QString exe = serverExecutable();
    if (!QFileInfo(exe).isExecutable()) {
        qWarning("orchestrator: %s not found", qPrintable(exe));
        return false;
    }
    QStringList args = m_opts.serverArgs;
    if (m_opts.socketPath != defaultSocketPath())
        args << QStringLiteral("--socket") << m_opts.socketPath;
    QProcess p;
    p.setProgram(exe);
    p.setArguments(args);
    if (!m_opts.privateServer) { // it outlives this window: its log goes to a file
        const QString log = runtimeDir() + QStringLiteral("/server.log");
        p.setStandardOutputFile(log, QIODevice::Append);
        p.setStandardErrorFile(log, QIODevice::Append);
    }
    qint64 pid = 0;
    if (!p.startDetached(&pid)) {
        qWarning("orchestrator: could not start %s", qPrintable(exe));
        return false;
    }
    qInfo("orchestrator: started %s (pid %lld)", qPrintable(exe), pid);
    return true;
}

// Is this build newer than the server's? (Same build tree: both binaries are rebuilt together.)
bool Backend::newerThan(const QVariantMap &server) const
{
    const QFileInfo mine(serverExecutable());
    return mine.exists() && mine.lastModified() > server.value(QStringLiteral("exeMtime")).toDateTime();
}

// The running server's binary was rebuilt (or reinstalled) since it started.
bool Backend::serverRebuilt(const QVariantMap &server) const
{
    const QString exe = server.value(QStringLiteral("exe")).toString();
    if (QFileInfo(exe).canonicalFilePath() != QFileInfo(serverExecutable()).canonicalFilePath())
        return false; // another installation / build tree: leave it alone while it's compatible
    return QFileInfo(exe).lastModified() != server.value(QStringLiteral("exeMtime")).toDateTime();
}

QString Backend::waitForServer(qint64 notPid, int timeoutMs)
{
    QElapsedTimer t;
    t.start();
    QString err = QStringLiteral("the server didn't start");
    while (t.elapsed() < timeoutMs) {
        QVariantMap info;
        err = m_client->connectTo(m_opts.socketPath, 3000, &info);
        if (err.isEmpty() && notPid && info.value(QStringLiteral("pid")).toLongLong() == notPid) {
            m_client->disconnectFromServer(); // still the old one: the new one hasn't taken over yet
            err = QStringLiteral("the old server is still running");
        } else if (err.isEmpty()) {
            return {};
        }
        QThread::msleep(100);
    }
    return err;
}

QString Backend::start(int timeoutMs)
{
    setState(QStringLiteral("connecting"));
    QVariantMap info;
    QString err = m_client->connectTo(m_opts.socketPath, 5000, &info);
    const qint64 runningPid = info.value(QStringLiteral("pid")).toLongLong();
    if (err.isEmpty()) {
        if (!m_opts.mayReplace || !serverRebuilt(info)) {
            setState(QStringLiteral("connected"));
            return {};
        }
        // Rebuilt since it started: run the new build. It takes the sessions over live.
        qInfo("orchestrator: the server binary changed; starting the new one (it takes over the running sessions)");
        m_client->disconnectFromServer();
        if (!spawnServer())
            return waitForServer(0, timeoutMs);
        err = waitForServer(runningPid, timeoutMs);
    } else if (!info.isEmpty()) {
        // A server that speaks another interface.
        if (!m_opts.mayReplace || !newerThan(info)) {
            const QString msg = QStringLiteral("The running Orchestrator server (pid %1) is newer than this window. "
                                               "Start the window that belongs to it, or quit that server first.").arg(runningPid);
            setState(QStringLiteral("outdated"), msg);
            return msg;
        }
        qInfo("orchestrator: the running server is an older version; starting ours (it takes over the running sessions)");
        if (!spawnServer())
            return QStringLiteral("could not start %1").arg(serverExecutable());
        err = waitForServer(runningPid, timeoutMs);
    } else {
        if (!m_opts.mayStart)
            return err;
        if (!spawnServer())
            return QStringLiteral("could not start %1").arg(serverExecutable());
        err = waitForServer(0, timeoutMs);
    }
    setState(err.isEmpty() ? QStringLiteral("connected") : QStringLiteral("failed"), err);
    return err;
}

void Backend::onConnectedChanged()
{
    if (m_client->isConnected()) {
        m_reconnect.stop();
        setState(QStringLiteral("connected"));
        return;
    }
    if (m_quitting || m_state == QLatin1String("connecting"))
        return;
    setState(QStringLiteral("reconnecting"), QStringLiteral("Reconnecting to the Orchestrator server…"));
    m_lost.start();
    m_spawnedSinceLost = false;
    m_reconnect.start();
}

bool Backend::reexecIfRebuilt()
{
    if (QFileInfo(QCoreApplication::applicationFilePath()).lastModified() == m_exeMtime)
        return false;
    qInfo("orchestrator: the server was updated and so was this UI; restarting the window");
    QStringList args = QCoreApplication::arguments().mid(1);
    QProcess::startDetached(QCoreApplication::applicationFilePath(), args);
    m_quitting = true;
    QCoreApplication::quit();
    return true;
}

void Backend::reconnectTick()
{
    if (m_client->isConnected() || m_quitting)
        return;
    QVariantMap info;
    const QString err = m_client->connectTo(m_opts.socketPath, 1500, &info);
    if (err.isEmpty())
        return; // onConnectedChanged
    if (!info.isEmpty()) {
        // a server of another version took over
        m_reconnect.stop();
        if (newerThan(info) && !m_spawnedSinceLost) {
            m_spawnedSinceLost = spawnServer(); // ours is newer after all: replace it
            m_reconnect.start();
        } else if (!reexecIfRebuilt()) {
            setState(QStringLiteral("outdated"), QStringLiteral("The Orchestrator server was updated. Restart this window to keep working."));
        }
        return;
    }
    // Gone for good (crashed / killed): start it again. Not sooner: a newer server taking over the
    // sessions needs a moment before it listens.
    if (!m_spawnedSinceLost && m_lost.elapsed() > 6000 && m_opts.mayStart)
        m_spawnedSinceLost = spawnServer();
    if (m_lost.elapsed() > 30000) {
        m_reconnect.stop();
        setState(QStringLiteral("failed"), QStringLiteral("Can't reach the Orchestrator server (%1).").arg(err));
    }
}

void Backend::retry()
{
    if (m_client->isConnected())
        return;
    setState(QStringLiteral("reconnecting"), QStringLiteral("Reconnecting to the Orchestrator server…"));
    m_lost.start();
    m_spawnedSinceLost = false;
    m_reconnect.start();
}

void Backend::quitServer()
{
    m_quitting = true;
    if (!m_client->isConnected()) {
        QCoreApplication::quit();
        return;
    }
    m_client->quitServer(); // it answers with Shutdown("quit"), which closes us
    QTimer::singleShot(5000, qApp, &QCoreApplication::quit);
}
