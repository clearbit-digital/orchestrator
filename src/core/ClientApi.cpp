#include "ClientApi.h"
#include "AgentUtil.h"
#include "AppController.h"
#include "BoxFs.h"
#include "Boxes.h"
#include "CommsModel.h"
#include "LocalServer.h"
#include "SpawnQueue.h"
#include "Workspace.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>

namespace {

constexpr int kVersion = 1;
// Until a connection has said hello it may hold this much unparsed input, for this long; after that, one line at most this.
constexpr qsizetype kMaxPreHelloBytes = 64 * 1024;
constexpr int kHelloTimeoutMs = 15000;
constexpr qsizetype kMaxLineBytes = 32 * 1024 * 1024;
constexpr int kStateIntervalMs = 100; // state events: at most 10 a second per agent
constexpr int kMaxTools = 64;

const QStringList &engines()
{
    static const QStringList e{QStringLiteral("claude"), QStringLiteral("cmd"), QStringLiteral("cursor"), QStringLiteral("codex"),
                               QStringLiteral("opencode"), QStringLiteral("ollama")};
    return e;
}

// What runs in boxes: the engines Agent::ensureBox accepts.
bool runsInBoxes(const QString &engine)
{
    return engine == QLatin1String("claude") || engine == QLatin1String("cursor") || engine == QLatin1String("codex");
}

QString engineLabel(const QString &engine)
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

QString str(const QJsonObject &p, const char *key)
{
    return p.value(QLatin1String(key)).toString().trimmed();
}

QStringList ids(const QJsonValue &v)
{
    QStringList out;
    for (const QJsonValue &x : v.toArray())
        out << x.toString();
    return out;
}

QJsonObject rowJson(const TranscriptItem &it)
{
    return {{QStringLiteral("id"), it.id},
            {QStringLiteral("kind"), it.kind},
            {QStringLiteral("text"), it.text},
            {QStringLiteral("toolName"), it.toolName},
            {QStringLiteral("toolKind"), it.toolKind},
            {QStringLiteral("toolSummary"), it.toolSummary},
            {QStringLiteral("toolInput"), it.toolInput},
            {QStringLiteral("toolOutput"), it.toolOutput},
            {QStringLiteral("toolStatus"), it.toolStatus},
            {QStringLiteral("toolDetail"), QJsonObject::fromVariantMap(it.toolDetail)},
            {QStringLiteral("requestId"), it.requestId},
            {QStringLiteral("permissionState"), it.permissionState},
            {QStringLiteral("fromName"), it.fromName},
            {QStringLiteral("toName"), it.toName},
            {QStringLiteral("direction"), it.direction},
            {QStringLiteral("streaming"), it.streaming},
            {QStringLiteral("timestamp"), it.timestamp.toUTC().toString(Qt::ISODateWithMs)},
            {QStringLiteral("meta"), QJsonObject::fromVariantMap(it.meta)}};
}

} // namespace

ClientApi::ClientApi(AppController *app, OrchestrationHub *hub)
    : QObject(hub)
    , m_app(app)
    , m_hub(hub)
{
    m_stateTimer = new QTimer(this);
    m_stateTimer->setSingleShot(true);
    m_stateTimer->setInterval(kStateIntervalMs);
    connect(m_stateTimer, &QTimer::timeout, this, &ClientApi::flushStates);
    // Questions to "user" come and get answered on the comms feed.
    CommsModel *comms = app->comms();
    connect(comms, &QAbstractItemModel::rowsInserted, this, &ClientApi::requestsMaybeChanged);
    connect(comms, &QAbstractItemModel::dataChanged, this, &ClientApi::requestsMaybeChanged);
    connect(comms, &QAbstractItemModel::modelReset, this, &ClientApi::requestsMaybeChanged);
    // A followed lead's new workers: what they wait on the user for is the lead's too.
    connect(app->agents(), &AgentListModel::countChanged, this, [this] {
        for (Agent *a : m_app->agents()->agents())
            if (!m_tracked.contains(a->id()) && followsLead(a)) {
                track(a);
                m_requestsDirty.insert(a->parentId());
            }
        requestsMaybeChanged(); // and one that left
    });
}

ClientApi::~ClientApi()
{
    if (m_server)
        m_server->close();
    if (m_sharedServer)
        m_sharedServer->close();
    for (LocalServer *s : std::as_const(m_boxServers))
        s->close();
    qDeleteAll(m_clients);
}

QString ClientApi::defaultSocketPath()
{
    return AgentUtil::runtimeDir() + QStringLiteral("/client.sock");
}

LocalServer *ClientApi::makeServer(const QString &box, const QString &path, QString *error)
{
    QLocalServer::removeServer(path); // ours: a previous instance's, or one that crashed
    auto *server = new LocalServer(this);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!server->listen(path)) {
        if (error)
            *error = server->errorString();
        delete server;
        return nullptr;
    }
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner); // 0600
    connect(server, &QLocalServer::newConnection, this, [this, server, box] {
        while (QLocalSocket *sock = server->nextPendingConnection()) {
            auto *c = new Client;
            c->serial = ++m_seq;
            c->sock = sock;
            c->box = box;
            m_clients.insert(c->serial, c);
            connect(sock, &QLocalSocket::readyRead, this, [this, c] { onReadyRead(c); });
            connect(sock, &QLocalSocket::disconnected, this, [this, c] { onDisconnected(c); });
            // Connections that never say hello are dropped.
            QTimer::singleShot(kHelloTimeoutMs, sock, [this, serial = c->serial] {
                if (Client *x = client(serial); x && !x->hello)
                    x->sock->disconnectFromServer();
            });
        }
    });
    return server;
}

bool ClientApi::listen(const QString &path, QString *error)
{
    if (m_server && m_server->isListening() && m_server->fullServerName() == path)
        return true;
    if (m_server) {
        m_server->close();
        m_server->deleteLater();
    }
    QString err;
    m_server = makeServer({}, path, &err);
    m_path = m_server ? path : QString();
    if (!m_server) {
        qWarning("client api: cannot listen on %s: %s", qPrintable(path), qPrintable(err));
        if (error)
            *error = err;
    }
    return m_server;
}

bool ClientApi::listenShared(const QString &path, QString *error)
{
    if (m_sharedServer && m_sharedServer->isListening() && m_sharedServer->fullServerName() == path)
        return true;
    if (m_sharedServer) {
        m_sharedServer->close();
        m_sharedServer->deleteLater();
    }
    m_sharedServer = makeServer({}, path, error);
    return m_sharedServer;
}

bool ClientApi::listenForBox(const QString &box, const QString &path, QString *error)
{
    if (LocalServer *existing = m_boxServers.value(box)) {
        if (existing->isListening() && existing->fullServerName() == path)
            return true;
        existing->close();
        existing->deleteLater();
        m_boxServers.remove(box);
    }
    LocalServer *server = makeServer(box, path, error);
    if (!server)
        return false;
    m_boxServers.insert(box, server);
    return true;
}

// ---------------------------------------------------------------------------
// Connections
// ---------------------------------------------------------------------------

ClientApi::Client *ClientApi::client(quint64 serial) const
{
    Client *c = m_clients.value(serial);
    return c && !c->closed ? c : nullptr;
}

void ClientApi::onReadyRead(Client *c)
{
    if (c->closed)
        return;
    c->buf += c->sock->readAll();
    if ((!c->hello && c->buf.size() > kMaxPreHelloBytes) || c->buf.size() > kMaxLineBytes) {
        c->sock->disconnectFromServer();
        return;
    }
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
            handle(c, doc.object());
        if (c->closed)
            return;
    }
}

