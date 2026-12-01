#include "OrchestrationHub.h"

#include <cerrno>
#include <csignal>
#include "BoxFs.h"
#include "ClientApi.h"
#include "Boxes.h"
#include "AgentUtil.h"
#include "AppController.h"
#include "ClaudeAgent.h"
#include "CmdAgent.h"
#include "Workspace.h"
#include "SpawnQueue.h"
#include "Backlogs.h"
#include "Approvals.h"
#include "ModelCaps.h"
#include "EngineCatalog.h"
#include "CodeIndex.h"
#include "LocalServer.h"

#include <memory>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QLocale>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QRandomGenerator>
#include <QRegularExpression>
#include "Hashing.h"
#include <QStandardPaths>
#include <QTimer>

#include <fcntl.h>
#include <unistd.h>
#include <utility>

namespace {

QJsonObject schema(const QJsonObject &props, const QStringList &required = {})
{
    QJsonObject s{{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), props}};
    if (!required.isEmpty())
        s.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    return s;
}

QJsonObject prop(const QString &type, const QString &description)
{
    return {{QStringLiteral("type"), type}, {QStringLiteral("description"), description}};
}

QJsonObject toolDef(const QString &name, const QString &description, const QJsonObject &inputSchema, bool readOnly)
{
    return {{QStringLiteral("name"), name},
            {QStringLiteral("description"), description},
            {QStringLiteral("schema"), inputSchema},
            {QStringLiteral("readOnly"), readOnly}};
}

QString escapeAttr(QString s)
{
    return s.replace(QLatin1Char('"'), QStringLiteral("'")).replace(QLatin1Char('\n'), QLatin1Char(' '));
}

// Token comparison whose duration doesn't depend on where the strings differ.
bool constantTimeEquals(const QByteArray &a, const QByteArray &b)
{
    unsigned char diff = a.size() == b.size() ? 0 : 1;
    const qsizetype n = qMin(a.size(), b.size());
    for (qsizetype i = 0; i < n; ++i)
        diff |= static_cast<unsigned char>(a.at(i) ^ b.at(i));
    return diff == 0;
}

// Until a connection has said a valid hello it may hold this much unparsed input, for this long.
constexpr qsizetype kMaxPreAuthBytes = 64 * 1024;
constexpr int kAuthTimeoutMs = 15000;

// Remove leftovers of instances that are gone: sockets nobody listens on, and their mod copies.
void removeStaleRuntimeFiles(const QString &dir, const QString &ownSocket)
{
    const QFileInfoList socks = QDir(dir).entryInfoList({QStringLiteral("hub-*.sock")}, QDir::System | QDir::Files);
    for (const QFileInfo &fi : socks) {
        if (fi.absoluteFilePath() == ownSocket)
            continue;
        // A live hub may listen on a socket named after an earlier pid (handover), so probe it.
        QLocalSocket probe;
        probe.connectToServer(fi.absoluteFilePath());
        if (probe.waitForConnected(200)) {
            probe.disconnectFromServer();
            continue;
        }
        if (probe.error() == QLocalSocket::ConnectionRefusedError || probe.error() == QLocalSocket::ServerNotFoundError)
            QFile::remove(fi.absoluteFilePath());
    }
    const auto deadPid = [](qint64 pid) {
        if (pid <= 0 || pid == QCoreApplication::applicationPid())
            return false;
#ifdef __linux__
        return !QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid));
#else
        return ::kill(pid_t(pid), 0) != 0 && errno == ESRCH;
#endif
    };
    for (const QFileInfo &fi : QDir(dir).entryInfoList({QStringLiteral("orchestrator-mod-*.mjs")}, QDir::Files))
        if (deadPid(fi.completeBaseName().section(QLatin1Char('-'), -1).toLongLong()))
            QFile::remove(fi.absoluteFilePath());
    // Per-agent files of AgentUtil::writeRuntimeFile: <prefix>-<pid>-<agent>.
    for (const QFileInfo &fi : QDir(dir).entryInfoList({QStringLiteral("mcp-*-*.json"), QStringLiteral("prompt-*-*.md")}, QDir::Files))
        if (deadPid(fi.fileName().section(QLatin1Char('-'), 1, 1).toLongLong()))
            QFile::remove(fi.absoluteFilePath());
}

} // namespace

OrchestrationHub::OrchestrationHub(AppController *app)
    : QObject(app)
    , m_app(app)
{
    QByteArray secret(32, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(secret.data()), secret.size() / int(sizeof(quint32)));
    m_token = QString::fromLatin1(secret.toHex());
    m_deadlineTimer = new QTimer(this);
    m_deadlineTimer->setInterval(1000);
    connect(m_deadlineTimer, &QTimer::timeout, this, &OrchestrationHub::checkDeadlines);
    m_deadlineTimer->start();
    m_clientApi = new ClientApi(app, this);
    // Once the saved agents are back (or not restored): drop the prompts of agents that are gone.
    QTimer::singleShot(60000, this, &OrchestrationHub::pruneSessionPrefixes);
}

OrchestrationHub::~OrchestrationHub()
{
    if (m_server)
        m_server->close();
    qDeleteAll(m_conns);
    if (!m_modPath.isEmpty())
        QFile::remove(m_modPath); // ours alone (per pid); running Command Code processes have loaded it already
}

bool OrchestrationHub::listen()
{
    const QString dir = AgentUtil::runtimeDir();
    if (m_socketPath.isEmpty()) // else: taken over from the previous instance (adoptIdentity)
        m_socketPath = dir + QStringLiteral("/hub-%1.sock").arg(QCoreApplication::applicationPid());
    QLocalServer::removeServer(m_socketPath);
    removeStaleRuntimeFiles(dir, m_socketPath);
    m_server = new LocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server->listen(m_socketPath)) {
        qWarning("orchestration hub: cannot listen on %s: %s", qPrintable(m_socketPath), qPrintable(m_server->errorString()));
        m_socketPath.clear();
        return false;
    }
    connect(m_server, &QLocalServer::newConnection, this, &OrchestrationHub::onNewConnection);

    // Materialize the Command Code mod next to the socket: one copy per instance, written atomically,
    // so a `cmd` starting up never reads a half-written file of another instance.
    QFile res(QStringLiteral(":/resources/integration/orchestrator-mod.mjs"));
    if (res.open(QIODevice::ReadOnly)) {
        m_modPath = dir + QStringLiteral("/orchestrator-mod-%1.mjs").arg(QCoreApplication::applicationPid());
        if (!AgentUtil::writeFileAtomic(m_modPath, res.readAll()))
            m_modPath.clear();
    } else {
        qWarning("orchestration hub: mod resource missing");
    }
    return true;
}

bool OrchestrationHub::listenForBox(const QString &box, const QString &path, QString *error)
{
    // The box's client programs (heoagent) get their own socket next to its hub's.
    const QString clientSock = QFileInfo(path).dir().filePath(QStringLiteral("client.sock"));
    if (LocalServer *existing = m_boxServers.value(box)) {
        if (existing->isListening() && existing->fullServerName() == path)
            return m_clientApi->listenForBox(box, clientSock, error);
        existing->close();
        existing->deleteLater();
    }
    QLocalServer::removeServer(path); // ours: a previous instance's, or one handed over
    auto *server = new LocalServer(this);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!server->listen(path)) {
        if (error)
            *error = server->errorString();
        delete server;
        return false;
    }
    connect(server, &QLocalServer::newConnection, this, [this, server, box] {
        while (QLocalSocket *sock = server->nextPendingConnection())
            addConnection(sock, box)->serial = ++m_seq;
    });
    m_boxServers.insert(box, server);
    return m_clientApi->listenForBox(box, clientSock, error);
}

// ---------------------------------------------------------------------------
// Connections
// ---------------------------------------------------------------------------

void OrchestrationHub::onNewConnection()
{
    while (QLocalSocket *sock = m_server->nextPendingConnection())
        addConnection(sock)->serial = ++m_seq;
}

OrchestrationHub::Conn *OrchestrationHub::addConnection(QLocalSocket *sock, const QString &box)
{
    auto *c = new Conn;
    c->sock = sock;
    c->box = box;
    m_conns.insert(sock, c);
    connect(sock, &QLocalSocket::readyRead, this, [this, c] { onReadyRead(c); });
    connect(sock, &QLocalSocket::disconnected, this, [this, c] { onDisconnected(c); });
    // Connections that never authenticate are dropped (the socket is the context: no call after it's gone).
    QTimer::singleShot(kAuthTimeoutMs, sock, [this, sock] {
        Conn *conn = m_conns.value(sock);
        if (conn && !conn->authed && !conn->closed)
            sock->disconnectFromServer();
    });
    return c;
}

void OrchestrationHub::respondToCall(Conn *c, const QJsonValue &requestId, bool ok, const QString &text)
{
    if (!c)
        return;
    if (c->client == QLatin1String("mod"))
        sendJson(c, {{QStringLiteral("type"), QStringLiteral("response")}, {QStringLiteral("id"), requestId},
                     {QStringLiteral("ok"), ok}, {QStringLiteral("text"), text}});
    else
        sendJson(c, {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), requestId},
                     {QStringLiteral("result"), QJsonObject{{QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                                                                             {QStringLiteral("text"), text}}}},
                                                            {QStringLiteral("isError"), !ok}}}});
}

// ---------------------------------------------------------------------------
// Live handover (Handover.h)
// ---------------------------------------------------------------------------

void OrchestrationHub::prepareHandover()
{
    // Blocking calls can't move to another process: answer them; what they wait for still arrives as a push.
    const QList<Waiter> waiters = std::exchange(m_waiters, {});
    for (const Waiter &w : waiters)
        w.done(true, w.isWait ? QStringLiteral("The Orchestrator app was just updated; the agents keep running. Their messages and reports will "
                                               "be pushed to you automatically; call wait_for_agents again if you want to block until then.")
                              : QStringLiteral("No reply yet (the Orchestrator app was just updated). The question stays open: a later reply "
                                               "will be pushed to you as a side-channel message."));
    for (auto it = m_spawnBatches.begin(); it != m_spawnBatches.end(); ++it) {
        respondToCall(it.value().first, it.value().second, true,
                      QStringLiteral("The Orchestrator app was just updated. Your proposed workers are still waiting for the user's review; "
                                     "the outcome will be pushed to you as a message."));
        const QString orchId = m_app->spawnQueue()->orchestratorOf(it.key());
        m_app->spawnQueue()->setResolver(it.key(), reportingResolver(orchId));
    }
    m_spawnBatches.clear();
    for (auto it = m_approvalCalls.begin(); it != m_approvalCalls.end(); ++it) {
        respondToCall(it.value().first, it.value().second, false,
                      QStringLiteral("The Orchestrator app was updated before the user decided, so nothing was applied. Propose it again if it's still needed."));
        m_app->approvals()->cancel(it.key(), QStringLiteral("The app was updated before you decided"));
    }
    m_approvalCalls.clear();
    m_clientApi->prepareHandover();
}

SpawnQueue::Resolver OrchestrationHub::reportingResolver(const QString &orchestratorId)
{
    return [this, orchestratorId](const QList<SpawnQueue::Proposal> &decided) {
        Agent *orch = m_app->agentById(orchestratorId);
        if (!orch)
            return;
        QStringList lines;
        int started = 0;
        for (const auto &p : decided) {
            if (p.state == QLatin1String("accepted")) {
                bool ok = false;
                lines << launchWorker(orch, p, &ok);
                started += ok ? 1 : 0;
            } else {
                lines << QStringLiteral("%1: declined by the user%2.").arg(p.name.isEmpty() ? QStringLiteral("worker") : p.name,
                                                                          p.rejectReason.isEmpty() ? QString() : QStringLiteral(" — ") + p.rejectReason);
            }
        }
        post(QStringLiteral("user"), orchestratorId,
             QStringLiteral("The user reviewed the workers you proposed:\n") + lines.join(QLatin1Char('\n'))
                 + (started ? QStringLiteral("\nTheir messages and final reports will be pushed to you automatically.") : QStringLiteral("\nNo workers were started.")));
    };
}

QJsonObject OrchestrationHub::handoverState(QList<int> *fds)
{
    QJsonArray conns;
    for (Conn *c : std::as_const(m_conns)) {
        if (c->closed)
            continue;
        c->sock->flush();
        while (c->sock->bytesToWrite() > 0 && c->sock->waitForBytesWritten(1000)) {
        }
        c->buf += c->sock->readAll();
        const int fd = ::fcntl(int(c->sock->socketDescriptor()), F_DUPFD_CLOEXEC, 3);
        if (fd < 0)
            continue;
        *fds << fd;
        conns << QJsonObject{{QStringLiteral("fd"), int(fds->size()) - 1},
                             {QStringLiteral("serial"), double(c->serial)},
                             {QStringLiteral("box"), c->box},
                             {QStringLiteral("agentId"), c->agentId},
                             {QStringLiteral("client"), c->client},
                             {QStringLiteral("authed"), c->authed},
                             {QStringLiteral("mod"), m_modConns.value(c->agentId) == c},
                             {QStringLiteral("buf"), QString::fromLatin1(c->buf.toBase64())}};
    }
    QJsonObject inflight;
    for (auto it = m_inflight.begin(); it != m_inflight.end(); ++it) {
        QJsonArray list;
        for (const Inflight &f : it.value())
            list << QJsonObject{{QStringLiteral("msgId"), f.msgId}, {QStringLiteral("text"), f.text}, {QStringLiteral("serial"), double(f.serial)}};
        inflight.insert(it.key(), list);
    }
    QJsonObject modPerms;
    for (auto it = m_modPerms.begin(); it != m_modPerms.end(); ++it)
        if (it.value().first)
            modPerms.insert(it.key(), QJsonObject{{QStringLiteral("serial"), double(it.value().first->serial)}, {QStringLiteral("id"), it.value().second}});
    return {{QStringLiteral("socketPath"), m_socketPath},
            {QStringLiteral("token"), m_token},
            {QStringLiteral("seq"), double(m_seq)},
            {QStringLiteral("conns"), conns},
            {QStringLiteral("inflight"), inflight},
            {QStringLiteral("modPerms"), modPerms}};
}

void OrchestrationHub::adoptIdentity(const QJsonObject &state)
{
    m_socketPath = state.value(QStringLiteral("socketPath")).toString();
    m_token = state.value(QStringLiteral("token")).toString(m_token);
    m_seq = qMax(m_seq, quint64(state.value(QStringLiteral("seq")).toDouble()));
}

void OrchestrationHub::adoptConnections(const QJsonObject &state, const QList<int> &fds)
{
    QHash<quint64, Conn *> bySerial;
    for (const auto &v : state.value(QStringLiteral("conns")).toArray()) {
        const QJsonObject o = v.toObject();
        const int i = o.value(QStringLiteral("fd")).toInt(-1);
        if (i < 0 || i >= fds.size())
            continue;
        auto *sock = new QLocalSocket(this);
        if (!sock->setSocketDescriptor(fds.at(i), QLocalSocket::ConnectedState, QIODevice::ReadWrite)) {
            ::close(fds.at(i));
            delete sock;
            continue;
        }
        Conn *c = addConnection(sock, o.value(QStringLiteral("box")).toString());
        c->serial = quint64(o.value(QStringLiteral("serial")).toDouble());
        c->agentId = o.value(QStringLiteral("agentId")).toString();
        c->client = o.value(QStringLiteral("client")).toString();
        c->authed = o.value(QStringLiteral("authed")).toBool();
        c->buf = QByteArray::fromBase64(o.value(QStringLiteral("buf")).toString().toLatin1());
        if (o.value(QStringLiteral("mod")).toBool())
            m_modConns.insert(c->agentId, c);
        bySerial.insert(c->serial, c);
        QTimer::singleShot(0, this, [this, c] { onReadyRead(c); }); // lines that arrived during the handover
    }
    const QJsonObject inflight = state.value(QStringLiteral("inflight")).toObject();
    for (auto it = inflight.begin(); it != inflight.end(); ++it)
        for (const auto &v : it.value().toArray()) {
            const QJsonObject f = v.toObject();
            const QString msgId = f.value(QStringLiteral("msgId")).toString();
            m_inflight[it.key()].insert(msgId, {msgId, f.value(QStringLiteral("text")).toString(), quint64(f.value(QStringLiteral("serial")).toDouble())});
        }
    const QJsonObject modPerms = state.value(QStringLiteral("modPerms")).toObject();
    for (auto it = modPerms.begin(); it != modPerms.end(); ++it) {
        const QJsonObject p = it.value().toObject();
        if (Conn *c = bySerial.value(quint64(p.value(QStringLiteral("serial")).toDouble())))
            m_modPerms.insert(it.key(), {c, p.value(QStringLiteral("id"))});
    }
}

void OrchestrationHub::onDisconnected(Conn *c)
{
    if (c->closed || !m_conns.contains(c->sock))
        return;
    c->closed = true;
    m_conns.remove(c->sock);
    cancelWaiters([c](const Waiter &w) { return w.conn == c; }, {}, false);
    dropSpawnBatches([c](Conn *bc, const QJsonValue &) { return bc == c; });
    dropApprovals([c](Conn *bc, const QJsonValue &) { return bc == c; });
    m_clientApi->dropCalls([c](Conn *bc, const QJsonValue &) { return bc == c; });
    for (auto it = m_modPerms.begin(); it != m_modPerms.end();) {
        if (it.value().first == c)
            it = m_modPerms.erase(it);
        else
            ++it;
    }
    if (c->client == QLatin1String("mod")) {
        if (m_modConns.value(c->agentId) == c)
            m_modConns.remove(c->agentId);
        requeueInflight(c->agentId, c->serial);
    }
    c->sock->deleteLater();
    // Deferred: we may be inside onReadyRead/handleLine for this connection.
    QTimer::singleShot(0, this, [c] { delete c; });
}

void OrchestrationHub::onReadyRead(Conn *c)
{
    if (c->closed)
        return;
    c->buf += c->sock->readAll();
    if (!c->authed && c->buf.size() > kMaxPreAuthBytes) {
        c->sock->disconnectFromServer();
        return;
    }
    // Take all complete lines out at once, then walk them with an offset (removing line by line
    // is quadratic on big chunks). Anything handled re-entrantly only sees what comes after them.
    const qsizetype end = c->buf.lastIndexOf('\n');
    if (end < 0)
        return;
    const QByteArray lines = c->buf.left(end + 1);
    c->buf.remove(0, end + 1);
    for (qsizetype start = 0, nl; (nl = lines.indexOf('\n', start)) >= 0; start = nl + 1) {
        const QByteArrayView line = QByteArrayView(lines).sliced(start, nl - start).trimmed();
        if (line.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line.toByteArray());
        if (doc.isObject())
            handleLine(c, doc.object());
        if (c->closed)
            return; // closed while handling
    }
}

void OrchestrationHub::sendJson(Conn *c, const QJsonObject &obj)
{
    if (!c || c->closed || !m_conns.contains(c->sock))
        return;
    c->sock->write(QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n');
    c->sock->flush();
}

void OrchestrationHub::handleLine(Conn *c, const QJsonObject &msg)
{
    if (!c->authed) {
        if (msg.value(QStringLiteral("type")).toString() != QLatin1String("hello"))
            return;
        const QString agentId = msg.value(QStringLiteral("agentId")).toString();
        Agent *a = m_app->agentById(agentId);
        // The socket names the box: an agent of another box (or of the host) can't speak here, whatever token it shows.
        if (!a || a->box() != c->box
            || !constantTimeEquals(msg.value(QStringLiteral("token")).toString().toUtf8(), tokenFor(agentId).toUtf8())) {
            sendJson(c, {{QStringLiteral("type"), QStringLiteral("response")}, {QStringLiteral("id"), msg.value(QStringLiteral("id"))},
                         {QStringLiteral("ok"), false}, {QStringLiteral("text"), QStringLiteral("unknown agent")}});
            c->sock->disconnectFromServer();
            return;
        }
        c->authed = true;
        c->agentId = agentId;
        c->client = msg.value(QStringLiteral("client")).toString();
        // "btw": a side question run on the session (Agent::btw) only takes its prompt and tools; it is not the agent's
        // connection and nothing it sends is handled (its mod runs no tools).
        const bool btw = c->client == QLatin1String("btw");
        if (c->client == QLatin1String("mod") || btw) {
            if (!btw) {
                m_modConns.insert(agentId, c);
                if (auto *cmdAgent = qobject_cast<CmdAgent *>(a))
                    QTimer::singleShot(0, cmdAgent, [cmdAgent] { cmdAgent->pushPendingToMod(); });
            }
            // Asked again on every Command Code run: the conversation's own prompt and tools, so its cache holds.
            QJsonArray tools;
            for (const auto &v : sessionToolDefs(a)) {
                const QJsonObject d = v.toObject();
                tools << QJsonObject{{QStringLiteral("name"), d.value(QStringLiteral("name"))},
                                     {QStringLiteral("description"), d.value(QStringLiteral("description"))},
                                     {QStringLiteral("input_schema"), d.value(QStringLiteral("schema"))},
                                     {QStringLiteral("readOnly"), d.value(QStringLiteral("readOnly"))}};
            }
            sendJson(c, {{QStringLiteral("type"), QStringLiteral("response")},
                         {QStringLiteral("id"), msg.value(QStringLiteral("id"))},
                         {QStringLiteral("ok"), true},
                         {QStringLiteral("tools"), tools},
                         {QStringLiteral("systemPrompt"), sessionSystemPrompt(a)},
                         {QStringLiteral("permissionMode"), a->permissionMode()}});
        }
        return;
    }
    if (c->client == QLatin1String("mcp"))
        handleMcp(c, msg);
    else if (c->client == QLatin1String("mod"))
        handleMod(c, msg);
}

// ---------------------------------------------------------------------------
// MCP (Claude Code, via orch-bridge)
// ---------------------------------------------------------------------------

void OrchestrationHub::handleMcp(Conn *c, const QJsonObject &msg)
{
    const QString method = msg.value(QStringLiteral("method")).toString();
    const QJsonValue id = msg.value(QStringLiteral("id"));
    const bool isRequest = msg.contains(QStringLiteral("id")) && !method.isEmpty();
    auto reply = [this, c, id](const QJsonObject &result) {
        sendJson(c, {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}});
    };
    auto replyError = [this, c, id](int code, const QString &message) {
        sendJson(c, {{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id},
                     {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), message}}}});
    };

    if (method == QLatin1String("notifications/cancelled")) {
        const QJsonValue rid = msg.value(QStringLiteral("params")).toObject().value(QStringLiteral("requestId"));
        cancelWaiters([c, rid](const Waiter &w) { return w.conn == c && w.requestId == rid; }, {}, false);
        dropSpawnBatches([c, rid](Conn *bc, const QJsonValue &brid) { return bc == c && brid == rid; });
        dropApprovals([c, rid](Conn *bc, const QJsonValue &brid) { return bc == c && brid == rid; });
        m_clientApi->dropCalls([c, rid](Conn *bc, const QJsonValue &brid) { return bc == c && brid == rid; });
        return;
    }
    if (!isRequest)
        return; // other notifications / responses

    Agent *agent = m_app->agentById(c->agentId);
    if (method == QLatin1String("initialize")) {
        const QString pv = msg.value(QStringLiteral("params")).toObject().value(QStringLiteral("protocolVersion")).toString();
        reply({{QStringLiteral("protocolVersion"), pv.isEmpty() ? QStringLiteral("2025-06-18") : pv},
               {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject{}}}},
               {QStringLiteral("serverInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("orchestrator")},
                                                          {QStringLiteral("version"), QStringLiteral("0.1.0")}}},
               {QStringLiteral("instructions"), QStringLiteral("Team tools of the Orchestrator app: talk to other agents and (for orchestrators) manage workers.")}});
        return;
    }
    if (method == QLatin1String("ping")) {
        reply({});
        return;
    }
    if (method == QLatin1String("tools/list")) {
        QJsonArray tools;
        for (const auto &v : agent ? sessionToolDefs(agent) : QJsonArray()) {
            const QJsonObject d = v.toObject();
            QJsonObject t{{QStringLiteral("name"), d.value(QStringLiteral("name"))},
                          {QStringLiteral("description"), d.value(QStringLiteral("description"))},
                          {QStringLiteral("inputSchema"), d.value(QStringLiteral("schema"))}};
            if (d.value(QStringLiteral("readOnly")).toBool())
                t.insert(QStringLiteral("annotations"), QJsonObject{{QStringLiteral("readOnlyHint"), true}});
            if (d.value(QStringLiteral("alwaysLoad")).toBool()) // Claude Code: never deferred behind ToolSearch
                t.insert(QStringLiteral("_meta"), QJsonObject{{QStringLiteral("anthropic/alwaysLoad"), true}});
            tools << t;
        }
        reply({{QStringLiteral("tools"), tools}});
        return;
    }
    if (method == QLatin1String("tools/call")) {
        const QJsonObject params = msg.value(QStringLiteral("params")).toObject();
        if (!agent) {
            replyError(-32000, QStringLiteral("agent not found"));
            return;
        }
        callTool(agent, c, id, params.value(QStringLiteral("name")).toString(), params.value(QStringLiteral("arguments")).toObject(),
                 [reply](bool ok, const QString &text) {
                     reply({{QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                                                               {QStringLiteral("text"), text}}}},
                            {QStringLiteral("isError"), !ok}});
                 });
        return;
    }
    if (method == QLatin1String("resources/list")) {
        reply({{QStringLiteral("resources"), QJsonArray{}}});
        return;
    }
    if (method == QLatin1String("prompts/list")) {
        reply({{QStringLiteral("prompts"), QJsonArray{}}});
        return;
    }
    replyError(-32601, QStringLiteral("Method not found: %1").arg(method));
}

