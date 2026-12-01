// The client API (ClientApi, ../heoagent/PROTOCOL.md): hello first, engines and projects, sessions with the client's
// tools and prompt (a tool call round trip through the hub, as the Command Code mod speaks it), and box scoping: a
// box's client sees and runs agents in its box only, and an agent outside it starts only once the user approved
// (never by bypass, never by the box itself). basebox_stub.py stands in for basebox; no model is called.
#include "Agent.h"
#include "AppController.h"
#include "Approvals.h"
#include "Boxes.h"
#include "ClientApi.h"
#include "CommsModel.h"
#include "OrchestrationHub.h"
#include "SpawnQueue.h"
#include "hubclient.h"
#include "testenv.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QtTest>

// One connection to the client API: requests wait for their response, events are kept until a test takes them.
class ApiClient
{
public:
    explicit ApiClient(const QString &path)
    {
        sock.connectToServer(path);
        sock.waitForConnected(3000);
    }
    // Send a request without waiting: its id.
    int post(const QString &method, const QJsonObject &params = {})
    {
        const int id = ++seq;
        sock.write(QJsonDocument(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("method"), method}, {QStringLiteral("params"), params}})
                       .toJson(QJsonDocument::Compact)
                   + '\n');
        sock.flush();
        return id;
    }
    QJsonObject request(const QString &method, const QJsonObject &params = {}, int timeoutMs = 10000)
    {
        return response(post(method, params), timeoutMs);
    }
    // The response to request `id` (empty on timeout / disconnect).
    QJsonObject response(int id, int timeoutMs = 10000)
    {
        QJsonObject r;
        pump([&] {
            for (qsizetype i = 0; i < pending.size(); ++i)
                if (pending.at(i).value(QStringLiteral("id")).toInt() == id && !pending.at(i).contains(QStringLiteral("event"))) {
                    r = pending.takeAt(i);
                    return true;
                }
            return false;
        }, timeoutMs);
        return r;
    }
    QJsonObject hello(const QString &clientId = QStringLiteral("client-1"))
    {
        return request(QStringLiteral("hello"), {{QStringLiteral("client"), QStringLiteral("heoagent")},
                                                 {QStringLiteral("clientId"), clientId},
                                                 {QStringLiteral("version"), 1}});
    }
    // The first event `name` (matching `pred`), taken out of what arrived.
    QJsonObject event(const QString &name, std::function<bool(const QJsonObject &)> pred = {}, int timeoutMs = 10000)
    {
        QJsonObject e;
        pump([&] {
            for (qsizetype i = 0; i < pending.size(); ++i)
                if (pending.at(i).value(QStringLiteral("event")).toString() == name && (!pred || pred(pending.at(i)))) {
                    e = pending.takeAt(i);
                    return true;
                }
            return false;
        }, timeoutMs);
        return e;
    }
    bool waitDisconnected()
    {
        pump([&] { return sock.state() == QLocalSocket::UnconnectedState; }, 5000);
        return sock.state() == QLocalSocket::UnconnectedState;
    }

    QLocalSocket sock;
    QList<QJsonObject> pending;
    int seq = 0;

private:
    void pump(const std::function<bool()> &done, int timeoutMs)
    {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < timeoutMs) {
            while (sock.canReadLine())
                pending << QJsonDocument::fromJson(sock.readLine()).object();
            if (done())
                return;
            if (sock.state() != QLocalSocket::ConnectedState && !sock.bytesAvailable())
                return;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            sock.waitForReadyRead(20);
        }
    }
};

static QJsonObject result(const QJsonObject &r) { return r.value(QStringLiteral("result")).toObject(); }
static QString error(const QJsonObject &r) { return r.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString(); }

class TestClientApi : public QObject
{
    Q_OBJECT
    AppController *app = nullptr;
    QString repo, loose, hostSock, boxSock;