void ClientApi::onDisconnected(Client *c)
{
    if (c->closed)
        return;
    c->closed = true;
    m_clients.remove(c->serial);
    for (auto it = m_handlers.begin(); it != m_handlers.end();)
        it = it.value() == c->serial ? m_handlers.erase(it) : std::next(it);
    // Its approvals can't be answered to anyone now: the cards go.
    for (auto it = m_approvals.begin(); it != m_approvals.end();) {
        if (it.value() == c->serial) {
            m_app->approvals()->cancel(it.key(), QStringLiteral("%1 disconnected").arg(c->name));
            it = m_approvals.erase(it);
        } else {
            ++it;
        }
    }
    // Tool calls it was answering: the agents hear now.
    QStringList orphaned;
    for (auto it = m_calls.cbegin(); it != m_calls.cend(); ++it)
        if (it->client == c->serial)
            orphaned << it.key();
    for (const QString &id : std::as_const(orphaned)) {
        const Call call = m_calls.take(id);
        call.done(false, QStringLiteral("%1 disconnected before answering.").arg(c->name.isEmpty() ? QStringLiteral("The client") : c->name));
    }
    c->sock->deleteLater();
    QTimer::singleShot(0, this, [c] { delete c; }); // we may be inside onReadyRead for it
}

void ClientApi::send(Client *c, const QJsonObject &obj)
{
    if (!c || c->closed)
        return;
    c->sock->write(QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n');
    c->sock->flush();
}

void ClientApi::reply(quint64 serial, const QJsonValue &id, const QJsonObject &result)
{
    send(client(serial), {{QStringLiteral("id"), id}, {QStringLiteral("result"), result}});
}

void ClientApi::fail(quint64 serial, const QJsonValue &id, const QString &message)
{
    send(client(serial), {{QStringLiteral("id"), id}, {QStringLiteral("error"), QJsonObject{{QStringLiteral("message"), message}}}});
}

void ClientApi::handle(Client *c, const QJsonObject &msg)
{
    const QJsonValue id = msg.value(QStringLiteral("id"));
    const QString method = msg.value(QStringLiteral("method")).toString();
    const QJsonObject p = msg.value(QStringLiteral("params")).toObject();
    const quint64 serial = c->serial;
    QString err;
    if (!c->hello) {
        if (method != QLatin1String("hello")) {
            fail(serial, id, QStringLiteral("say hello first"));
            c->sock->disconnectFromServer();
            return;
        }
        const QJsonObject r = hello(c, p, &err);
        if (!err.isEmpty()) {
            fail(serial, id, err);
            c->sock->disconnectFromServer();
            return;
        }
        reply(serial, id, r);
        // What its agents wait on it for already.
        for (Agent *a : m_app->agents()->agents())
            if (owns(c, a) || watches(c, a))
                if (const QJsonArray all = requestsOf(a); !all.isEmpty())
                    send(c, {{QStringLiteral("event"), QStringLiteral("input_needed")},
                             {QStringLiteral("agent"), a->id()},
                             {QStringLiteral("requests"), requestsFor(c, a, all)}});
        return;
    }

    // The agent named in params, if this connection may do `what` with it: own (owned or watched) or see (in scope).
    auto agentArg = [&](bool needOwn, bool needSee) -> Agent * {
        Agent *a = m_app->agentById(str(p, "agent"));
        if (!a) {
            err = QStringLiteral("no agent %1").arg(str(p, "agent"));
            return nullptr;
        }
        if ((needOwn && !owns(c, a) && !watches(c, a)) || (needSee && !inScope(c, a))) {
            err = QStringLiteral("agent %1 is not yours to %2").arg(a->id(), method);
            return nullptr;
        }
        return a;
    };
    const auto done = [&](const QJsonObject &result = {}) {
        if (err.isEmpty())
            reply(serial, id, result);
        else
            fail(serial, id, err);
    };

    if (method == QLatin1String("hello")) {
        err = QStringLiteral("already said hello");
        done();
    } else if (method == QLatin1String("list_engines")) {
        done(listEngines(c));
    } else if (method == QLatin1String("list_projects")) {
        done(listProjects(c));
    } else if (method == QLatin1String("create_session")) {
        done(createSession(c, p, &err));
    } else if (method == QLatin1String("attach")) {
        QJsonArray out;
        for (const QString &aid : ids(p.value(QStringLiteral("agents"))))
            if (Agent *a = m_app->agentById(aid); a && owns(c, a)) {
                m_handlers.insert(aid, serial);
                track(a);
                out << agentInfo(c, aid);
            }
        done({{QStringLiteral("agents"), out}});
    } else if (method == QLatin1String("send") || method == QLatin1String("interrupt") || method == QLatin1String("stop")
               || method == QLatin1String("remove")) {
        if (Agent *a = agentArg(true, false)) {
            if (method == QLatin1String("send")) {
                const QString text = p.value(QStringLiteral("text")).toString();
                if (text.trimmed().isEmpty())
                    err = QStringLiteral("text is empty");
                else
                    a->send(text); // a stopped agent resumes
            } else if (method == QLatin1String("interrupt")) {
                a->interrupt();
            } else if (method == QLatin1String("stop")) {
                a->stop();
            } else {
                m_app->removeAgent(a->id(), true);
            }
        }
        done();
    } else if (method == QLatin1String("subscribe")) {
        QJsonObject r;
        if (Agent *a = agentArg(false, true)) {
            c->subscribed.insert(a->id());
            track(a);
            trackRows(a);
            QJsonArray rows;
            for (const TranscriptItem &it : a->transcript()->items())
                rows << rowJson(it);
            r = {{QStringLiteral("rows"), rows}, {QStringLiteral("state"), stateOf(c, a)}};
        }
        done(r);
    } else if (method == QLatin1String("unsubscribe")) {
        c->subscribed.remove(str(p, "agent"));
        done();
    } else if (method == QLatin1String("respond_permission") || method == QLatin1String("answer_question")
               || method == QLatin1String("answer_ask")) {
        // A followed lead's workers are answered like the lead.
        Agent *a = agentArg(false, true);
        Agent *lead = a ? m_app->agentById(a->parentId()) : nullptr;
        if (a && method == QLatin1String("answer_ask") && !owns(c, a) && !watches(c, a) && !(lead && (owns(c, lead) || watches(c, lead)))) {
            err = QStringLiteral("agent %1 is not yours to %2").arg(a->id(), method);
            a = nullptr;
        }
        if (a)
            err = answer(c, a, method, p);
        done();
    } else if (method == QLatin1String("spawn")) {
        spawn(c, id, p); // may answer much later (an approval)
    } else if (method == QLatin1String("agent_info")) {
        QJsonArray out;
        for (const QString &aid : ids(p.value(QStringLiteral("agents"))))
            out << agentInfo(c, aid);
        done({{QStringLiteral("agents"), out}});
    } else if (method == QLatin1String("tool_result")) {
        const QString callId = str(p, "callId");
        const auto it = m_calls.constFind(callId);
        if (it == m_calls.cend() || it->clientId != c->clientId) {
            err = QStringLiteral("no tool call %1 waiting (answered, cancelled, or not yours)").arg(callId);
        } else {
            const Call call = m_calls.take(callId);
            call.done(p.value(QStringLiteral("ok")).toBool(true), p.value(QStringLiteral("text")).toString());
        }
        done();
    } else {
        err = QStringLiteral("unknown method %1").arg(method);
        done();
    }
}

// ---------------------------------------------------------------------------
// Methods
// ---------------------------------------------------------------------------

QJsonObject ClientApi::hello(Client *c, const QJsonObject &p, QString *err)
{
    const QString clientId = str(p, "clientId");
    if (clientId.isEmpty() || clientId.size() > 128) {
        *err = QStringLiteral("hello needs a clientId (a stable id of this installation)");
        return {};
    }
    if (p.value(QStringLiteral("version")).toInt(kVersion) < kVersion) {
        *err = QStringLiteral("protocol version %1 is not supported (this server speaks %2)").arg(p.value(QStringLiteral("version")).toInt()).arg(kVersion);
        return {};
    }
    c->hello = true;
    c->clientId = clientId;
    c->name = str(p, "client").left(64);
    if (c->name.isEmpty())
        c->name = QStringLiteral("the client");
    // Its sessions and watched agents: their state reaches it from now on.
    for (Agent *a : m_app->agents()->agents())
        if (owns(c, a) || watches(c, a) || followsLead(a))
            track(a);
    const QString version = QCoreApplication::applicationVersion();
    return {{QStringLiteral("server"), version.isEmpty() ? QStringLiteral("dev") : version},
            {QStringLiteral("version"), kVersion},
            {QStringLiteral("box"), c->box},
            {QStringLiteral("boxFolders"), QJsonArray::fromStringList(c->box.isEmpty() ? QStringList() : boxFolders(c->box))},
            {QStringLiteral("home"), QDir::homePath()}}; // a box's home is where the user's is
}

QJsonObject ClientApi::listEngines(const Client *c) const
{
    QJsonArray out;
    for (const QString &engine : engines()) {
        if (!c->box.isEmpty() && !runsInBoxes(engine))
            continue;
        QJsonArray models;
        for (const QString &m : m_app->modelsFor(engine))
            models << QJsonObject{{QStringLiteral("id"), m},
                                  {QStringLiteral("tier"), m_app->modelTier(engine, m)},
                                  {QStringLiteral("efforts"), QJsonArray::fromStringList(m_app->effortLevels(engine, m))},
                                  {QStringLiteral("defaultEffort"), m_app->defaultEffort(engine, m)},
                                  {QStringLiteral("free"), m_app->isFreeModel(engine, m)}};
        out << QJsonObject{{QStringLiteral("engine"), engine},
                           {QStringLiteral("label"), engineLabel(engine)},
                           {QStringLiteral("available"), m_app->engineAvailable(engine)},
                           {QStringLiteral("models"), models},
                           {QStringLiteral("permissionModes"), QJsonArray::fromStringList(m_app->permissionModesFor(engine))},
                           {QStringLiteral("defaultPermissionMode"), m_app->defaultPermissionMode(engine, QStringLiteral("standalone"))}};
    }
    return {{QStringLiteral("engines"), out}};
}

QJsonObject ClientApi::listProjects(const Client *c) const
{
    Boxes *boxes = m_app->boxes();
    QJsonArray out;
    for (const QVariant &v : m_app->workspace()->projects()) {
        const QVariantMap m = v.toMap();
        const QString path = m.value(QStringLiteral("path")).toString();
        const QString box = boxes->enabled() ? boxes->boxFor(path) : QString();
        QJsonObject p{{QStringLiteral("path"), path},
                      {QStringLiteral("name"), m.value(QStringLiteral("name")).toString()},
                      {QStringLiteral("box"), box}};
        if (!c->box.isEmpty() && box != c->box) {
            // Another box's project, or the host's: its name, so the client can ask the user to start something there.
            p.insert(QStringLiteral("inScope"), false);
            out << p;
            continue;
        }
        p.insert(QStringLiteral("path"), clientPath(c, path));
        p.insert(QStringLiteral("branch"), m.value(QStringLiteral("branch")).toString());
        p.insert(QStringLiteral("pinned"), m.value(QStringLiteral("pinned")).toBool());
        p.insert(QStringLiteral("context"), m_app->workspace()->projectContext(path));
        p.insert(QStringLiteral("agents"), m.value(QStringLiteral("agentCount")).toInt());
        p.insert(QStringLiteral("busyAgents"), m.value(QStringLiteral("busyCount")).toInt());
        p.insert(QStringLiteral("inScope"), true);
        out << p;
    }
    return {{QStringLiteral("projects"), out}};
}

QString ClientApi::engineOptions(const Client *c, const QJsonObject &p, Agent::Options *o) const
{
    QString engine = str(p, "engine").toLower();
    if (engine.isEmpty())
        engine = QStringLiteral("claude");
    if (!engines().contains(engine))
        return QStringLiteral("unknown engine \"%1\" (%2)").arg(engine, engines().join(QStringLiteral(", ")));
    if (!c->box.isEmpty() && o->box == c->box && !runsInBoxes(engine))
        return QStringLiteral("%1 doesn't run in boxes yet: use claude").arg(engineLabel(engine));
    if (!m_app->engineAvailable(engine))
        return QStringLiteral("%1 is not installed on this computer").arg(engineLabel(engine));
    o->engine = engine;
    o->model = str(p, "model");
    o->effort = str(p, "effort");
    QString mode = str(p, "permissionMode");
    if (!mode.isEmpty() && !m_app->permissionModesFor(engine).contains(mode))
        return QStringLiteral("permission mode \"%1\" is not one of %2's (%3)")
            .arg(mode, engineLabel(engine), m_app->permissionModesFor(engine).join(QStringLiteral(", ")));
    if (mode.isEmpty()) {
        m_app->placeAgent(*o); // its box decides the default, as for any new agent
        const QString bypass = QStringLiteral("bypassPermissions");
        mode = !o->box.isEmpty() && m_app->boxes()->bypassInBox(o->box) && m_app->permissionModesFor(engine).contains(bypass)
                   ? bypass
                   : m_app->defaultPermissionMode(engine, o->role);
    }
    o->permissionMode = mode;
    return {};
}

QString ClientApi::hostDir(const QString &pathIn, QString *err) const
{
    QString path = pathIn.trimmed();
    if (path.startsWith(QLatin1Char('~')))
        path = QDir::homePath() + path.mid(1);
    if (path.isEmpty() || QFileInfo(path).isRelative()) {
        *err = QStringLiteral("cwd must be an absolute path");
        return {};
    }
    path = QDir::cleanPath(path);
    // A box's folders are looked at only through BoxFs (a link there leads nowhere outside).
    const bool exists = Boxes::boxForPath(path).isEmpty() ? QFileInfo(path).isDir() : BoxFs::isDir(path);
    if (!exists) {
        *err = QStringLiteral("directory does not exist: %1").arg(path);
        return {};
    }
    return path;
}

QString ClientApi::boxDir(const Client *c, const QString &pathIn, QString *err) const
{
    Boxes *boxes = m_app->boxes();
    const Boxes::Box *b = boxes->box(c->box);
    QString path = pathIn.trimmed();
    if (path.startsWith(QLatin1Char('~')))
        path = QDir::homePath() + path.mid(1);
    const QString host = b && !QFileInfo(path).isRelative() ? boxes->hostPath(c->box, QDir::cleanPath(path)) : QString();
    const QString dir = host.isEmpty() ? QString() : boxes->boxDirFor(c->box, host);
    if (!b || dir.isEmpty() || dir == b->home) {
        *err = QStringLiteral("%1 is not in one of your box's folders (%2)").arg(path, boxFolders(c->box).join(QStringLiteral(", ")));
        return {};
    }
    if (!BoxFs::isDir(host)) {
        *err = QStringLiteral("directory does not exist: %1").arg(path);
        return {};
    }
    return host; // agents' folders are kept as the host has them
}

QString ClientApi::clientPath(const Client *c, const QString &hostPath) const
{
    if (c->box.isEmpty() || hostPath.isEmpty())
        return hostPath;
    const QString inBox = m_app->boxes()->inBoxPath(c->box, hostPath);
    return inBox.isEmpty() ? hostPath : inBox;
}

QStringList ClientApi::boxFolders(const QString &box) const
{
    Boxes *boxes = m_app->boxes();
    const Boxes::Box *b = boxes->box(box);
    if (!b)
        return {};
    QStringList out;
    for (const QString &d : QStringList{b->realDir} + b->rwFolders)
        if (!d.isEmpty())
            if (const QString in = boxes->inBoxPath(box, d); !in.isEmpty() && !out.contains(in))
                out << in;
    return out;
}

QJsonObject ClientApi::createSession(Client *c, const QJsonObject &p, QString *err)
{
    Agent::Options o;
    o.role = QStringLiteral("standalone");
    o.name = str(p, "name");
    o.box = c->box; // a box's sessions run in it, wherever they say they work
    const QString cwd = str(p, "cwd");
    if (!c->box.isEmpty())
        o.cwd = boxDir(c, cwd.isEmpty() ? boxFolders(c->box).value(0) : cwd, err);
    else
        o.cwd = hostDir(cwd.isEmpty() ? QDir::homePath() : cwd, err);
    if (o.cwd.isEmpty())
        return {};

    // Its tools: names an MCP client accepts, each once.
    static const QRegularExpression nameRe(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
    const QJsonArray tools = p.value(QStringLiteral("tools")).toArray();
    if (tools.size() > kMaxTools) {
        *err = QStringLiteral("at most %1 tools").arg(kMaxTools);
        return {};
    }
    QStringList names;
    for (const QJsonValue &v : tools) {
        const QJsonObject t = v.toObject();
        const QString name = t.value(QStringLiteral("name")).toString();
        if (!nameRe.match(name).hasMatch() || name.startsWith(QLatin1String("mcp__")) || names.contains(name)) {
            *err = QStringLiteral("bad or repeated tool name \"%1\" (letters, digits, _ and -, at most 64)").arg(name);
            return {};
        }
        names << name;
        QJsonObject schema = t.value(QStringLiteral("inputSchema")).toObject();
        if (schema.isEmpty())
            schema = {{QStringLiteral("type"), QStringLiteral("object")}, {QStringLiteral("properties"), QJsonObject{}}};
        o.clientTools << QVariantMap{{QStringLiteral("name"), name},
                                     {QStringLiteral("description"), t.value(QStringLiteral("description")).toString()},
                                     {QStringLiteral("inputSchema"), schema.toVariantMap()}};
    }
    o.clientId = c->clientId;
    o.clientName = c->name;
    o.clientPrompt = p.value(QStringLiteral("systemPrompt")).toString();
    if (const QString e = engineOptions(c, p, &o); !e.isEmpty()) {
        *err = e;
        return {};
    }
    Agent *a = m_app->spawn(o, /*start=*/false); // stopped until its first message
    if (!a) {
        *err = QStringLiteral("the agent could not be created");
        return {};
    }
    // The app's own tools keep their names.
    QStringList taken;
    for (const QJsonValue &t : m_hub->hubToolDefs(a))
        if (names.contains(t.toObject().value(QStringLiteral("name")).toString()))
            taken << t.toObject().value(QStringLiteral("name")).toString();
    if (!taken.isEmpty()) {
        m_app->removeAgent(a->id(), false);
        *err = QStringLiteral("tool names already taken by Orchestrator's own tools: %1").arg(taken.join(QStringLiteral(", ")));
        return {};
    }
    m_handlers.insert(a->id(), c->serial);
    track(a);
    return {{QStringLiteral("agent"), a->id()}};
}

Agent *ClientApi::launch(Client *c, Agent::Options o, const QString &isolation, QString *err)
{
    // Runaway protection, as for workers: the live-agent cap.
    const int maxLive = m_app->setting(QStringLiteral("agents/maxLive"), 32).toInt();
    int live = 0;
    for (const Agent *a : m_app->agents()->agents())
        live += a->isAlive();
    if (maxLive > 0 && live >= maxLive) {
        *err = QStringLiteral("%1 agents are already running (limit %2)").arg(live).arg(maxLive);
        return nullptr;
    }
    o.watcherId = c->clientId;
    if (o.role == QLatin1String("orchestrator"))
        o.confirmSpawns = m_app->setting(QStringLiteral("orchestrator/confirmSpawns"), true).toBool();
    QVariantMap worktree;
    if (isolation == QLatin1String("worktree")) {
        worktree = m_app->workspace()->planWorktree(o.cwd, o.name.isEmpty() ? o.role : o.name);
        if (!worktree.value(QStringLiteral("ok")).toBool()) {
            *err = QStringLiteral("could not create a worktree: %1").arg(worktree.value(QStringLiteral("error")).toString());
            return nullptr;
        }
        o.cwd = worktree.value(QStringLiteral("path")).toString();
        o.worktreePath = worktree.value(QStringLiteral("worktree")).toString();
        o.worktreeBranch = worktree.value(QStringLiteral("branch")).toString();
    }
    Agent *a = m_app->spawn(o, /*start=*/false);
    if (!a) {
        *err = QStringLiteral("the agent could not be created");
        return nullptr;
    }
    track(a); // before it starts: one that can't start ends its turn at once
    // Started now (its task is its first message); with a worktree once git has created it, off the GUI thread.
    if (worktree.isEmpty()) {
        a->start();
    } else {
        a->setStatus(QStringLiteral("starting"), QStringLiteral("Creating its git worktree…"));
        m_app->workspace()->createWorktree(worktree, [guard = QPointer<Agent>(a)](const QVariantMap &wt) {
            if (!guard)
                return;
            if (!wt.value(QStringLiteral("ok")).toBool())
                guard->setError(QStringLiteral("Couldn't create a git worktree: %1").arg(wt.value(QStringLiteral("error")).toString()));
            else
                guard->start();
        });
    }
    return a;
}

void ClientApi::spawn(Client *c, const QJsonValue &id, const QJsonObject &p)
{
    const quint64 serial = c->serial;
    Agent::Options o;
    o.role = str(p, "role").isEmpty() ? QStringLiteral("standalone") : str(p, "role");
    if (o.role != QLatin1String("standalone") && o.role != QLatin1String("orchestrator")) {
        fail(serial, id, QStringLiteral("role must be standalone or orchestrator"));
        return;
    }
    o.name = str(p, "name");
    o.task = p.value(QStringLiteral("prompt")).toString().trimmed();
    if (o.task.isEmpty()) {
        fail(serial, id, QStringLiteral("a prompt is required"));
        return;
    }
    const QString isolation = str(p, "isolation").toLower();
    QString err;
    bool outside = false;
    if (c->box.isEmpty()) {
        o.cwd = hostDir(str(p, "cwd"), &err);
    } else {
        // In the box: a folder of it, as the box sees it. Anything else names a directory of the host's, outside the box.
        QString inBoxErr;
        o.cwd = boxDir(c, str(p, "cwd"), &inBoxErr);
        if (!o.cwd.isEmpty()) {
            o.box = c->box;
        } else {
            outside = true;
            o.cwd = hostDir(str(p, "cwd"), &err);
        }
    }
    if (o.cwd.isEmpty()) {
        fail(serial, id, err);
        return;
    }
    if (const QString e = engineOptions(c, p, &o); !e.isEmpty()) {
        fail(serial, id, e);
        return;
    }
    if (!outside) {
        Agent *a = launch(c, o, isolation, &err);
        if (a)
            reply(serial, id, {{QStringLiteral("agent"), a->id()}});
        else
            fail(serial, id, err);
        return;
    }

    // Outside the box: the user decides, on a card in the session that asks (else any session of this client in the box).
    Agent *requester = m_app->agentById(str(p, "requester"));
    if (requester && (!owns(c, requester) || !inScope(c, requester)))
        requester = nullptr;
    for (Agent *a : m_app->agents()->agents())
        if (!requester && owns(c, a) && inScope(c, a))
            requester = a;
    if (!requester) {
        fail(serial, id, QStringLiteral("starting an agent outside your box needs one of your sessions to ask the user in (requester)"));
        return;
    }
    const QString project = m_app->workspace()->projectFor(o.cwd);
    const QString where = QFileInfo(project.isEmpty() ? o.cwd : project).fileName();
    const QString title = QStringLiteral("%1 in box %2 wants to start %3 %4 in %5")
                              .arg(c->name, c->box, o.role == QLatin1String("orchestrator") ? QStringLiteral("an orchestrator") : QStringLiteral("an agent"),
                                   engineLabel(o.engine), where);
    const QVariantMap detail{{QStringLiteral("cwd"), o.cwd},
                             {QStringLiteral("engine"), o.engine},
                             {QStringLiteral("model"), o.model},
                             {QStringLiteral("role"), o.role},
                             {QStringLiteral("permissionMode"), o.permissionMode},
                             {QStringLiteral("prompt"), o.task},
                             {QStringLiteral("box"), c->box}};
    auto approvalId = std::make_shared<QString>();
    *approvalId = m_app->approvals()->request(requester, QStringLiteral("client-spawn"), title, AgentUtil::truncate(o.task, 600), detail,
                                              [this, serial, id, o, isolation, approvalId](bool allowed, const QString &message) {
                                                  m_approvals.remove(*approvalId);
                                                  Client *x = client(serial);
                                                  if (!x)
                                                      return; // nobody to watch it: nothing starts
                                                  if (!allowed) {
                                                      fail(serial, id, message.isEmpty() ? QStringLiteral("The user declined.") : message);
                                                      return;
                                                  }
                                                  QString err;
                                                  Agent::Options opts = o;
                                                  opts.box.clear(); // where its project runs (placeAgent), not the asking box
                                                  m_app->placeAgent(opts);
                                                  Agent *a = launch(x, opts, isolation, &err);
                                                  if (a)
                                                      reply(serial, id, {{QStringLiteral("agent"), a->id()}});
                                                  else
                                                      fail(serial, id, err);
                                              });
    if (!approvalId->isEmpty())
        m_approvals.insert(*approvalId, serial);
}

QString ClientApi::answer(const Client *c, Agent *a, const QString &method, const QJsonObject &p)
{
    const QString requestId = str(p, "requestId");
    QString err;
    const QString kind = answerable(c, a, requestId, &err).value(QStringLiteral("kind")).toString();
    if (!err.isEmpty())
        return err;
    const QString how = kind == QLatin1String("ask")        ? QStringLiteral("answer_ask")
                        : kind == QLatin1String("question") ? QStringLiteral("answer_question")
                                                            : QStringLiteral("respond_permission");
    if (method != how && !(method == QLatin1String("respond_permission") && kind == QLatin1String("question")))
        return QStringLiteral("%1 (%2) is answered with %3").arg(requestId, kind, how); // (a question may be declined)
    if (method == QLatin1String("answer_ask")) {
        const QString text = p.value(QStringLiteral("text")).toString().trimmed();
        if (text.isEmpty())
            return QStringLiteral("text is empty");
        m_app->answerQuestion(requestId, text); // the user's reply, as if typed in Orchestrator
        return {};
    }
    const QString decision = str(p, "decision");
    if (method == QLatin1String("respond_permission") && decision != QLatin1String("allow") && decision != QLatin1String("allowAlways")
        && decision != QLatin1String("deny"))
        return QStringLiteral("decision must be allow, allowAlways or deny");
    if (method == QLatin1String("answer_question")) {
        a->answerToolQuestion(requestId, p.value(QStringLiteral("answers")).toObject().toVariantMap());
    } else if (kind == QLatin1String("spawn")) {
        // The whole proposed team, as the user's "Start all" / "Decline all" for that call (the engines and models as proposed).
        SpawnQueue *queue = m_app->spawnQueue();
        QStringList rows;
        for (const SpawnQueue::Proposal &x : queue->proposals())
            if (spawnRequestId(x.batchId) == requestId && x.state == QLatin1String("pending"))
                rows << x.id;
        for (const QString &row : std::as_const(rows)) {
            if (decision == QLatin1String("deny")) {
                queue->reject(row, p.value(QStringLiteral("message")).toString());
                continue;
            }
            SpawnQueue::Proposal current;
            bool found = false;
            for (const SpawnQueue::Proposal &x : queue->proposals()) {
                if (x.id != row)
                    continue;
                current = x;
                found = true;
                break;
            }
            if (found && !current.proposedEngine.isEmpty()) {
                if (current.engine != current.proposedEngine || current.model != current.proposedModel)
                    queue->setChoice(row, current.proposedEngine, current.proposedModel);
                queue->setEffort(row, current.proposedEffort);
            }
            queue->accept(row);
        }
    } else {
        a->respondPermission(requestId, decision, p.value(QStringLiteral("message")).toString());
    }
    // An engine that no longer has the request (its process ended) leaves the card as it was.
    QString gone;
    if (!answerable(c, a, requestId, &gone).isEmpty())
        return QStringLiteral("%1 can't take the answer to %2 now (its session ended?): answer it in Orchestrator").arg(a->name(), requestId);
    return {};
}

QJsonObject ClientApi::agentInfo(const Client *c, const QString &agentId) const
{
    const Agent *a = m_app->agentById(agentId);
    if (!a || (!owns(c, a) && !watches(c, a)))
        return {{QStringLiteral("agent"), agentId}, {QStringLiteral("exists"), false}};
    QJsonArray workers;
    for (const Agent *w : m_app->agents()->agents())
        if (w->parentId() == a->id())
            workers << QJsonObject{{QStringLiteral("agent"), w->id()}, {QStringLiteral("name"), w->name()}, {QStringLiteral("busy"), w->isBusy()}};
    const QString project = a->projectPath();
    return {{QStringLiteral("agent"), a->id()},
            {QStringLiteral("name"), a->name()},
            {QStringLiteral("cwd"), clientPath(c, a->cwd())},
            {QStringLiteral("project"), QFileInfo(project).fileName()},
            {QStringLiteral("engine"), a->engine()},
            {QStringLiteral("model"), a->model()},
            {QStringLiteral("role"), a->role()},
            {QStringLiteral("status"), a->status()},
            {QStringLiteral("error"), a->status() == QLatin1String("error") ? a->lastError() : QString()},
            {QStringLiteral("busy"), a->isBusy()},
            {QStringLiteral("alive"), a->isAlive()},
            {QStringLiteral("teamBusy"), teamBusy(a)},
            {QStringLiteral("finalText"), m_finalText.value(a->id(), a->isBusy() ? QString() : a->lastAssistantText())},
            {QStringLiteral("turnCount"), a->turnCount()},
            {QStringLiteral("pendingPermissions"), a->pendingPermissions()},
            {QStringLiteral("requests"), requestsFor(c, a, requestsOf(a))},
            {QStringLiteral("workers"), workers},
            {QStringLiteral("exists"), true}};
}

// ---------------------------------------------------------------------------
// Ownership, state and rows
// ---------------------------------------------------------------------------

bool ClientApi::owns(const Client *c, const Agent *a)
{
    return c->hello && !a->options().clientId.isEmpty() && a->options().clientId == c->clientId;
}

bool ClientApi::watches(const Client *c, const Agent *a)
{
    return c->hello && !a->options().watcherId.isEmpty() && a->options().watcherId == c->clientId;
}

bool ClientApi::teamBusy(const Agent *lead) const
{
    if (lead->role() != QLatin1String("orchestrator"))
        return false;
    for (const Agent *w : m_app->agents()->agents())
        if (w->parentId() == lead->id() && w->isAlive() && (w->isBusy() || w->status() == QLatin1String("queued")))
            return true;
    return false;
}

QList<ClientApi::Client *> ClientApi::clientsOf(const Agent *a) const
{
    QList<Client *> out;
    for (Client *c : m_clients)
        if (!c->closed && (owns(c, a) || watches(c, a)))
            out << c;
    return out;
}

QJsonObject ClientApi::stateOf(const Client *c, const Agent *a) const
{
    // What waits for the user there is only shown in the agent's own scope (a box watching an agent elsewhere hears that
    // it waits, not what for).
    return {{QStringLiteral("agent"), a->id()},
            {QStringLiteral("name"), a->name()},
            {QStringLiteral("status"), a->status()},
            {QStringLiteral("statusText"), a->statusText()},
            {QStringLiteral("busy"), a->isBusy()},
            {QStringLiteral("alive"), a->isAlive()},
            {QStringLiteral("pendingPermissions"), inScope(c, a) ? QJsonArray::fromVariantList(a->pendingPermissionList()) : QJsonArray()},
            {QStringLiteral("contextTokens"), double(a->contextTokens())},
            {QStringLiteral("costUsd"), a->costUsd()},
            {QStringLiteral("model"), a->model()},
            {QStringLiteral("effort"), a->effort()}};
}

QString ClientApi::spawnRequestId(const QString &batchId)
{
    return QStringLiteral("spawn-") + batchId;
}

bool ClientApi::followsLead(const Agent *a) const
{
    const Agent *lead = a->parentId().isEmpty() ? nullptr : m_app->agentById(a->parentId());
    return lead && (!lead->options().clientId.isEmpty() || !lead->options().watcherId.isEmpty());
}

QJsonArray ClientApi::requestsOf(const Agent *a) const
{
    QJsonArray out = ownRequestsOf(a);
    for (const Agent *w : m_app->agents()->agents())
        if (w->parentId() == a->id())
            for (const QJsonValue &r : ownRequestsOf(w))
                out << r;
    return out;
}

QJsonArray ClientApi::ownRequestsOf(const Agent *a) const
{
    QJsonArray out;
    for (const QVariant &v : a->pendingPermissionList()) {
        const QVariantMap p = v.toMap();
        const QString tool = p.value(QStringLiteral("toolName")).toString();
        const QString summary = p.value(QStringLiteral("toolSummary")).toString();
        const QString text = p.value(QStringLiteral("text")).toString();
        const QVariantMap detail = p.value(QStringLiteral("toolDetail")).toMap();
        QJsonObject r{{QStringLiteral("requestId"), p.value(QStringLiteral("requestId")).toString()},
                      {QStringLiteral("toolName"), tool},
                      {QStringLiteral("summary"), summary}};
        if (tool == QLatin1String("AskUserQuestion")) {
            QJsonArray questions;
            for (const QVariant &qv : detail.value(QStringLiteral("questions")).toList()) {
                const QVariantMap q = qv.toMap();
                QJsonArray options;
                for (const QVariant &ov : q.value(QStringLiteral("options")).toList())
                    options << QJsonObject{{QStringLiteral("label"), ov.toMap().value(QStringLiteral("label")).toString()},
                                           {QStringLiteral("description"), ov.toMap().value(QStringLiteral("description")).toString()}};
                questions << QJsonObject{{QStringLiteral("question"), q.value(QStringLiteral("question")).toString()},
                                         {QStringLiteral("header"), q.value(QStringLiteral("header")).toString()},
                                         {QStringLiteral("options"), options},
                                         {QStringLiteral("multiSelect"), q.value(QStringLiteral("multiSelect")).toBool()}};
            }
            r.insert(QStringLiteral("kind"), QStringLiteral("question"));
            r.insert(QStringLiteral("detail"), text);
            r.insert(QStringLiteral("questions"), questions);
        } else if (tool == QLatin1String("ExitPlanMode")) {
            // Claude Code's plan is its input; Codex's is the request's text.
            const QString plan = detail.value(QStringLiteral("plan")).toString();
            r.insert(QStringLiteral("kind"), QStringLiteral("plan"));
            r.insert(QStringLiteral("detail"), AgentUtil::truncate(!plan.isEmpty() ? plan : !text.isEmpty() ? text : summary, 20000));
        } else {
            // What it would run, as the card shows it: the reason, then the tool's input.
            QString what = text;
            if (!detail.isEmpty())
                what += (what.isEmpty() ? QString() : QStringLiteral("\n\n")) + AgentUtil::prettyJson(QJsonObject::fromVariantMap(detail));
            r.insert(QStringLiteral("kind"), QStringLiteral("permission"));
            r.insert(QStringLiteral("detail"), AgentUtil::truncate(what, 4000));
        }
        out << r;
    }
    // Its team questions to the user: open until someone replies.
    for (const CommsMessage &m : m_app->comms()->messages())
        if (m.fromId == a->id() && m.toId == QLatin1String("user") && m.kind == QLatin1String("question") && m.state == QLatin1String("pending"))
            out << QJsonObject{{QStringLiteral("requestId"), m.id},
                               {QStringLiteral("kind"), QStringLiteral("ask")},
                               {QStringLiteral("toolName"), QStringLiteral("ask")},
                               {QStringLiteral("summary"), AgentUtil::truncate(m.text.simplified(), 160)},
                               {QStringLiteral("detail"), AgentUtil::truncate(m.text, 20000)}};
    // Workers it proposed that wait for the user's confirmation: one request per spawn_agent / spawn_agents call.
    QStringList batches;
    QHash<QString, QJsonArray> workers;
    QHash<QString, QStringList> names, tasks;
    for (const SpawnQueue::Proposal &x : m_app->spawnQueue()->proposals()) {
        if (x.orchestratorId != a->id() || x.state != QLatin1String("pending"))
            continue;
        if (!batches.contains(x.batchId))
            batches << x.batchId;
        const bool asProposed = !x.proposedEngine.isEmpty();
        const QString engine = asProposed ? x.proposedEngine : x.engine;
        const QString modelId = asProposed ? x.proposedModel : x.model;
        const QString effort = asProposed ? x.proposedEffort : x.effort;
        const QString model = modelId.isEmpty() ? QStringLiteral("default model") : modelId;
        workers[x.batchId] << QJsonObject{{QStringLiteral("name"), x.name},
                                          {QStringLiteral("engine"), engine},
                                          {QStringLiteral("model"), modelId},
                                          {QStringLiteral("effort"), effort},
                                          {QStringLiteral("cwd"), x.cwd},
                                          {QStringLiteral("isolation"), x.isolation},
                                          {QStringLiteral("reason"), x.reason},
                                          {QStringLiteral("task"), AgentUtil::truncate(x.task, 4000)}};
        names[x.batchId] << QStringLiteral("%1 (%2/%3)").arg(x.name, engine, model);
        tasks[x.batchId] << QStringLiteral("## %1 · %2/%3\n%4").arg(x.name, engine, model, AgentUtil::truncate(x.task, 1500));
    }
    for (const QString &batch : std::as_const(batches))
        out << QJsonObject{{QStringLiteral("requestId"), spawnRequestId(batch)},
                           {QStringLiteral("kind"), QStringLiteral("spawn")},
                           {QStringLiteral("toolName"), QStringLiteral("spawn_agents")},
                           {QStringLiteral("summary"), AgentUtil::truncate(QStringLiteral("Start %1: %2").arg(names[batch].size() == 1 ? QStringLiteral("a worker") : QStringLiteral("%1 workers").arg(names[batch].size()),
                                                                                                              names[batch].join(QStringLiteral(", "))), 300)},
                           {QStringLiteral("detail"), AgentUtil::truncate(tasks[batch].join(QStringLiteral("\n\n")), 20000)},
                           {QStringLiteral("workers"), workers[batch]}};
    // Whose each is: answers go to that agent.
    for (qsizetype i = 0; i < out.size(); ++i) {
        QJsonObject r = out.at(i).toObject();
        r.insert(QStringLiteral("agent"), a->id());
        r.insert(QStringLiteral("agentName"), a->name());
        out.replace(i, r);
    }
    return out;
}

QJsonArray ClientApi::requestsFor(const Client *c, const Agent *a, const QJsonArray &all) const
{
    QJsonArray out;
    for (const QJsonValue &v : all) {
        QJsonObject r = v.toObject();
        const Agent *who = m_app->agentById(r.value(QStringLiteral("agent")).toString());
        if (!inScope(c, who ? who : a)) {
            // Outside its box: that it waits, and for what kind of answer; the user gives it in Orchestrator.
            out << QJsonObject{{QStringLiteral("kind"), r.value(QStringLiteral("kind"))}, {QStringLiteral("answerable"), false}};
            continue;
        }
        // The app's own approval cards are the user's for a box (else a box approves its own spawns).
        r.insert(QStringLiteral("answerable"), c->box.isEmpty() || !r.value(QStringLiteral("requestId")).toString().startsWith(QLatin1String("app-")));
        out << r;
    }
    return out;
}

QJsonObject ClientApi::answerable(const Client *c, const Agent *a, const QString &requestId, QString *err) const
{
    if (!inScope(c, a)) {
        *err = QStringLiteral("%1 runs outside your box: the user answers it in Orchestrator").arg(a->id());
        return {};
    }
    for (const QJsonValue &v : requestsFor(c, a, ownRequestsOf(a))) {
        const QJsonObject r = v.toObject();
        if (r.value(QStringLiteral("requestId")).toString() != requestId)
            continue;
        if (!r.value(QStringLiteral("answerable")).toBool()) {
            *err = QStringLiteral("approvals are the user's: answer them in Orchestrator");
            return {};
        }
        return r;
    }
    *err = QStringLiteral("%1 doesn't wait for %2 (answered already, or no such request)").arg(a->name(), requestId);
    return {};
}

void ClientApi::checkRequests(const Agent *a)
{
    if (a->options().clientId.isEmpty() && a->options().watcherId.isEmpty())
        return;
    const QJsonArray all = requestsOf(a);
    const auto it = m_requests.constFind(a->id());
    if (it == m_requests.cend() ? all.isEmpty() : *it == all)
        return;
    m_requests.insert(a->id(), all);
    for (Client *c : clientsOf(a))
        send(c, {{QStringLiteral("event"), QStringLiteral("input_needed")},
                 {QStringLiteral("agent"), a->id()},
                 {QStringLiteral("requests"), requestsFor(c, a, all)}});
}

void ClientApi::requestsMaybeChanged()
{
    for (const QString &id : std::as_const(m_tracked))
        m_requestsDirty.insert(id);
    if (!m_requestsDirty.isEmpty() && !m_stateTimer->isActive())
        m_stateTimer->start();
}

void ClientApi::track(Agent *a)
{
    if (!m_queueHooked && m_app->spawnQueue()) {
        // (created after the hub) Proposed workers come and get decided there.
        m_queueHooked = true;
        const auto proposals = [this](const QString &orchestratorId) {
            m_requestsDirty.insert(orchestratorId);
            if (!m_stateTimer->isActive())
                m_stateTimer->start();
        };
        connect(m_app->spawnQueue(), &SpawnQueue::batchAdded, this, proposals);
        connect(m_app->spawnQueue(), &SpawnQueue::pendingChanged, this, proposals);
    }
    if (m_tracked.contains(a->id()))
        return;
    m_tracked.insert(a->id());
    const QString id = a->id();
    const auto dirty = [this, id] {
        m_dirty.insert(id);
        if (!m_stateTimer->isActive())
            m_stateTimer->start();
    };
    for (auto sig : {&Agent::statusChanged, &Agent::usageChanged, &Agent::pendingPermissionsChanged, &Agent::nameChanged,
                     &Agent::modelChanged, &Agent::effortChanged})
        connect(a, sig, this, dirty);
    // An error with no turn to end (it couldn't even start: no box, no CLI): its clients hear that it ended too.
    connect(a, &Agent::statusChanged, this, [this, a] {
        if (a->status() != QLatin1String("error") || m_errorPending.contains(a->id()))
            return;
        m_errorPending.insert(a->id());
        QTimer::singleShot(0, this, [this, guard = QPointer<Agent>(a)] {
            if (guard && m_errorPending.remove(guard->id()) && guard->status() == QLatin1String("error"))
                agentTurnEnded(guard, guard->lastAssistantText(), QStringLiteral("error"), guard->lastError());
        });
    });
    connect(a, &QObject::destroyed, this, [this, id] {
        m_tracked.remove(id);
        m_rowsTracked.remove(id);
    });
}

void ClientApi::flushStates()
{
    const QSet<QString> dirty = std::exchange(m_dirty, {});
    QSet<QString> requests = std::exchange(m_requestsDirty, {});
    requests.unite(dirty); // a permission card came or went
    for (const QString &id : QSet<QString>(requests))
        if (const Agent *a = m_app->agentById(id); a && !a->parentId().isEmpty())
            requests.insert(a->parentId()); // a worker's are its lead's too
    for (const QString &id : dirty) {
        const Agent *a = m_app->agentById(id);
        if (!a)
            continue;
        for (Client *c : std::as_const(m_clients))
            if (!c->closed && (c->subscribed.contains(id) || owns(c, a) || watches(c, a))) {
                QJsonObject e = stateOf(c, a);
                e.insert(QStringLiteral("event"), QStringLiteral("state"));
                send(c, e);
            }
    }
    for (const QString &id : std::as_const(requests))
        if (const Agent *a = m_app->agentById(id))
            checkRequests(a);
}

void ClientApi::trackRows(Agent *a)
{
    if (m_rowsTracked.contains(a->id()))
        return;
    m_rowsTracked.insert(a->id());
    const QString id = a->id();
    TranscriptModel *t = a->transcript();
    connect(t, &QAbstractItemModel::rowsInserted, this, [this, id](const QModelIndex &, int first, int last) {
        rowsChanged(id, QStringLiteral("insert"), first, last);
    });
    connect(t, &QAbstractItemModel::dataChanged, this, [this, id](const QModelIndex &tl, const QModelIndex &br) {
        rowsChanged(id, QStringLiteral("update"), tl.row(), br.row());
    });
    connect(t, &QAbstractItemModel::rowsRemoved, this, [this, id](const QModelIndex &, int first, int last) {
        rowsChanged(id, QStringLiteral("remove"), first, last);
    });
    connect(t, &QAbstractItemModel::modelReset, this, [this, id] { rowsChanged(id, QStringLiteral("reset"), 0, -1); });
    connect(t, &QAbstractItemModel::layoutChanged, this, [this, id] { rowsChanged(id, QStringLiteral("reset"), 0, -1); });
}

void ClientApi::rowsChanged(const QString &agentId, const QString &op, int first, int last)
{
    QList<Client *> to;
    for (Client *c : std::as_const(m_clients))
        if (!c->closed && c->subscribed.contains(agentId))
            to << c;
    const Agent *a = m_app->agentById(agentId);
    if (to.isEmpty() || !a)
        return;
    const QList<TranscriptItem> &items = a->transcript()->items();
    QJsonObject e{{QStringLiteral("event"), QStringLiteral("rows")}, {QStringLiteral("agent"), agentId}, {QStringLiteral("op"), op},
                  {QStringLiteral("index"), first}};
    if (op == QLatin1String("remove")) {
        e.insert(QStringLiteral("count"), last - first + 1);
    } else {
        if (op == QLatin1String("reset"))
            last = int(items.size()) - 1;
        QJsonArray rows;
        for (int i = qMax(0, first); i <= last && i < items.size(); ++i)
            rows << rowJson(items.at(i));
        e.insert(QStringLiteral("rows"), rows);
    }
    for (Client *c : std::as_const(to))
        send(c, e);
}

// ---------------------------------------------------------------------------
// Turns, removal, the team going idle
// ---------------------------------------------------------------------------

void ClientApi::agentTurnEnded(Agent *agent, const QString &finalText, const QString &stopReason, const QString &error)
{
    m_errorPending.remove(agent->id()); // the error's turn end, told now
    const QString parentId = agent->parentId();
    if (m_teamWait.contains(parentId))
        QTimer::singleShot(0, this, [this, parentId] { checkTeamIdle(parentId); }); // after its report reached the lead
    const bool followed = !agent->options().clientId.isEmpty() || !agent->options().watcherId.isEmpty();
    if (!followed)
        return;
    if (stopReason == QLatin1String("done") && !finalText.trimmed().isEmpty())
        m_finalText.insert(agent->id(), finalText);
    const bool busyTeam = teamBusy(agent);
    if (busyTeam)
        m_teamWait.insert(agent->id());
    else
        m_teamWait.remove(agent->id());
    QJsonObject e{{QStringLiteral("event"), QStringLiteral("turn_finished")},
                  {QStringLiteral("agent"), agent->id()},
                  {QStringLiteral("finalText"), finalText},
                  {QStringLiteral("status"), agent->status()},
                  {QStringLiteral("teamBusy"), busyTeam},
                  {QStringLiteral("stopReason"), stopReason}};
    if (!error.isEmpty())
        e.insert(QStringLiteral("error"), error);
    for (Client *c : clientsOf(agent))
        send(c, e);
}

void ClientApi::checkTeamIdle(const QString &leadId)
{
    Agent *lead = m_app->agentById(leadId);
    if (!lead) {
        m_teamWait.remove(leadId);
        return;
    }
    if (!m_teamWait.contains(leadId) || lead->isBusy() || teamBusy(lead))
        return; // a busy lead says so itself when its turn ends
    m_teamWait.remove(leadId);
    const QJsonObject e{{QStringLiteral("event"), QStringLiteral("turn_finished")},
                        {QStringLiteral("agent"), leadId},
                        {QStringLiteral("finalText"), m_finalText.value(leadId, lead->lastAssistantText())},
                        {QStringLiteral("status"), lead->status()},
                        {QStringLiteral("teamBusy"), false},
                        {QStringLiteral("stopReason"), QStringLiteral("done")}};
    for (Client *c : clientsOf(lead))
        send(c, e);
}

void ClientApi::agentRemoved(Agent *agent)
{
    const QString id = agent->id();
    for (Client *c : clientsOf(agent))
        send(c, {{QStringLiteral("event"), QStringLiteral("removed")}, {QStringLiteral("agent"), id}});
    for (Client *c : std::as_const(m_clients))
        c->subscribed.remove(id);
    m_handlers.remove(id);
    m_finalText.remove(id);
    m_teamWait.remove(id);
    m_dirty.remove(id);
    m_errorPending.remove(id);
    m_requests.remove(id);
    m_requestsDirty.remove(id);
    // Its tool calls end with it.
    for (auto it = m_calls.begin(); it != m_calls.end();)
        it = it->agentId == id ? m_calls.erase(it) : std::next(it);
    const QString parentId = agent->parentId();
    if (m_teamWait.contains(parentId))
        QTimer::singleShot(0, this, [this, parentId] { checkTeamIdle(parentId); });
}

// ---------------------------------------------------------------------------
// Client tools
// ---------------------------------------------------------------------------

QJsonArray ClientApi::toolDefsOf(const Agent *agent)
{
    QJsonArray out;
    for (const QVariant &v : agent->options().clientTools) {
        const QVariantMap t = v.toMap();
        // Loaded up front: they are what the session is for (Claude Code would otherwise defer them behind ToolSearch).
        out << QJsonObject{{QStringLiteral("name"), t.value(QStringLiteral("name")).toString()},
                           {QStringLiteral("description"), t.value(QStringLiteral("description")).toString()},
                           {QStringLiteral("schema"), QJsonObject::fromVariantMap(t.value(QStringLiteral("inputSchema")).toMap())},
                           {QStringLiteral("readOnly"), false},
                           {QStringLiteral("alwaysLoad"), true}};
    }
    return out;
}

bool ClientApi::isClientTool(const Agent *agent, const QString &tool) const
{
    for (const QVariant &v : agent->options().clientTools)
        if (v.toMap().value(QStringLiteral("name")).toString() == tool) {
            for (const QJsonValue &t : m_hub->hubToolDefs(agent)) // the app's own tools keep their names
                if (t.toObject().value(QStringLiteral("name")).toString() == tool)
                    return false;
            return true;
        }
    return false;
}

void ClientApi::callTool(Agent *caller, OrchestrationHub::Conn *conn, const QJsonValue &requestId, const QString &tool,
                         const QJsonObject &args, std::function<void(bool, const QString &)> done)
{
    const QString clientId = caller->options().clientId;
    // The connection that attached the session, else any of the same client in a scope that sees the agent.
    Client *c = client(m_handlers.value(caller->id()));
    if (!c || c->clientId != clientId)
        c = nullptr;
    for (Client *x : std::as_const(m_clients))
        if (!c && !x->closed && x->hello && x->clientId == clientId && inScope(x, caller))
            c = x;
    if (!c) {
        const QString who = caller->options().clientName.isEmpty() ? QStringLiteral("The client") : caller->options().clientName;
        done(false, QStringLiteral("%1 is not running: %2 is unavailable").arg(who, tool));
        return;
    }
    const QString callId = QStringLiteral("c%1").arg(++m_seq);
    m_calls.insert(callId, {caller->id(), clientId, c->serial, conn, requestId, std::move(done)});
    send(c, {{QStringLiteral("event"), QStringLiteral("tool_call")},
             {QStringLiteral("callId"), callId},
             {QStringLiteral("agent"), caller->id()},
             {QStringLiteral("tool"), tool},
             {QStringLiteral("args"), args}});
}

void ClientApi::dropCalls(std::function<bool(OrchestrationHub::Conn *, const QJsonValue &)> pred)
{
    for (auto it = m_calls.begin(); it != m_calls.end();)
        it = pred(it->conn, it->requestId) ? m_calls.erase(it) : std::next(it);
}

void ClientApi::prepareHandover()
{
    const QHash<QString, Call> calls = std::exchange(m_calls, {});
    for (const Call &call : calls)
        call.done(false, QStringLiteral("The Orchestrator app was just updated while this tool ran: call it again."));
}