// ---------------------------------------------------------------------------
// Command Code mod
// ---------------------------------------------------------------------------

void OrchestrationHub::handleMod(Conn *c, const QJsonObject &msg)
{
    const QString type = msg.value(QStringLiteral("type")).toString();
    const QJsonValue id = msg.value(QStringLiteral("id"));
    Agent *agent = m_app->agentById(c->agentId);

    if (type == QLatin1String("call")) {
        if (!agent)
            return;
        callTool(agent, c, id, msg.value(QStringLiteral("tool")).toString(), msg.value(QStringLiteral("args")).toObject(),
                 [this, c, id](bool ok, const QString &text) {
                     sendJson(c, {{QStringLiteral("type"), QStringLiteral("response")}, {QStringLiteral("id"), id},
                                  {QStringLiteral("ok"), ok}, {QStringLiteral("text"), text}});
                 });
        return;
    }
    if (type == QLatin1String("cancel")) {
        const QJsonValue callId = msg.value(QStringLiteral("callId"));
        cancelWaiters([c, callId](const Waiter &w) { return w.conn == c && w.requestId == callId; },
                      QStringLiteral("Cancelled"), true);
        dropSpawnBatches([c, callId](Conn *bc, const QJsonValue &brid) { return bc == c && brid == callId; });
        dropApprovals([c, callId](Conn *bc, const QJsonValue &brid) { return bc == c && brid == callId; });
        m_clientApi->dropCalls([c, callId](Conn *bc, const QJsonValue &brid) { return bc == c && brid == callId; });
        return;
    }
    if (type == QLatin1String("permission")) {
        auto *cmdAgent = qobject_cast<CmdAgent *>(agent);
        if (!cmdAgent) {
            sendJson(c, {{QStringLiteral("type"), QStringLiteral("response")}, {QStringLiteral("id"), id}, {QStringLiteral("allow"), false},
                         {QStringLiteral("message"), QStringLiteral("Not a Command Code agent.")}});
            return;
        }
        const QString reqId = QStringLiteral("cp%1").arg(++m_seq);
        m_modPerms.insert(reqId, {c, id});
        cmdAgent->modPermissionRequest(reqId, msg.value(QStringLiteral("tool")).toString(), msg.value(QStringLiteral("input")).toObject());
        return;
    }
    if (type == QLatin1String("queued") || type == QLatin1String("consumed")) {
        if (type == QLatin1String("consumed")) {
            auto &inflight = m_inflight[c->agentId];
            QStringList texts;
            for (const auto &v : msg.value(QStringLiteral("msgIds")).toArray())
                if (inflight.contains(v.toString()))
                    texts << inflight.take(v.toString()).text;
            if (auto *cmdAgent = qobject_cast<CmdAgent *>(agent))
                cmdAgent->markConsumed(texts);
        }
        return;
    }
    if (type == QLatin1String("compacted")) {
        if (auto *cmdAgent = qobject_cast<CmdAgent *>(agent))
            cmdAgent->compactFinished(msg.value(QStringLiteral("ok")).toBool(), msg.value(QStringLiteral("error")).toString());
        return;
    }
    if (type == QLatin1String("unconsumed") || type == QLatin1String("rejected")) {
        // This run is over: stop pushing into it (otherwise requeue -> push -> reject loops).
        if (m_modConns.value(c->agentId) == c)
            m_modConns.remove(c->agentId);
        QStringList texts;
        auto &inflight = m_inflight[c->agentId];
        for (const auto &v : msg.value(QStringLiteral("msgIds")).toArray()) {
            const QString mid = v.toString();
            if (inflight.contains(mid))
                texts << inflight.take(mid).text;
        }
        if (auto *cmdAgent = qobject_cast<CmdAgent *>(agent))
            cmdAgent->requeue(texts);
        return;
    }
}

bool OrchestrationHub::pushToMod(const QString &agentId, const QString &text)
{
    Conn *c = m_modConns.value(agentId);
    if (!c || !m_conns.contains(c->sock))
        return false;
    const QString msgId = QStringLiteral("d%1").arg(++m_seq);
    m_inflight[agentId].insert(msgId, {msgId, text, c->serial});
    sendJson(c, {{QStringLiteral("type"), QStringLiteral("deliver")}, {QStringLiteral("msgId"), msgId}, {QStringLiteral("text"), text}});
    return true;
}

void OrchestrationHub::requeueInflight(const QString &agentId, quint64 serial)
{
    // Only deliveries handed to that run (a newer run may already have its own in flight).
    auto &all = m_inflight[agentId];
    QStringList texts;
    for (auto it = all.begin(); it != all.end();) {
        if (serial == 0 || it->serial == serial) {
            texts << it->text;
            it = all.erase(it);
        } else {
            ++it;
        }
    }
    if (all.isEmpty())
        m_inflight.remove(agentId);
    if (texts.isEmpty())
        return;
    if (auto *cmdAgent = qobject_cast<CmdAgent *>(m_app->agentById(agentId)))
        cmdAgent->requeue(texts);
}

void OrchestrationHub::answerModPermission(const QString &agentId, const QString &requestId, bool allow, const QString &message)
{
    Q_UNUSED(agentId)
    const auto target = m_modPerms.take(requestId);
    if (!target.first)
        return;
    QJsonObject resp{{QStringLiteral("type"), QStringLiteral("response")}, {QStringLiteral("id"), target.second}, {QStringLiteral("allow"), allow}};
    if (!message.isEmpty())
        resp.insert(QStringLiteral("message"), message);
    sendJson(target.first, resp);
}

bool OrchestrationHub::requestModCompact(const QString &agentId)
{
    Conn *c = m_modConns.value(agentId);
    if (!c)
        return false;
    sendJson(c, {{QStringLiteral("type"), QStringLiteral("compact")}});
    return true;
}

void OrchestrationHub::modPermissionModeChanged(const QString &agentId, const QString &mode)
{
    if (Conn *c = m_modConns.value(agentId))
        sendJson(c, {{QStringLiteral("type"), QStringLiteral("mode")}, {QStringLiteral("permissionMode"), mode}});
}

// ---------------------------------------------------------------------------
// Agent lifecycle hooks
// ---------------------------------------------------------------------------

qint64 OrchestrationHub::autoCompactThreshold(const Agent *agent)
{
    constexpr qint64 kTokens = 200000;
    // A model with a smaller window must compact before it fills up.
    return agent->contextWindow() > 0 ? qMin(kTokens, agent->contextWindow() / 10 * 8) : kTokens;
}

void OrchestrationHub::maybeCompactOrchestrator(Agent *agent)
{
    if (agent->role() != QLatin1String("orchestrator") || agent->engine() == QLatin1String("cursor")
        || agent->engine() == QLatin1String("opencode"))
        return;
    if (agent->contextTokens() < autoCompactThreshold(agent))
        return;
    // Compacting only pays off if more work follows. An orchestrator with no worker still running or waiting to start
    // has finished: leave its context alone (sending it a new message offers to compact first).
    bool moreWork = false;
    for (Agent *a : m_app->agents()->agents())
        if (a->parentId() == agent->id() && a->isAlive() && !a->userStopped()
            && (a->isBusy() || a->status() == QLatin1String("queued"))) {
            moreWork = true;
            break;
        }
    if (!moreWork)
        return;
    // The end of a turn is the natural seam: nothing is half-done in this context. Not with news already waiting.
    QTimer::singleShot(0, agent, [guard = QPointer<Agent>(agent)] {
        if (!guard || guard->isBusy() || !guard->isAlive() || guard->userStopped() || guard->queuedCount() > 0
            || guard->contextTokens() < autoCompactThreshold(guard))
            return;
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Context is %1k tokens: compacting it automatically.").arg(guard->contextTokens() / 1000);
        guard->transcript()->append(s);
        guard->compact();
    });
}

void OrchestrationHub::agentTurnFinished(Agent *agent, const QString &finalText)
{
    if (agent) {
        maybeCompactOrchestrator(agent);
        m_clientApi->agentTurnEnded(agent, finalText, agent->limitBlocked() ? QStringLiteral("usageLimit") : QStringLiteral("done"));
    }
    if (!agent || agent->parentId().isEmpty() || !m_app->agentById(agent->parentId()))
        return;
    if (agent->role() == QLatin1String("goal-worker"))
        return; // the goal sends its lead one combined report per block (and forwards later turns itself)
    if (agent->role() == QLatin1String("worker") && agent->limitBlocked()) {
        tellParentAboutUsageLimit(agent, finalText);
        return;
    }
    QString text = finalText.trimmed();
    if (text.isEmpty()) {
        // e.g. a /compact turn — nothing to report
        for (auto it = agent->transcript()->items().crbegin(); it != agent->transcript()->items().crend(); ++it)
            if (it->kind == QLatin1String("user")) {
                if (it->text.startsWith(QLatin1Char('/')))
                    return;
                break;
            }
        text = QStringLiteral("(finished its turn without a text reply)");
    }
    post(agent->id(), agent->parentId(), text, QStringLiteral("event"));
}

QStringList OrchestrationHub::inflightTexts(const QString &agentId) const
{
    QStringList out;
    for (const Inflight &f : m_inflight.value(agentId))
        out << f.text;
    return out;
}

void OrchestrationHub::agentStopped(Agent *agent, bool tellClients)
{
    // The app is quitting: agents stop because of that, not because they're done — tell nobody.
    if (!agent || m_app->isShuttingDown())
        return;
    // Anyone blocked in ask() on this agent gets an answer instead of waiting forever.
    const QString id = agent->id();
    QList<Waiter> hit;
    for (const Waiter &w : std::as_const(m_waiters)) {
        if (!w.questionId.isEmpty()) {
            CommsMessage *q = m_app->comms()->find(w.questionId);
            if (q && q->toId == id)
                hit << w;
        } else if (w.isWait && (w.watch.isEmpty() || w.watch.contains(id))) {
            hit << w;
        }
    }
    for (const Waiter &w : hit) {
        m_waiters.removeIf([&](const Waiter &x) { return x.id == w.id; });
        w.done(true, w.isWait ? QStringLiteral("%1 stopped (status: %2).").arg(describeAgent(agent), agent->status())
                              : QStringLiteral("%1 stopped before answering.").arg(agent->name()));
    }
    // Drop waiters owned by the stopped agent itself.
    cancelWaiters([id](const Waiter &w) { return w.callerId == id; }, {}, false);
    if (tellClients)
        m_clientApi->agentTurnEnded(agent, agent->lastAssistantText(), QStringLiteral("stopped"));
}

void OrchestrationHub::agentRunEnded(CmdAgent *agent)
{
    if (!agent)
        return;
    // No more pushes into this run. Give the mod's last consumed/unconsumed
    // notes a moment to arrive before re-queuing what it never saw.
    Conn *c = m_modConns.take(agent->id());
    const quint64 serial = c ? c->serial : quint64(0);
    if (serial)
        QTimer::singleShot(400, this, [this, id = agent->id(), serial] { requeueInflight(id, serial); });
    cancelWaiters([id = agent->id()](const Waiter &w) { return w.callerId == id; }, {}, false);
}

void OrchestrationHub::agentRemoved(Agent *agent)
{
    m_clientApi->agentRemoved(agent);
    agentStopped(agent, false); // its clients hear "removed" instead
    m_inflight.remove(agent->id());
    resetSessionPrefix(agent);
}

// ---------------------------------------------------------------------------
// Messaging
// ---------------------------------------------------------------------------

QString OrchestrationHub::nameOf(const QString &id) const
{
    if (id == QLatin1String("user"))
        return QStringLiteral("user");
    if (Agent *a = m_app->agentById(id))
        return a->name();
    return id;
}

QString OrchestrationHub::envelope(const QString &fromId, const QString &text, const QString &kind, const QString &msgId) const
{
    const QString fromName = nameOf(fromId);
    QString body = text.trimmed();
    QString hint;
    if (kind == QLatin1String("question"))
        hint = QStringLiteral("\n\n(%1 is blocked waiting for your answer — reply with the `reply` tool, message_id \"%2\".)").arg(fromName, msgId);
    else if (kind == QLatin1String("task"))
        hint = QStringLiteral("\n\n(Task from %1. Done: short report, no preamble — forwarded to %1 automatically.)").arg(fromName);
    else if (kind == QLatin1String("limit"))
        hint = QStringLiteral("\n\n(Usage limit — the task is unfinished. You decide: merge, hand it to a different model, or tell this worker to continue.)");
    else if (kind == QLatin1String("event"))
        body = QStringLiteral("%1 finished its turn. Its final report:\n\n%2").arg(fromName, body);
    return QStringLiteral("<side-channel from=\"%1\" from_id=\"%2\" kind=\"%3\" msg_id=\"%4\">\n%5%6\n</side-channel>")
        .arg(escapeAttr(fromName), fromId, kind == QLatin1String("event") ? QStringLiteral("turn_finished") : kind, msgId, body, hint);
}

QString OrchestrationHub::post(QString fromId, QString toId, QString text, QString kind, QString replyTo)
{
    Agent *from = fromId == QLatin1String("user") ? nullptr : m_app->agentById(fromId);
    Agent *to = toId == QLatin1String("user") ? nullptr : m_app->agentById(toId);
    if (toId != QLatin1String("user") && !to)
        return {};

    CommsMessage m;
    m.fromId = fromId;
    m.fromName = nameOf(fromId);
    m.toId = toId;
    m.toName = nameOf(toId);
    m.text = text;
    m.kind = kind;
    m.replyTo = replyTo;
    m.state = kind == QLatin1String("question") ? QStringLiteral("pending") : QStringLiteral("delivered");
    const QString msgId = m_app->comms()->append(m);
    if (!replyTo.isEmpty())
        m_app->comms()->setState(replyTo, QStringLiteral("answered"));

    // Mirror into transcripts.
    auto busItem = [&](const QString &direction) {
        TranscriptItem it;
        it.kind = QStringLiteral("bus");
        it.fromName = m.fromName;
        it.toName = m.toName;
        it.direction = direction;
        it.text = text;
        it.meta[QStringLiteral("msgKind")] = kind;
        it.meta[QStringLiteral("msgId")] = msgId;
        it.meta[QStringLiteral("fromId")] = fromId;
        it.meta[QStringLiteral("toId")] = toId;
        if (!replyTo.isEmpty())
            it.meta[QStringLiteral("replyTo")] = replyTo;
        return it;
    };
    if (from && kind != QLatin1String("event") && kind != QLatin1String("limit"))
        from->transcript()->append(busItem(QStringLiteral("out")));
    if (to) {
        to->transcript()->append(busItem(QStringLiteral("in")));
        to->bumpUnread();
    }

    if (!to) {
        // To the human.
        emit m_app->notify(kind == QLatin1String("question") ? QStringLiteral("%1 asks you").arg(m.fromName)
                                                              : QStringLiteral("Message from %1").arg(m.fromName),
                           AgentUtil::truncate(text, 240), fromId,
                           kind == QLatin1String("question") ? QStringLiteral("attention") : QStringLiteral("info"));
        routeToWaiter(toId, fromId, text, kind, msgId, replyTo);
        return msgId;
    }

    if (routeToWaiter(toId, fromId, text, kind, msgId, replyTo))
        return msgId;

    // Push it into the recipient's session right away (held if the user stopped it).
    if (!to->pushMessage(envelope(fromId, text, kind, msgId)))
        m_app->comms()->setState(msgId, QStringLiteral("queued"));
    return msgId;
}

bool OrchestrationHub::routeToWaiter(const QString &toId, const QString &fromId, const QString &text, const QString &kind,
                                     const QString &msgId, const QString &replyTo)
{
    for (int i = 0; i < m_waiters.size(); ++i) {
        const Waiter &w = m_waiters.at(i);
        if (w.callerId != toId)
            continue;
        if (!w.questionId.isEmpty()) {
            if (replyTo != w.questionId)
                continue;
            Waiter hit = m_waiters.takeAt(i);
            hit.done(true, QStringLiteral("Reply from %1 (msg_id %2):\n\n%3").arg(nameOf(fromId), msgId, text));
            return true;
        }
        if (w.isWait && (w.watch.isEmpty() || w.watch.contains(fromId) || fromId == QLatin1String("user"))) {
            Waiter hit = m_waiters.takeAt(i);
            QString head;
            if (kind == QLatin1String("event"))
                head = QStringLiteral("%1 finished its turn. Final report:").arg(nameOf(fromId));
            else if (kind == QLatin1String("limit"))
                head = QStringLiteral("%1 stopped on a usage limit. The task is unfinished:").arg(nameOf(fromId));
            else if (kind == QLatin1String("question"))
                head = QStringLiteral("%1 asks (msg_id %2 — answer with the reply tool):").arg(nameOf(fromId), msgId);
            else
                head = QStringLiteral("Message from %1 (msg_id %2):").arg(nameOf(fromId), msgId);
            hit.done(true, head + QStringLiteral("\n\n") + text);
            return true;
        }
    }
    return false;
}

void OrchestrationHub::cancelWaiters(std::function<bool(const Waiter &)> pred, const QString &reason, bool respond)
{
    QList<Waiter> hit;
    for (int i = int(m_waiters.size()) - 1; i >= 0; --i)
        if (pred(m_waiters.at(i)))
            hit << m_waiters.takeAt(i);
    if (respond)
        for (const Waiter &w : hit)
            w.done(false, reason);
}

void OrchestrationHub::checkDeadlines()
{
    if (m_waiters.isEmpty())
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<Waiter> expired;
    for (int i = int(m_waiters.size()) - 1; i >= 0; --i)
        if (m_waiters.at(i).deadline > 0 && m_waiters.at(i).deadline <= now)
            expired << m_waiters.takeAt(i);
    for (const Waiter &w : expired) {
        if (w.isWait) {
            QStringList busy;
            for (const QString &id : w.watch)
                if (Agent *a = m_app->agentById(id))
                    busy << describeAgent(a);
            w.done(true, QStringLiteral("Timed out with no new messages. Current state:\n") + busy.join(QLatin1Char('\n')));
        } else {
            w.done(true, QStringLiteral("No reply yet (timed out). The question stays open: a later reply will be pushed to you as a side-channel message."));
        }
    }
}

// ---------------------------------------------------------------------------
// Tools
// ---------------------------------------------------------------------------

static QString engineName(const QString &engine)
{
    if (engine == QLatin1String("cmd"))
        return QStringLiteral("Command Code");
    if (engine == QLatin1String("cursor"))
        return QStringLiteral("Cursor Agent");
    if (engine == QLatin1String("codex"))
        return QStringLiteral("Codex");
    if (engine == QLatin1String("opencode"))
        return QStringLiteral("OpenCode");
    if (engine == QLatin1String("ollama"))
        return QStringLiteral("Ollama");
    return QStringLiteral("Claude Code");
}

static int permRank(const QString &engine, const QString &mode)
{
    // auto approves more than acceptEdits (commands too) but still blocks risky actions
    static const QStringList claude = {QStringLiteral("plan"), QStringLiteral("default"), QStringLiteral("acceptEdits"), QStringLiteral("auto"),
                                       QStringLiteral("bypassPermissions")};
    static const QStringList cmd = {QStringLiteral("plan"), QStringLiteral("ask"), QStringLiteral("accept-edits"), QStringLiteral("yolo")};
    static const QStringList cursor = {QStringLiteral("plan"), QStringLiteral("allowlist"), QStringLiteral("auto-review"), QStringLiteral("force")};
    static const QStringList codex = {QStringLiteral("plan"), QStringLiteral("untrusted"), QStringLiteral("on-failure"), QStringLiteral("on-request"),
                                      QStringLiteral("bypass")};
    static const QStringList opencode = {QStringLiteral("plan"), QStringLiteral("allow")};
    return int((engine == QLatin1String("cmd") ? cmd : engine == QLatin1String("cursor") ? cursor : engine == QLatin1String("codex") ? codex
                  : engine == QLatin1String("opencode") ? opencode : claude).indexOf(mode));
}

// Requested mode if it is valid and no more permissive than `ceiling`, else the ceiling.
static QString capPermissionMode(const QString &engine, const QString &requested, const QString &ceiling)
{
    const int r = permRank(engine, requested);
    return (r >= 0 && r <= permRank(engine, ceiling)) ? requested : ceiling;
}

// Human-readable summary of an orchestrator's worker whitelist ("" = unrestricted).
static QString policyText(const QVariantMap &policy)
{
    if (policy.isEmpty())
        return {};
    QStringList parts;
    for (auto it = policy.begin(); it != policy.end(); ++it) {
        const QString label = QStringLiteral("%1 (\"%2\")").arg(engineName(it.key()), it.key());
        const QStringList models = it.value().toStringList();
        parts << (models.isEmpty() ? QStringLiteral("%1 with any model").arg(label)
                                   : QStringLiteral("%1 with model %2").arg(label, models.join(QStringLiteral(" | "))));
    }
    return parts.join(QStringLiteral("; "));
}