    QStringList names(const QJsonArray &list, const char *key)
    {
        QStringList out;
        for (const QJsonValue &v : list)
            out << v.toObject().value(QLatin1String(key)).toString();
        return out;
    }
    // A card waiting for the user, as an engine (or the app) would put it in the transcript.
    void addCard(Agent *a, const QString &requestId, const QString &tool, const QVariantMap &detail, const QString &text = {})
    {
        TranscriptItem it;
        it.kind = QStringLiteral("permission");
        it.requestId = requestId;
        it.permissionState = QStringLiteral("pending");
        it.toolName = tool;
        it.toolSummary = tool + QStringLiteral(" summary");
        it.toolDetail = detail;
        it.text = text;
        a->transcript()->append(it);
        a->setPendingPermissions(int(a->pendingPermissionList().size()));
    }
    // The next input_needed for the agent with n requests: those requests.
    QJsonArray requests(ApiClient &c, const Agent *a, int n)
    {
        const QJsonObject e = c.event(QStringLiteral("input_needed"), [&](const QJsonObject &x) {
            return x.value(QStringLiteral("agent")).toString() == a->id() && x.value(QStringLiteral("requests")).toArray().size() == n;
        });
        if (!e.contains(QStringLiteral("requests")))
            QTest::qFail(qPrintable(QStringLiteral("no input_needed with %1 requests for %2").arg(n).arg(a->id())), __FILE__, __LINE__);
        return e.value(QStringLiteral("requests")).toArray();
    }
    QJsonObject request(const QJsonArray &list, const QString &requestId)
    {
        for (const QJsonValue &v : list)
            if (v.toObject().value(QStringLiteral("requestId")).toString() == requestId)
                return v.toObject();
        return {};
    }
    static QString spawnRequestOf(const QString &batchId) { return QStringLiteral("spawn-") + batchId; }
    QString pendingApproval(Agent *a)
    {
        for (const QVariant &v : a->pendingPermissionList())
            if (v.toMap().value(QStringLiteral("toolName")).toString() == QLatin1String("client-spawn"))
                return v.toMap().value(QStringLiteral("requestId")).toString();
        return {};
    }

private slots:
    void initTestCase()
    {
        repo = TestEnv::makeRepo(QStringLiteral("shop"));
        loose = TestEnv::makeRepo(QStringLiteral("loose"));
        const QString state = TestEnv::root() + QStringLiteral("/basebox-state.json");
        QFile s(state);
        QVERIFY(s.open(QIODevice::WriteOnly));
        s.write(QJsonDocument(QJsonObject{{QStringLiteral("boxes"), QJsonObject{{QStringLiteral("shop"),
                                                                                 QJsonObject{{QStringLiteral("files"), repo}}}}}})
                    .toJson());
        s.close();
        qputenv("ORCH_BASEBOX", ORCH_UNIT_DIR "/basebox_stub.py");
        qputenv("BASEBOX_STUB_STATE", QFile::encodeName(state));
        TestEnv::isolateApp();
        qputenv("ORCH_GATEWAY_UPSTREAM", "127.0.0.1:1"); // nothing leaves this computer
        // The box's Claude Code: a stand-in (found on PATH, as the claude-code app's software would be).
        const QString bin = TestEnv::root() + QStringLiteral("/bin");
        QDir().mkpath(bin);
        QFile claude(bin + QStringLiteral("/claude"));
        QVERIFY(claude.open(QIODevice::WriteOnly));
        QFile src(QStringLiteral(ORCH_UNIT_DIR "/box_claude_stub.py"));
        QVERIFY(src.open(QIODevice::ReadOnly));
        claude.write(src.readAll().replace("LOG", "'" + QFile::encodeName(TestEnv::root() + QStringLiteral("/box-claude")) + "'"));
        claude.close();
        claude.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PATH", QFile::encodeName(bin) + ':' + qgetenv("PATH"));
        qputenv("ANTHROPIC_API_KEY", "sk-host-key");
        app = AppController::instance();
        QVERIFY(app->boxes()->enabled());
        hostSock = TestEnv::root() + QStringLiteral("/run/client-test.sock");
        QVERIFY(app->hub()->clientApi()->listen(hostSock));
        QString err;
        QVERIFY2(app->boxes()->prepare(QStringLiteral("shop"), &err), qPrintable(err));
        boxSock = app->boxes()->serviceFile(QStringLiteral("shop"), QStringLiteral("client.sock"), false);
        QVERIFY(QFileInfo::exists(boxSock));
        QCOMPARE(QFileInfo(hostSock).permissions() & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther),
                 QFileDevice::Permissions());
        app->workspace()->pinProject(repo);
        app->workspace()->pinProject(loose);
    }

    void helloComesFirst()
    {
        ApiClient c(hostSock);
        QVERIFY(!error(c.request(QStringLiteral("list_projects"))).isEmpty());
        QVERIFY(c.waitDisconnected());
        ApiClient d(hostSock);
        QVERIFY(!error(d.request(QStringLiteral("hello"), {{QStringLiteral("client"), QStringLiteral("heoagent")}})).isEmpty()); // no clientId
        QVERIFY(d.waitDisconnected());
    }

    void helloSaysWhereTheClientIs()
    {
        ApiClient host(hostSock);
        const QJsonObject h = result(host.hello());
        QCOMPARE(h.value(QStringLiteral("version")).toInt(), 1);
        QCOMPARE(h.value(QStringLiteral("box")).toString(), QString());
        QVERIFY(h.value(QStringLiteral("boxFolders")).toArray().isEmpty());
        QCOMPARE(h.value(QStringLiteral("home")).toString(), QDir::homePath());

        ApiClient box(boxSock);
        const QJsonObject b = result(box.hello());
        QCOMPARE(b.value(QStringLiteral("box")).toString(), QStringLiteral("shop"));
        const QStringList folders = b.value(QStringLiteral("boxFolders")).toVariant().toStringList();
        QCOMPARE(folders, QStringList{app->boxes()->inBoxPath(QStringLiteral("shop"), repo)});
    }

    void enginesPerScope()
    {
        ApiClient host(hostSock);
        host.hello();
        const QJsonArray all = result(host.request(QStringLiteral("list_engines"))).value(QStringLiteral("engines")).toArray();
        QCOMPARE(names(all, "engine"), (QStringList{QStringLiteral("claude"), QStringLiteral("cmd"), QStringLiteral("cursor"), QStringLiteral("codex"), QStringLiteral("ollama")}));
        QVERIFY(all.first().toObject().value(QStringLiteral("permissionModes")).toArray().contains(QStringLiteral("default")));
        ApiClient box(boxSock);
        box.hello();
        QCOMPARE(names(result(box.request(QStringLiteral("list_engines"))).value(QStringLiteral("engines")).toArray(), "engine"),
                 (QStringList{QStringLiteral("claude"), QStringLiteral("cursor"), QStringLiteral("codex")}));
    }

    void projectsPerScope()
    {
        app->workspace()->setProjectContext(loose, QStringLiteral("loose notes"));
        app->workspace()->setProjectContext(repo, QStringLiteral("shop notes"));
        ApiClient host(hostSock);
        host.hello();
        QHash<QString, QJsonObject> byName;
        for (const QJsonValue &v : result(host.request(QStringLiteral("list_projects"))).value(QStringLiteral("projects")).toArray())
            byName.insert(v.toObject().value(QStringLiteral("name")).toString(), v.toObject());
        QVERIFY(byName.value(QStringLiteral("loose")).value(QStringLiteral("inScope")).toBool());
        QCOMPARE(byName.value(QStringLiteral("loose")).value(QStringLiteral("context")).toString(), QStringLiteral("loose notes"));
        QCOMPARE(byName.value(QStringLiteral("shop")).value(QStringLiteral("box")).toString(), QStringLiteral("shop"));
        QCOMPARE(byName.value(QStringLiteral("shop")).value(QStringLiteral("path")).toString(), repo);

        ApiClient box(boxSock);
        box.hello();
        byName.clear();
        for (const QJsonValue &v : result(box.request(QStringLiteral("list_projects"))).value(QStringLiteral("projects")).toArray())
            byName.insert(v.toObject().value(QStringLiteral("name")).toString(), v.toObject());
        const QJsonObject own = byName.value(QStringLiteral("shop")), other = byName.value(QStringLiteral("loose"));
        QVERIFY(own.value(QStringLiteral("inScope")).toBool());
        QCOMPARE(own.value(QStringLiteral("path")).toString(), app->boxes()->inBoxPath(QStringLiteral("shop"), repo));
        QCOMPARE(own.value(QStringLiteral("context")).toString(), QStringLiteral("shop notes"));
        // Elsewhere: its name and path, nothing more.
        QVERIFY(!other.isEmpty());
        QCOMPARE(other.value(QStringLiteral("inScope")).toBool(true), false);
        QVERIFY(!other.contains(QStringLiteral("context")));
        QVERIFY(!other.contains(QStringLiteral("agents")));
    }

    void sessionToolsRoundTrip()
    {
        ApiClient c(hostSock);
        c.hello(QStringLiteral("heo-host"));
        const QJsonObject tool{{QStringLiteral("name"), QStringLiteral("memory_search")},
                               {QStringLiteral("description"), QStringLiteral("Search the memories.")},
                               {QStringLiteral("inputSchema"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                                                                           {QStringLiteral("properties"), QJsonObject{{QStringLiteral("query"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}}}}}};
        const QJsonObject r = c.request(QStringLiteral("create_session"), {{QStringLiteral("name"), QStringLiteral("Heo: test")},
                                                                           {QStringLiteral("engine"), QStringLiteral("claude")},
                                                                           {QStringLiteral("cwd"), loose},
                                                                           {QStringLiteral("systemPrompt"), QStringLiteral("You are Heo.")},
                                                                           {QStringLiteral("tools"), QJsonArray{tool}}});
        Agent *a = app->agentById(result(r).value(QStringLiteral("agent")).toString());
        QVERIFY2(a, qPrintable(error(r)));
        QCOMPARE(a->name(), QStringLiteral("Heo: test"));
        QCOMPARE(a->status(), QStringLiteral("stopped")); // nothing runs until send
        QCOMPARE(a->options().clientId, QStringLiteral("heo-host"));
        // Frozen in the conversation's prefix with the app's own prompt and tools.
        QVERIFY(app->hub()->sessionSystemPrompt(a).endsWith(QStringLiteral("You are Heo.")));
        QVERIFY(names(app->hub()->sessionToolDefs(a), "name").contains(QStringLiteral("memory_search")));
        // Saved with the roster even before its first message.
        app->saveState();
        bool saved = false;
        for (const QVariant &v : QSettings(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Orchestrator"), QStringLiteral("Orchestrator")).value(QStringLiteral("session/agents")).toList())
            saved |= v.toMap().value(QStringLiteral("id")).toString() == a->id()
                     && v.toMap().value(QStringLiteral("clientTools")).toList().size() == 1;
        QVERIFY(saved);

        // The agent calls it (as the Command Code mod would): the client gets a tool_call and answers it.
        HubClient mod(app->hubSocket());
        const QJsonObject hello = mod.hello(a, app->hub()->tokenFor(a->id()));
        QVERIFY(toolNames(hello).contains(QStringLiteral("memory_search")));
        QVERIFY(hello.value(QStringLiteral("systemPrompt")).toString().contains(QStringLiteral("You are Heo.")));
        mod.sendRaw(QJsonDocument(QJsonObject{{QStringLiteral("type"), QStringLiteral("call")}, {QStringLiteral("id"), 900},
                                              {QStringLiteral("tool"), QStringLiteral("mcp__orchestrator__memory_search")},
                                              {QStringLiteral("args"), QJsonObject{{QStringLiteral("query"), QStringLiteral("japan")}}}})
                        .toJson(QJsonDocument::Compact)
                    + '\n');
        const QJsonObject call = c.event(QStringLiteral("tool_call"));
        QCOMPARE(call.value(QStringLiteral("agent")).toString(), a->id());
        QCOMPARE(call.value(QStringLiteral("tool")).toString(), QStringLiteral("memory_search"));
        QCOMPARE(call.value(QStringLiteral("args")).toObject().value(QStringLiteral("query")).toString(), QStringLiteral("japan"));
        // Someone else's tool_result doesn't count.
        ApiClient other(hostSock);
        other.hello(QStringLiteral("someone-else"));
        QVERIFY(!error(other.request(QStringLiteral("tool_result"), {{QStringLiteral("callId"), call.value(QStringLiteral("callId"))},
                                                                     {QStringLiteral("text"), QStringLiteral("forged")}})).isEmpty());
        const QJsonObject res = c.request(QStringLiteral("tool_result"), {{QStringLiteral("callId"), call.value(QStringLiteral("callId"))},
                                                                          {QStringLiteral("ok"), true},
                                                                          {QStringLiteral("text"), QStringLiteral("trip-japan-2027")}});
        QVERIFY2(res.contains(QStringLiteral("result")), QJsonDocument(res).toJson().constData());
        QTRY_VERIFY(mod.sock.canReadLine());
        const QJsonObject answer = QJsonDocument::fromJson(mod.sock.readLine()).object();
        QCOMPARE(answer.value(QStringLiteral("id")).toInt(), 900);
        QVERIFY(answer.value(QStringLiteral("ok")).toBool());
        QCOMPARE(answer.value(QStringLiteral("text")).toString(), QStringLiteral("trip-japan-2027"));

        // Someone else may not drive it, nor see its info.
        QVERIFY(!error(other.request(QStringLiteral("send"), {{QStringLiteral("agent"), a->id()}, {QStringLiteral("text"), QStringLiteral("hi")}})).isEmpty());
        const QJsonObject info = result(other.request(QStringLiteral("agent_info"), {{QStringLiteral("agents"), QJsonArray{a->id()}}}));
        QCOMPARE(info.value(QStringLiteral("agents")).toArray().first().toObject().value(QStringLiteral("exists")).toBool(true), false);
        // A reconnect attaches it again.
        ApiClient again(hostSock);
        again.hello(QStringLiteral("heo-host"));
        const QJsonArray attached = result(again.request(QStringLiteral("attach"), {{QStringLiteral("agents"), QJsonArray{a->id(), QStringLiteral("a99999")}}}))
                                        .value(QStringLiteral("agents")).toArray();
        QCOMPARE(names(attached, "agent"), QStringList{a->id()});

        // No client connected: the agent hears so at once.
        c.sock.disconnectFromServer();
        again.sock.disconnectFromServer();
        QTest::qWait(100);
        const QJsonObject gone = mod.call(QStringLiteral("memory_search"), {{QStringLiteral("query"), QStringLiteral("x")}});
        QCOMPARE(gone.value(QStringLiteral("ok")).toBool(true), false);
        QCOMPARE(gone.value(QStringLiteral("text")).toString(), QStringLiteral("heoagent is not running: memory_search is unavailable"));
    }

    void toolNamesAreChecked()
    {
        ApiClient c(hostSock);
        c.hello();
        auto create = [&](const QJsonArray &tools) {
            return c.request(QStringLiteral("create_session"), {{QStringLiteral("cwd"), loose}, {QStringLiteral("tools"), tools}});
        };
        const int before = app->agents()->agents().size();
        QVERIFY(error(create({QJsonObject{{QStringLiteral("name"), QStringLiteral("save_screenshot")}}})).contains(QStringLiteral("already taken")));
        QVERIFY(!error(create({QJsonObject{{QStringLiteral("name"), QStringLiteral("bad name")}}})).isEmpty());
        QVERIFY(!error(create({QJsonObject{{QStringLiteral("name"), QStringLiteral("x")}}, QJsonObject{{QStringLiteral("name"), QStringLiteral("x")}}})).isEmpty());
        QCOMPARE(app->agents()->agents().size(), before);
    }

    void boxSessionsStayInTheBox()
    {
        ApiClient box(boxSock);
        box.hello(QStringLiteral("heo-box"));
        const QString inBox = app->boxes()->inBoxPath(QStringLiteral("shop"), repo);
        // Not outside its folders, not an engine that can't run in boxes.
        QVERIFY(!error(box.request(QStringLiteral("create_session"), {{QStringLiteral("cwd"), loose}})).isEmpty());
        QVERIFY(!error(box.request(QStringLiteral("create_session"), {{QStringLiteral("cwd"), QDir::homePath()}})).isEmpty());
        QVERIFY(!error(box.request(QStringLiteral("create_session"), {{QStringLiteral("cwd"), inBox}, {QStringLiteral("engine"), QStringLiteral("cmd")}})).isEmpty());
        const QJsonObject r = box.request(QStringLiteral("create_session"), {{QStringLiteral("cwd"), inBox}, {QStringLiteral("name"), QStringLiteral("boxed")}});
        Agent *a = app->agentById(result(r).value(QStringLiteral("agent")).toString());
        QVERIFY2(a, qPrintable(error(r)));
        QCOMPARE(a->box(), QStringLiteral("shop"));
        QCOMPARE(a->cwd(), repo);

        // It reads agents of its box only.
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = loose;
        Agent *outside = app->spawn(o, false);
        QVERIFY(!error(box.request(QStringLiteral("subscribe"), {{QStringLiteral("agent"), outside->id()}})).isEmpty());
        QVERIFY(!error(box.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), outside->id()}, {QStringLiteral("requestId"), QStringLiteral("x")},
                                                                         {QStringLiteral("decision"), QStringLiteral("allow")}})).isEmpty());
        const QJsonObject sub = result(box.request(QStringLiteral("subscribe"), {{QStringLiteral("agent"), a->id()}}));
        QCOMPARE(sub.value(QStringLiteral("state")).toObject().value(QStringLiteral("agent")).toString(), a->id());
        // Rows follow: a new one, then its update.
        TranscriptItem it;
        it.kind = QStringLiteral("system");
        it.text = QStringLiteral("first");
        const QString itemId = a->transcript()->append(it);
        QJsonObject ev = box.event(QStringLiteral("rows"), [&](const QJsonObject &e) { return e.value(QStringLiteral("op")).toString() == QLatin1String("insert"); });
        QCOMPARE(ev.value(QStringLiteral("rows")).toArray().first().toObject().value(QStringLiteral("text")).toString(), QStringLiteral("first"));
        a->transcript()->update(itemId, [](TranscriptItem &t) { t.text = QStringLiteral("second"); });
        ev = box.event(QStringLiteral("rows"), [&](const QJsonObject &e) { return e.value(QStringLiteral("op")).toString() == QLatin1String("update"); });
        QCOMPARE(ev.value(QStringLiteral("rows")).toArray().first().toObject().value(QStringLiteral("id")).toString(), itemId);
        // State, coalesced.
        a->setStatus(QStringLiteral("stopped"), QStringLiteral("one"));
        a->setStatus(QStringLiteral("stopped"), QStringLiteral("two"));
        QCOMPARE(box.event(QStringLiteral("state")).value(QStringLiteral("statusText")).toString(), QStringLiteral("two"));
        app->removeAgent(outside->id());
    }

    void spawnInTheBoxNeedsNoApproval()
    {
        ApiClient box(boxSock);
        box.hello(QStringLiteral("heo-box"));
        const QJsonObject r = box.request(QStringLiteral("spawn"), {{QStringLiteral("cwd"), app->boxes()->inBoxPath(QStringLiteral("shop"), repo)},
                                                                    {QStringLiteral("prompt"), QStringLiteral("do it")},
                                                                    {QStringLiteral("engine"), QStringLiteral("claude")}});
        Agent *a = app->agentById(result(r).value(QStringLiteral("agent")).toString());
        QVERIFY2(a, qPrintable(error(r)));
        QCOMPARE(a->box(), QStringLiteral("shop"));
        QCOMPARE(a->options().watcherId, QStringLiteral("heo-box"));
        QCOMPARE(a->task(), QStringLiteral("do it"));
        a->stop();
        app->removeAgent(a->id());
        QCOMPARE(box.event(QStringLiteral("removed")).value(QStringLiteral("agent")).toString(), a->id());
    }

    void spawnOutsideTheBoxAsksTheUser()
    {
        ApiClient box(boxSock);
        box.hello(QStringLiteral("heo-box2"));
        // The session that asks runs without asking (the box's "Work without asking"): the card still comes.
        const QJsonObject s = box.request(QStringLiteral("create_session"), {{QStringLiteral("cwd"), app->boxes()->inBoxPath(QStringLiteral("shop"), repo)},
                                                                             {QStringLiteral("permissionMode"), QStringLiteral("bypassPermissions")}});
        Agent *session = app->agentById(result(s).value(QStringLiteral("agent")).toString());
        QVERIFY2(session && session->fullAutonomy(), qPrintable(error(s)));
        const QJsonObject spawn{{QStringLiteral("cwd"), loose}, {QStringLiteral("prompt"), QStringLiteral("fix the tests")},
                                {QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("requester"), session->id()}};

        // Declined.
        const int id = box.post(QStringLiteral("spawn"), spawn);
        QString card;
        QTRY_VERIFY(!(card = pendingApproval(session)).isEmpty());
        // It hears that its session waits for the user, and that this one isn't its to answer.
        const QJsonObject listed = request(requests(box, session, 1), card);
        QCOMPARE(listed.value(QStringLiteral("toolName")).toString(), QStringLiteral("client-spawn"));
        QCOMPARE(listed.value(QStringLiteral("kind")).toString(), QStringLiteral("permission"));
        QCOMPARE(listed.value(QStringLiteral("answerable")).toBool(true), false);
        // The box can't answer it itself.
        QVERIFY(error(box.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), session->id()}, {QStringLiteral("requestId"), card},
                                                                        {QStringLiteral("decision"), QStringLiteral("allow")}})).contains(QStringLiteral("user's")));
        QVERIFY(app->approvals()->resolve(card, QStringLiteral("deny"), QStringLiteral("not now")));
        QJsonObject r = box.response(id);
        QCOMPARE(error(r), QStringLiteral("The user declined: not now"));

        // Approved: it runs where its project does (no box here), watched by the client.
        const int id2 = box.post(QStringLiteral("spawn"), spawn);
        QTRY_VERIFY(!(card = pendingApproval(session)).isEmpty());
        QVERIFY(app->approvals()->resolve(card, QStringLiteral("allow"), {}));
        r = box.response(id2);
        Agent *a = app->agentById(result(r).value(QStringLiteral("agent")).toString());
        QVERIFY2(a, qPrintable(error(r)));
        QCOMPARE(a->box(), QString());
        QCOMPARE(a->cwd(), loose);
        QCOMPARE(a->options().watcherId, QStringLiteral("heo-box2"));
        // Watched, not read: its info and its turns' ends, no rows.
        const QJsonObject info = result(box.request(QStringLiteral("agent_info"), {{QStringLiteral("agents"), QJsonArray{a->id()}}}))
                                     .value(QStringLiteral("agents")).toArray().first().toObject();
        QVERIFY(info.value(QStringLiteral("exists")).toBool());
        QCOMPARE(info.value(QStringLiteral("cwd")).toString(), loose);
        QVERIFY(!error(box.request(QStringLiteral("subscribe"), {{QStringLiteral("agent"), a->id()}})).isEmpty());
        // (with basebox, a project without a box doesn't run: its turn ends at once, with an error)
        const QJsonObject fin = box.event(QStringLiteral("turn_finished"), [&](const QJsonObject &e) { return e.value(QStringLiteral("agent")).toString() == a->id(); });
        QCOMPARE(fin.value(QStringLiteral("stopReason")).toString(), QStringLiteral("error"));
        // It waits for the user: the box hears that and what kind of answer, not what for, and can't give it.
        addCard(a, QStringLiteral("outside-1"), QStringLiteral("Bash"), {{QStringLiteral("command"), QStringLiteral("cat ~/.ssh/id_ed25519")}});
        const QJsonArray outside = requests(box, a, 1);
        QCOMPARE(outside.first().toObject(), (QJsonObject{{QStringLiteral("kind"), QStringLiteral("permission")}, {QStringLiteral("answerable"), false}}));
        const QJsonObject outsideInfo = result(box.request(QStringLiteral("agent_info"), {{QStringLiteral("agents"), QJsonArray{a->id()}}}))
                                            .value(QStringLiteral("agents")).toArray().first().toObject();
        QCOMPARE(outsideInfo.value(QStringLiteral("requests")).toArray(), outside);
        QVERIFY(!error(box.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), a->id()}, {QStringLiteral("requestId"), QStringLiteral("outside-1")},
                                                                         {QStringLiteral("decision"), QStringLiteral("allow")}})).isEmpty());
        QCOMPARE(a->pendingPermissions(), 1);
        // A worker of that agent, and a team it proposes, are the same: the kind of answer, nothing else.
        Agent::Options wo = a->options();
        wo.role = QStringLiteral("worker");
        wo.parentId = a->id();
        wo.watcherId.clear();
        wo.clientId.clear();
        wo.name = QStringLiteral("helper");
        wo.task.clear();
        Agent *helper = app->spawn(wo, false);
        addCard(helper, QStringLiteral("w-out"), QStringLiteral("Bash"), {{QStringLiteral("command"), QStringLiteral("ls /root")}});
        SpawnQueue::Proposal hidden;
        hidden.orchestratorId = a->id();
        hidden.name = QStringLiteral("extra");
        hidden.engine = QStringLiteral("claude");
        hidden.proposedEngine = QStringLiteral("claude");
        hidden.model = QStringLiteral("opus");
        hidden.proposedModel = QStringLiteral("sonnet");
        hidden.task = QStringLiteral("secret task");
        hidden.cwd = loose;
        const QString hiddenBatch = app->spawnQueue()->addBatch({hidden}, [](const QList<SpawnQueue::Proposal> &) {});
        const QJsonArray hiddenReqs = requests(box, a, 3);
        QStringList kinds;
        for (const QJsonValue &v : hiddenReqs) {
            const QJsonObject o = v.toObject();
            QCOMPARE(o.size(), 2);
            QCOMPARE(o.value(QStringLiteral("answerable")).toBool(), false);
            kinds << o.value(QStringLiteral("kind")).toString();
        }
        QCOMPARE(kinds.count(QStringLiteral("permission")), 2);
        QCOMPARE(kinds.count(QStringLiteral("spawn")), 1);
        const QByteArray blob = QJsonDocument(hiddenReqs).toJson();
        QVERIFY(!blob.contains("secret"));
        QVERIFY(!blob.contains("ls /root"));
        QVERIFY(!blob.contains("sonnet"));
        QVERIFY(!error(box.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), helper->id()}, {QStringLiteral("requestId"), QStringLiteral("w-out")},
                                                                         {QStringLiteral("decision"), QStringLiteral("allow")}})).isEmpty());
        QVERIFY(!error(box.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), a->id()}, {QStringLiteral("requestId"), spawnRequestOf(hiddenBatch)},
                                                                         {QStringLiteral("decision"), QStringLiteral("allow")}})).isEmpty());
        bool stillPending = false;
        for (const SpawnQueue::Proposal &p : app->spawnQueue()->proposals())
            stillPending = stillPending || (p.batchId == hiddenBatch && p.state == QLatin1String("pending"));
        QVERIFY(stillPending);
        QStringList drop;
        for (const SpawnQueue::Proposal &p : app->spawnQueue()->proposals())
            if (p.batchId == hiddenBatch && p.state == QLatin1String("pending"))
                drop << p.id;
        for (const QString &id : drop)
            app->spawnQueue()->reject(id);
        app->removeAgent(helper->id());

        // A policy of "deny" answers at once.
        app->approvals()->setPolicy(QStringLiteral("client-spawn"), QStringLiteral("deny"));
        QVERIFY(error(box.request(QStringLiteral("spawn"), spawn)).startsWith(QStringLiteral("Not allowed")));
        app->approvals()->setPolicy(QStringLiteral("client-spawn"), QStringLiteral("ask"));
        // And without a session of its own to ask in, a box client can't start anything outside.
        ApiClient lone(boxSock);
        lone.hello(QStringLiteral("nobody-here"));
        QVERIFY(error(lone.request(QStringLiteral("spawn"), spawn)).contains(QStringLiteral("requester")));
    }

    void inputNeededAndFirstAnswerWins()
    {
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = loose;
        o.role = QStringLiteral("orchestrator");
        o.watcherId = QStringLiteral("heo-answers");
        Agent *lead = app->spawn(o, false);
        ApiClient c(hostSock);
        c.hello(QStringLiteral("heo-answers")); // follows its agents from now on

        // Each card it waits on reaches the watcher with what an answer needs.
        addCard(lead, QStringLiteral("perm-1"), QStringLiteral("Bash"), {{QStringLiteral("command"), QStringLiteral("rm -rf build")}}, QStringLiteral("Clean the build"));
        QJsonObject perm = requests(c, lead, 1).first().toObject();
        QCOMPARE(perm.value(QStringLiteral("requestId")).toString(), QStringLiteral("perm-1"));
        QCOMPARE(perm.value(QStringLiteral("kind")).toString(), QStringLiteral("permission"));
        QCOMPARE(perm.value(QStringLiteral("toolName")).toString(), QStringLiteral("Bash"));
        QVERIFY(perm.value(QStringLiteral("detail")).toString().startsWith(QStringLiteral("Clean the build")));
        QVERIFY(perm.value(QStringLiteral("detail")).toString().contains(QStringLiteral("rm -rf build")));
        QVERIFY(perm.value(QStringLiteral("answerable")).toBool());
        addCard(lead, QStringLiteral("plan-1"), QStringLiteral("ExitPlanMode"), {{QStringLiteral("plan"), QStringLiteral("1. Do it.")}});
        const QJsonObject plan = request(requests(c, lead, 2), QStringLiteral("plan-1"));
        QCOMPARE(plan.value(QStringLiteral("kind")).toString(), QStringLiteral("plan"));
        QCOMPARE(plan.value(QStringLiteral("detail")).toString(), QStringLiteral("1. Do it."));
        const QVariantList options{QVariantMap{{QStringLiteral("label"), QStringLiteral("sqlite")}, {QStringLiteral("description"), QStringLiteral("small")}},
                                   QVariantMap{{QStringLiteral("label"), QStringLiteral("postgres")}, {QStringLiteral("description"), QStringLiteral("big")}}};
        addCard(lead, QStringLiteral("q-1"), QStringLiteral("AskUserQuestion"),
             {{QStringLiteral("questions"), QVariantList{QVariantMap{{QStringLiteral("question"), QStringLiteral("Which db?")},
                                                                     {QStringLiteral("header"), QStringLiteral("DB")},
                                                                     {QStringLiteral("options"), options},
                                                                     {QStringLiteral("multiSelect"), true}}}}});
        const QJsonArray three = requests(c, lead, 3);
        const QJsonObject q = request(three, QStringLiteral("q-1")).value(QStringLiteral("questions")).toArray().first().toObject();
        QCOMPARE(request(three, QStringLiteral("q-1")).value(QStringLiteral("kind")).toString(), QStringLiteral("question"));
        QCOMPARE(q.value(QStringLiteral("question")).toString(), QStringLiteral("Which db?"));
        QCOMPARE(q.value(QStringLiteral("header")).toString(), QStringLiteral("DB"));
        QVERIFY(q.value(QStringLiteral("multiSelect")).toBool());
        QCOMPARE(names(q.value(QStringLiteral("options")).toArray(), "label"), (QStringList{QStringLiteral("sqlite"), QStringLiteral("postgres")}));
        // agent_info has them too.
        const QJsonObject info = result(c.request(QStringLiteral("agent_info"), {{QStringLiteral("agents"), QJsonArray{lead->id()}}}))
                                     .value(QStringLiteral("agents")).toArray().first().toObject();
        QCOMPARE(info.value(QStringLiteral("requests")).toArray(), three);

        // Each kind has its method.
        const auto respond = [&](const QString &requestId, const QString &decision) {
            return c.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), lead->id()}, {QStringLiteral("requestId"), requestId},
                                                                    {QStringLiteral("decision"), decision}});
        };
        QVERIFY(error(c.request(QStringLiteral("answer_question"), {{QStringLiteral("agent"), lead->id()}, {QStringLiteral("requestId"), QStringLiteral("perm-1")},
                                                                    {QStringLiteral("answers"), QJsonObject{}}}))
                    .contains(QStringLiteral("respond_permission")));
        // The user answers in Orchestrator first: the client's answer comes too late.
        lead->respondPermission(QStringLiteral("perm-1"), QStringLiteral("allow"));
        QVERIFY(request(requests(c, lead, 2), QStringLiteral("perm-1")).isEmpty());
        QVERIFY(error(respond(QStringLiteral("perm-1"), QStringLiteral("deny"))).contains(QStringLiteral("doesn't wait")));
        // The client approves the plan.
        QJsonObject r = respond(QStringLiteral("plan-1"), QStringLiteral("allow"));
        QVERIFY2(r.contains(QStringLiteral("result")), qPrintable(error(r)));
        QVERIFY(request(requests(c, lead, 1), QStringLiteral("plan-1")).isEmpty());
        QVERIFY(!error(respond(QStringLiteral("plan-1"), QStringLiteral("allow"))).isEmpty());
        // An engine that no longer holds the request (no Claude Code running here) can't take an answer: the client hears so.
        QVERIFY(error(c.request(QStringLiteral("answer_question"), {{QStringLiteral("agent"), lead->id()}, {QStringLiteral("requestId"), QStringLiteral("q-1")},
                                                                    {QStringLiteral("answers"), QJsonObject{{QStringLiteral("Which db?"), QStringLiteral("sqlite")}}}}))
                    .contains(QStringLiteral("can't take")));

        // Its team question to the user.
        const QString msgId = app->hub()->post(lead->id(), QStringLiteral("user"), QStringLiteral("Postgres or SQLite?"), QStringLiteral("question"));
        const QJsonObject ask = request(requests(c, lead, 2), msgId);
        QCOMPARE(ask.value(QStringLiteral("kind")).toString(), QStringLiteral("ask"));
        QCOMPARE(ask.value(QStringLiteral("detail")).toString(), QStringLiteral("Postgres or SQLite?"));
        const auto answerAsk = [&](ApiClient &x, const QString &text) {
            return x.request(QStringLiteral("answer_ask"), {{QStringLiteral("agent"), lead->id()}, {QStringLiteral("requestId"), msgId},
                                                            {QStringLiteral("text"), text}});
        };
        ApiClient other(hostSock);
        other.hello(QStringLiteral("someone-else"));
        QVERIFY(!error(answerAsk(other, QStringLiteral("Postgres"))).isEmpty()); // not its agent
        QVERIFY(error(respond(msgId, QStringLiteral("allow"))).contains(QStringLiteral("answer_ask")));
        r = answerAsk(c, QStringLiteral("SQLite"));
        QVERIFY2(r.contains(QStringLiteral("result")), qPrintable(error(r)));
        QCOMPARE(app->comms()->find(msgId)->state, QStringLiteral("answered"));
        bool replied = false;
        for (const CommsMessage &m : app->comms()->messages())
            replied |= m.replyTo == msgId && m.fromId == QLatin1String("user") && m.text == QLatin1String("SQLite");
        QVERIFY(replied);
        QVERIFY(request(requests(c, lead, 1), msgId).isEmpty());
        QVERIFY(error(answerAsk(c, QStringLiteral("Postgres"))).contains(QStringLiteral("doesn't wait")));
        app->removeAgent(lead->id());
    }

    void leadsWorkersAndProposedTeam()
    {
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = loose;
        o.role = QStringLiteral("orchestrator");
        o.watcherId = QStringLiteral("heo-team");
        Agent *lead = app->spawn(o, false);
        o.role = QStringLiteral("worker");
        o.parentId = lead->id();
        o.watcherId.clear();
        o.name = QStringLiteral("backend");
        Agent *worker = app->spawn(o, false);
        ApiClient c(hostSock);
        c.hello(QStringLiteral("heo-team"));

        // A worker's card is its lead's request, answered at the worker.
        addCard(worker, QStringLiteral("w-1"), QStringLiteral("Bash"), {{QStringLiteral("command"), QStringLiteral("make")}});
        QJsonObject r = requests(c, lead, 1).first().toObject();
        QCOMPARE(r.value(QStringLiteral("agent")).toString(), worker->id());
        QCOMPARE(r.value(QStringLiteral("agentName")).toString(), QStringLiteral("backend"));
        QVERIFY(r.value(QStringLiteral("answerable")).toBool());
        QVERIFY(!error(c.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), lead->id()}, {QStringLiteral("requestId"), QStringLiteral("w-1")},
                                                                       {QStringLiteral("decision"), QStringLiteral("allow")}})).isEmpty());
        QJsonObject res = c.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), worker->id()}, {QStringLiteral("requestId"), QStringLiteral("w-1")},
                                                                          {QStringLiteral("decision"), QStringLiteral("allow")}});
        QVERIFY2(res.contains(QStringLiteral("result")), qPrintable(error(res)));
        QVERIFY(requests(c, lead, 0).isEmpty());

        // One that joins later, and its question to the user.
        o.name = QStringLiteral("tests");
        Agent *late = app->spawn(o, false);
        const QString msgId = app->hub()->post(late->id(), QStringLiteral("user"), QStringLiteral("Which test runner?"), QStringLiteral("question"));
        r = requests(c, lead, 1).first().toObject();
        QCOMPARE(r.value(QStringLiteral("requestId")).toString(), msgId);
        QCOMPARE(r.value(QStringLiteral("agent")).toString(), late->id());
        res = c.request(QStringLiteral("answer_ask"), {{QStringLiteral("agent"), late->id()}, {QStringLiteral("requestId"), msgId}, {QStringLiteral("text"), QStringLiteral("ctest")}});
        QVERIFY2(res.contains(QStringLiteral("result")), qPrintable(error(res)));
        QVERIFY(requests(c, lead, 0).isEmpty());
        ApiClient other(hostSock);
        other.hello(QStringLiteral("someone-else"));
        const QString msg2 = app->hub()->post(late->id(), QStringLiteral("user"), QStringLiteral("And the CI?"), QStringLiteral("question"));
        requests(c, lead, 1);
        QVERIFY(error(other.request(QStringLiteral("answer_ask"), {{QStringLiteral("agent"), late->id()}, {QStringLiteral("requestId"), msg2},
                                                                   {QStringLiteral("text"), QStringLiteral("no")}}))
                    .contains(QStringLiteral("not yours")));
        app->hub()->post(QStringLiteral("user"), late->id(), QStringLiteral("none"), QStringLiteral("reply"), msg2);
        QVERIFY(requests(c, lead, 0).isEmpty());

        // Workers it proposes, waiting for confirmation: one request per call, approved or declined as a whole.
        QList<QList<SpawnQueue::Proposal>> decided;
        const auto propose = [&] {
            SpawnQueue::Proposal a, b;
            a.orchestratorId = b.orchestratorId = lead->id();
            a.name = QStringLiteral("api");
            b.name = QStringLiteral("docs");
            a.engine = b.engine = QStringLiteral("claude");
            a.model = QStringLiteral("sonnet");
            a.task = QStringLiteral("Build the API.");
            b.task = QStringLiteral("Write the docs.");
            a.cwd = b.cwd = loose;
            return app->spawnQueue()->addBatch({a, b}, [&](const QList<SpawnQueue::Proposal> &d) { decided << d; });
        };
        const QString batch = propose();
        r = requests(c, lead, 1).first().toObject();
        QCOMPARE(r.value(QStringLiteral("kind")).toString(), QStringLiteral("spawn"));
        QCOMPARE(r.value(QStringLiteral("agent")).toString(), lead->id());
        QVERIFY(r.value(QStringLiteral("summary")).toString().contains(QStringLiteral("api (claude/sonnet)")));
        QVERIFY(r.value(QStringLiteral("detail")).toString().contains(QStringLiteral("Write the docs.")));
        QCOMPARE(names(r.value(QStringLiteral("workers")).toArray(), "name"), (QStringList{QStringLiteral("api"), QStringLiteral("docs")}));
        QCOMPARE(r.value(QStringLiteral("workers")).toArray().first().toObject().value(QStringLiteral("task")).toString(), QStringLiteral("Build the API."));
        const QString spawnId = r.value(QStringLiteral("requestId")).toString();
        QVERIFY(spawnId.endsWith(batch));
        QVERIFY(error(c.request(QStringLiteral("answer_question"), {{QStringLiteral("agent"), lead->id()}, {QStringLiteral("requestId"), spawnId},
                                                                    {QStringLiteral("answers"), QJsonObject{}}})).contains(QStringLiteral("respond_permission")));
        res = c.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), lead->id()}, {QStringLiteral("requestId"), spawnId},
                                                              {QStringLiteral("decision"), QStringLiteral("allow")}});
        QVERIFY2(res.contains(QStringLiteral("result")), qPrintable(error(res)));
        QCOMPARE(decided.size(), 1);
        QCOMPARE(decided.first().size(), 2);
        QCOMPARE(decided.first().first().state, QStringLiteral("accepted"));
        QCOMPARE(decided.first().last().state, QStringLiteral("accepted"));
        QVERIFY(requests(c, lead, 0).isEmpty());
        QVERIFY(!error(c.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), lead->id()}, {QStringLiteral("requestId"), spawnId},
                                                                       {QStringLiteral("decision"), QStringLiteral("allow")}})).isEmpty());
        const QString second = spawnRequestOf(propose());
        requests(c, lead, 1);
        res = c.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), lead->id()}, {QStringLiteral("requestId"), second},
                                                              {QStringLiteral("decision"), QStringLiteral("deny")}, {QStringLiteral("message"), QStringLiteral("one is enough")}});
        QVERIFY2(res.contains(QStringLiteral("result")), qPrintable(error(res)));
        QCOMPARE(decided.size(), 2);
        QCOMPARE(decided.last().first().state, QStringLiteral("rejected"));
        QCOMPARE(decided.last().first().rejectReason, QStringLiteral("one is enough"));
        // Allow starts the engines and models the lead proposed, even if the queue was edited in Orchestrator.
        SpawnQueue::Proposal edited;
        edited.orchestratorId = lead->id();
        edited.name = QStringLiteral("api");
        edited.engine = QStringLiteral("claude");
        edited.proposedEngine = QStringLiteral("claude");
        edited.model = QStringLiteral("sonnet");
        edited.proposedModel = QStringLiteral("sonnet");
        edited.effort = QStringLiteral("high");
        edited.proposedEffort = QStringLiteral("high");
        edited.task = QStringLiteral("Build the API.");
        edited.cwd = loose;
        const QString editedBatch = app->spawnQueue()->addBatch({edited}, [&](const QList<SpawnQueue::Proposal> &d) { decided << d; });
        QString rowId;
        for (const SpawnQueue::Proposal &x : app->spawnQueue()->proposals())
            if (x.batchId == editedBatch)
                rowId = x.id;
        app->spawnQueue()->setChoice(rowId, QStringLiteral("claude"), QStringLiteral("opus"));
        app->spawnQueue()->setEffort(rowId, QStringLiteral("low"));
        r = requests(c, lead, 1).first().toObject();
        QCOMPARE(r.value(QStringLiteral("workers")).toArray().first().toObject().value(QStringLiteral("model")).toString(), QStringLiteral("sonnet"));
        QCOMPARE(r.value(QStringLiteral("workers")).toArray().first().toObject().value(QStringLiteral("effort")).toString(), QStringLiteral("high"));
        QVERIFY(r.value(QStringLiteral("summary")).toString().contains(QStringLiteral("claude/sonnet")));
        res = c.request(QStringLiteral("respond_permission"), {{QStringLiteral("agent"), lead->id()}, {QStringLiteral("requestId"), spawnRequestOf(editedBatch)},
                                                              {QStringLiteral("decision"), QStringLiteral("allow")}});
        QVERIFY2(res.contains(QStringLiteral("result")), qPrintable(error(res)));
        QCOMPARE(decided.size(), 3);
        QCOMPARE(decided.last().first().state, QStringLiteral("accepted"));
        QCOMPARE(decided.last().first().model, QStringLiteral("sonnet"));
        QCOMPARE(decided.last().first().effort, QStringLiteral("high"));
        app->removeAgent(late->id());
        app->removeAgent(worker->id());
        app->removeAgent(lead->id());
    }

    void boxSessionQuestionIsAnswered()
    {
        // Claude Code in the box asks (AskUserQuestion); the client's answers reach it as the user's would.
        ApiClient box(boxSock);
        box.hello(QStringLiteral("heo-box3"));
        const QJsonObject s = box.request(QStringLiteral("create_session"), {{QStringLiteral("cwd"), app->boxes()->inBoxPath(QStringLiteral("shop"), repo)}});
        Agent *a = app->agentById(result(s).value(QStringLiteral("agent")).toString());
        QVERIFY2(a, qPrintable(error(s)));
        QVERIFY(result(box.request(QStringLiteral("send"), {{QStringLiteral("agent"), a->id()}, {QStringLiteral("text"), QStringLiteral("ASK THE USER")}}))
                    .isEmpty());
        const QJsonObject q = requests(box, a, 1).first().toObject();
        QCOMPARE(q.value(QStringLiteral("kind")).toString(), QStringLiteral("question"));
        QVERIFY(q.value(QStringLiteral("answerable")).toBool());
        const QJsonObject first = q.value(QStringLiteral("questions")).toArray().first().toObject();
        QCOMPARE(first.value(QStringLiteral("question")).toString(), QStringLiteral("Which colour?"));
        QCOMPARE(names(first.value(QStringLiteral("options")).toArray(), "label"), (QStringList{QStringLiteral("red"), QStringLiteral("blue")}));
        const QJsonObject r = box.request(QStringLiteral("answer_question"), {{QStringLiteral("agent"), a->id()},
                                                                             {QStringLiteral("requestId"), q.value(QStringLiteral("requestId"))},
                                                                             {QStringLiteral("answers"), QJsonObject{{QStringLiteral("Which colour?"), QStringLiteral("blue")}}}});
        QVERIFY2(r.contains(QStringLiteral("result")), qPrintable(error(r)));
        const QJsonObject fin = box.event(QStringLiteral("turn_finished"), [&](const QJsonObject &e) { return e.value(QStringLiteral("agent")).toString() == a->id(); });
        QCOMPARE(fin.value(QStringLiteral("finalText")).toString(), QStringLiteral("answers={\"Which colour?\": \"blue\"}"));
        QVERIFY(requests(box, a, 0).isEmpty());
        a->stop();
        app->removeAgent(a->id());
    }

    void orchestratorTeamGoingIdleIsReported()
    {
        ApiClient c(hostSock);
        c.hello(QStringLiteral("heo-lead"));
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = loose;
        o.role = QStringLiteral("orchestrator");
        o.watcherId = QStringLiteral("heo-lead");
        Agent *lead = app->spawn(o, false);
        o.role = QStringLiteral("worker");
        o.parentId = lead->id();
        o.watcherId.clear();
        Agent *worker = app->spawn(o, false);
        worker->setStatus(QStringLiteral("busy"));
        lead->setStatus(QStringLiteral("idle"));
        app->hub()->agentTurnFinished(lead, QStringLiteral("started a worker"));
        QJsonObject e = c.event(QStringLiteral("turn_finished"));
        QCOMPARE(e.value(QStringLiteral("agent")).toString(), lead->id());
        QVERIFY(e.value(QStringLiteral("teamBusy")).toBool());
        // The worker finishes; the lead stays idle (stopped by the user, so the report waits): the team is idle now.
        lead->stop();
        worker->setStatus(QStringLiteral("idle"));
        app->hub()->agentTurnFinished(worker, QStringLiteral("done"));
        e = c.event(QStringLiteral("turn_finished"));
        QCOMPARE(e.value(QStringLiteral("agent")).toString(), lead->id());
        QCOMPARE(e.value(QStringLiteral("teamBusy")).toBool(true), false);
        QCOMPARE(e.value(QStringLiteral("finalText")).toString(), QStringLiteral("started a worker"));
    }
};

QTEST_MAIN(TestClientApi)
#include "tst_clientapi.moc"