QJsonArray OrchestrationHub::roleToolDefs(const Agent *agent) const
{
    QJsonArray tools;
    if (!agent)
        return tools;
    const bool orch = agent->role() == QLatin1String("orchestrator");
    const bool worker = agent->role() == QLatin1String("worker");
    const bool helper = agent->role() == QLatin1String("helper");
    // A parallel goal's lead and its workers are a team too (the goal starts the workers, one per todo).
    const bool goalLead = agent->role() == QLatin1String("goal") && m_app->goals()->isParallel(agent);
    const bool goalWorker = agent->role() == QLatin1String("goal-worker");
    if (agent->role() == QLatin1String("expert-builder") || helper) {
        QJsonObject skillItem = schema({{QStringLiteral("name"), prop(QStringLiteral("string"), QStringLiteral("kebab-case skill name, e.g. \"blender-low-poly\"."))},
                                        {QStringLiteral("description"), prop(QStringLiteral("string"), QStringLiteral("What the skill does AND when to use it (the agent decides from this)."))},
                                        {QStringLiteral("body"), prop(QStringLiteral("string"), QStringLiteral("Markdown body of SKILL.md (no frontmatter): procedures, commands, conventions, checklists, pitfalls."))}},
                                       {QStringLiteral("name"), QStringLiteral("description"), QStringLiteral("body")});
        tools << toolDef(QStringLiteral("save_expert"),
                         QStringLiteral("Save the expert (preprompt + skills + defaults) to the user's library. Pass id to update an existing expert; "
                                        "skills replaces the expert's whole skill set."),
                         schema({{QStringLiteral("name"), prop(QStringLiteral("string"), QStringLiteral("Short name, e.g. \"3D Model Builder\"."))},
                                 {QStringLiteral("description"), prop(QStringLiteral("string"), QStringLiteral("One sentence: what this expert is for."))},
                                 {QStringLiteral("isolation"), prop(QStringLiteral("string"), QStringLiteral("\"worktree\" to give each run its own git worktree, else empty."))},
                                 {QStringLiteral("prompt"), prop(QStringLiteral("string"), QStringLiteral("The preprompt (markdown) appended to the agent's system prompt."))},
                                 {QStringLiteral("skills"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), skillItem}}},
                                 {QStringLiteral("id"), prop(QStringLiteral("string"), QStringLiteral("Existing expert id to update (optional)."))}},
                                {QStringLiteral("name"), QStringLiteral("prompt")}),
                         true);
        tools << toolDef(QStringLiteral("list_experts"), QStringLiteral("List the experts in the user's library."), schema({}), true);
        tools << toolDef(QStringLiteral("get_expert"), QStringLiteral("Show an expert's full preprompt and skills."),
                         schema({{QStringLiteral("id"), prop(QStringLiteral("string"), QStringLiteral("Expert id."))}}, {QStringLiteral("id")}), true);
        if (!helper)
            return tools;
    }
    if (agent->role() == QLatin1String("backlog-planner")) {
        QJsonObject item = schema({{QStringLiteral("title"), prop(QStringLiteral("string"), QStringLiteral("Short, specific title."))},
                                   {QStringLiteral("details"), prop(QStringLiteral("string"), QStringLiteral("What to do, where, and the acceptance criteria."))}},
                                  {QStringLiteral("title")});
        tools << toolDef(QStringLiteral("add_backlog_items"), QStringLiteral("Add items to the backlog you are planning (they wait as proposals until the user approves them)."),
                         schema({{QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), item}}}},
                                {QStringLiteral("items")}),
                         true);
        tools << toolDef(QStringLiteral("list_backlog_items"), QStringLiteral("List the backlog's current items and their status."), schema({}), true);
        return tools;
    }
    if (agent->role() == QLatin1String("workflow-builder") || helper) {
        tools << toolDef(QStringLiteral("save_workflow"),
                         QStringLiteral("Save the workflow to the user's workflow library (shown in the app's Workflows page). Pass id to update an existing workflow."),
                         schema({{QStringLiteral("name"), prop(QStringLiteral("string"), QStringLiteral("Short name, e.g. \"Worktree per feature, PR-style review\"."))},
                                 {QStringLiteral("description"), prop(QStringLiteral("string"), QStringLiteral("One sentence summary."))},
                                 {QStringLiteral("body"), prop(QStringLiteral("string"), QStringLiteral("The workflow instructions as markdown."))},
                                 {QStringLiteral("id"), prop(QStringLiteral("string"), QStringLiteral("Existing workflow id to update (optional)."))}},
                                {QStringLiteral("name"), QStringLiteral("body")}),
                         true);
        tools << toolDef(QStringLiteral("list_workflows"), QStringLiteral("List the workflows in the user's library (id, name, description)."),
                         schema({}), true);
        if (!helper)
            return tools;
    }
    if (agent->role() == QLatin1String("goal")) {
        QJsonObject strList{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}};
        const bool parallel = m_app->goals()->isParallel(agent);
        tools << toolDef(QStringLiteral("goal_status"), QStringLiteral("Show the goal, its status and the todo list."), schema({}), true);
        if (parallel) {
            const QJsonObject todo = schema({{QStringLiteral("text"), prop(QStringLiteral("string"), QStringLiteral("What to do + acceptance criteria."))},
                                             {QStringLiteral("block"), prop(QStringLiteral("integer"), QStringLiteral("1, 2, 3…: same block = runs in parallel; each block waits for all earlier blocks."))},
                                             {QStringLiteral("brief"), prop(QStringLiteral("string"), QStringLiteral("Everything the worker needs so it doesn't have to search: files/functions to change, interfaces, snippets, conventions, how to verify."))},
                                             {QStringLiteral("files"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                                                                                {QStringLiteral("description"), QStringLiteral("Paths (relative to the project) whose current contents are attached to the worker's prompt.")}}}},
                                            {QStringLiteral("text"), QStringLiteral("block"), QStringLiteral("brief")});
            const QJsonObject todoList{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), todo}};
            tools << toolDef(QStringLiteral("goal_set_todos"), QStringLiteral("Set (or re-plan) the todos, in blocks. Done and running todos are kept; open ones are replaced. "
                                                                              "Each todo runs in a fresh worker agent; todos in the same block run at the same time."),
                             schema({{QStringLiteral("todos"), todoList}}, {QStringLiteral("todos")}), true);
            tools << toolDef(QStringLiteral("goal_add_todos"), QStringLiteral("Append todos (with block, brief, files)."),
                             schema({{QStringLiteral("todos"), todoList}}, {QStringLiteral("todos")}), true);
            tools << toolDef(QStringLiteral("goal_update_todo"), QStringLiteral("Change an open todo (text, brief, block, files) or its status (pending|done|dropped). Running todos can't be changed."),
                             schema({{QStringLiteral("id"), prop(QStringLiteral("string"), QStringLiteral("Todo id from goal_status."))},
                                     {QStringLiteral("status"), prop(QStringLiteral("string"), QStringLiteral("pending|done|dropped (optional)"))},
                                     {QStringLiteral("text"), prop(QStringLiteral("string"), QStringLiteral("New text (optional)."))},
                                     {QStringLiteral("brief"), prop(QStringLiteral("string"), QStringLiteral("New brief (optional)."))},
                                     {QStringLiteral("block"), prop(QStringLiteral("integer"), QStringLiteral("Move to another block (optional)."))},
                                     {QStringLiteral("files"), strList},
                                     {QStringLiteral("note"), prop(QStringLiteral("string"), QStringLiteral("Why (optional)."))}},
                                    {QStringLiteral("id")}),
                             true);
            tools << toolDef(QStringLiteral("goal_set_context"), QStringLiteral("Shared context for every worker (architecture, conventions, commands, shared interfaces) "
                                                                                "plus shared files. Sent identically to each worker, so it's prompt-cached once."),
                             schema({{QStringLiteral("context"), prop(QStringLiteral("string"), QStringLiteral("Markdown."))}, {QStringLiteral("files"), strList}},
                                    {QStringLiteral("context")}),
                             true);
            tools << toolDef(QStringLiteral("goal_retry_todo"), QStringLiteral("Run a failed (or done) todo again in a fresh worker, optionally with a better brief."),
                             schema({{QStringLiteral("id"), prop(QStringLiteral("string"), QStringLiteral("Todo id."))},
                                     {QStringLiteral("brief"), prop(QStringLiteral("string"), QStringLiteral("New brief (optional)."))}},
                                    {QStringLiteral("id")}),
                             true);
        } else {
        tools << toolDef(QStringLiteral("goal_set_todos"), QStringLiteral("Set (or re-plan) the goal's todo list. Done todos are kept; open ones are replaced."),
                         schema({{QStringLiteral("todos"), strList}}, {QStringLiteral("todos")}), true);
        tools << toolDef(QStringLiteral("goal_add_todos"), QStringLiteral("Append newly discovered todos."),
                         schema({{QStringLiteral("todos"), strList}}, {QStringLiteral("todos")}), true);
        tools << toolDef(QStringLiteral("goal_update_todo"), QStringLiteral("Update a todo's status (pending|in_progress|done|dropped) with an optional short note."),
                         schema({{QStringLiteral("id"), prop(QStringLiteral("string"), QStringLiteral("Todo id from goal_status."))},
                                 {QStringLiteral("status"), prop(QStringLiteral("string"), QStringLiteral("pending|in_progress|done|dropped"))},
                                 {QStringLiteral("note"), prop(QStringLiteral("string"), QStringLiteral("What you did / why (optional)."))}},
                                {QStringLiteral("id"), QStringLiteral("status")}),
                         true);
        }
        tools << toolDef(QStringLiteral("goal_pause"), QStringLiteral("Pause the automatic continuation because you need the user (say why)."),
                         schema({{QStringLiteral("reason"), prop(QStringLiteral("string"), QStringLiteral("What you need from the user."))}}, {QStringLiteral("reason")}), true);
        tools << toolDef(QStringLiteral("goal_complete"), QStringLiteral("Mark the whole goal as achieved and verified."),
                         schema({{QStringLiteral("summary"), prop(QStringLiteral("string"), QStringLiteral("What was achieved and how it was verified."))}}, {QStringLiteral("summary")}), true);
        if (!goalLead)
            return tools; // (a goal without workers has no team)
    }
    if (helper) {
        auto str = [](const QString &d) { return prop(QStringLiteral("string"), d); };
        QJsonObject sub = schema({{QStringLiteral("name"), str(QStringLiteral("e.g. \"backend\", \"ios\"."))},
                                  {QStringLiteral("path"), str(QStringLiteral("Absolute directory."))},
                                  {QStringLiteral("platform"), str(QStringLiteral("web|backend|ios|android|desktop|library|other"))},
                                  {QStringLiteral("description"), str(QStringLiteral("Optional."))}},
                                 {QStringLiteral("name"), QStringLiteral("path")});
        tools << toolDef(QStringLiteral("list_projects"), QStringLiteral("List the user's projects (path, branch, agent counts, whether it has project context)."), schema({}), true);
        tools << toolDef(QStringLiteral("get_project_context"), QStringLiteral("Read a project's shared context notes."),
                         schema({{QStringLiteral("project"), str(QStringLiteral("Project path."))}}, {QStringLiteral("project")}), true);
        tools << toolDef(QStringLiteral("set_project_context"), QStringLiteral("Replace a project's shared context notes (markdown injected into every agent in that project)."),
                         schema({{QStringLiteral("project"), str(QStringLiteral("Project path."))}, {QStringLiteral("markdown"), str(QStringLiteral("The full new context."))}},
                                {QStringLiteral("project"), QStringLiteral("markdown")}), true);
        tools << toolDef(QStringLiteral("list_products"), QStringLiteral("List products and their subprojects."), schema({}), true);
        tools << toolDef(QStringLiteral("save_product"), QStringLiteral("Create or update a product (a group of related subprojects, e.g. website/backend/iOS/Android)."),
                         schema({{QStringLiteral("id"), str(QStringLiteral("Existing product id to update (optional)."))},
                                 {QStringLiteral("name"), str(QStringLiteral("Product name."))},
                                 {QStringLiteral("description"), str(QStringLiteral("Optional."))},
                                 {QStringLiteral("dispatch_engine"), str(QStringLiteral("Default engine for smart-dispatch ports: claude|cmd|cursor|codex (optional)."))},
                                 {QStringLiteral("dispatch_model"), str(QStringLiteral("Default model for ports (optional)."))},
                                 {QStringLiteral("subprojects"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), sub}}}},
                                {QStringLiteral("name"), QStringLiteral("subprojects")}),
                         true);
        tools << toolDef(QStringLiteral("create_backlog"), QStringLiteral("Create a backlog (work queue) in a project, worked through by an expert."),
                         schema({{QStringLiteral("name"), str(QStringLiteral("Backlog name, e.g. \"3D models\"."))},
                                 {QStringLiteral("description"), str(QStringLiteral("What belongs in it."))},
                                 {QStringLiteral("project"), str(QStringLiteral("Project path."))},
                                 {QStringLiteral("expert"), str(QStringLiteral("Expert id or name that works through it."))},
                                 {QStringLiteral("mode"), str(QStringLiteral("fresh (new agent per item, default) | single (one long-lived agent)."))},
                                 {QStringLiteral("concurrency"), prop(QStringLiteral("number"), QStringLiteral("Items worked in parallel (fresh mode), default 1."))},
                                 {QStringLiteral("engine"), str(QStringLiteral("claude (default) | cmd | cursor | codex: the engine the items run on."))},
                                 {QStringLiteral("model"), str(QStringLiteral("Model for the items (empty = the engine's default)."))}},
                                {QStringLiteral("name"), QStringLiteral("project")}),
                         true);
        tools << toolDef(QStringLiteral("list_models"), QStringLiteral("List models per engine with their tier and whether they are favourites."), schema({}), true);
        tools << toolDef(QStringLiteral("set_model_tier"), QStringLiteral("Set a model's quality tier: god|great|medium|ok|bad, or \"\" to unrate."),
                         schema({{QStringLiteral("engine"), str(QStringLiteral("claude|cmd|cursor|codex|ollama"))}, {QStringLiteral("model"), str(QStringLiteral("Model id/alias."))},
                                 {QStringLiteral("tier"), str(QStringLiteral("god|great|medium|ok|bad|\"\""))}},
                                {QStringLiteral("engine"), QStringLiteral("model"), QStringLiteral("tier")}),
                         true);
        tools << toolDef(QStringLiteral("set_favourite_models"), QStringLiteral("Replace an engine's favourite models list (order = preference)."),
                         schema({{QStringLiteral("engine"), str(QStringLiteral("claude|cmd|cursor|codex|ollama"))},
                                 {QStringLiteral("models"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}}}},
                                {QStringLiteral("engine"), QStringLiteral("models")}),
                         true);
        tools << toolDef(QStringLiteral("list_all_agents"), QStringLiteral("Overview of every agent in the app: id, name, role, engine/model, status, project, title."), schema({}), true);
        tools << toolDef(QStringLiteral("start_agent"),
                         QStringLiteral("Propose starting an agent (standalone or orchestrator) for the user. It waits for the user's approval in the app; "
                                        "only use it when the user asked for an agent to be started."),
                         schema({{QStringLiteral("engine"), str(QStringLiteral("claude|cmd|cursor|codex"))},
                                 {QStringLiteral("model"), str(QStringLiteral("Optional model."))},
                                 {QStringLiteral("role"), str(QStringLiteral("standalone (default) | orchestrator"))},
                                 {QStringLiteral("name"), str(QStringLiteral("Short name."))},
                                 {QStringLiteral("cwd"), str(QStringLiteral("Working directory (absolute)."))},
                                 {QStringLiteral("prompt"), str(QStringLiteral("The first message / task."))},
                                 {QStringLiteral("workflow_id"), str(QStringLiteral("Workflow for an orchestrator (optional)."))},
                                 {QStringLiteral("expert_id"), str(QStringLiteral("Run as this expert (optional)."))},
                                 {QStringLiteral("model_reason"), str(QStringLiteral("Why this engine/model (shown to the user)."))}},
                                {QStringLiteral("engine"), QStringLiteral("cwd"), QStringLiteral("prompt")}),
                         false);
        return tools;
    }
    if (!orch && !worker && !goalLead && !goalWorker)
        return tools;

    if (orch) {
        const QVariantMap policy = agent->workerPolicy();
        QString spawnDesc = QStringLiteral("Start a new worker agent (a separate Claude Code, Command Code, Cursor Agent or Codex session) on a task. "
                                           "The worker cannot see your conversation, so the task must be self-contained: goal, relevant files, "
                                           "constraints, and definition of done. Returns immediately with the worker's id; its messages and its "
                                           "final report are pushed to you automatically.");
        // The model menu and the allowed workers are in the system prompt ("# Worker models", "# Allowed workers"); not
        // repeated here, where they would be sent (and cached) twice on every request.
        if (!policy.isEmpty())
            spawnDesc += QStringLiteral(" Only the workers listed under \"Allowed workers\" in your instructions are allowed.");
        if (!workerMenuText(const_cast<Agent *>(agent)).isEmpty())
            spawnDesc += QStringLiteral(" Pick engine, model and effort from the worker models list in your instructions: the cheapest tier that will "
                                        "reliably do the job.");
        if (agent->confirmSpawns())
            spawnDesc += QStringLiteral("\n\nThe user reviews each proposed worker (task + model) before it starts and may change the model or effort, or "
                                        "decline it; the call returns once they decide. To propose several workers, use spawn_agents (one review for the whole team).");
        tools << toolDef(QStringLiteral("spawn_agent"),
                         spawnDesc,
                         schema({{QStringLiteral("engine"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                                        {QStringLiteral("enum"), QJsonArray{QStringLiteral("claude"), QStringLiteral("cmd"), QStringLiteral("cursor"), QStringLiteral("codex"), QStringLiteral("opencode"), QStringLiteral("ollama")}},
                                                                        {QStringLiteral("description"), QStringLiteral("\"claude\" = Claude Code (strong reasoning), \"cmd\" = Command Code (open models, cheaper; good for well-specified tasks), "
                                                                                                                       "\"cursor\" = Cursor Agent (Cursor's models; no team tools, so it can't ask or message you mid-task — only its end-of-turn report reaches you, and messages you send it wait for its next turn), "
                                                                                                                       "\"codex\" = Codex (OpenAI; team tools via the orchestrator MCP server, same as Claude Code), "
                                                                                                                       "\"opencode\" = OpenCode (a wide catalogue including free models; team tools via the orchestrator MCP server, but messages reach it only at the start of its next turn), "
                                                                                                                       "\"ollama\" = Claude Code on a local Ollama model (free, private; weaker than hosted models).")}}},
                                 {QStringLiteral("task"), prop(QStringLiteral("string"), QStringLiteral("Self-contained task, brief: goal, files, constraints, done. No preamble or niceties."))},
                                 {QStringLiteral("name"), prop(QStringLiteral("string"), QStringLiteral("Short name for the worker, e.g. \"backend\" or \"tests\"."))},
                                 {QStringLiteral("cwd"), prop(QStringLiteral("string"), QStringLiteral("Working directory (absolute, or relative to yours). Defaults to your working directory."))},
                                 {QStringLiteral("model"), prop(QStringLiteral("string"), QStringLiteral("Optional model, e.g. \"sonnet\"/\"opus\" for claude, \"deepseek/deepseek-v4-pro\" for cmd, \"composer-2.5\" for cursor, \"gpt-5.4\" for codex, \"opencode/deepseek-v4.1-flash-free\" for opencode or a pulled model such as \"qwen3-coder:30b\" for ollama."))},
                                 {QStringLiteral("permission_mode"), prop(QStringLiteral("string"), QStringLiteral("Optional. claude: default|acceptEdits|auto|plan|bypassPermissions (auto: Claude's classifier approves safe actions; not on Haiku); cmd: ask|accept-edits|plan|yolo; cursor: allowlist|auto-review|plan|force (allowlist: edits, only allow-listed shell commands); codex: untrusted|on-failure|on-request|plan|bypass (untrusted asks first; on-failure edits freely and asks before commands; on-request asks only when unsure; bypass never asks); opencode: allow|plan. Defaults to your own mode (carried over to the worker's engine); a worker never gets more autonomy than you have."))},
                                 {QStringLiteral("effort"), prop(QStringLiteral("string"), QStringLiteral("Optional reasoning effort: low|medium|high|xhigh|max — only levels the chosen model supports (see the model list); others are clamped."))},
                                 {QStringLiteral("model_reason"), prop(QStringLiteral("string"), QStringLiteral("One short sentence on why this model/tier fits the job (shown to the user)."))},
                                 {QStringLiteral("isolation"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                                           {QStringLiteral("enum"), QJsonArray{QStringLiteral("none"), QStringLiteral("worktree")}},
                                                                           {QStringLiteral("description"), QStringLiteral("\"worktree\" = the worker gets its own git worktree on a new branch orch/<name>-…, so parallel workers never touch the same checkout. You merge the branch when it's done. Requires cwd inside a git repo.")}}}},
                                {QStringLiteral("engine"), QStringLiteral("task")}),
                         false);
        if (m_app->claudeAccounts()->hasExtra()) {
            // Several Claude accounts (Settings → Logins): which one a Claude worker runs on.
            QJsonObject s = tools.last().toObject().value(QStringLiteral("schema")).toObject();
            QJsonObject props = s.value(QStringLiteral("properties")).toObject();
            props.insert(QStringLiteral("account"),
                         prop(QStringLiteral("string"),
                              QStringLiteral("Claude workers only: the Claude account it runs on, by name (usage_status lists them with their usage). "
                                             "It stays on that account even when it is limited. \"auto\" = the account with the most usage that would "
                                             "otherwise go unused, moving on when it is limited. Default: the account you are kept on, if the user "
                                             "chose one for you, else auto.")));
            s.insert(QStringLiteral("properties"), props);
            QJsonObject def = tools.last().toObject();
            def.insert(QStringLiteral("schema"), s);
            tools.last() = def;
        }
        {
            // spawn_agents: same worker spec, as an array.
            const QJsonObject single = tools.last().toObject().value(QStringLiteral("schema")).toObject();
            QJsonObject workers{{QStringLiteral("type"), QStringLiteral("array")},
                                {QStringLiteral("description"), QStringLiteral("One entry per worker, same fields as spawn_agent.")},
                                {QStringLiteral("items"), single}};
            tools << toolDef(QStringLiteral("spawn_agents"),
                             QStringLiteral("Start several workers at once (same fields per worker as spawn_agent). Prefer this when you split work "
                                            "into a team: the user reviews and approves the whole team in one go."),
                             schema({{QStringLiteral("workers"), workers}}, {QStringLiteral("workers")}), false);
        }
        tools << toolDef(QStringLiteral("wait_for_agents"),
                         QStringLiteral("Block until one of the given workers sends you a message, asks a question, or finishes its turn. "
                                        "Returns immediately if none of them is currently busy. You don't have to call this — "
                                        "you can also just end your turn and you will be woken when there is news."),
                         schema({{QStringLiteral("agent_ids"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                                                                           {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                                                                           {QStringLiteral("description"), QStringLiteral("Worker ids or names. Defaults to all your workers.")}}},
                                 {QStringLiteral("timeout_seconds"), prop(QStringLiteral("number"), QStringLiteral("Give up after this long (default 1800)."))}}),
                         true);
    }
    if (orch || goalLead) {
        tools << toolDef(QStringLiteral("get_agent_output"),
                         QStringLiteral("Inspect a worker: status, its latest reply, recent tool calls and open questions."),
                         schema({{QStringLiteral("agent_id"), prop(QStringLiteral("string"), QStringLiteral("Worker id or name."))},
                                 {QStringLiteral("max_chars"), prop(QStringLiteral("number"), QStringLiteral("Truncate the output (default 8000)."))}},
                                {QStringLiteral("agent_id")}),
                         true);
        tools << toolDef(QStringLiteral("stop_agent"),
                         orch ? QStringLiteral("Stop one of your workers' processes (its session is kept and can be resumed by the user).")
                              : QStringLiteral("Stop one of your workers (its session is kept). A todo it is doing is marked failed, so you can retry "
                                               "it with a better brief or drop it."),
                         schema({{QStringLiteral("agent_id"), prop(QStringLiteral("string"), QStringLiteral("Worker id or name."))}},
                                {QStringLiteral("agent_id")}),
                         false);
    }
    if (orch) {
        tools << toolDef(QStringLiteral("compact_agent"),
                         QStringLiteral("Compact (/compact) the context of one of your workers: its conversation is replaced by a summary, so it keeps "
                                        "what it learned but its context stops growing. Call it when a worker has finished a task and before you give it "
                                        "the next one. The worker must be idle (not mid-task). Nothing happens yet: it is compacted right before its next "
                                        "message (yours or the user's) is delivered, and not at all if it gets none. Only a context over ~200k tokens is "
                                        "compacted."),
                         schema({{QStringLiteral("agent_id"), prop(QStringLiteral("string"), QStringLiteral("Worker id or name."))}},
                                {QStringLiteral("agent_id")}),
                         false);
        tools << toolDef(QStringLiteral("usage_status"),
                         QStringLiteral("Current quota situation: whether Claude's 5-hour / weekly limits will expire unused (use them) or run out "
                                        "early (conserve), each Claude account's usage when there are several, and Command Code and Cursor Agent plan "
                                        "usage. Check it before choosing models (and Claude accounts) for a team."),
                         schema({}), true);
    }
    const QString toDesc = orch || goalLead ? QStringLiteral("Agent id or name, or \"user\".")
                           : goalWorker     ? QStringLiteral("\"lead\", a sibling's id or name, or \"user\".")
                                            : QStringLiteral("\"orchestrator\", a sibling's id or name, or \"user\".");
    tools << toolDef(QStringLiteral("send_message"),
                     QStringLiteral("Send a side-channel message to another agent or to the user. It is pushed to the recipient immediately "
                                    "(injected into its current turn if it is busy, or starting a new turn if idle). Non-blocking."),
                     schema({{QStringLiteral("to"), prop(QStringLiteral("string"), toDesc)},
                             {QStringLiteral("message"), prop(QStringLiteral("string"), QStringLiteral("The message. To another agent: brief, just the point — no greetings or filler."))}},
                            {QStringLiteral("to"), QStringLiteral("message")}),
                     true);
    tools << toolDef(QStringLiteral("ask"),
                     QStringLiteral("Ask another agent (or the user) a question and wait for the answer. Blocks until they reply."),
                     schema({{QStringLiteral("to"), prop(QStringLiteral("string"), toDesc)},
                             {QStringLiteral("question"),prop(QStringLiteral("string"), QStringLiteral("The question. To another agent: brief, just what's needed to answer."))},
                             {QStringLiteral("timeout_seconds"), prop(QStringLiteral("number"), QStringLiteral("Stop waiting after this long (default 1800)."))}},
                            {QStringLiteral("to"), QStringLiteral("question")}),
                     true);
    tools << toolDef(QStringLiteral("reply"),
                     QStringLiteral("Answer a question another agent asked you (a <side-channel kind=\"question\"> message). Unblocks the asker."),
                     schema({{QStringLiteral("message_id"), prop(QStringLiteral("string"), QStringLiteral("The msg_id of the question."))},
                             {QStringLiteral("message"), prop(QStringLiteral("string"), QStringLiteral("Your answer."))}},
                            {QStringLiteral("message_id"), QStringLiteral("message")}),
                     true);
    tools << toolDef(QStringLiteral("list_agents"),
                     QStringLiteral("List the agents on your team with their id, engine, status and what they are doing."),
                     schema({}), true);
    return tools;
}

QList<Agent *> OrchestrationHub::teamOf(const Agent *agent) const
{
    QList<Agent *> out;
    const bool leads = agent->role() == QLatin1String("orchestrator") || agent->role() == QLatin1String("goal");
    const QString root = leads ? agent->id() : agent->parentId();
    for (Agent *a : m_app->agents()->agents())
        if ((a->id() == root || a->parentId() == root) && (agent->box().isEmpty() || a->box() == agent->box()))
            out << a;
    return out;
}

QString OrchestrationHub::describeAgent(const Agent *a) const
{
    QString line = QStringLiteral("- %1 (id %2) · %3 · %4 · %5").arg(a->name(), a->id(), a->engineLabel(), a->role(), a->status());
    if (!a->statusText().isEmpty() && a->statusText() != QLatin1String("Idle"))
        line += QStringLiteral(" (%1)").arg(a->statusText());
    line += QStringLiteral(" · cwd %1").arg(m_app->shortenPath(a->cwd()));
    if (a->contextTokens() >= 1000)
        line += QStringLiteral(" · context %1k").arg(a->contextTokens() / 1000);
    if (!a->summary().isEmpty())
        line += QStringLiteral("\n  latest: %1").arg(AgentUtil::truncate(a->summary(), 220));
    return line;
}

Agent *OrchestrationHub::resolveTarget(const Agent *caller, const QString &toRaw, QString *error) const
{
    const QString to = toRaw.trimmed();
    const QString lower = to.toLower();
    // An agent in a basebox box reaches only agents of its own box: a message is how one agent steers another.
    const auto reachable = [caller](const Agent *a) { return a && (caller->box().isEmpty() || a->box() == caller->box()); };
    if (lower == QLatin1String("orchestrator") || lower == QLatin1String("parent") || lower == QLatin1String("lead")) {
        if (Agent *p = m_app->agentById(caller->parentId()); reachable(p))
            return p;
    }
    if (Agent *a = m_app->agentById(to); reachable(a))
        return a;
    // by name: team first, then everyone
    const QList<Agent *> team = teamOf(caller);
    for (const QList<Agent *> &pool : {team, m_app->agents()->agents()})
        for (Agent *a : pool)
            if (reachable(a) && a->name().compare(to, Qt::CaseInsensitive) == 0)
                return a;
    if (error)
        *error = caller->box().isEmpty() || !m_app->agentById(to)
                     ? QStringLiteral("No agent named \"%1\". Use list_agents to see your team.").arg(to)
                     : QStringLiteral("%1 runs outside your box (%2): you can't reach it.").arg(to, caller->box());
    return nullptr;
}

void OrchestrationHub::callTool(Agent *caller, Conn *conn, const QJsonValue &requestId, const QString &toolRaw,
                                const QJsonObject &args, std::function<void(bool, const QString &)> done)
{
    const QString tool = toolRaw.startsWith(QLatin1String("mcp__orchestrator__")) ? toolRaw.mid(19) : toolRaw;
    const bool orch = caller->role() == QLatin1String("orchestrator");
    auto str = [&](const char *k) { return args.value(QLatin1String(k)).toString().trimmed(); };
    auto timeoutMs = [&](int defSeconds) {
        const double s = args.value(QStringLiteral("timeout_seconds")).toDouble(defSeconds);
        return qint64(qBound(5.0, s <= 0 ? defSeconds : s, 86400.0) * 1000);
    };

    // Only tools this agent was offered may run: the role decides, not whatever name a (possibly
    // prompt-injected) agent sends.
    bool offered = false;
    for (const QJsonValue &d : toolDefs(caller))
        if (d.toObject().value(QStringLiteral("name")).toString() == tool) {
            offered = true;
            break;
        }
    if (!offered) {
        done(false, QStringLiteral("The tool \"%1\" isn't available to you.").arg(tool));
        return;
    }

    if (m_clientApi->isClientTool(caller, tool)) {
        m_clientApi->callTool(caller, conn, requestId, tool, args, done);
        return;
    }
    if (caller->role() == QLatin1String("helper") && handleHelperTool(caller, conn, requestId, tool, args, done))
        return;
    if (CodeIndex::isTool(tool)) {
        m_app->codeIndex()->callTool(caller, tool, args, done);
        return;
    }
    if (tool.startsWith(QLatin1String("goal_"))) {
        const QVariantMap a = args.toVariantMap();
        if (tool == QLatin1String("goal_set_todos") || tool == QLatin1String("goal_add_todos")) {
            QStringList todos;
            for (const QVariant &v : a.value(QStringLiteral("todos")).toList()) {
                const QVariantMap m = v.toMap();
                todos << (m.isEmpty() ? v.toString()
                                      : (m.contains(QStringLiteral("block")) ? QStringLiteral("[block %1] ").arg(m.value(QStringLiteral("block")).toInt()) : QString())
                                            + m.value(QStringLiteral("text")).toString());
            }
            QPointer<Agent> guard(caller);
            withApproval(caller, conn, requestId, QStringLiteral("goal.plan"),
                         tool == QLatin1String("goal_set_todos") ? QStringLiteral("Re-plan the goal") : QStringLiteral("Add goal todos"),
                         todos.join(QStringLiteral(" · ")), {{QStringLiteral("todos"), todos}}, done,
                         [this, guard, tool, a](bool *ok) {
                             QString result;
                             *ok = guard && m_app->goals()->handleTool(guard, tool, a, &result);
                             return result;
                         });
            return;
        }
        QString result;
        const bool ok = m_app->goals()->handleTool(caller, tool, a, &result);
        done(ok, result);
        return;
    }

    if (tool == QLatin1String("propose_expert_update") || tool == QLatin1String("propose_workflow_update")
        || tool == QLatin1String("propose_context_update")) {
        handleProposal(caller, conn, requestId, tool, args, done);
        return;
    }

    if (tool == QLatin1String("save_screenshot") || tool == QLatin1String("capture_screen")) {
        const QString caption = str("caption");
        if (tool == QLatin1String("save_screenshot")) {
            QString path = str("path");
            if (path.startsWith(QLatin1Char('~')))
                path = QDir::homePath() + path.mid(1);
            if (QFileInfo(path).isRelative()) // a boxed agent's paths are as its box sees them (Workspace::addScreenshot)
                path = QDir(caller->box().isEmpty() ? caller->cwd() : m_app->boxes()->inBoxPath(caller->box(), caller->cwd())).absoluteFilePath(path);
            QPointer<Agent> guard(caller);
            withApproval(caller, conn, requestId, QStringLiteral("screenshot.save"), QStringLiteral("Add an image to the gallery"),
                         caption.isEmpty() ? QFileInfo(path).fileName() : caption, {{QStringLiteral("path"), path}}, done,
                         [this, guard, path, caption](bool *ok) {
                             QString err;
                             const QString stored = guard ? m_app->workspace()->addScreenshot(guard->cwd(), path, caption, guard->id(), guard->name(), &err) : QString();
                             *ok = !stored.isEmpty();
                             return *ok ? QStringLiteral("Saved to the gallery: %1").arg(stored) : err;
                         });
        } else {
            const QString region = str("region");
            QPointer<Agent> guard(caller);
            withApprovalAsync(caller, conn, requestId, QStringLiteral("screen.capture"), QStringLiteral("Capture your screen"),
                              caption.isEmpty() ? QStringLiteral("Screenshot of the whole screen") : caption,
                              {{QStringLiteral("region"), region.isEmpty() ? QStringLiteral("whole screen") : region}}, done,
                              [this, guard, caption, region](std::function<void(bool, const QString &)> finish) {
                                  if (!guard) {
                                      finish(false, QStringLiteral("The agent is gone."));
                                      return;
                                  }
                                  // The capture tool runs off the GUI thread.
                                  m_app->workspace()->captureScreen(guard->cwd(), caption, region, guard->id(), guard->name(),
                                                                    [finish](const QString &stored, const QString &err) {
                                                                        if (stored.isEmpty())
                                                                            finish(false, err);
                                                                        else
                                                                            finish(true, QStringLiteral("Saved to the gallery: %1").arg(stored));
                                                                    });
                              });
        }
        return;
    }
    if (tool == QLatin1String("list_subprojects")) {
        const QVariantMap pf = m_app->workspace()->productFor(caller->cwd());
        const QVariantMap product = pf.value(QStringLiteral("product")).toMap();
        const QString mine = pf.value(QStringLiteral("subproject")).toMap().value(QStringLiteral("name")).toString();
        QStringList lines{QStringLiteral("Product: %1 — %2").arg(product.value(QStringLiteral("name")).toString(), product.value(QStringLiteral("description")).toString())};
        for (const QVariant &v : product.value(QStringLiteral("subprojects")).toList()) {
            const QVariantMap sp = v.toMap();
            lines << QStringLiteral("- %1 (%2) %3%4%5").arg(sp.value(QStringLiteral("name")).toString(), sp.value(QStringLiteral("platform")).toString(),
                                                           sp.value(QStringLiteral("path")).toString(),
                                                           sp.value(QStringLiteral("description")).toString().isEmpty() ? QString() : QStringLiteral(" — ") + sp.value(QStringLiteral("description")).toString(),
                                                           sp.value(QStringLiteral("name")).toString() == mine ? QStringLiteral("  ← you") : QString());
        }
        done(true, lines.join(QLatin1Char('\n')));
        return;
    }
    if (tool == QLatin1String("dispatch_change")) {
        QStringList targets;
        for (const auto &v : args.value(QStringLiteral("targets")).toArray())
            targets << v.toString();
        if (str("summary").isEmpty()) {
            done(false, QStringLiteral("summary is required."));
            return;
        }
        dispatchChange(caller, targets, str("summary"), args.value(QStringLiteral("details")).toString(), done, conn, requestId);
        return;
    }

    if (tool == QLatin1String("list_agents")) {
        QStringList lines;
        for (Agent *a : teamOf(caller))
            lines << describeAgent(a) + (a == caller ? QStringLiteral("  ← you") : QString());
        lines << QStringLiteral("- user · the human operating the Orchestrator app (address as \"user\")");
        done(true, lines.join(QLatin1Char('\n')));
        return;
    }

    if (tool == QLatin1String("send_message") || tool == QLatin1String("ask")) {
        const QString to = str("to");
        const QString text = tool == QLatin1String("ask") ? str("question") : str("message");
        if (text.isEmpty()) {
            done(false, QStringLiteral("Empty message."));
            return;
        }
        QString toId;
        Agent *target = nullptr;
        if (to.compare(QLatin1String("user"), Qt::CaseInsensitive) == 0 || to.compare(QLatin1String("human"), Qt::CaseInsensitive) == 0) {
            toId = QStringLiteral("user");
        } else {
            QString err;
            target = resolveTarget(caller, to, &err);
            if (!target) {
                done(false, err);
                return;
            }
            if (target == caller) {
                done(false, QStringLiteral("You can't message yourself."));
                return;
            }
            if (const QString why = coldWorker(caller, target); !why.isEmpty()) {
                done(false, why);
                return;
            }
            toId = target->id();
            m_app->goals()->wakeWorker(target); // a goal worker parked after its todo answers too
        }
        if (tool == QLatin1String("send_message")) {
            const QString wasStatus = target ? target->status() : QString();
            const QString msgId = post(caller->id(), toId, text, QStringLiteral("message"));
            QString how;
            if (!target)
                how = QStringLiteral("The user was notified.");
            else if (wasStatus == QLatin1String("busy") || wasStatus == QLatin1String("waiting"))
                how = QStringLiteral("%1 is busy; the message was injected into its current turn.").arg(target->name());
            else if (target->userStopped())
                how = QStringLiteral("%1 is stopped; the message waits until it is resumed.").arg(target->name());
            else
                how = QStringLiteral("%1 was idle and has started working on it.").arg(target->name());
            done(true, QStringLiteral("Sent (msg_id %1). %2").arg(msgId, how));
            return;
        }
        // ask: register the waiter before posting so an instant reply can't be missed.
        Waiter w;
        w.id = ++m_seq;
        w.callerId = caller->id();
        w.conn = conn;
        w.requestId = requestId;
        w.done = done;
        w.deadline = QDateTime::currentMSecsSinceEpoch() + timeoutMs(1800);
        const quint64 wid = w.id;
        m_waiters << w;
        const QString msgId = post(caller->id(), toId, text, QStringLiteral("question"));
        for (Waiter &x : m_waiters)
            if (x.id == wid)
                x.questionId = msgId;
        return;
    }

    if (tool == QLatin1String("reply")) {
        const QString qid = str("message_id");
        CommsMessage *q = m_app->comms()->find(qid);
        if (!q) {
            done(false, QStringLiteral("Unknown message_id \"%1\".").arg(qid));
            return;
        }
        if (q->fromId == caller->id()) {
            done(false, QStringLiteral("That is your own question."));
            return;
        }
        const QString target = q->fromId;
        if (Agent *asker = m_app->agentById(target))
            m_app->goals()->wakeWorker(asker);
        const QString msgId = post(caller->id(), target, str("message"), QStringLiteral("reply"), qid);
        done(true, QStringLiteral("Reply sent to %1 (msg_id %2).").arg(nameOf(target), msgId));
        return;
    }

    if (tool == QLatin1String("save_workflow") || tool == QLatin1String("list_workflows")) {
        Workspace *ws = m_app->workspace();
        if (tool == QLatin1String("list_workflows")) {
            QStringList lines;
            for (const QVariant &v : ws->workflows()) {
                const QVariantMap w = v.toMap();
                lines << QStringLiteral("- %1 (id %2%3): %4").arg(w.value(QStringLiteral("name")).toString(), w.value(QStringLiteral("id")).toString(),
                                                                 w.value(QStringLiteral("builtin")).toBool() ? QStringLiteral(", built-in") : QString(),
                                                                 w.value(QStringLiteral("description")).toString());
            }
            done(true, lines.isEmpty() ? QStringLiteral("No workflows yet.") : lines.join(QLatin1Char('\n')));
            return;
        }
        if (str("name").isEmpty() || str("body").isEmpty()) {
            done(false, QStringLiteral("name and body are required."));
            return;
        }
        const QVariantMap wf{{QStringLiteral("id"), str("id")}, {QStringLiteral("name"), str("name")},
                             {QStringLiteral("description"), str("description")}, {QStringLiteral("body"), args.value(QStringLiteral("body")).toString()}};
        const QVariantMap before = ws->workflow(str("id"));
        withApproval(caller, conn, requestId, QStringLiteral("workflow.save"), QStringLiteral("Save workflow \"%1\"").arg(str("name")), str("description"),
                     {{QStringLiteral("name"), str("name")}, {QStringLiteral("before"), before.value(QStringLiteral("body")).toString()},
                      {QStringLiteral("after"), wf.value(QStringLiteral("body")).toString()}},
                     done, [this, ws, wf](bool *ok) {
                         const QString id = ws->saveWorkflow(wf);
                         *ok = !id.isEmpty();
                         return *ok ? QStringLiteral("Saved workflow \"%1\" (id %2). The user can now pick it when starting an orchestrator.").arg(wf.value(QStringLiteral("name")).toString(), id)
                                    : QStringLiteral("Could not write the workflow file.");
                     });
        return;
    }

    if (tool == QLatin1String("save_expert") || tool == QLatin1String("list_experts") || tool == QLatin1String("get_expert")) {
        Workspace *ws = m_app->workspace();
        if (tool == QLatin1String("list_experts")) {
            QStringList lines;
            for (const QVariant &v : ws->experts()) {
                const QVariantMap e = v.toMap();
                lines << QStringLiteral("- %1 (id %2): %3 — skills: %4")
                             .arg(e.value(QStringLiteral("name")).toString(), e.value(QStringLiteral("id")).toString(),
                                  e.value(QStringLiteral("description")).toString(), e.value(QStringLiteral("skills")).toStringList().join(QStringLiteral(", ")));
            }
            done(true, lines.isEmpty() ? QStringLiteral("No experts yet.") : lines.join(QLatin1Char('\n')));
            return;
        }
        if (tool == QLatin1String("get_expert")) {
            const QVariantMap e = ws->expert(str("id"));
            if (e.isEmpty()) {
                done(false, QStringLiteral("Unknown expert."));
                return;
            }
            QStringList out{QStringLiteral("# %1\n%2").arg(e.value(QStringLiteral("name")).toString(), e.value(QStringLiteral("description")).toString()),
                            QStringLiteral("## Preprompt\n") + e.value(QStringLiteral("prompt")).toString()};
            for (const QVariant &v : e.value(QStringLiteral("skillDetails")).toList()) {
                const QVariantMap sk = v.toMap();
                out << QStringLiteral("## Skill %1\n%2\n\n%3").arg(sk.value(QStringLiteral("name")).toString(), sk.value(QStringLiteral("description")).toString(),
                                                                   sk.value(QStringLiteral("body")).toString());
            }
            done(true, out.join(QStringLiteral("\n\n")));
            return;
        }
        QVariantMap e{{QStringLiteral("id"), str("id")}, {QStringLiteral("name"), str("name")}, {QStringLiteral("description"), str("description")},
                      {QStringLiteral("isolation"), str("isolation")},
                      {QStringLiteral("prompt"), args.value(QStringLiteral("prompt")).toString()}};
        if (args.contains(QStringLiteral("skills")))
            e[QStringLiteral("skills")] = args.value(QStringLiteral("skills")).toArray().toVariantList();
        if (str("name").isEmpty()) {
            done(false, QStringLiteral("name is required."));
            return;
        }
        if (!str("id").isEmpty() && ws->expert(str("id")).isEmpty()) {
            done(false, QStringLiteral("Unknown expert id \"%1\" (omit id to create a new expert).").arg(str("id")));
            return;
        }
        QStringList skillNames;
        for (const QVariant &v : e.value(QStringLiteral("skills")).toList())
            skillNames << v.toMap().value(QStringLiteral("name")).toString();
        withApproval(caller, conn, requestId, QStringLiteral("expert.save"), QStringLiteral("Save expert \"%1\"").arg(str("name")), str("description"),
                     {{QStringLiteral("name"), str("name")},
                      {QStringLiteral("before"), ws->expert(str("id")).value(QStringLiteral("prompt")).toString()},
                      {QStringLiteral("after"), e.value(QStringLiteral("prompt")).toString()}, {QStringLiteral("skills"), skillNames}},
                     done, [ws, e](bool *ok) {
                         const QString id = ws->saveExpert(e);
                         *ok = !id.isEmpty();
                         return *ok ? QStringLiteral("Saved expert \"%1\" (id %2) with %3 skill(s). The user can now use it for backlogs or new agents.")
                                          .arg(e.value(QStringLiteral("name")).toString(), id).arg(ws->expert(id).value(QStringLiteral("skills")).toStringList().size())
                                    : QStringLiteral("Could not save the expert.");
                     });
        return;
    }

    if (tool == QLatin1String("add_backlog_items") || tool == QLatin1String("list_backlog_items")
        || tool == QLatin1String("list_backlogs") || tool == QLatin1String("add_to_backlog")) {
        Backlogs *bl = m_app->backlogs();
        if (tool == QLatin1String("list_backlogs")) {
            const QString list = backlogListText();
            done(true, list.isEmpty() ? QStringLiteral("No backlogs.") : list);
            return;
        }
        QString backlogId = tool == QLatin1String("add_to_backlog") && !str("backlog").isEmpty() ? bl->resolve(str("backlog")) : caller->backlogId();
        if (backlogId.isEmpty()) {
            // add_to_backlog's description doesn't list them (it heads the prompt cache): the list comes with the retry hint.
            const QString list = backlogListText();
            done(false, list.isEmpty() ? QStringLiteral("The user has no backlogs yet.")
                                       : QStringLiteral("%1. The user's backlogs:\n%2")
                                             .arg(str("backlog").isEmpty() ? QStringLiteral("Say which backlog") : QStringLiteral("Unknown backlog"), list));
            return;
        }
        if (tool == QLatin1String("list_backlog_items")) {
            QStringList lines;
            for (const QVariant &v : bl->items(backlogId)) {
                const QVariantMap i = v.toMap();
                lines << QStringLiteral("- [%1] %2").arg(i.value(QStringLiteral("status")).toString(), i.value(QStringLiteral("title")).toString());
            }
            done(true, lines.isEmpty() ? QStringLiteral("The backlog is empty.") : lines.join(QLatin1Char('\n')));
            return;
        }
        // Never blocks: "ask" (the default) adds them as proposed items the user approves later on the Backlogs page.
        const QVariantList items = args.value(QStringLiteral("items")).toArray().toVariantList();
        const QString blName = bl->backlog(backlogId).value(QStringLiteral("name")).toString();
        const QString policy = m_app->approvals()->policy(QStringLiteral("backlog.items"));
        if (policy == QLatin1String("deny")) {
            done(false, QStringLiteral("The user doesn't accept backlog items from agents."));
            return;
        }
        const bool direct = policy == QLatin1String("allow");
        const int n = direct ? bl->addItems(backlogId, items) : bl->proposeFromAgent(backlogId, items, caller->name());
        if (n == 0)
            done(false, QStringLiteral("Nothing added: every item needs a title."));
        else
            done(true, direct ? QStringLiteral("Added %1 item(s) to \"%2\".").arg(n).arg(blName)
                              : QStringLiteral("Proposed %1 item(s) for \"%2\". They wait there for the user's approval — carry on with your work.").arg(n).arg(blName));
        return;
    }

    if (!orch && caller->role() != QLatin1String("goal")) { // (a goal lead was only offered the ones for its team)
        done(false, QStringLiteral("Only the orchestrator can use %1.").arg(tool));
        return;
    }

    if (tool == QLatin1String("spawn_agent") || tool == QLatin1String("spawn_agents")) {
        QList<QJsonObject> specs;
        if (tool == QLatin1String("spawn_agent")) {
            specs << args;
        } else {
            for (const auto &v : args.value(QStringLiteral("workers")).toArray())
                specs << v.toObject();
            if (specs.isEmpty()) {
                done(false, QStringLiteral("workers must be a non-empty array."));
                return;
            }
        }
        spawnWorkers(caller, conn, requestId, specs, done);
        return;
    }

    if (tool == QLatin1String("wait_for_agents")) {
        QStringList watch;
        for (const auto &v : args.value(QStringLiteral("agent_ids")).toArray()) {
            QString err;
            if (Agent *a = resolveTarget(caller, v.toString(), &err))
                watch << a->id();
        }
        if (watch.isEmpty())
            for (Agent *a : m_app->agents()->agents())
                if (a->parentId() == caller->id())
                    watch << a->id();
        if (watch.isEmpty()) {
            done(true, QStringLiteral("You have no workers. Use spawn_agent first."));
            return;
        }
        bool anyBusy = false;
        for (const QString &id : watch)
            if (Agent *a = m_app->agentById(id); a && a->isBusy())
                anyBusy = true;
        if (!anyBusy) {
            QStringList lines;
            for (const QString &id : watch)
                if (Agent *a = m_app->agentById(id))
                    lines << describeAgent(a);
            done(true, QStringLiteral("None of them is busy right now:\n") + lines.join(QLatin1Char('\n')));
            return;
        }
        Waiter w;
        w.id = ++m_seq;
        w.callerId = caller->id();
        w.conn = conn;
        w.requestId = requestId;
        w.isWait = true;
        w.watch = watch;
        w.done = done;
        w.deadline = QDateTime::currentMSecsSinceEpoch() + timeoutMs(1800);
        m_waiters << w;
        return;
    }

    if (tool == QLatin1String("get_agent_output")) {
        QString err;
        Agent *a = resolveTarget(caller, str("agent_id"), &err);
        if (!a) {
            done(false, err);
            return;
        }
        QStringList out;
        out << describeAgent(a);
        QStringList tools;
        QString lastReply;
        const auto &items = a->transcript()->items();
        for (auto it = items.crbegin(); it != items.crend() && (tools.size() < 12 || lastReply.isEmpty()); ++it) {
            if (it->kind == QLatin1String("assistant") && lastReply.isEmpty())
                lastReply = it->text;
            else if (it->kind == QLatin1String("tool") && tools.size() < 12)
                tools.prepend(QStringLiteral("  %1 %2 [%3]").arg(it->toolName, it->toolSummary, it->toolStatus));
        }
        if (!tools.isEmpty())
            out << QStringLiteral("Recent tool calls:") << tools;
        if (!lastReply.isEmpty())
            out << QStringLiteral("Latest reply:") << lastReply;
        if (a->pendingPermissions() > 0)
            out << QStringLiteral("(Waiting for the user to approve %1 tool call(s).)").arg(a->pendingPermissions());
        const int max = qBound(500, args.value(QStringLiteral("max_chars")).toInt(8000), 50000);
        done(true, AgentUtil::truncate(out.join(QLatin1Char('\n')), max));
        return;
    }

    if (tool == QLatin1String("usage_status")) {
        QStringList lines;
        const QString hint = m_app->usageForecast()->promptHint();
        lines << (hint.isEmpty() ? QStringLiteral("Claude: no usage data yet (no Claude Code session has reported its limits).") : hint);
        if (m_app->claudeAccounts()->hasExtra())
            lines << claudeAccountsText(caller);
        const QVariantMap cu = m_app->cmdUsage()->usage();
        if (cu.contains(QStringLiteral("usedPercent"))) {
            const QVariantMap wk = cu.value(QStringLiteral("weekly")).toMap();
            lines << QStringLiteral("Command Code: %1 plan, %2% of the monthly allowance used, %3 days to renew%4 (checked %5).")
                         .arg(cu.value(QStringLiteral("plan")).toString())
                         .arg(cu.value(QStringLiteral("usedPercent")).toDouble())
                         .arg(cu.value(QStringLiteral("daysToRenew")).toInt())
                         .arg(wk.isEmpty() ? QString() : QStringLiteral("; weekly limit %1% used").arg(wk.value(QStringLiteral("percent")).toDouble()),
                              cu.value(QStringLiteral("updatedAt")).toDateTime().toString(QStringLiteral("ddd HH:mm")));
        } else {
            lines << QStringLiteral("Command Code: plan usage not read yet.");
        }
        const QVariantMap xu = m_app->cursorUsage()->usage();
        const bool cursorNums = xu.contains(QStringLiteral("autoPercent")) || xu.contains(QStringLiteral("apiPercent"));
        if (cursorNums) {
            const QString plan = xu.value(QStringLiteral("plan")).toString();
            QString line = plan.isEmpty() ? QStringLiteral("Cursor Agent") : QStringLiteral("Cursor Agent: %1 plan").arg(plan);
            line += QStringLiteral(": monthly usage %1% on Cursor models (Auto/Composer), %2% on other models")
                        .arg(qRound(xu.value(QStringLiteral("autoPercent")).toDouble()))
                        .arg(qRound(xu.value(QStringLiteral("apiPercent")).toDouble()));
            const QDateTime reset = xu.value(QStringLiteral("resetsAt")).toDateTime();
            if (reset.isValid())
                line += QStringLiteral(", renews %1").arg(reset.toString(QStringLiteral("ddd HH:mm")));
            const QString msg = xu.value(QStringLiteral("message")).toString();
            if (!msg.isEmpty())
                line += QStringLiteral(" (") + msg + QLatin1Char(')');
            lines << line + QLatin1Char('.');
        } else if (m_app->cursorAvailable()) {
            lines << QStringLiteral("Cursor Agent: plan usage not read yet.");
        }
        done(true, lines.join(QLatin1Char('\n')));
        return;
    }

    if (tool == QLatin1String("stop_agent")) {
        QString err;
        Agent *a = resolveTarget(caller, str("agent_id"), &err);
        if (!a) {
            done(false, err);
            return;
        }
        if (a->parentId() != caller->id()) {
            done(false, QStringLiteral("%1 is not one of your workers.").arg(a->name()));
            return;
        }
        if (a->role() == QLatin1String("goal-worker")) {
            const QString todo = m_app->goals()->stopWorker(a);
            done(true, QStringLiteral("Stopping %1.%2").arg(a->name(), todo));
            return;
        }
        a->stop();
        done(true, QStringLiteral("Stopping %1.").arg(a->name()));
        return;
    }

    if (tool == QLatin1String("compact_agent")) {
        QString err;
        Agent *a = resolveTarget(caller, str("agent_id"), &err);
        if (!a) {
            done(false, err);
            return;
        }
        if (a->parentId() != caller->id()) {
            done(false, QStringLiteral("%1 is not one of your workers.").arg(a->name()));
            return;
        }
        if (a->engine() == QLatin1String("cursor") || a->engine() == QLatin1String("opencode")) {
            done(false, QStringLiteral("%1 is a %2 session, which can't be compacted.").arg(a->name(), engineName(a->engine())));
            return;
        }
        if (!a->isAlive() || a->userStopped()) {
            done(false, QStringLiteral("%1 is stopped; there is nothing to compact.").arg(a->name()));
            return;
        }
        if (a->isBusy()) {
            done(false, QStringLiteral("%1 is busy. Compact it once it has finished its task (its report reaches you).").arg(a->name()));
            return;
        }
        const qint64 before = a->contextTokens();
        if (before < autoCompactThreshold(a)) {
            done(true, QStringLiteral("%1's context is only %2k tokens: it is compacted only above %3k, so it is left as it is.")
                           .arg(a->name()).arg(before / 1000).arg(autoCompactThreshold(a) / 1000));
            return;
        }
        // Only worth it if more work follows: done when its next instructions arrive (Agent::compactIfRequested).
        a->requestCompactBeforeNext();
        done(true, QStringLiteral("%1%2 will be compacted right before its next message is delivered.")
                       .arg(a->name(), before > 0 ? QStringLiteral(" (context %1k tokens)").arg(before / 1000) : QString()));
        return;
    }

    done(false, QStringLiteral("Unknown tool %1").arg(tool));
}

// ---------------------------------------------------------------------------
// Prompts
// ---------------------------------------------------------------------------

static QString ccToolHint(const Agent *agent)
{
    if (agent->engine() == QLatin1String("cursor")) {
        if (agent->role() == QLatin1String("orchestrator"))
            return QStringLiteral("\nIn this session the team tools are MCP tools from the server \"orchestrator\". Call them by the names above "
                                  "(spawn_agent, wait_for_agents, send_message, ask, reply, list_agents, and the rest).\n");
        return QStringLiteral("\nThis session (Cursor Agent) has no team tools: send_message, ask, reply, list_agents and the other tools named "
                              "below are NOT available. Messages for you arrive at the start of your next turn. If you are blocked on a decision "
                              "only the orchestrator or the user can make, end your turn with your question in the report; the answer comes back "
                              "as a new message.\n");
    }
    if (agent->engine() == QLatin1String("codex"))
        return QStringLiteral("\nIn this session the team tools are the tools of the orchestrator MCP server. Call them by the names in the tool list.\n");
    if (agent->engine() == QLatin1String("opencode"))
        return QStringLiteral("\nIn this session the team tools are MCP tools named mcp__orchestrator__<tool> (for example "
                              "mcp__orchestrator__spawn_agent). Call them directly by those names.\n");
    if (!EngineCatalog::isClaudeCode(agent->engine()))
        return {};
    return QStringLiteral("\nIn this session the team tools are MCP tools named mcp__orchestrator__<tool>. If they are deferred, load them all "
                          "in ONE ToolSearch call: select:mcp__orchestrator__spawn_agent,mcp__orchestrator__spawn_agents,mcp__orchestrator__send_message,"
                          "mcp__orchestrator__ask,mcp__orchestrator__reply,mcp__orchestrator__wait_for_agents,mcp__orchestrator__list_agents,"
                          "mcp__orchestrator__get_agent_output,mcp__orchestrator__stop_agent%1\n")
        .arg(agent->role() == QLatin1String("orchestrator") ? QStringLiteral(",mcp__orchestrator__usage_status,mcp__orchestrator__compact_agent") : QString());
}

// How to use the code index tools. Constant per engine (it heads the prompt cache): nothing about the project in it.
static QString codeIndexPrompt(const Agent *agent)
{
    QString load;
    if (EngineCatalog::isClaudeCode(agent->engine()))
        load = QStringLiteral("\nThey are the mcp__orchestrator__ tools of those names. If they ever show as deferred, load all five in ONE ToolSearch call: "
                              "select:mcp__orchestrator__code_search,mcp__orchestrator__file_outline,mcp__orchestrator__find_references,"
                              "mcp__orchestrator__code_map,mcp__orchestrator__ask_files");
    return QStringLiteral(
               "# Code index\n"
               "This project is indexed: every definition with its line span, who uses what, and short summaries written by a small model. "
               "The index tools answer with exact path:line spans for a fraction of the tokens grep and reading files cost, so use them "
               "before Grep, Glob, find or opening files to look for something. Pick the tool by the question:\n"
               "- How does X work / where is Y / what handles Z? → code_search \"<in words or identifiers>\": ranked definitions, key lines "
               "inlined. The default first step; skip it when you can already name the file and symbol.\n"
               "- What's in this file, what can I call? → file_outline <file>: every definition, span and one-liner, not the whole file.\n"
               "- Who uses X, what breaks if I change it, what does X use? → find_references <symbol> (direction \"out\": what it uses; "
               "depth 2+: blast radius). Always before changing a signature or behaviour.\n"
               "- Where do things live? → code_map (the project) or code_map <directory> (its files, what each does).\n"
               "- What else does a change to this file touch? → code_map <file>: what it depends on and what depends on it.\n"
               "- Which files make up feature X? → code_map query \"<feature>\": the files involved and how they connect; use it to plan a "
               "change across files.\n"
               "- Does this file handle Y, where in it is X? (files you haven't read) → ask_files <files> \"<question>\": a cheap model "
               "reads them and answers, instead of you reading a long file for one fact.\n"
               "One call usually answers: act on it. Don't ask the same thing again reworded; if the hits are weak, switch tool (or grep "
               "an exact string). Read a file yourself for the span you are about to edit.%1")
        .arg(load);
}

static QString messagesReachYou(const Agent *agent)
{
    if (agent->engine() == QLatin1String("cursor") || agent->engine() == QLatin1String("opencode"))
        return QStringLiteral("## How messages reach you\n"
                              "This session is %1, so nothing can be pushed in while you are working. "
                              "Call wait_for_agents to receive worker messages: it returns at once if nobody is busy, "
                              "and otherwise blocks until a worker messages you or finishes its turn. "
                              "If you end your turn while workers are still running, you are not woken; "
                              "what arrived is delivered at the start of your next turn. "
                              "A question from a worker waits until you answer it with the reply tool.\n\n")
            .arg(agent->engine() == QLatin1String("cursor") ? QStringLiteral("Cursor Agent") : QStringLiteral("OpenCode"));
    return QStringLiteral("## How messages reach you\n"
                          "You never need to poll. Messages from workers and their end-of-turn reports are pushed into your context "
                          "automatically as <side-channel ...> blocks, even while you are working. If you end your turn while workers are still "
                          "running, you will be woken up as their reports arrive. A <side-channel kind=\"question\"> means the worker is blocked "
                          "until you answer it with the reply tool.\n\n");
}

static QString ownContextNote(const Agent *agent)
{
    if (agent->engine() == QLatin1String("cursor") || agent->engine() == QLatin1String("opencode"))
        return QStringLiteral("%1 sessions are not compacted. Keep what you must remember (the plan, decisions, which worker owns what, "
                              "open issues) in your replies and, for long projects, in a notes file.\n\n")
            .arg(agent->engine() == QLatin1String("cursor") ? QStringLiteral("Cursor Agent") : QStringLiteral("OpenCode"));
    return QStringLiteral("Your own context is compacted automatically by the app at a convenient point once it is large (~200k tokens), right after "
                          "one of your turns: keep what you must remember (the plan, decisions, which worker owns what, open issues) in your replies "
                          "and, for long projects, in a notes file, so it survives the summary.\n\n");
}

QString OrchestrationHub::rolePromptFor(const Agent *agent) const
{
    if (!agent)
        return {};
    if (agent->role() == QLatin1String("orchestrator")) {
        return QStringLiteral(
                   "# Orchestrator role\n"
                   "You are the orchestrator agent \"%1\" (id %2), running inside the Orchestrator desktop app. You lead a team of coding "
                   "agents: you can spawn Claude Code (\"claude\"), Command Code (\"cmd\"), Cursor Agent (\"cursor\"), Codex (\"codex\") and OpenCode (\"opencode\") worker sessions. Each worker is a separate "
                   "agent process with its own context, working in a directory you choose.\n\n"
                   "## Team tools\n"
                   "- spawn_agent: start a worker on a self-contained task. Workers can't see your conversation, so the task includes "
                   "goal, relevant files, constraints, done — brief, no preamble.\n"
                   "- send_message: new info or instructions for a worker; delivered immediately, even mid-task. Brief.\n"
                   "- ask: ask a worker (or the user, to=\"user\") a question and block until they reply.\n"
                   "- reply: answer a question a worker asked you, using its msg_id.\n"
                   "- wait_for_agents: block until a worker messages you or finishes its turn (returns at once if none is busy).\n"
                   "- compact_agent: compact a worker's context (see \"Keeping contexts short\").\n"
                   "- list_agents, get_agent_output, stop_agent: inspect and manage the team.\n%3\n"
                   "%4"
                   "## Keeping contexts short\n"
                   "Long contexts make every turn slower and costlier and degrade quality. When a worker has finished a task (its report has "
                   "arrived) and you will give it another one, call compact_agent on it first (it runs when your message reaches the worker, and only over ~200k tokens), then send the next task. Don't compact a worker "
                   "that is mid-task, or one you are done with (stop it instead). list_agents shows each worker's context size. "
                   "%5"
                   "## Guidelines\n"
                   "- Split work into independent pieces with clear file ownership so workers don't edit the same files at the same time.\n"
                   "- Prefer a few well-scoped workers over many tiny ones. Command Code workers run open models (cheaper, good for "
                   "well-specified work); OpenCode workers can run free models for simple, well-specified work; Claude Code workers are stronger at open-ended reasoning. Cursor Agent and OpenCode workers "
                   "can't be compacted, and what you send them waits for their next turn (OpenCode workers have the team tools, so they can ask you questions; Cursor Agent workers do not).\n"
                   "- Review and integrate the workers' results, and verify (build/test) before reporting back to the user.\n"
                   "- A worker that hits a usage limit sends a <side-channel kind=\"limit\">. The task is unfinished and the worker waits; its session is kept. "
                   "Merge its branch when the work so far is worth keeping, stop_agent and spawn a different model or engine to carry on, or send_message for this same session to continue "
                   "(only while its prompt cache lasts: the message says).\n"
                   "- A Claude Code worker idle for about an hour has lost its prompt cache: resuming it would re-read its whole conversation at full "
                   "price, so messages to it are refused. stop_agent it and spawn_agent a new agent with a short handover (goal, what is done, what remains).\n"
                   "- Tasks and messages between you and workers (spawn task, send_message, ask, reply): brief. No greetings, filler, or "
                   "polished prose. State the point — what, which files, constraints, done. Include what they can't see, still short.\n"
                   "- The user watches the whole team in the app and may talk to any worker directly.")
            .arg(agent->name(), agent->id(), ccToolHint(agent), messagesReachYou(agent), ownContextNote(agent));
    }
    if (agent->role() == QLatin1String("worker")) {
        const Agent *parent = m_app->agentById(agent->parentId());
        return QStringLiteral(
                   "# Worker role\n"
                   "You are \"%1\" (id %2), a worker agent in a team led by the orchestrator \"%3\" (id %4), running inside the "
                   "Orchestrator desktop app. Other agents may be working in the same repository at the same time, so stay within your "
                   "assigned scope.\n%5\n"
                   "Your task arrives as a <side-channel kind=\"task\"> message. Messages from the orchestrator, sibling workers or the "
                   "user are pushed into your context automatically as <side-channel ...> blocks, sometimes while you are mid-task: read "
                   "them and adapt.\n\n"
                   "- When you finish, end your turn with a short report: what changed, files, how verified, open issues. No preamble. "
                   "It is forwarded to the orchestrator automatically, so don't also send it with send_message.\n"
                   "- If you are blocked on a decision only the orchestrator or the user can make, use ask (to=\"orchestrator\"); it waits "
                   "for the answer. Decide routine things yourself.\n"
                   "- Messages to the orchestrator or siblings (send_message, ask, reply): brief. No greetings or niceties — just the point. "
                   "send_message only for important mid-task updates or a shared interface (see list_agents), and infrequently.\n"
                   "- If you receive a <side-channel kind=\"question\">, answer it with the reply tool.")
            .arg(agent->name(), agent->id(), parent ? parent->name() : QStringLiteral("orchestrator"), agent->parentId(), ccToolHint(agent));
    }
    if (agent->role() == QLatin1String("goal")) {
        QString hint;
        if (EngineCatalog::isClaudeCode(agent->engine()))
            hint = QStringLiteral("\nIn this session the goal tools are MCP tools named mcp__orchestrator__goal_*. If they are deferred, load them all in ONE "
                                  "ToolSearch call: select:mcp__orchestrator__goal_status,mcp__orchestrator__goal_set_todos,mcp__orchestrator__goal_add_todos,"
                                  "mcp__orchestrator__goal_update_todo,mcp__orchestrator__goal_pause,mcp__orchestrator__goal_complete%1")
                       .arg(m_app->goals()->isParallel(agent) ? QStringLiteral(",mcp__orchestrator__goal_set_context,mcp__orchestrator__goal_retry_todo,"
                                                                               "mcp__orchestrator__send_message,mcp__orchestrator__ask,mcp__orchestrator__reply,"
                                                                               "mcp__orchestrator__list_agents,mcp__orchestrator__get_agent_output,"
                                                                               "mcp__orchestrator__stop_agent")
                                                              : QString());
        return m_app->goals()->promptFor(agent) + hint;
    }
    if (agent->role() == QLatin1String("goal-worker"))
        return m_app->goals()->workerPromptFor(agent);
    if (agent->role() == QLatin1String("helper")) {
        QFile guide(QStringLiteral(":/resources/integration/app-guide.md"));
        const QString text = guide.open(QIODevice::ReadOnly) ? QString::fromUtf8(guide.readAll()) : QString();
        QString hint;
        if (EngineCatalog::isClaudeCode(agent->engine()))
            hint = QStringLiteral("\n\nYour app tools are MCP tools named mcp__orchestrator__<tool>. If they are deferred, load them all at once with "
                                  "ToolSearch query \"+orchestrator\" (max_results 30) before using them.");
        return QStringLiteral("# You are the Orchestrator app's help agent\nThe user talks to you to learn the app and to have things set up for them. "
                              "Your working directory is only a default; you are not here to change code.%1\n\n%2")
            .arg(hint, text);
    }
    if (agent->role() == QLatin1String("expert-builder")) {
        return QStringLiteral(
                   "# Expert building mode\n"
                   "You help the user create an *expert*: a reusable agent preset in the Orchestrator app, used to work through backlogs "
                   "(e.g. a \"3D model builder\" working through a models backlog, a \"texture enhancer\" for a textures backlog) or on its own. "
                   "An expert is:\n"
                   "- a **preprompt** (markdown appended to the agent's system prompt): its role and standards, the project's conventions for this "
                   "kind of work, the step-by-step process, how to verify results, the definition of done, and the format of its final report;\n"
                   "- **skills**: focused SKILL.md capabilities loaded into its session. Each has a name, a description that says what it does AND "
                   "when to use it, and a body with concrete procedures, exact commands/scripts, file locations and naming conventions, "
                   "checklists and known pitfalls. One capability per skill; prefer 1-4 skills;\n"
                   "- optionally isolation \"worktree\" (each run gets its own git worktree).\n\n"
                   "An expert is not tied to an engine or model: the user runs it on whichever one they pick, so write the preprompt and skills "
                   "to work with any.\n\n"
                   "Process: explore the project to learn its real tools and conventions for this kind of work (scripts, asset pipelines, build "
                   "and preview commands, existing examples); ask the user a few focused questions where their preferences matter; draft the "
                   "preprompt and skills and show them; iterate; then save with save_expert (pass id to update). Use list_experts / get_expert "
                   "to see existing ones. Don't modify the project's files.%1")
            .arg(ccToolHint(agent).replace(QStringLiteral("mcp__orchestrator__spawn_agent,mcp__orchestrator__spawn_agents,mcp__orchestrator__send_message,mcp__orchestrator__ask,mcp__orchestrator__reply,mcp__orchestrator__wait_for_agents,mcp__orchestrator__list_agents,mcp__orchestrator__get_agent_output,mcp__orchestrator__stop_agent"),
                                           QStringLiteral("mcp__orchestrator__save_expert,mcp__orchestrator__list_experts,mcp__orchestrator__get_expert")));
    }
    if (agent->role() == QLatin1String("backlog-planner")) {
        return QStringLiteral(
                   "# Backlog planning mode\n"
                   "You propose items for one of the user's backlogs in the Orchestrator app. Each item is later done by an expert agent in a fresh "
                   "session that only sees the item, so every item must be self-contained and independently doable in one session: a short "
                   "specific title, plus details saying what to do, where (files/assets), and the acceptance criteria. Explore the project first so "
                   "the items are grounded in what actually exists and is missing. Unless the user asks otherwise, propose 5-15 items, most valuable "
                   "first. Add them with add_backlog_items (list_backlog_items shows what is there), then end with a short summary. Don't modify "
                   "the project's files.%1")
            .arg(ccToolHint(agent).replace(QStringLiteral("mcp__orchestrator__spawn_agent,mcp__orchestrator__spawn_agents,mcp__orchestrator__send_message,mcp__orchestrator__ask,mcp__orchestrator__reply,mcp__orchestrator__wait_for_agents,mcp__orchestrator__list_agents,mcp__orchestrator__get_agent_output,mcp__orchestrator__stop_agent"),
                                           QStringLiteral("mcp__orchestrator__add_backlog_items,mcp__orchestrator__list_backlog_items")));
    }
    if (agent->role() == QLatin1String("workflow-builder")) {
        return QStringLiteral(
                   "# Workflow building mode\n"
                   "You help the user write a *workflow*: reusable instructions that an orchestrator agent and its workers follow in "
                   "the Orchestrator desktop app. In that app an orchestrator spawns Claude Code / Command Code / Codex worker agents "
                   "(spawn_agent, optionally with isolation \"worktree\" = own git worktree + branch orch/<name>-…), talks to them "
                   "(send_message / ask / reply), waits for their reports, and integrates their work.\n\n"
                   "A good workflow states concretely:\n"
                   "- Where agents work: same checkout with file ownership, or a git worktree per worker; which branches.\n"
                   "- How to split work and what goes into each worker's task; which engine/model for which kind of task.\n"
                   "- How tools should be used (build/test commands, linters, what not to touch, commit conventions).\n"
                   "- How work is verified and reviewed.\n"
                   "- How results are merged/integrated and what the final report to the user contains.\n\n"
                   "Process: look at the project if one is given (build system, tests, structure, git conventions) to tailor the "
                   "workflow; ask the user a few focused questions (not too many) where their preference matters; then draft the "
                   "workflow as concise markdown sections and show it. Iterate on feedback. When the user is happy (or asks you to "
                   "save), call save_workflow (pass id to update an existing one). list_workflows shows existing ones. Don't modify "
                   "the project's files.%1")
            .arg(ccToolHint(agent).replace(QStringLiteral("mcp__orchestrator__spawn_agent,mcp__orchestrator__spawn_agents,mcp__orchestrator__send_message,mcp__orchestrator__ask,mcp__orchestrator__reply,mcp__orchestrator__wait_for_agents,mcp__orchestrator__list_agents,mcp__orchestrator__get_agent_output,mcp__orchestrator__stop_agent"),
                                           QStringLiteral("mcp__orchestrator__save_workflow,mcp__orchestrator__list_workflows")));
    }
    return {};
}

QString OrchestrationHub::systemPromptFor(const Agent *agent) const
{
    if (!agent)
        return {};
    QStringList parts;
    const QString role = rolePromptFor(agent);
    if (!role.isEmpty())
        parts << role;
    Workspace *ws = m_app->workspace();
    // Workers follow their orchestrator's workflow.
    QString workflowId = agent->workflowId();
    if (workflowId.isEmpty() && agent->role() == QLatin1String("worker"))
        if (Agent *p = m_app->agentById(agent->parentId()))
            workflowId = p->workflowId();
    const QString wf = ws->workflowPrompt(workflowId, agent->role());
    if (!wf.isEmpty())
        parts << wf + QStringLiteral("\n\nThe workflow is a living document: if it proves wrong or incomplete for this kind of work, propose a refinement "
                                     "with propose_workflow_update (the user approves). Adapt your plan as you learn more instead of following a stale one.");
    if (!agent->worktreeBranch().isEmpty())
        parts << QStringLiteral("# Your git worktree\nYou work in your own git worktree on branch `%1` (%2), separate from the main checkout. "
                                "Commit your work on this branch with clear messages when you finish; do not push, and do not switch branches.")
                     .arg(agent->worktreeBranch(), agent->worktreePath());
    if (agent->role() == QLatin1String("orchestrator")) {
        const QString menu = workerMenuText(const_cast<Agent *>(agent));
        if (!menu.isEmpty())
            parts << QStringLiteral("# Worker models\nChoose the engine + model for every worker yourself, from this list (quality tiers: god > great > medium > ok > bad):\n%1\n"
                                    "Match the tier to the job: god/great for hard design, tricky debugging or broad refactors; medium for typical feature work; "
                                    "ok for well-specified, mechanical tasks; bad only for trivial chores. Prefer the cheapest tier that will reliably succeed, "
                                    "and give a one-line model_reason.%2")
                         .arg(menu, agent->confirmSpawns() ? QStringLiteral(" The user confirms (and may change) each choice before the worker starts — "
                                                                             "propose a whole team with spawn_agents so they can review it at once.")
                                                           : QString());
    }
    if (agent->role() == QLatin1String("orchestrator"))
        // Kept constant so the prompt (and the prompt cache) survives relaunches; live numbers come from the tool.
        parts << QStringLiteral("# Usage\nBefore choosing models for a new team, call usage_status: it says whether Claude or Command Code "
                                "quota is about to expire unused (prefer using it) or will run out early (prefer cheaper tiers / the other engine), "
                                "and how much of the Cursor Agent plan is left.");
    if (agent->role() == QLatin1String("orchestrator") && !agent->workerPolicy().isEmpty())
        parts << QStringLiteral("# Allowed workers\nFor this task the user only allows these workers: %1. spawn_agent rejects anything else; "
                                "when you omit the model, the first allowed model is used.")
                     .arg(policyText(agent->workerPolicy()));
    if (!agent->expertId().isEmpty()) {
        const QVariantMap e = ws->expert(agent->expertId());
        const QString prompt = e.value(QStringLiteral("prompt")).toString();
        if (!prompt.isEmpty() || !e.value(QStringLiteral("skills")).toStringList().isEmpty()) {
            QString section = QStringLiteral("# Expert: %1\n%2").arg(e.value(QStringLiteral("name")).toString(), prompt);
            const QStringList skills = e.value(QStringLiteral("skills")).toStringList();
            if (!skills.isEmpty())
                section += QStringLiteral("\n\nSkills loaded for this work: %1. Use them whenever they apply.").arg(skills.join(QStringLiteral(", ")));
            section += QStringLiteral("\n\nKeep this expert improving: when you discover something durable that would make future runs better (a technique that "
                                      "worked, a project convention, a pitfall, a better procedure), propose it with propose_expert_update — concise, specific, "
                                      "and only what is genuinely useful. The user reviews each proposal.");
            parts << section;
        }
    }
    const QVariantMap pf = ws->productFor(agent->cwd());
    if (!pf.isEmpty()) {
        const QVariantMap product = pf.value(QStringLiteral("product")).toMap();
        const QVariantMap mine = pf.value(QStringLiteral("subproject")).toMap();
        QStringList siblings;
        for (const QVariant &v : product.value(QStringLiteral("subprojects")).toList()) {
            const QVariantMap sp = v.toMap();
            if (sp.value(QStringLiteral("name")).toString() != mine.value(QStringLiteral("name")).toString())
                siblings << QStringLiteral("%1 (%2, %3)").arg(sp.value(QStringLiteral("name")).toString(), sp.value(QStringLiteral("platform")).toString(),
                                                              sp.value(QStringLiteral("path")).toString());
        }
        parts << QStringLiteral("# Product: %1\nYou work in the %2 subproject (%3). Sibling subprojects: %4.\n"
                                "Smart dispatch: when you finish a change the siblings must mirror (API contract or data model changes, shared "
                                "behaviour, a UI change to replicate on the other platform), call dispatch_change with a clear summary and the "
                                "specifics they need. The user approves each port before it starts, and the workers' reports come back to you. "
                                "Don't dispatch purely internal changes.")
                     .arg(product.value(QStringLiteral("name")).toString(), mine.value(QStringLiteral("name")).toString(),
                          mine.value(QStringLiteral("platform")).toString(), siblings.join(QStringLiteral("; ")));
    }
    parts << QStringLiteral("# Screenshots\nDon't take or save screenshots unless the user or your task asks. When they do, add each image with "
                            "save_screenshot (or write it into %1) with a short caption. capture_screen grabs the user's screen only when they ask "
                            "you to look at or record it.")
                 .arg(ws->screenshotDir(agent->cwd()));
    if (m_app->codeIndex()->enabledFor(agent)) {
        parts << codeIndexPrompt(agent);
        const QString map = m_app->codeIndex()->orientation(agent->cwd()); // frozen with the rest for the conversation
        if (!map.isEmpty())
            parts << map;
    }
    const QString ctx = ws->contextPromptFor(agent->cwd());
    if (!ctx.isEmpty())
        parts << ctx;
    if (!agent->options().clientPrompt.trimmed().isEmpty()) // what the client program (heoagent) adds, last
        parts << agent->options().clientPrompt.trimmed();
    return parts.join(QStringLiteral("\n\n"));
}

// ---------------------------------------------------------------------------
// Spawning workers (with optional user confirmation)
// ---------------------------------------------------------------------------

QString OrchestrationHub::inheritedPermissionMode(const Agent *parent, const QString &engine, const QString &model) const
{
    const QString mode = parent ? ModelCaps::translatePermissionMode(parent->permissionMode(), parent->engine(), engine, model) : QString();
    return !mode.isEmpty() ? mode : m_app->defaultPermissionMode(engine, QStringLiteral("worker"));
}

void OrchestrationHub::parentPermissionModeChanged(Agent *parent, const QString &previous)
{
    // Workers that had the parent's old mode follow it; the rest keep theirs, capped at the new one.
    for (Agent *w : m_app->agents()->agents()) {
        const bool goalWorker = w->role() == QLatin1String("goal-worker");
        if (w->parentId() != parent->id() || (w->role() != QLatin1String("worker") && !goalWorker))
            continue;
        if (goalWorker && parent->permissionMode() == QLatin1String("plan"))
            continue; // a goal lead re-planning doesn't stop its workers' todos
        const QString now = inheritedPermissionMode(parent, w->engine(), w->model());
        const QString was = ModelCaps::translatePermissionMode(previous, parent->engine(), w->engine(), w->model());
        // Goal workers always run in their lead's mode (they get no say in it).
        const QString mode = goalWorker || w->permissionMode() == was ? now : capPermissionMode(w->engine(), w->permissionMode(), now);
        if (mode != w->permissionMode())
            w->setPermissionMode(mode);
    }
}

bool OrchestrationHub::prepareWorker(Agent *caller, const QJsonObject &spec, SpawnQueue::Proposal *p, QString *err) const
{
    auto str = [&](const char *k) { return spec.value(QLatin1String(k)).toString().trimmed(); };
    QString engine = str("engine").toLower();
    if (engine == QLatin1String("command-code") || engine == QLatin1String("command code") || engine == QLatin1String("commandcode"))
        engine = QStringLiteral("cmd");
    if (engine == QLatin1String("cursor-agent") || engine == QLatin1String("cursor agent") || engine == QLatin1String("agent"))
        engine = QStringLiteral("cursor");
    if (engine == QLatin1String("openai") || engine == QLatin1String("openai-codex"))
        engine = QStringLiteral("codex");
    if (engine == QLatin1String("open-code") || engine == QLatin1String("open code"))
        engine = QStringLiteral("opencode");
    if (engine != QLatin1String("cmd") && engine != QLatin1String("cursor") && engine != QLatin1String("codex")
        && engine != QLatin1String("opencode") && engine != QLatin1String("ollama"))
        engine = QStringLiteral("claude");
    const QString label = engineName(engine);
    const QString name = str("name");
    const QString who = name.isEmpty() ? QStringLiteral("worker") : name;

    const QVariantMap policy = caller->workerPolicy();
    QString model = str("model");
    if (!policy.isEmpty()) {
        if (!policy.contains(engine)) {
            *err = QStringLiteral("%1: the user does not allow %2 workers for this task. Allowed: %3.").arg(who, label, policyText(policy));
            return false;
        }
        const QStringList models = policy.value(engine).toStringList();
        if (!models.isEmpty() && !model.isEmpty() && !models.contains(model)) {
            *err = QStringLiteral("%1: model \"%2\" is not allowed for %3 workers. Allowed: %4.").arg(who, model, engine, models.join(QStringLiteral(", ")));
            return false;
        }
        if (model.isEmpty() && !models.isEmpty())
            model = models.first(); // default to the first allowed model
    }
    if (!m_app->engineAvailable(engine)) {
        *err = QStringLiteral("%1: %2 is not installed on this machine.").arg(who, label);
        return false;
    }
    const QString task = spec.value(QStringLiteral("task")).toString().trimmed();
    if (task.isEmpty()) {
        *err = QStringLiteral("%1: a task is required.").arg(who);
        return false;
    }
    QString cwd = str("cwd");
    if (cwd.startsWith(QLatin1Char('~')))
        cwd = QDir::homePath() + cwd.mid(1);
    if (!caller->box().isEmpty()) {
        // A boxed caller's worker runs in the same box: it names a folder as the box sees it, which must be one of the
        // box's folders (not its home), and is looked at only through BoxFs (a link there leads nowhere outside).
        Boxes *boxes = m_app->boxes();
        const Boxes::Box *b = boxes->box(caller->box());
        const QString callerCwd = boxes->inBoxPath(caller->box(), caller->cwd());
        const QString inBox = QDir::cleanPath(cwd.isEmpty() ? callerCwd : QFileInfo(cwd).isRelative() ? callerCwd + QLatin1Char('/') + cwd : cwd);
        const QString host = boxes->hostPath(caller->box(), inBox);
        const QString dir = host.isEmpty() ? QString() : boxes->boxDirFor(caller->box(), host);
        if (!b || dir.isEmpty() || dir == b->home) {
            *err = QStringLiteral("%1: %2 is not in your box's project folder (%3).").arg(who, inBox, b ? b->path : caller->box());
            return false;
        }
        if (!BoxFs::isDir(host)) {
            *err = QStringLiteral("%1: directory does not exist: %2").arg(who, inBox);
            return false;
        }
        cwd = host; // agents' folders are kept as the host has them
    } else if (cwd.isEmpty()) {
        cwd = caller->cwd();
    } else if (QFileInfo(cwd).isRelative()) {
        cwd = QDir(caller->cwd()).absoluteFilePath(cwd);
    }
    cwd = QDir::cleanPath(cwd);
    if (!caller->box().isEmpty()) {
        // checked above
    } else if (!QFileInfo(cwd).isDir()) {
        *err = QStringLiteral("%1: directory does not exist: %2").arg(who, cwd);
        return false;
    }
    if (caller->box().isEmpty() && !workerCwdAllowed(caller, cwd)) {
        *err = QStringLiteral("%1: %2 is outside your project (%3). Workers may only work in your project, its product's subprojects or "
                              "the user's projects.")
                   .arg(who, cwd, m_app->workspace()->projectFor(caller->cwd()));
        return false;
    }
    p->orchestratorId = caller->id();
    p->orchestratorName = caller->name();
    p->name = name;
    p->engine = p->proposedEngine = engine;
    p->model = p->proposedModel = model;
    p->task = task;
    p->cwd = cwd;
    p->isolation = str("isolation").toLower() == QLatin1String("worktree") ? QStringLiteral("worktree") : QString();
    // Workers inherit the caller's permission mode; it may ask for a stricter one, never a looser one.
    p->permissionMode = capPermissionMode(engine, str("permission_mode"), inheritedPermissionMode(caller, engine, model));
    p->effort = p->proposedEffort = ModelCaps::clampEffort(engine, model, str("effort"));
    p->reason = str("model_reason");
    if (engine == QLatin1String("claude")) {
        // Its workers stay on the account the orchestrator is kept on, unless it asks for another one (or "auto").
        const ClaudeAccounts *accounts = m_app->claudeAccounts();
        const QString asked = str("account");
        QString account = accounts->contains(caller->claudeAccountPin()) ? caller->claudeAccountPin() : QString();
        if (asked.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0) {
            account.clear();
        } else if (!asked.isEmpty()) {
            account = accounts->resolve(asked);
            if (account.isEmpty()) {
                QStringList names;
                for (const QVariant &v : accounts->accounts())
                    names << v.toMap().value(QStringLiteral("name")).toString();
                *err = QStringLiteral("%1: there is no Claude account \"%2\". Accounts: %3 (or \"auto\").").arg(who, asked, names.join(QStringLiteral(", ")));
                return false;
            }
        }
        p->account = p->proposedAccount = account;
    }
    return true;
}

QString OrchestrationHub::claudeAccountsText(Agent *caller) const
{
    const ClaudeAccounts *accounts = m_app->claudeAccounts();
    const QVariantMap counts = accounts->agentCounts();
    auto window = [](const QVariantMap &a, const char *key, const char *label) {
        const QString k = QLatin1String(key);
        if (!a.contains(k))
            return QStringLiteral("%1 unknown").arg(QLatin1String(label));
        const QDateTime resets = a.value(k + QStringLiteral("ResetsAt")).toDateTime();
        return QStringLiteral("%1 %2% used%3")
            .arg(QLatin1String(label))
            .arg(qRound(a.value(k).toDouble() * 100))
            .arg(resets.isValid() ? QStringLiteral(" (renews %1)").arg(resets.toString(QStringLiteral("ddd HH:mm"))) : QString());
    };
    QStringList lines{QStringLiteral("Claude accounts (spawn_agent's account field; auto picks the one marked):")};
    for (const QVariant &v : accounts->accounts()) {
        const QVariantMap a = v.toMap();
        const QString id = a.value(QStringLiteral("id")).toString();
        QStringList bits{window(a, "fiveHour", "5-hour"), window(a, "sevenDay", "weekly")};
        if (a.value(QStringLiteral("limited")).toBool())
            bits.prepend(QStringLiteral("LIMITED until %1").arg(a.value(QStringLiteral("limitedUntil")).toDateTime().toString(QStringLiteral("ddd HH:mm"))));
        if (a.value(QStringLiteral("active")).toBool())
            bits << QStringLiteral("in use for new agents");
        if (const int working = counts.value(id).toMap().value(QStringLiteral("working")).toInt())
            bits << QStringLiteral("%1 agent(s) working on it").arg(working);
        if (a.value(QStringLiteral("autoPick")).toBool())
            bits << QStringLiteral("← auto");
        if (caller && caller->claudeAccountPin() == id)
            bits << QStringLiteral("you are kept on it");
        lines << QStringLiteral("- %1: %2").arg(a.value(QStringLiteral("name")).toString(), bits.join(QStringLiteral(" · ")));
    }
    return lines.join(QLatin1Char('\n'));
}

QString OrchestrationHub::spawnLimitError(Agent *caller, int count, bool countRequest)
{
    const int maxLive = m_app->setting(QStringLiteral("agents/maxLive"), 32).toInt();
    const int maxPerOrchestrator = caller->maxWorkers() >= 0 ? caller->maxWorkers()
                                                             : m_app->setting(QStringLiteral("orchestrator/maxLiveWorkers"), 12).toInt();
    const int maxPerMinute = m_app->setting(QStringLiteral("orchestrator/maxSpawnsPerMinute"), 12).toInt();
    int live = 0, mine = 0;
    for (Agent *a : m_app->agents()->agents()) {
        if (!a->isAlive())
            continue;
        ++live;
        if (a->parentId() == caller->id() && a->role() == QLatin1String("worker"))
            ++mine;
    }
    if (maxLive > 0 && live + count > maxLive)
        return QStringLiteral("%1 agents are already running (limit %2). Stop finished workers (stop_agent) or ask the user to raise the "
                              "limit in Settings.")
            .arg(live)
            .arg(maxLive);
    if (maxPerOrchestrator > 0 && mine + count > maxPerOrchestrator)
        return QStringLiteral("you already have %1 running workers (limit %2 per orchestrator). Reuse them with send_message or stop "
                              "finished ones with stop_agent.")
            .arg(mine)
            .arg(maxPerOrchestrator);
    if (countRequest && maxPerMinute > 0) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        QList<qint64> &times = m_spawnTimes[caller->id()];
        times.removeIf([now](qint64 t) { return now - t > 60000; });
        if (times.size() + count > maxPerMinute)
            return QStringLiteral("too many workers requested in the last minute (limit %1). Wait for the ones you started.").arg(maxPerMinute);
        for (int i = 0; i < count; ++i)
            times << now;
    }
    return {};
}

bool OrchestrationHub::workerCwdAllowed(Agent *caller, const QString &dir) const
{
    if (m_app->setting(QStringLiteral("orchestrator/workerCwdScope"), QStringLiteral("project")).toString() == QLatin1String("any"))
        return true;
    Workspace *ws = m_app->workspace();
    const QString canon = QFileInfo(dir).canonicalFilePath().isEmpty() ? QDir::cleanPath(dir) : QFileInfo(dir).canonicalFilePath();
    const auto inside = [&canon](const QString &rootIn) {
        if (rootIn.isEmpty())
            return false;
        const QString root = QFileInfo(rootIn).canonicalFilePath().isEmpty() ? QDir::cleanPath(rootIn) : QFileInfo(rootIn).canonicalFilePath();
        // The home directory or / as a "project" would allow everything: never count those.
        if (root == QDir::homePath() || root == QDir::rootPath())
            return canon == root;
        return canon == root || canon.startsWith(root + QLatin1Char('/'));
    };
    // The caller's own project and working directory (worktrees belong to their repository).
    if (inside(ws->projectFor(caller->cwd())) || inside(caller->cwd()) || inside(caller->worktreePath()))
        return true;
    // Sibling subprojects of the caller's product, and projects the user works in or pinned.
    const QVariantMap product = ws->productFor(caller->cwd()).value(QStringLiteral("product")).toMap();
    for (const QVariant &sp : product.value(QStringLiteral("subprojects")).toList())
        if (inside(sp.toMap().value(QStringLiteral("path")).toString()))
            return true;
    for (const QVariant &p : ws->projects())
        if (inside(p.toMap().value(QStringLiteral("path")).toString()))
            return true;
    return false;
}

QString OrchestrationHub::launchWorker(Agent *caller, const SpawnQueue::Proposal &p, bool *ok)
{
    *ok = false;
    // Batches approved later still respect the live-agent caps.
    if (const QString limit = spawnLimitError(caller, 1, false); !limit.isEmpty())
        return QStringLiteral("%1: not started — %2").arg(p.name.isEmpty() ? QStringLiteral("worker") : p.name, limit);
    Agent::Options o;
    o.engine = p.engine;
    o.role = QStringLiteral("worker");
    o.parentId = caller->id();
    o.name = p.name;
    o.cwd = p.cwd;
    o.model = p.model;
    o.effort = p.effort;
    // Proposals without a mode (smart dispatch) inherit the caller's.
    const QString mode = p.permissionMode.isEmpty() ? inheritedPermissionMode(caller, o.engine, o.model) : p.effectivePermissionMode();
    o.permissionMode = m_app->permissionModesFor(o.engine).contains(mode) ? mode : m_app->defaultPermissionMode(o.engine, o.role);
    o.task = p.task;
    o.workflowId = caller->workflowId();
    if (o.engine == QLatin1String("claude"))
        o.claudeAccountPin = m_app->claudeAccounts()->contains(p.account) ? p.account : QString();
    const QString who = p.name.isEmpty() ? QStringLiteral("worker") : p.name;
    QVariantMap worktree;
    if (p.isolation == QLatin1String("worktree")) {
        worktree = m_app->workspace()->planWorktree(o.cwd, who);
        if (!worktree.value(QStringLiteral("ok")).toBool())
            return QStringLiteral("%1: could not create a worktree: %2").arg(who, worktree.value(QStringLiteral("error")).toString());
        o.cwd = worktree.value(QStringLiteral("path")).toString();
        o.worktreePath = worktree.value(QStringLiteral("worktree")).toString();
        o.worktreeBranch = worktree.value(QStringLiteral("branch")).toString();
    }
    // With a worktree, the worker starts (and gets its task) once git has created it, off the GUI thread.
    Agent *w = m_app->spawn(o, /*start=*/worktree.isEmpty());
    if (!w)
        return QStringLiteral("%1: failed to start.").arg(who);
    if (worktree.isEmpty()) {
        post(caller->id(), w->id(), p.task, QStringLiteral("task"));
    } else {
        w->setStatus(QStringLiteral("starting"), QStringLiteral("Creating its git worktree…"));
        QPointer<Agent> guard(w);
        const QString callerId = caller->id(), task = p.task;
        m_app->workspace()->createWorktree(worktree, [this, guard, callerId, task, who](const QVariantMap &wt) {
            if (!guard)
                return;
            if (!wt.value(QStringLiteral("ok")).toBool()) {
                const QString err = wt.value(QStringLiteral("error")).toString();
                guard->setError(QStringLiteral("Couldn't create a git worktree: %1").arg(err));
                post(QStringLiteral("user"), callerId, QStringLiteral("Worker %1 (id %2) could not start: creating its git worktree failed: %3").arg(who, guard->id(), err));
                return;
            }
            guard->start();
            post(callerId, guard->id(), task, QStringLiteral("task"));
        });
    }
    *ok = true;
    QString where = m_app->shortenPath(w->cwd());
    if (!o.worktreeBranch.isEmpty())
        where = QStringLiteral("its own git worktree %1 on branch %2 (merge it from your checkout with `git merge %2` when it is done)")
                    .arg(m_app->shortenPath(o.worktreePath), o.worktreeBranch);
    QString line = QStringLiteral("Spawned %1 (id %2, %3%4%5, permission mode %6) in %7.")
                       .arg(w->name(), w->id(), w->engineLabel(), o.model.isEmpty() ? QString() : QStringLiteral(" · ") + o.model,
                            w->effort().isEmpty() ? QString() : QStringLiteral(" · effort ") + w->effort(), w->permissionMode(), where);
    if (p.engine != p.proposedEngine || p.model != p.proposedModel)
        line += QStringLiteral(" (You proposed %1%2; the user changed it.)")
                    .arg(engineName(p.proposedEngine),
                         p.proposedModel.isEmpty() ? QString() : QStringLiteral(" · ") + p.proposedModel);
    else if (p.effort != p.proposedEffort)
        line += QStringLiteral(" (You proposed effort %1; the user changed it.)")
                    .arg(p.proposedEffort.isEmpty() ? QStringLiteral("default") : p.proposedEffort);
    if (const ClaudeAccounts *accounts = m_app->claudeAccounts(); o.engine == QLatin1String("claude") && accounts->hasExtra()) {
        const QString on = o.claudeAccountPin.isEmpty() ? w->claudeAccountInUse() : o.claudeAccountPin;
        if (!on.isEmpty())
            line += QStringLiteral(" Claude account: %1%2.").arg(accounts->nameOf(on), o.claudeAccountPin.isEmpty() ? QStringLiteral(" (auto)") : QString());
        if (p.account != p.proposedAccount)
            line += QStringLiteral(" (The user changed the account.)");
    }
    return line;
}

void OrchestrationHub::spawnWorkers(Agent *caller, Conn *conn, const QJsonValue &requestId, const QList<QJsonObject> &specs,
                                    std::function<void(bool, const QString &)> done)
{
    QList<SpawnQueue::Proposal> proposals;
    QStringList errors;
    for (const QJsonObject &spec : specs) {
        SpawnQueue::Proposal p;
        QString err;
        if (prepareWorker(caller, spec, &p, &err))
            proposals << p;
        else
            errors << err;
    }
    if (!errors.isEmpty()) {
        done(false, QStringLiteral("Nothing was spawned:\n- ") + errors.join(QStringLiteral("\n- ")));
        return;
    }
    if (const QString limit = spawnLimitError(caller, int(proposals.size()), true); !limit.isEmpty()) {
        done(false, QStringLiteral("Nothing was spawned: ") + limit);
        return;
    }
    const QString tail = QStringLiteral("\nTheir messages and final reports will be pushed to you automatically.");
    if (!caller->confirmSpawns()) {
        QStringList lines;
        bool anyOk = false;
        for (const auto &p : std::as_const(proposals)) {
            bool ok = false;
            lines << launchWorker(caller, p, &ok);
            anyOk |= ok;
        }
        done(anyOk, lines.join(QLatin1Char('\n')) + (anyOk ? tail : QString()));
        return;
    }
    // Hold for the user's confirmation; the tool call returns once every proposal is decided.
    QPointer<Agent> guard(caller);
    auto batchId = std::make_shared<QString>();
    *batchId = m_app->spawnQueue()->addBatch(proposals, [this, guard, done, tail, batchId](const QList<SpawnQueue::Proposal> &decided) {
        m_spawnBatches.remove(*batchId);
        if (!guard) {
            return;
        }
        QStringList lines;
        int accepted = 0;
        for (const auto &p : decided) {
            if (p.state == QLatin1String("accepted")) {
                bool ok = false;
                lines << launchWorker(guard, p, &ok);
                accepted += ok ? 1 : 0;
            } else {
                lines << QStringLiteral("%1: declined by the user%2.").arg(p.name.isEmpty() ? QStringLiteral("worker") : p.name,
                                                                          p.rejectReason.isEmpty() ? QString() : QStringLiteral(" — ") + p.rejectReason);
            }
        }
        done(true, lines.join(QLatin1Char('\n')) + (accepted ? tail : QStringLiteral("\nNo workers were started.")));
    });
    m_spawnBatches.insert(*batchId, {conn, requestId});
}

void OrchestrationHub::dropSpawnBatches(std::function<bool(Conn *, const QJsonValue &)> pred)
{
    const auto batches = m_spawnBatches;
    for (auto it = batches.begin(); it != batches.end(); ++it)
        if (pred(it.value().first, it.value().second)) {
            m_spawnBatches.remove(it.key());
            m_app->spawnQueue()->dropBatch(it.key());
        }
}

QString OrchestrationHub::workerMenuText(Agent *orchestrator) const
{
    QStringList lines;
    for (const QVariant &v : m_app->workerModelMenu(orchestrator)) {
        const QVariantMap m = v.toMap();
        const QString tier = m.value(QStringLiteral("tier")).toString();
        const QStringList efforts = m.value(QStringLiteral("efforts")).toStringList();
        lines << QStringLiteral("- engine \"%1\", model \"%2\" — tier: %3 — effort: %4")
                     .arg(m.value(QStringLiteral("engine")).toString(), m.value(QStringLiteral("model")).toString(),
                          tier.isEmpty() ? QStringLiteral("unrated") : tier,
                          efforts.isEmpty() ? QStringLiteral("not supported") : efforts.join(QLatin1Char('|')));
    }
    return lines.join(QLatin1Char('\n'));
}

QString OrchestrationHub::backlogListText() const
{
    QStringList lines;
    for (const QVariant &v : m_app->backlogs()->backlogs()) {
        const QVariantMap b = v.toMap();
        const QVariantMap c = b.value(QStringLiteral("counts")).toMap();
        const QString desc = b.value(QStringLiteral("description")).toString().simplified();
        lines << QStringLiteral("- \"%1\" (id %2, project %3) · expert %4 · %5 todo, %6 done%7%8")
                     .arg(b.value(QStringLiteral("name")).toString(), b.value(QStringLiteral("id")).toString(),
                          m_app->shortenPath(b.value(QStringLiteral("projectPath")).toString()), b.value(QStringLiteral("expertName")).toString(),
                          c.value(QStringLiteral("todo")).toString(), c.value(QStringLiteral("done")).toString(),
                          b.value(QStringLiteral("running")).toBool() ? QStringLiteral(", running") : QString(),
                          desc.isEmpty() ? QString() : QStringLiteral(": ") + desc);
    }
    return lines.join(QLatin1Char('\n'));
}

// ---------------------------------------------------------------------------
// Each conversation keeps the system prompt and tools it started with
// ---------------------------------------------------------------------------

QString OrchestrationHub::sessionPrefixFile(const QString &agentId, const QString &suffix) const
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/.local/share/Orchestrator");
    return base + QStringLiteral("/prompt-prefixes/") + agentId + suffix;
}

void OrchestrationHub::saveSessionPrefix(const QString &agentId) const
{
    const auto it = m_sessionPrefixes.constFind(agentId);
    if (it == m_sessionPrefixes.cend() || !m_app->persists())
        return;
    // On disk so a restart, a handover or "Resume all" continues the conversation with the same prefix.
    const QJsonObject o{{QStringLiteral("sessionId"), it->sessionId},
                        {QStringLiteral("systemPrompt"), it->systemPrompt},
                        {QStringLiteral("tools"), it->tools},
                        {QStringLiteral("expertDir"), it->expertDir},
                        {QStringLiteral("capabilities"), QJsonObject::fromVariantMap(it->capabilities)}};
    AgentUtil::writeFileAtomic(sessionPrefixFile(agentId), QJsonDocument(o).toJson(QJsonDocument::Compact));
}

OrchestrationHub::SessionPrefix *OrchestrationHub::storedSessionPrefix(const QString &agentId)
{
    auto it = m_sessionPrefixes.find(agentId);
    if (it == m_sessionPrefixes.end()) {
        const QString path = sessionPrefixFile(agentId);
        const QJsonObject o = m_app->persists() && QFileInfo::exists(path) ? AgentUtil::readJsonFile(path).object() : QJsonObject();
        if (!o.contains(QStringLiteral("tools")))
            return nullptr;
        const QString expertDir = o.value(QStringLiteral("expertDir")).toString();
        if (!expertDir.isEmpty() && !QFileInfo(expertDir).isDir())
            return nullptr; // the skills snapshot is gone: start over
        it = m_sessionPrefixes.insert(agentId, {o.value(QStringLiteral("sessionId")).toString(), o.value(QStringLiteral("systemPrompt")).toString(),
                                                o.value(QStringLiteral("tools")).toArray(), expertDir,
                                                o.value(QStringLiteral("capabilities")).toObject().toVariantMap()});
    }
    return &it.value();
}

OrchestrationHub::SessionPrefix OrchestrationHub::sessionPrefix(const Agent *agent)
{
    SessionPrefix *p = storedSessionPrefix(agent->id());
    if (!p || p->sessionId != agent->sessionId()) {
        SessionPrefix fresh{agent->sessionId(), systemPromptFor(agent), toolDefs(agent), {}, m_app->resolveCapabilities(agent->options())};
        Workspace *ws = m_app->workspace();
        if (ws->expertHasSkills(agent->expertId())) {
            // Skills are listed in the prompt too: the session loads a copy, so an edited expert doesn't change it.
            fresh.expertDir = ws->expertDir(agent->expertId());
            const QString copy = sessionPrefixFile(agent->id(), QStringLiteral(".expert"));
            if (m_app->persists() && QDir(copy).removeRecursively()
                && AgentUtil::copyTree(fresh.expertDir + QStringLiteral("/.claude-plugin"), copy + QStringLiteral("/.claude-plugin"))
                && AgentUtil::copyTree(fresh.expertDir + QStringLiteral("/skills"), copy + QStringLiteral("/skills")))
                fresh.expertDir = copy;
        }
        p = &m_sessionPrefixes.insert(agent->id(), fresh).value();
        saveSessionPrefix(agent->id());
    }
    return *p;
}

QString OrchestrationHub::sessionSystemPrompt(const Agent *agent)
{
    return agent ? sessionPrefix(agent).systemPrompt : QString();
}

QJsonArray OrchestrationHub::sessionToolDefs(const Agent *agent)
{
    return agent ? sessionPrefix(agent).tools : QJsonArray();
}

QString OrchestrationHub::sessionExpertDir(const Agent *agent)
{
    return agent ? sessionPrefix(agent).expertDir : QString();
}

QVariantMap OrchestrationHub::sessionCapabilities(const Agent *agent)
{
    return agent ? sessionPrefix(agent).capabilities : QVariantMap();
}

void OrchestrationHub::resetSessionPrefix(const Agent *agent)
{
    m_sessionPrefixes.remove(agent->id());
    if (!m_app->persists())
        return; // --demo shares the data directory: leave the real agents' files alone
    QFile::remove(sessionPrefixFile(agent->id()));
    QDir(sessionPrefixFile(agent->id(), QStringLiteral(".expert"))).removeRecursively();
}

void OrchestrationHub::pruneSessionPrefixes()
{
    if (!m_app->persists())
        return;
    const QDir dir(QFileInfo(sessionPrefixFile(QStringLiteral("x"))).path());
    for (const QFileInfo &fi : dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (m_app->agentById(fi.fileName().section(QLatin1Char('.'), 0, 0)))
            continue;
        if (fi.isDir())
            QDir(fi.filePath()).removeRecursively(); // an expert skills snapshot
        else
            QFile::remove(fi.filePath());
    }
}

void OrchestrationHub::agentSessionIdChanged(const Agent *agent)
{
    if (agent->sessionId().isEmpty()) {
        resetSessionPrefix(agent); // cleared: the next conversation starts with the current prompt and tools
        return;
    }
    // Same conversation under a new id (a rewound branch, the id a first Command Code run reports): same prefix.
    SessionPrefix *p = storedSessionPrefix(agent->id());
    if (!p || p->sessionId == agent->sessionId())
        return;
    p->sessionId = agent->sessionId();
    saveSessionPrefix(agent->id());
}

// ---------------------------------------------------------------------------
// Tools every agent gets (screenshots; smart dispatch inside a product)
// ---------------------------------------------------------------------------

QJsonArray OrchestrationHub::toolDefs(const Agent *agent) const
{
    QJsonArray tools = hubToolDefs(agent);
    if (!agent || agent->options().clientTools.isEmpty())
        return tools;
    // A client's tools follow the app's (whose names win). Fixed for the agent's life, like the rest of its prefix.
    QStringList names;
    for (const QJsonValue &t : std::as_const(tools))
        names << t.toObject().value(QStringLiteral("name")).toString();
    for (const QJsonValue &t : ClientApi::toolDefsOf(agent))
        if (!names.contains(t.toObject().value(QStringLiteral("name")).toString()))
            tools << t;
    return tools;
}

QJsonArray OrchestrationHub::hubToolDefs(const Agent *agent) const
{
    QJsonArray tools = roleToolDefs(agent);
    if (!agent)
        return tools;
    tools << toolDef(QStringLiteral("save_screenshot"),
                     QStringLiteral("Add an image to the user's screenshots gallery, with a caption. Only when the user or your task asked for a screenshot."),
                     schema({{QStringLiteral("path"), prop(QStringLiteral("string"), QStringLiteral("Path of the image file (absolute or relative to your working directory)."))},
                             {QStringLiteral("caption"), prop(QStringLiteral("string"), QStringLiteral("Short caption: what it shows and why."))}},
                            {QStringLiteral("path")}),
                     true);
    tools << toolDef(QStringLiteral("capture_screen"),
                     QStringLiteral("Take a screenshot of the user's screen (or a region) into the gallery. Use it when asked to look at or record what is on screen."),
                     schema({{QStringLiteral("caption"), prop(QStringLiteral("string"), QStringLiteral("Short caption."))},
                             {QStringLiteral("region"), prop(QStringLiteral("string"), QStringLiteral("Optional region \"x,y wxh\" in screen pixels."))}}),
                     true);
    tools << toolDef(QStringLiteral("propose_context_update"),
                     QStringLiteral("Propose a change to this project's shared context notes (injected into every agent working here) — e.g. a convention, "
                                    "command or pitfall every agent should know. The user approves it. Pass the full new text."),
                     schema({{QStringLiteral("summary"), prop(QStringLiteral("string"), QStringLiteral("What you learned and why every agent should know it."))},
                             {QStringLiteral("markdown"), prop(QStringLiteral("string"), QStringLiteral("The complete new project context (keep what is still valid)."))}},
                            {QStringLiteral("summary"), QStringLiteral("markdown")}),
                     true);
    if (!agent->expertId().isEmpty()) {
        QJsonObject skillItem = schema({{QStringLiteral("name"), prop(QStringLiteral("string"), QStringLiteral("Skill name (existing name = replace it)."))},
                                        {QStringLiteral("description"), prop(QStringLiteral("string"), QStringLiteral("What it does and when to use it."))},
                                        {QStringLiteral("body"), prop(QStringLiteral("string"), QStringLiteral("Full SKILL.md body (markdown)."))}},
                                       {QStringLiteral("name"), QStringLiteral("description"), QStringLiteral("body")});
        tools << toolDef(QStringLiteral("propose_expert_update"),
                         QStringLiteral("Improve the expert you are running as, for its future runs: a technique that worked, a convention, a pitfall to avoid, a "
                                        "better procedure. The user approves the change. Pass the full new preprompt and/or skills to add or replace."),
                         schema({{QStringLiteral("summary"), prop(QStringLiteral("string"), QStringLiteral("What you learned and why it makes the expert better."))},
                                 {QStringLiteral("prompt"), prop(QStringLiteral("string"), QStringLiteral("Optional: the complete new preprompt."))},
                                 {QStringLiteral("upsert_skills"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), skillItem}}}},
                                {QStringLiteral("summary")}),
                         true);
    }
    QString wfId = agent->workflowId();
    if (wfId.isEmpty() && agent->role() == QLatin1String("worker"))
        if (Agent *p = m_app->agentById(agent->parentId()))
            wfId = p->workflowId();
    if (!wfId.isEmpty())
        tools << toolDef(QStringLiteral("propose_workflow_update"),
                         QStringLiteral("Propose a refinement to the team workflow you follow when it proved wrong, incomplete or improvable. The user approves it; "
                                        "built-in workflows are saved as the user's own refined copy."),
                         schema({{QStringLiteral("summary"), prop(QStringLiteral("string"), QStringLiteral("What didn't work / what to change, and why."))},
                                 {QStringLiteral("body"), prop(QStringLiteral("string"), QStringLiteral("The complete new workflow text."))}},
                                {QStringLiteral("summary"), QStringLiteral("body")}),
                         true);
    if (m_app->codeIndex()->enabledFor(agent)) {
        // The code index. Fixed text, like every description here: they head the prompt cache. Always loaded: Claude Code
        // otherwise defers MCP tools behind ToolSearch, and agents skip a tool they'd have to load first and grep instead.
        const qsizetype firstCodeTool = tools.size();
        const QJsonObject repos{{QStringLiteral("type"), QStringLiteral("array")},
                                {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                                {QStringLiteral("description"), QStringLiteral("In a folder of git repositories (the project map lists them): only these "
                                                                               "repositories, by name (default: all). With path: that directory inside each.")}};
        tools << toolDef(QStringLiteral("code_search"),
                         QStringLiteral("Search this project's code index: the definitions (functions, classes, methods, QML objects, doc sections) "
                                        "that matter for a task or question, ranked, with path:line spans, one-line descriptions and the key lines "
                                        "of the top hits inlined. Use it first to locate or understand code, instead of grep + opening files."),
                         schema({{QStringLiteral("query"), prop(QStringLiteral("string"), QStringLiteral("What you need, in words and/or identifiers (e.g. \"where are permission prompts answered\", \"SpawnQueue addBatch\")."))},
                                 {QStringLiteral("limit"), prop(QStringLiteral("integer"), QStringLiteral("How many results (default 6, at most 15)."))},
                                 {QStringLiteral("path"), prop(QStringLiteral("string"), QStringLiteral("Only under this directory (relative to the project root)."))},
                                 {QStringLiteral("repos"), repos},
                                 {QStringLiteral("source"), prop(QStringLiteral("boolean"), QStringLiteral("Inline code for the top 3 hits (default true)."))}},
                                {QStringLiteral("query")}),
                         true);
        tools << toolDef(QStringLiteral("file_outline"),
                         QStringLiteral("A file's whole API without reading it: summary, imports, and every definition with its line span, signature "
                                        "and a one-line description, for about a tenth of the file's tokens. Then read only the span you need."),
                         schema({{QStringLiteral("path"), prop(QStringLiteral("string"), QStringLiteral("File path: absolute, relative, or a unique file name."))}},
                                {QStringLiteral("path")}),
                         true);
        tools << toolDef(QStringLiteral("find_references"),
                         QStringLiteral("Exact cross-references from the code index. direction \"in\" (default): every line that uses the symbol, grouped "
                                        "by the definition it is in; run it before changing a symbol. direction \"out\": what the symbol's definition "
                                        "uses. depth 2 or more follows the chain: the blast radius of a change."),
                         schema({{QStringLiteral("symbol"), prop(QStringLiteral("string"), QStringLiteral("Name, optionally qualified (Class::method, module.func)."))},
                                 {QStringLiteral("direction"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                                                                           {QStringLiteral("enum"), QJsonArray{QStringLiteral("in"), QStringLiteral("out")}},
                                                                           {QStringLiteral("description"), QStringLiteral("\"in\": who uses it (default); \"out\": what it uses.")}}},
                                 {QStringLiteral("depth"), prop(QStringLiteral("integer"), QStringLiteral("Levels to follow: 1 (default) lists every use; 2-50 lists the definitions reached, level by level."))},
                                 {QStringLiteral("path"), prop(QStringLiteral("string"), QStringLiteral("Only in files under this directory."))},
                                 {QStringLiteral("repos"), repos}},
                                {QStringLiteral("symbol")}),
                         true);
        tools << toolDef(QStringLiteral("code_map"),
                         QStringLiteral("Where things live and how files connect, from the reference graph and the file summaries (no code). "
                                        "No arguments: the project's directories, their main files and what they do, the most-used definitions. "
                                        "path = a directory: its files with one-line summaries. path = a file: what it depends on and what "
                                        "depends on it, with summaries (what else a change there touches). query: the files that make up a "
                                        "feature or flow and how they connect (to plan a change across files)."),
                         schema({{QStringLiteral("path"), prop(QStringLiteral("string"), QStringLiteral("A directory to list, or a file to show its neighbours."))},
                                 {QStringLiteral("query"), prop(QStringLiteral("string"), QStringLiteral("A feature or flow in words (e.g. \"permission prompts\"): the files involved."))},
                                 {QStringLiteral("repos"), repos}}),
                         true);
        tools << toolDef(QStringLiteral("ask_files"),
                         QStringLiteral("Ask a small, cheap model a question about files you have NOT read, instead of reading them yourself: it reads "
                                        "them whole and answers briefly with path:line references. For \"where/how does this file do X\" or \"does it "
                                        "handle Y\". Not for files you are about to edit (read those) or files already in your context."),
                         schema({{QStringLiteral("paths"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                                                                       {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                                                                       {QStringLiteral("description"), QStringLiteral("The files to read (1-8; absolute or relative paths).")}}},
                                 {QStringLiteral("question"), prop(QStringLiteral("string"), QStringLiteral("The question, specific and self-contained."))}},
                                {QStringLiteral("paths"), QStringLiteral("question")}),
                         true);
        for (qsizetype i = firstCodeTool; i < tools.size(); ++i) {
            QJsonObject d = tools.at(i).toObject();
            d.insert(QStringLiteral("alwaysLoad"), true);
            tools[i] = d;
        }
    }
    if (agent->role() != QLatin1String("backlog-planner")) {
        // Every agent can queue work on the user's backlogs. Nothing live in these descriptions (no backlog list, no
        // names): tool definitions head the prompt cache, so a change would make every session re-read its conversation.
        QJsonObject item = schema({{QStringLiteral("title"), prop(QStringLiteral("string"), QStringLiteral("Short, specific title."))},
                                   {QStringLiteral("details"), prop(QStringLiteral("string"), QStringLiteral("Brief description: what to do, where, and why (acceptance criteria if useful)."))}},
                                  {QStringLiteral("title"), QStringLiteral("details")});
        const QString mine = agent->backlogId().isEmpty() ? QString() : QStringLiteral(" Defaults to the backlog you are working on.");
        tools << toolDef(QStringLiteral("add_to_backlog"),
                         QStringLiteral("Add work items to one of the user's backlogs (work queues an expert agent works through) — e.g. follow-up work you "
                                        "noticed but shouldn't do now. Call list_backlogs first to see the backlogs (name, id, project, purpose). Items "
                                        "wait in the backlog until the user approves them; this returns at once, so carry on with your own work."),
                         schema({{QStringLiteral("backlog"), prop(QStringLiteral("string"), QStringLiteral("Backlog name or id, from list_backlogs.") + mine)},
                                 {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), item}}}},
                                agent->backlogId().isEmpty() ? QStringList{QStringLiteral("backlog"), QStringLiteral("items")} : QStringList{QStringLiteral("items")}),
                         false);
        tools << toolDef(QStringLiteral("list_backlogs"), QStringLiteral("List the user's backlogs: name, id, project, purpose and item counts."),
                         schema({}), true);
    }
    const QVariantMap pf = m_app->workspace()->productFor(agent->cwd());
    if (!pf.isEmpty()) {
        tools << toolDef(QStringLiteral("list_subprojects"), QStringLiteral("List the subprojects of the product you are working in (name, platform, path)."),
                         schema({}), true);
        tools << toolDef(QStringLiteral("dispatch_change"),
                         QStringLiteral("Smart dispatch: after you finish a change that the product's other subprojects must mirror (an API contract, shared "
                                        "behaviour, a UI change to replicate on another platform), propose porting it — one worker per target subproject. "
                                        "The user approves (and may edit) each before it starts; the workers' reports are pushed back to you."),
                         schema({{QStringLiteral("targets"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                                                                         {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
                                                                         {QStringLiteral("description"), QStringLiteral("Subproject names to update (empty = all other subprojects).")}}},
                                 {QStringLiteral("summary"), prop(QStringLiteral("string"), QStringLiteral("One paragraph: what changed and why."))},
                                 {QStringLiteral("details"), prop(QStringLiteral("string"), QStringLiteral("Specifics the other platforms need: endpoints/fields/types, behaviour, UI details, file references in your subproject."))}},
                                {QStringLiteral("summary")}),
                         false);
    }
    if (agent->engine() == QLatin1String("cursor") && agent->role() != QLatin1String("orchestrator")) {
        // A Cursor worker's orchestrator MCP server exists only for the code index (see ccToolHint: no team tools).
        QJsonArray codeOnly;
        for (const QJsonValue &t : std::as_const(tools))
            if (CodeIndex::isTool(t.toObject().value(QStringLiteral("name")).toString()))
                codeOnly << t;
        return codeOnly;
    }
    return tools;
}

void OrchestrationHub::dispatchChange(Agent *source, const QStringList &targetsIn, const QString &summary, const QString &details,
                                      std::function<void(bool, const QString &)> done, Conn *conn, const QJsonValue &requestId)
{
    auto finish = [done](bool ok, const QString &text) {
        if (done)
            done(ok, text);
    };
    const QVariantMap pf = m_app->workspace()->productFor(source->cwd());
    if (pf.isEmpty()) {
        finish(false, QStringLiteral("This agent is not working inside a product with subprojects."));
        return;
    }
    const QVariantMap product = pf.value(QStringLiteral("product")).toMap();
    const QVariantMap from = pf.value(QStringLiteral("subproject")).toMap();
    QStringList targets;
    for (const QString &t : targetsIn)
        if (!t.trimmed().isEmpty())
            targets << t.trimmed().toLower();
    QList<SpawnQueue::Proposal> proposals;
    for (const QVariant &v : product.value(QStringLiteral("subprojects")).toList()) {
        const QVariantMap sp = v.toMap();
        const QString name = sp.value(QStringLiteral("name")).toString();
        if (name == from.value(QStringLiteral("name")).toString())
            continue;
        if (!targets.isEmpty() && !targets.contains(name.toLower()) && !targets.contains(sp.value(QStringLiteral("platform")).toString().toLower()))
            continue;
        if (!QFileInfo(sp.value(QStringLiteral("path")).toString()).isDir())
            continue;
        SpawnQueue::Proposal p;
        p.orchestratorId = source->id();
        p.orchestratorName = source->name();
        p.name = QStringLiteral("%1-port").arg(slugName(name));
        p.engine = p.proposedEngine = product.value(QStringLiteral("dispatchEngine")).toString().isEmpty()
                                          ? source->engine() : product.value(QStringLiteral("dispatchEngine")).toString();
        p.model = p.proposedModel = product.value(QStringLiteral("dispatchModel")).toString().isEmpty()
                                        ? source->model() : product.value(QStringLiteral("dispatchModel")).toString();
        p.cwd = sp.value(QStringLiteral("path")).toString();
        p.reason = QStringLiteral("Mirror the change from %1 (%2) in %3 (%4).")
                       .arg(from.value(QStringLiteral("name")).toString(), from.value(QStringLiteral("platform")).toString(), name,
                            sp.value(QStringLiteral("platform")).toString());
        p.task = QStringLiteral("# Port a change from %1 (%2)\n"
                                "The %1 subproject of %3 (%4) just changed:\n\n%5\n%6\n"
                                "Your job: make the equivalent change in this subproject — %7 (%8, %9) — so the product stays consistent. "
                                "Adapt it to this platform's idioms and architecture instead of copying code. If you need specifics, look at the "
                                "change itself in %4 (e.g. its git diff / latest commits). When done, report what you changed, how you verified it, "
                                "and anything that could not be mirrored.")
                     .arg(from.value(QStringLiteral("name")).toString(), from.value(QStringLiteral("platform")).toString(),
                          product.value(QStringLiteral("name")).toString(), from.value(QStringLiteral("path")).toString(), summary.trimmed(),
                          details.trimmed().isEmpty() ? QString() : QStringLiteral("\nDetails:\n") + details.trimmed() + QLatin1Char('\n'),
                          name, sp.value(QStringLiteral("platform")).toString(), sp.value(QStringLiteral("path")).toString());
        proposals << p;
    }
    if (proposals.isEmpty()) {
        finish(false, QStringLiteral("No matching sibling subprojects to dispatch to."));
        return;
    }
    // Dispatches always wait for the user's approval.
    QPointer<Agent> guard(source);
    auto batchId = std::make_shared<QString>();
    *batchId = m_app->spawnQueue()->addBatch(proposals, [this, guard, finish, batchId](const QList<SpawnQueue::Proposal> &decided) {
        m_spawnBatches.remove(*batchId);
        if (!guard)
            return;
        QStringList lines;
        int started = 0;
        for (const auto &p : decided) {
            if (p.state == QLatin1String("accepted")) {
                bool ok = false;
                lines << launchWorker(guard, p, &ok);
                started += ok ? 1 : 0;
            } else {
                lines << QStringLiteral("%1: declined by the user%2.").arg(p.name, p.rejectReason.isEmpty() ? QString() : QStringLiteral(" — ") + p.rejectReason);
            }
        }
        finish(true, lines.join(QLatin1Char('\n')) + (started ? QStringLiteral("\nTheir reports will be pushed to you automatically.")
                                                              : QStringLiteral("\nNothing was dispatched.")));
    });
    if (conn)
        m_spawnBatches.insert(*batchId, {conn, requestId});
}

QString OrchestrationHub::slugName(const QString &s)
{
    QString out = s.toLower();
    out.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    return out.isEmpty() ? QStringLiteral("subproject") : out;
}

// ---------------------------------------------------------------------------
// Helper agent ("Ask Orchestrator") tools
// ---------------------------------------------------------------------------

bool OrchestrationHub::handleHelperTool(Agent *caller, Conn *conn, const QJsonValue &requestId, const QString &tool,
                                        const QJsonObject &args, std::function<void(bool, const QString &)> done)
{
    Workspace *ws = m_app->workspace();
    auto str = [&](const char *k) { return args.value(QLatin1String(k)).toString().trimmed(); };
    auto expand = [](QString p) { return QDir::cleanPath(p.startsWith(QLatin1Char('~')) ? QDir::homePath() + p.mid(1) : p); };

    if (tool == QLatin1String("list_projects")) {
        QStringList lines;
        for (const QVariant &v : ws->projects()) {
            const QVariantMap p = v.toMap();
            lines << QStringLiteral("- %1 (%2)%3 · %4 agents%5%6").arg(p.value(QStringLiteral("name")).toString(), p.value(QStringLiteral("path")).toString(),
                                                                       p.value(QStringLiteral("branch")).toString().isEmpty() ? QString() : QStringLiteral(" · branch ") + p.value(QStringLiteral("branch")).toString(),
                                                                       p.value(QStringLiteral("agentCount")).toString(),
                                                                       p.value(QStringLiteral("hasContext")).toBool() ? QStringLiteral(" · has project context") : QString(),
                                                                       p.value(QStringLiteral("pinned")).toBool() ? QStringLiteral(" · pinned") : QString());
        }
        done(true, lines.isEmpty() ? QStringLiteral("No projects yet.") : lines.join(QLatin1Char('\n')));
        return true;
    }
    if (tool == QLatin1String("get_project_context")) {
        const QString ctx = ws->projectContext(expand(str("project")));
        done(true, ctx.isEmpty() ? QStringLiteral("(no project context yet)") : ctx);
        return true;
    }
    if (tool == QLatin1String("set_project_context")) {
        const QString path = expand(str("project"));
        if (!QFileInfo(path).isDir()) {
            done(false, QStringLiteral("No such directory: %1").arg(path));
            return true;
        }
        const QString markdown = args.value(QStringLiteral("markdown")).toString();
        withApproval(caller, conn, requestId, QStringLiteral("project.context"), QStringLiteral("Change the project context of %1").arg(QFileInfo(ws->projectFor(path)).fileName()),
                     QString(), {{QStringLiteral("project"), ws->projectFor(path)}, {QStringLiteral("before"), ws->projectContext(path)}, {QStringLiteral("after"), markdown}},
                     done, [ws, path, markdown](bool *ok) {
                         ws->setProjectContext(path, markdown);
                         ws->pinProject(path);
                         *ok = true;
                         return QStringLiteral("Project context saved for %1.").arg(ws->projectFor(path));
                     });
        return true;
    }
    if (tool == QLatin1String("list_products")) {
        QStringList lines;
        for (const QVariant &v : ws->products()) {
            const QVariantMap p = v.toMap();
            lines << QStringLiteral("- %1 (id %2): %3").arg(p.value(QStringLiteral("name")).toString(), p.value(QStringLiteral("id")).toString(),
                                                           p.value(QStringLiteral("description")).toString());
            for (const QVariant &sv : p.value(QStringLiteral("subprojects")).toList()) {
                const QVariantMap sp = sv.toMap();
                lines << QStringLiteral("    - %1 (%2) %3").arg(sp.value(QStringLiteral("name")).toString(), sp.value(QStringLiteral("platform")).toString(),
                                                              sp.value(QStringLiteral("path")).toString());
            }
        }
        done(true, lines.isEmpty() ? QStringLiteral("No products yet.") : lines.join(QLatin1Char('\n')));
        return true;
    }
    if (tool == QLatin1String("save_product")) {
        QVariantList subs;
        QStringList missing;
        for (const auto &v : args.value(QStringLiteral("subprojects")).toArray()) {
            QVariantMap sp = v.toObject().toVariantMap();
            sp[QStringLiteral("path")] = expand(sp.value(QStringLiteral("path")).toString());
            if (!QFileInfo(sp.value(QStringLiteral("path")).toString()).isDir())
                missing << sp.value(QStringLiteral("path")).toString();
            subs << sp;
        }
        if (!missing.isEmpty()) {
            done(false, QStringLiteral("These directories don't exist: %1").arg(missing.join(QStringLiteral(", "))));
            return true;
        }
        const QVariantMap product{{QStringLiteral("id"), str("id")}, {QStringLiteral("name"), str("name")},
                                  {QStringLiteral("description"), str("description")}, {QStringLiteral("dispatchEngine"), str("dispatch_engine")},
                                  {QStringLiteral("dispatchModel"), str("dispatch_model")}, {QStringLiteral("subprojects"), subs}};
        QStringList names;
        for (const QVariant &v : subs)
            names << QStringLiteral("%1 (%2)").arg(v.toMap().value(QStringLiteral("name")).toString(), v.toMap().value(QStringLiteral("platform")).toString());
        withApproval(caller, conn, requestId, QStringLiteral("product.save"), QStringLiteral("Save product \"%1\"").arg(str("name")), names.join(QStringLiteral(", ")),
                     {{QStringLiteral("subprojects"), subs}}, done, [ws, product](bool *ok) {
                         const QString id = ws->saveProduct(product);
                         *ok = !id.isEmpty();
                         return *ok ? QStringLiteral("Saved product %1 (id %2).").arg(product.value(QStringLiteral("name")).toString(), id) : QStringLiteral("name is required.");
                     });
        return true;
    }
    if (tool == QLatin1String("create_backlog")) {
        QString expertId = str("expert");
        if (!expertId.isEmpty() && ws->expert(expertId).isEmpty()) {
            QString found;
            for (const QVariant &v : ws->experts())
                if (v.toMap().value(QStringLiteral("name")).toString().compare(expertId, Qt::CaseInsensitive) == 0)
                    found = v.toMap().value(QStringLiteral("id")).toString();
            if (found.isEmpty()) {
                done(false, QStringLiteral("Unknown expert \"%1\" (see list_experts).").arg(expertId));
                return true;
            }
            expertId = found;
        }
        const QString project = expand(str("project"));
        if (!QFileInfo(project).isDir()) {
            done(false, QStringLiteral("No such directory: %1").arg(project));
            return true;
        }
        const QVariantMap bl{{QStringLiteral("name"), str("name")}, {QStringLiteral("description"), str("description")},
                             {QStringLiteral("projectPath"), project}, {QStringLiteral("expertId"), expertId},
                             {QStringLiteral("mode"), str("mode")}, {QStringLiteral("concurrency"), args.value(QStringLiteral("concurrency")).toInt(1)},
                             {QStringLiteral("engine"), str("engine")}, {QStringLiteral("model"), str("model")}};
        withApproval(caller, conn, requestId, QStringLiteral("backlog.create"), QStringLiteral("Create backlog \"%1\"").arg(str("name")), str("description"),
                     {{QStringLiteral("project"), project}, {QStringLiteral("expert"), ws->expert(expertId).value(QStringLiteral("name")).toString()}}, done,
                     [this, bl](bool *ok) {
                         const QString id = m_app->backlogs()->createBacklog(bl);
                         *ok = !id.isEmpty();
                         return *ok ? QStringLiteral("Created backlog \"%1\" (id %2). Add items with add_to_backlog; the user starts it from the Backlogs page.")
                                          .arg(bl.value(QStringLiteral("name")).toString(), id)
                                    : QStringLiteral("name is required.");
                     });
        return true;
    }
    if (tool == QLatin1String("list_models")) {
        QStringList lines;
        for (const QString &engine : {QStringLiteral("claude"), QStringLiteral("cmd"), QStringLiteral("cursor"), QStringLiteral("codex"), QStringLiteral("opencode"), QStringLiteral("ollama")}) {
            if ((engine == QLatin1String("cursor") && !m_app->cursorAvailable()) || (engine == QLatin1String("codex") && !m_app->codexAvailable())
                || (engine == QLatin1String("opencode") && !m_app->opencodeAvailable())
                || (engine == QLatin1String("ollama") && !m_app->ollamaAvailable()))
                continue;
            const QStringList favs = m_app->favouriteModels(engine);
            lines << engineName(engine) + QLatin1Char(':');
            for (const QVariant &v : m_app->tieredModels(engine)) {
                const QVariantMap m = v.toMap();
                const QStringList efforts = m.value(QStringLiteral("efforts")).toStringList();
                const QString model = m.value(QStringLiteral("model")).toString();
                lines << QStringLiteral("- %1 — tier %2 — effort %3%4%5").arg(model,
                                                                m.value(QStringLiteral("tier")).toString().isEmpty() ? QStringLiteral("unrated") : m.value(QStringLiteral("tier")).toString(),
                                                                efforts.isEmpty() ? QStringLiteral("n/a") : efforts.join(QLatin1Char('|')),
                                                                favs.contains(model) ? QStringLiteral(" · favourite") : QString(),
                                                                m_app->isFreeModel(engine, model) ? QStringLiteral(" · free") : QString());
            }
        }
        const QVariantMap f = m_app->usageForecast()->forecast();
        lines << QStringLiteral("Claude usage forecast: %1").arg(f.value(QStringLiteral("message")).toString());
        done(true, lines.join(QLatin1Char('\n')));
        return true;
    }
    if (tool == QLatin1String("set_model_tier")) {
        static const QStringList tiers = {QStringLiteral("god"), QStringLiteral("great"), QStringLiteral("medium"), QStringLiteral("ok"), QStringLiteral("bad"), QString()};
        if (!tiers.contains(str("tier")) || (str("engine") != QLatin1String("claude") && str("engine") != QLatin1String("cmd") && str("engine") != QLatin1String("cursor") && str("engine") != QLatin1String("codex") && str("engine") != QLatin1String("opencode") && str("engine") != QLatin1String("ollama")) || str("model").isEmpty()) {
            done(false, QStringLiteral("engine must be claude|cmd|cursor|codex|opencode|ollama, tier one of god|great|medium|ok|bad|\"\"."));
            return true;
        }
        const QString engine = str("engine"), model = str("model"), tier = str("tier");
        withApproval(caller, conn, requestId, QStringLiteral("models.settings"), QStringLiteral("Set %1 to tier %2").arg(model, tier.isEmpty() ? QStringLiteral("unrated") : tier),
                     QStringLiteral("Was: %1").arg(m_app->modelTier(engine, model).isEmpty() ? QStringLiteral("unrated") : m_app->modelTier(engine, model)), {}, done,
                     [this, engine, model, tier](bool *ok) {
                         m_app->setModelTier(engine, model, tier);
                         *ok = true;
                         return QStringLiteral("%1 / %2 is now tier %3.").arg(engine, model, tier.isEmpty() ? QStringLiteral("unrated") : tier);
                     });
        return true;
    }
    if (tool == QLatin1String("set_favourite_models")) {
        QStringList models;
        for (const auto &v : args.value(QStringLiteral("models")).toArray())
            if (!v.toString().trimmed().isEmpty())
                models << v.toString().trimmed();
        if (str("engine") != QLatin1String("claude") && str("engine") != QLatin1String("cmd") && str("engine") != QLatin1String("cursor") && str("engine") != QLatin1String("codex") && str("engine") != QLatin1String("opencode") && str("engine") != QLatin1String("ollama")) {
            done(false, QStringLiteral("engine must be claude, cmd, cursor, codex, opencode or ollama."));
            return true;
        }
        const QString engine = str("engine");
        withApproval(caller, conn, requestId, QStringLiteral("models.settings"), QStringLiteral("Change %1 favourite models").arg(engineName(engine)),
                     QStringLiteral("%1  (was: %2)").arg(models.join(QStringLiteral(", ")), m_app->favouriteModels(engine).join(QStringLiteral(", "))), {}, done,
                     [this, engine, models](bool *ok) {
                         m_app->setFavouriteModels(engine, models);
                         *ok = true;
                         return QStringLiteral("Favourites for %1: %2").arg(engine, models.join(QStringLiteral(", ")));
                     });
        return true;
    }
    if (tool == QLatin1String("list_all_agents")) {
        QStringList lines;
        for (Agent *a : m_app->agents()->agents())
            lines << QStringLiteral("- %1 (id %2) · %3 · %4%5 · %6%7 · project %8%9")
                         .arg(a->name(), a->id(), a->role(), a->engineLabel(), a->model().isEmpty() ? QString() : QStringLiteral(" ") + a->model(),
                              a->status(), a->statusText().isEmpty() ? QString() : QStringLiteral(" (%1)").arg(a->statusText()),
                              m_app->shortenPath(a->projectPath()), a->title().isEmpty() ? QString() : QStringLiteral(" · \"%1\"").arg(a->title()));
        done(true, lines.isEmpty() ? QStringLiteral("No agents.") : lines.join(QLatin1Char('\n')));
        return true;
    }
    if (tool == QLatin1String("start_agent")) {
        SpawnQueue::Proposal p;
        p.orchestratorId = caller->id();
        p.orchestratorName = caller->name();
        p.engine = p.proposedEngine = str("engine") == QLatin1String("cmd") ? QStringLiteral("cmd") : QStringLiteral("claude");
        p.model = p.proposedModel = str("model");
        p.role = str("role") == QLatin1String("orchestrator") ? QStringLiteral("orchestrator") : QStringLiteral("standalone");
        p.name = str("name");
        p.cwd = expand(str("cwd"));
        p.task = args.value(QStringLiteral("prompt")).toString().trimmed();
        p.workflowId = str("workflow_id");
        p.expertId = str("expert_id");
        if (!p.workflowId.isEmpty() && ws->workflow(p.workflowId).isEmpty()) {
            done(false, QStringLiteral("Unknown workflow id \"%1\" (see list_workflows).").arg(p.workflowId));
            return true;
        }
        if (!p.expertId.isEmpty() && ws->expert(p.expertId).isEmpty()) {
            done(false, QStringLiteral("Unknown expert id \"%1\" (see list_experts).").arg(p.expertId));
            return true;
        }
        p.reason = str("model_reason");
        if (!QFileInfo(p.cwd).isDir() || p.task.isEmpty()) {
            done(false, QStringLiteral("cwd must be an existing directory and prompt must not be empty."));
            return true;
        }
        auto batchId = std::make_shared<QString>();
        *batchId = m_app->spawnQueue()->addBatch({p}, [this, done, batchId](const QList<SpawnQueue::Proposal> &decided) {
            m_spawnBatches.remove(*batchId);
            const SpawnQueue::Proposal &d = decided.first();
            if (d.state != QLatin1String("accepted")) {
                done(true, QStringLiteral("The user declined%1.").arg(d.rejectReason.isEmpty() ? QString() : QStringLiteral(": ") + d.rejectReason));
                return;
            }
            Agent *a = m_app->createAgent({{QStringLiteral("engine"), d.engine}, {QStringLiteral("model"), d.model}, {QStringLiteral("role"), d.role},
                                           {QStringLiteral("name"), d.name}, {QStringLiteral("cwd"), d.cwd}, {QStringLiteral("prompt"), d.task},
                                           {QStringLiteral("workflowId"), d.workflowId}, {QStringLiteral("expertId"), d.expertId}});
            done(a != nullptr, a ? QStringLiteral("Started %1 (id %2, %3%4) — it is now open in the app.").arg(a->name(), a->id(), a->engineLabel(),
                                                                                                             a->model().isEmpty() ? QString() : QStringLiteral(" · ") + a->model())
                                 : QStringLiteral("Failed to start the agent."));
        });
        m_spawnBatches.insert(*batchId, {conn, requestId});
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Approvals + agile proposals
// ---------------------------------------------------------------------------

void OrchestrationHub::withApproval(Agent *caller, Conn *conn, const QJsonValue &requestId, const QString &category, const QString &title,
                                    const QString &summary, const QVariantMap &detail, std::function<void(bool, const QString &)> done,
                                    std::function<QString(bool *ok)> apply)
{
    withApprovalAsync(caller, conn, requestId, category, title, summary, detail, done,
                      [apply](std::function<void(bool, const QString &)> finish) {
                          bool ok = true;
                          const QString text = apply(&ok);
                          finish(ok, text);
                      });
}

void OrchestrationHub::withApprovalAsync(Agent *caller, Conn *conn, const QJsonValue &requestId, const QString &category, const QString &title,
                                         const QString &summary, const QVariantMap &detail, std::function<void(bool, const QString &)> done,
                                         std::function<void(std::function<void(bool, const QString &)> finish)> apply)
{
    auto idHolder = std::make_shared<QString>();
    QLocalSocket *sock = conn ? conn->sock : nullptr;
    *idHolder = m_app->approvals()->request(caller, category, title, summary, detail,
                                             [this, done, apply, idHolder, conn, sock](bool allowed, const QString &message) {
                                                 m_approvalCalls.remove(*idHolder);
                                                 if (!allowed) {
                                                     done(false, message);
                                                     return;
                                                 }
                                                 apply([this, done, conn, sock](bool ok, const QString &text) {
                                                     // An async change may finish after the caller disconnected (conn is then gone).
                                                     if (conn && m_conns.value(sock) != conn)
                                                         return;
                                                     done(ok, text);
                                                 });
                                             });
    if (!idHolder->isEmpty())
        m_approvalCalls.insert(*idHolder, {conn, requestId});
}

void OrchestrationHub::dropApprovals(std::function<bool(Conn *, const QJsonValue &)> pred)
{
    const auto calls = m_approvalCalls;
    for (auto it = calls.begin(); it != calls.end(); ++it)
        if (pred(it.value().first, it.value().second)) {
            m_approvalCalls.remove(it.key());
            m_app->approvals()->cancel(it.key(), QStringLiteral("The agent stopped waiting"));
        }
}

void OrchestrationHub::handleProposal(Agent *caller, Conn *conn, const QJsonValue &requestId, const QString &tool, const QJsonObject &args,
                                      std::function<void(bool, const QString &)> done)
{
    Workspace *ws = m_app->workspace();
    const QString summary = args.value(QStringLiteral("summary")).toString().trimmed();
    if (summary.isEmpty()) {
        done(false, QStringLiteral("summary is required: say what you learned and why the change helps."));
        return;
    }

    if (tool == QLatin1String("propose_expert_update")) {
        const QVariantMap e = ws->expert(caller->expertId());
        if (e.isEmpty()) {
            done(false, QStringLiteral("You are not running as an expert."));
            return;
        }
        QVariantMap updated = e;
        updated.remove(QStringLiteral("skillDetails"));
        const QString newPrompt = args.value(QStringLiteral("prompt")).toString().trimmed();
        if (!newPrompt.isEmpty())
            updated[QStringLiteral("prompt")] = newPrompt;
        // Upsert skills by name; keep the others.
        QVariantList skills = e.value(QStringLiteral("skillDetails")).toList();
        QStringList changed;
        for (const auto &v : args.value(QStringLiteral("upsert_skills")).toArray()) {
            const QVariantMap sk = v.toObject().toVariantMap();
            const QString name = sk.value(QStringLiteral("name")).toString().trimmed();
            if (name.isEmpty())
                continue;
            bool replaced = false;
            for (QVariant &existing : skills)
                if (existing.toMap().value(QStringLiteral("name")).toString() == name) {
                    existing = sk;
                    replaced = true;
                }
            if (!replaced)
                skills << sk;
            changed << name;
        }
        if (newPrompt.isEmpty() && changed.isEmpty()) {
            done(false, QStringLiteral("Nothing to change: pass prompt (the full new preprompt) and/or upsert_skills."));
            return;
        }
        updated[QStringLiteral("skills")] = skills;
        withApproval(caller, conn, requestId, QStringLiteral("expert.update"), QStringLiteral("Update expert \"%1\"").arg(e.value(QStringLiteral("name")).toString()),
                     summary,
                     {{QStringLiteral("expert"), e.value(QStringLiteral("name")).toString()},
                      {QStringLiteral("before"), e.value(QStringLiteral("prompt")).toString()},
                      {QStringLiteral("after"), updated.value(QStringLiteral("prompt")).toString()},
                      {QStringLiteral("skills"), changed}},
                     done, [ws, updated](bool *ok) {
                         *ok = !ws->saveExpert(updated).isEmpty();
                         return *ok ? QStringLiteral("Expert updated; future runs use the new version.") : QStringLiteral("Could not save the expert.");
                     });
        return;
    }

    if (tool == QLatin1String("propose_workflow_update")) {
        QString workflowId = caller->workflowId();
        if (workflowId.isEmpty() && caller->role() == QLatin1String("worker"))
            if (Agent *p = m_app->agentById(caller->parentId()))
                workflowId = p->workflowId();
        const QVariantMap w = ws->workflow(workflowId);
        const QString body = args.value(QStringLiteral("body")).toString().trimmed();
        if (w.isEmpty() || body.isEmpty()) {
            done(false, w.isEmpty() ? QStringLiteral("Your team has no workflow.") : QStringLiteral("body (the full new workflow text) is required."));
            return;
        }
        QVariantMap updated = w;
        updated[QStringLiteral("body")] = body;
        const bool builtin = w.value(QStringLiteral("builtin")).toBool();
        if (builtin) {
            // Built-ins are read-only: save the refinement as the user's own copy.
            updated.remove(QStringLiteral("id"));
            updated[QStringLiteral("name")] = w.value(QStringLiteral("name")).toString() + QStringLiteral(" (refined)");
        }
        withApproval(caller, conn, requestId, QStringLiteral("workflow.update"),
                     QStringLiteral("Refine workflow \"%1\"%2").arg(w.value(QStringLiteral("name")).toString(), builtin ? QStringLiteral(" (as a copy)") : QString()),
                     summary, {{QStringLiteral("before"), w.value(QStringLiteral("body")).toString()}, {QStringLiteral("after"), body}}, done,
                     [ws, updated](bool *ok) {
                         const QString id = ws->saveWorkflow(updated);
                         *ok = !id.isEmpty();
                         return *ok ? QStringLiteral("Workflow saved (id %1); new teams using it get the refinement.").arg(id) : QStringLiteral("Could not save the workflow.");
                     });
        return;
    }

    // propose_context_update
    const QString markdown = args.value(QStringLiteral("markdown")).toString();
    const QString project = ws->projectFor(caller->cwd());
    withApproval(caller, conn, requestId, QStringLiteral("project.context"),
                 QStringLiteral("Update the project context of %1").arg(QFileInfo(project).fileName()), summary,
                 {{QStringLiteral("project"), project}, {QStringLiteral("before"), ws->projectContext(project)}, {QStringLiteral("after"), markdown}}, done,
                 [ws, project, markdown](bool *ok) {
                     ws->setProjectContext(project, markdown);
                     *ok = true;
                     return QStringLiteral("Project context updated; every agent started in this project from now on sees it.");
                 });
}

QString OrchestrationHub::coldWorker(const Agent *caller, const Agent *target) const
{
    // Idle with its prompt cache gone: resuming it would read its whole conversation again at full price. A new agent with
    // a handover costs a fraction of that.
    if (!target->isOrchestratorWorker() || target->isBusy() || target->status() == QLatin1String("waiting")
        || target->sessionId().isEmpty() || !target->promptCacheCold())
        return {};
    const QDateTime at = target->modelAnsweredAt();
    const QString since = at.isValid() ? QStringLiteral(" (idle %1 min)").arg(at.secsTo(QDateTime::currentDateTime()) / 60) : QString();
    const QString head = QStringLiteral("Not sent: %1's prompt cache has expired%2, so resuming its session would read its whole conversation again "
                                        "at full price.")
                             .arg(target->name(), since);
    if (caller->id() != target->parentId())
        return head + QStringLiteral(" Tell %1 (its orchestrator) instead; it starts a new agent for the work.").arg(nameOf(target->parentId()));
    const QString branch = target->worktreeBranch().isEmpty() ? QString() : QStringLiteral(" (its work is on branch `%1`)").arg(target->worktreeBranch());
    return head + QStringLiteral(" Instead: stop_agent it, then spawn_agent a new agent with a short handover in its task — the goal, what is "
                                 "done%1, what remains, and your new instructions. get_agent_output shows its last output.")
                      .arg(branch);
}

QString OrchestrationHub::usageLimitReport(const Agent *agent, const QString &finalText) const
{
    const QString model = agent->model().isEmpty() ? QString() : QStringLiteral(", %1").arg(agent->model());
    auto keep = [](const QString &t) {
        const QString s = t.trimmed();
        return !s.isEmpty() && !AgentUtil::isUsageLimitError(s);
    };
    QString progress;
    if (keep(finalText))
        progress = finalText.trimmed();
    else {
        const auto &items = agent->transcript()->items();
        for (auto it = items.crbegin(); it != items.crend(); ++it)
            if (it->kind == QLatin1String("assistant") && keep(it->text)) {
                progress = it->text.trimmed();
                break;
            }
    }
    if (progress.isEmpty())
        progress = finalText.trimmed().isEmpty() ? QStringLiteral("(none yet)") : finalText.trimmed();
    progress = AgentUtil::truncate(progress, 4000);
    QString head = QStringLiteral("%1 (%2%3) stopped because it reached a usage limit, with the task still unfinished. "
                                  "Its session is kept and it is waiting for you — it will not resume on its own.")
                       .arg(agent->name(), agent->engineLabel(), model);
    if (!agent->worktreeBranch().isEmpty())
        head += QStringLiteral(" What it committed is on branch `%1`.").arg(agent->worktreeBranch());
    else
        head += QStringLiteral(" What it already changed is in its working directory.");
    const QString merge = agent->worktreeBranch().isEmpty()
                              ? QStringLiteral("- keep the changes already in its working directory, when they are worth it\n")
                              : QStringLiteral("- merge `%1` when the work so far is worth keeping\n").arg(agent->worktreeBranch());
    // Another Claude account took over (ClaudeAccounts): this session has no prompt cache there, so continuing it means
    // reading the whole conversation again at full price. A new agent on that account with a handover is cheaper.
    const ClaudeAccounts *accounts = m_app->claudeAccounts();
    if (const auto *claude = qobject_cast<const ClaudeAgent *>(agent);
        claude && accounts->hasExtra() && accounts->isLimited(claude->launchedAccount()) && accounts->anyUsable()) {
        head += QStringLiteral(" Another Claude account has usage left, but this session has no prompt cache there: continuing it would "
                               "read its whole conversation again at full price.");
        return head + QStringLiteral("\n\nDo this:\n") + merge
               + QStringLiteral("- stop_agent it, then spawn_agent a new agent for what is left (it starts on an account with usage left), with a "
                                "short handover in its task: the goal, what is done (the branch / files), what remains, anything learned. "
                                "Not send_message to this one.\n\n"
                                "Last output:\n%1")
                     .arg(progress);
    }
    // Continuing this session only while its prompt cache lasts: now at lower priority, or a limit that resets soon enough.
    QString carryOn;
    const QDateTime resets = m_app->claudeUsage().value(QStringLiteral("limitResetsAt")).toDateTime();
    const QDateTime answered = agent->modelAnsweredAt();
    if (agent->engine() != QLatin1String("claude"))
        carryOn = QStringLiteral("- send_message to have this same session continue (after the limit resets)\n");
    else if (m_app->claudeLowPriority())
        carryOn = QStringLiteral("- send_message to have this same session continue now, at lower priority\n");
    else if (resets.isValid() && answered.isValid() && answered.secsTo(resets) < Agent::kPromptCacheSecs)
        carryOn = QStringLiteral("- send_message to have this same session continue once the limit resets (at %1)\n")
                      .arg(QLocale().toString(resets.time(), QLocale::ShortFormat));
    else
        carryOn = QStringLiteral("- once the limit resets%1, spawn_agent a new agent with a short handover (the goal, what is done, what "
                                 "remains) — not send_message to this one: its prompt cache will have expired by then\n")
                      .arg(resets.isValid() ? QStringLiteral(" (at %1)").arg(QLocale().toString(resets, QLocale::ShortFormat)) : QString());
    return head + QStringLiteral("\n\nYou decide what happens next:\n") + merge
           + QStringLiteral("- stop_agent, then spawn a different model or engine to carry the task on\n") + carryOn
           + QStringLiteral("- leave it\n\n"
                            "Last output:\n%1")
                 .arg(progress);
}

void OrchestrationHub::tellParentAboutUsageLimit(Agent *agent, const QString &finalText)
{
    if (!agent || agent->parentId().isEmpty() || !m_app->agentById(agent->parentId()))
        return;
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("Usage limit — told %1. It decides whether to merge, switch models, or continue this session.").arg(nameOf(agent->parentId()));
    agent->transcript()->append(s);
    post(agent->id(), agent->parentId(), usageLimitReport(agent, finalText), QStringLiteral("limit"));
    emit m_app->notify(QStringLiteral("%1 hit a usage limit").arg(agent->name()),
                       QStringLiteral("Its orchestrator can merge, switch models, or continue it."), agent->id(), QStringLiteral("attention"));
}

void OrchestrationHub::agentFailed(Agent *agent, const QString &reason)
{
    if (!agent || m_app->isShuttingDown())
        return;
    if (!agent->parentId().isEmpty() && m_app->agentById(agent->parentId()) && agent->role() != QLatin1String("goal-worker")) {
        if (agent->role() == QLatin1String("worker") && AgentUtil::isUsageLimitError(reason))
            tellParentAboutUsageLimit(agent, reason);
        else
            post(agent->id(), agent->parentId(), QStringLiteral("(%1 stopped without a final report: %2)").arg(agent->name(), reason), QStringLiteral("event"));
    }
    m_clientApi->agentTurnEnded(agent, agent->lastAssistantText(),
                                AgentUtil::isUsageLimitError(reason)             ? QStringLiteral("usageLimit")
                                : reason == QLatin1String("interrupted by the user") ? QStringLiteral("stopped")
                                                                                     : QStringLiteral("error"),
                                reason);
    agentStopped(agent, false);
}

QString OrchestrationHub::tokenFor(const QString &agentId) const
{
    return QString::fromLatin1(hashing::hmacSha256(agentId.toUtf8(), m_token.toUtf8()).toHex().left(40));
}
