// basebox boxes (Boxes): agents are placed in their project's box and stay there, run sealed through basebox
// (basebox_stub.py stands in for it), reach only their own box's hub socket, and get the API through the gateway
// with the user's token — which never reaches the box.
#include <QSignalSpy>
#include "Agent.h"
#include "AppController.h"
#include "Approvals.h"
#include "Boxes.h"
#include "OrchestrationHub.h"
#include "hubclient.h"
#include "testenv.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

static const QByteArray kToken = "sk-ant-oat01-" + QByteArray(48, 'T');

class TestBoxes : public QObject
{
    Q_OBJECT
    AppController *app = nullptr;
    QString repo, loose, state;
    QTcpServer api;
    QList<QByteArray> apiRequests;

    static QString stubLog() { return TestEnv::root() + QStringLiteral("/box-claude"); }
    static QList<QJsonObject> jsonLines(const QString &path)
    {
        QList<QJsonObject> out;
        QFile f(path);
        if (f.open(QIODevice::ReadOnly))
            for (const QByteArray &l : f.readAll().split('\n'))
                if (!l.trimmed().isEmpty())
                    out << QJsonDocument::fromJson(l).object();
        return out;
    }
    QList<QStringList> runs() const
    {
        QList<QStringList> out;
        QFile f(state + QStringLiteral(".runs"));
        if (f.open(QIODevice::ReadOnly))
            for (const QByteArray &l : f.readAll().split('\n'))
                if (!l.trimmed().isEmpty()) {
                    QStringList argv;
                    for (const QJsonValue &v : QJsonDocument::fromJson(l).array())
                        argv << v.toString();
                    out << argv;
                }
        return out;
    }
    Agent *agentIn(const QString &cwd, const QString &engine = QStringLiteral("claude"), const QString &parentId = {})
    {
        Agent::Options o;
        o.engine = engine;
        o.role = parentId.isEmpty() ? QStringLiteral("standalone") : QStringLiteral("worker");
        o.cwd = cwd;
        o.parentId = parentId;
        o.permissionMode = QStringLiteral("default");
        o.confirmSpawns = false;
        return app->spawn(o, /*start=*/false);
    }

private slots:
    void initTestCase()
    {
        repo = TestEnv::makeRepo(QStringLiteral("shop"));
        loose = TestEnv::makeRepo(QStringLiteral("loose"));
        state = TestEnv::root() + QStringLiteral("/basebox-state.json");
        QFile s(state);
        QVERIFY(s.open(QIODevice::WriteOnly));
        s.write(QJsonDocument(QJsonObject{{QStringLiteral("boxes"), QJsonObject{{QStringLiteral("shop"),
                                                                                 QJsonObject{{QStringLiteral("files"), repo}}}}}})
                    .toJson());
        s.close();
        qputenv("ORCH_BASEBOX", ORCH_UNIT_DIR "/basebox_stub.py");
        qputenv("BASEBOX_STUB_STATE", QFile::encodeName(state));
        TestEnv::isolateApp();
        // The box's Claude Code (found on PATH, as the claude-code app's software would be).
        const QString bin = TestEnv::root() + QStringLiteral("/bin");
        QDir().mkpath(bin);
        QFile claude(bin + QStringLiteral("/claude"));
        QVERIFY(claude.open(QIODevice::WriteOnly));
        QFile src(QStringLiteral(ORCH_UNIT_DIR "/box_claude_stub.py"));
        QVERIFY(src.open(QIODevice::ReadOnly));
        claude.write(src.readAll().replace("LOG", "'" + QFile::encodeName(stubLog()) + "'"));
        claude.close();
        claude.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PATH", QFile::encodeName(bin) + ':' + qgetenv("PATH"));
        // The API: says which credentials it got.
        QVERIFY(api.listen(QHostAddress::LocalHost));
        connect(&api, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *c = api.nextPendingConnection();
            connect(c, &QTcpSocket::readyRead, this, [this, c] {
                const QByteArray req = c->readAll();
                apiRequests << req;
                QByteArray auth = "none";
                for (const QByteArray &l : req.split('\n'))
                    if (l.toLower().startsWith("authorization:"))
                        auth = l.mid(14).trimmed();
                const QByteArray body = "auth=" + auth + (req.toLower().contains("x-api-key") ? " +apikey" : "");
                c->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                c->disconnectFromHost();
            });
        });
        qputenv("ORCH_GATEWAY_UPSTREAM", "127.0.0.1:" + QByteArray::number(api.serverPort()));
        qputenv("ANTHROPIC_API_KEY", "sk-host-key"); // ours: never in a box
        app = AppController::instance();
        QVERIFY(app->boxes()->enabled());
        QCOMPARE(app->boxes()->boxes().size(), 1);
    }

    void placementIsFixedAndInherited()
    {
        Agent *a = agentIn(repo + QStringLiteral("/sub"));
        QCOMPARE(a->box(), QStringLiteral("shop"));
        // Its worker stays in its box, wherever it says it works.
        Agent *w = agentIn(loose, QStringLiteral("claude"), a->id());
        QCOMPARE(w->box(), QStringLiteral("shop"));
        // A folder no box has: no box.
        QCOMPARE(agentIn(loose)->box(), QString());
        QCOMPARE(app->boxes()->boxFor(repo), QStringLiteral("shop"));
        QCOMPARE(app->boxes()->boxFor(loose), QString());
    }

    void noBoxNoHost()
    {
        // With basebox, an agent whose project has no box doesn't start on the host.
        Agent *a = agentIn(loose);
        a->start();
        QTRY_COMPARE(a->status(), QStringLiteral("error"));
        QVERIFY2(a->lastError().contains(QStringLiteral("no basebox box")), qPrintable(a->lastError()));
        // Nor does an engine that can't run in boxes yet.
        Agent *c = agentIn(repo, QStringLiteral("cmd"));
        c->start();
        QTRY_COMPARE(c->status(), QStringLiteral("error"));
        QVERIFY2(c->lastError().contains(QStringLiteral("can't run in basebox boxes")), qPrintable(c->lastError()));
    }

    void prepareGivesTheBoxItsService()
    {
        QString err;
        QVERIFY2(app->boxes()->prepare(QStringLiteral("shop"), &err), qPrintable(err));
        const QString hub = app->boxes()->serviceFile(QStringLiteral("shop"), QStringLiteral("hub.sock"), false);
        QVERIFY(QFileInfo(hub).exists());
        QVERIFY(QFileInfo(app->boxes()->serviceFile(QStringLiteral("shop"), QStringLiteral("proxy.sock"), false)).exists());
        QVERIFY(QFileInfo(app->boxes()->serviceFile(QStringLiteral("shop"), QStringLiteral("orch-bridge"), false)).isExecutable());
        QVERIFY(jsonLines(state).isEmpty() || true);
        QFile f(state);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(f.readAll().contains("\"orchestrator\"")); // `project set shop --add-service orchestrator`
    }

    void helloOnlyOnItsOwnBoxSocket()
    {
        Agent *boxed = agentIn(repo);
        Agent *host = agentIn(loose);
        const QString boxSock = app->boxes()->serviceFile(QStringLiteral("shop"), QStringLiteral("hub.sock"), false);
        {
            HubClient c(boxSock);
            QVERIFY(c.hello(boxed, app->hub()->tokenFor(boxed->id())).value(QStringLiteral("ok")).toBool());
        }
        {
            // A boxed agent's token is no good on the host socket...
            HubClient c(app->hubSocket());
            QCOMPARE(c.hello(boxed, app->hub()->tokenFor(boxed->id())).value(QStringLiteral("ok")).toBool(true), false);
        }
        {
            // ...nor a host agent's on the box's socket.
            HubClient c(boxSock);
            QCOMPARE(c.hello(host, app->hub()->tokenFor(host->id())).value(QStringLiteral("ok")).toBool(true), false);
        }
    }

    void sealedLaunchUsesApiKey_data()
    {
        QTest::addColumn<bool>("saved");
        QTest::newRow("host-environment") << false;
        QTest::newRow("saved-key") << true;
    }

    void sealedLaunchUsesApiKey()
    {
        QFETCH(bool, saved);
        const QByteArray key = saved ? "sk-ant-api03-" + QByteArray(48, 'K') : QByteArray("sk-host-key");
        QCOMPARE(app->boxes()->setClaudeToken(saved ? QString::fromLatin1(key) : QString()), QString());
        Agent *a = agentIn(repo);
        a->start();
        QTRY_VERIFY_WITH_TIMEOUT(a->status() == QLatin1String("idle") || a->status() == QLatin1String("error"), 15000);
        QVERIFY2(a->status() != QLatin1String("error"), qPrintable(a->lastError()));
        a->send(QStringLiteral("hello"));
        QTRY_VERIFY_WITH_TIMEOUT(a->summary().startsWith(QStringLiteral("api=")), 15000);
        QVERIFY2(a->summary().contains(QStringLiteral("auth=none +apikey")), qPrintable(a->summary()));
        QVERIFY(!apiRequests.isEmpty());
        QVERIFY(apiRequests.constLast().contains("x-api-key: " + key + "\r\n"));
        const QJsonObject env = jsonLines(stubLog() + QStringLiteral(".env")).constLast().value(QStringLiteral("env")).toObject();
        QCOMPARE(env.value(QStringLiteral("ANTHROPIC_API_KEY")).toString(), QStringLiteral("sk-ant-api03-orchestrator-gateway-placeholder"));
        QVERIFY(env.value(QStringLiteral("CLAUDE_CODE_OAUTH_TOKEN")).isNull());
        for (const QStringList &run : runs())
            QVERIFY(!run.join(QLatin1Char(' ')).contains(QString::fromLatin1(key)));
        a->stop();
        QCOMPARE(app->boxes()->setClaudeToken(QString()), QString());
    }

    void claudeAccountOrApiKey()
    {
        Boxes *b = app->boxes();
        QSignalSpy changed(b, &Boxes::claudeTokenChanged);
        const QByteArray key = "sk-ant-api03-" + QByteArray(48, 'K');
        QCOMPARE(b->setClaudeToken(QString::fromLatin1(kToken)), QString());
        // The account just saved is used; the host's ANTHROPIC_API_KEY is there to switch to.
        QVERIFY(b->hasClaudeAccount() && b->hasClaudeKey() && !b->hasSavedClaudeKey());
        QCOMPARE(b->claudeAuth(), QStringLiteral("account"));
        QCOMPARE(b->claudeToken(), kToken);
        QVERIFY(b->claudeApiKey().isEmpty());
        app->setSetting(QStringLiteral("boxes/claudeAuth"), QStringLiteral("apikey"));
        QVERIFY(!changed.isEmpty());
        QCOMPARE(b->claudeAuth(), QStringLiteral("apikey"));
        QCOMPARE(b->claudeApiKey(), QByteArray("sk-host-key"));
        QVERIFY(b->claudeToken().isEmpty());
        // A saved key has a file of its own: the account stays, and the key just saved is used.
        app->setSetting(QStringLiteral("boxes/claudeAuth"), QStringLiteral("account"));
        QCOMPARE(b->setClaudeToken(QString::fromLatin1(key)), QString());
        QVERIFY(b->hasClaudeAccount() && b->hasSavedClaudeKey());
        QCOMPARE(b->claudeAuth(), QStringLiteral("apikey"));
        QCOMPARE(b->claudeApiKey(), key);
        // Without the chosen one, the other.
        b->removeClaudeCredential(QStringLiteral("apikey"));
        app->setSetting(QStringLiteral("boxes/claudeAuth"), QStringLiteral("account"));
        b->removeClaudeCredential(QStringLiteral("account"));
        QVERIFY(!b->hasClaudeAccount());
        QCOMPARE(b->claudeAuth(), QStringLiteral("apikey"));
        QCOMPARE(b->claudeApiKey(), QByteArray("sk-host-key"));
        QCOMPARE(b->setClaudeToken(QString()), QString());
        app->removeSetting(QStringLiteral("boxes/claudeAuth"));
    }

    void sealedLaunchUsesTheGateway()
    {
        QCOMPARE(app->boxes()->setClaudeToken(QString::fromLatin1(kToken)), QString());
        QVERIFY(app->boxes()->hasClaudeToken());
        Agent *a = agentIn(repo);
        a->start();
        QTRY_VERIFY_WITH_TIMEOUT(a->status() == QLatin1String("idle") || a->status() == QLatin1String("error"), 15000);
        QVERIFY2(a->status() != QLatin1String("error"), qPrintable(a->lastError()));
        a->send(QStringLiteral("hello"));
        QString reply;
        QTRY_VERIFY_WITH_TIMEOUT((reply = a->summary()).startsWith(QStringLiteral("api=")), 15000);

        // basebox ran it sealed, the hub token not on its command line.
        QStringList run; // its launch (git of the code index may have run since)
        for (const QStringList &r : runs())
            if (r.contains(QStringLiteral("--app")))
                run = r;
        QCOMPARE(run.mid(0, 5), (QStringList{QStringLiteral("project"), QStringLiteral("run"), QStringLiteral("shop"), QStringLiteral("--net"), QStringLiteral("none")}));
        QVERIFY(run.join(QLatin1Char(' ')).contains(QStringLiteral("--pass-env ORCH_TOKEN")));
        QVERIFY(!run.join(QLatin1Char(' ')).contains(app->hub()->tokenFor(a->id())));
        QVERIFY(!run.join(QLatin1Char(' ')).contains(QString::fromLatin1(kToken)));
        QVERIFY(run.contains(QStringLiteral("--app")) && run.contains(QStringLiteral("claude-code")));

        // Inside: the placeholder, the gateway, its own hub socket, none of our credentials.
        const QJsonObject env = jsonLines(stubLog() + QStringLiteral(".env")).constLast().value(QStringLiteral("env")).toObject();
        QCOMPARE(env.value(QStringLiteral("CLAUDE_CODE_OAUTH_TOKEN")).toString(), QStringLiteral("sk-ant-oat01-orchestrator-gateway-placeholder"));
        QVERIFY(env.value(QStringLiteral("ANTHROPIC_BASE_URL")).toString().startsWith(QStringLiteral("http://127.0.0.1:")));
        QCOMPARE(env.value(QStringLiteral("HTTPS_PROXY")).toString(), env.value(QStringLiteral("ANTHROPIC_BASE_URL")).toString());
        QVERIFY(env.value(QStringLiteral("ANTHROPIC_API_KEY")).isNull());
        QCOMPARE(env.value(QStringLiteral("ORCH_TOKEN")).toString(), app->hub()->tokenFor(a->id()));
        QCOMPARE(env.value(QStringLiteral("ORCH_SOCKET")).toString(), app->boxes()->serviceFile(QStringLiteral("shop"), QStringLiteral("hub.sock"), true));
        QCOMPARE(env.value(QStringLiteral("CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC")).toString(), QStringLiteral("1"));

        // The API got our token only (not the placeholder, not a key from the box), and the tunnel was refused.
        QVERIFY2(reply.contains(QStringLiteral("auth=Bearer ") + QString::fromLatin1(kToken)), qPrintable(reply));
        QVERIFY(!reply.contains(QStringLiteral("+apikey")));
        QVERIFY2(reply.contains(QStringLiteral("tunnel=HTTP/1.1 403")), qPrintable(reply));
        bool denied = false;
        for (const QVariant &d : app->boxes()->deniedHosts())
            denied |= d.toMap().value(QStringLiteral("host")).toString() == QLatin1String("127.0.0.1");
        QVERIFY(denied);

        // Its MCP config lives in the box's service directory and names the box's bridge and hub socket.
        const QStringList args = jsonLines(stubLog() + QStringLiteral(".env")).constLast().value(QStringLiteral("args")).toVariant().toStringList();
        const QString cfg = args.value(args.indexOf(QStringLiteral("--mcp-config")) + 1);
        QVERIFY2(cfg.startsWith(app->boxes()->serviceFile(QStringLiteral("shop"), QStringLiteral("agents/"), true)), qPrintable(cfg));
        QFile cf(cfg);
        QVERIFY(cf.open(QIODevice::ReadOnly));
        const QJsonObject orch = QJsonDocument::fromJson(cf.readAll()).object().value(QStringLiteral("mcpServers")).toObject().value(QStringLiteral("orchestrator")).toObject();
        QCOMPARE(orch.value(QStringLiteral("command")).toString(), app->boxes()->serviceFile(QStringLiteral("shop"), QStringLiteral("orch-bridge"), true));
        QVERIFY(args.contains(QStringLiteral("--strict-mcp-config"))); // no host MCP servers
        a->stop();
    }

    // Several Claude accounts (ClaudeAccounts): each Claude Code in a box keeps the account it started on (its placeholder
    // names it; the gateway sends that one's credential), so a switch doesn't move a running session to an account
    // where it has no prompt cache; agents started afterwards use the new one. The box never sees any of them.
    void gatewayKeepsEachAgentOnItsAccount()
    {
        Boxes *b = app->boxes();
        ClaudeAccounts *accounts = app->claudeAccounts();
        const QByteArray spare = "sk-ant-oat01-" + QByteArray(48, 'S');
        const QByteArray key = "sk-ant-api03-" + QByteArray(48, 'Q');
        QCOMPARE(b->setClaudeToken(QString::fromLatin1(kToken)), QString());
        QCOMPARE(accounts->add(QStringLiteral("Spare"), QString::fromLatin1(spare)), QString());
        QCOMPARE(accounts->add(QStringLiteral("Keyed"), QString::fromLatin1(key)), QString());
        QVERIFY(!accounts->add(QStringLiteral("Again"), QString::fromLatin1(spare)).isEmpty()); // already added
        const QVariantList list = accounts->accounts();
        QCOMPARE(list.size(), 3);
        const QString spareId = list.at(1).toMap().value(QStringLiteral("id")).toString();
        const QString keyId = list.at(2).toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(accounts->active(), QStringLiteral("default"));
        QCOMPARE(b->claudeToken(), kToken);

        // Started on the default account, it stays there after the switch.
        Agent *a = agentIn(repo);
        a->start();
        QTRY_VERIFY_WITH_TIMEOUT(a->status() == QLatin1String("idle") || a->status() == QLatin1String("error"), 15000);
        QVERIFY2(a->status() != QLatin1String("error"), qPrintable(a->lastError()));
        accounts->use(spareId);
        QCOMPARE(b->claudeToken(), spare);
        QVERIFY(b->claudeApiKey().isEmpty());
        a->send(QStringLiteral("hello"));
        QString reply;
        QTRY_VERIFY_WITH_TIMEOUT((reply = a->summary()).startsWith(QStringLiteral("api=")), 15000);
        QVERIFY2(reply.contains(QStringLiteral("auth=Bearer ") + QString::fromLatin1(kToken)), qPrintable(reply));
        a->stop();

        // One started now runs on the spare account; its placeholder names it, the token stays on the host.
        Agent *c = agentIn(repo);
        c->start();
        QTRY_VERIFY_WITH_TIMEOUT(c->status() == QLatin1String("idle") || c->status() == QLatin1String("error"), 15000);
        QVERIFY2(c->status() != QLatin1String("error"), qPrintable(c->lastError()));
        c->send(QStringLiteral("hello"));
        QTRY_VERIFY_WITH_TIMEOUT((reply = c->summary()).startsWith(QStringLiteral("api=")), 15000);
        QVERIFY2(reply.contains(QStringLiteral("auth=Bearer ") + QString::fromLatin1(spare)), qPrintable(reply));
        const QJsonObject env = jsonLines(stubLog() + QStringLiteral(".env")).constLast().value(QStringLiteral("env")).toObject();
        QCOMPARE(env.value(QStringLiteral("CLAUDE_CODE_OAUTH_TOKEN")).toString(),
                 QStringLiteral("sk-ant-oat01-orchestrator-gateway-placeholder-acct-") + spareId);
        for (const QStringList &run : runs())
            QVERIFY(!run.join(QLatin1Char(' ')).contains(QString::fromLatin1(spare)));
        c->stop();

        // An API key account: a box's Claude Code starts with the API key placeholder.
        accounts->use(keyId);
        QCOMPARE(b->claudeApiKey(), key);
        QVERIFY(b->claudeToken().isEmpty());
        QCOMPARE(b->claudeSealEnv().value(QStringLiteral("ANTHROPIC_API_KEY")),
                 QStringLiteral("sk-ant-api03-orchestrator-gateway-placeholder-acct-") + keyId);
        // A placeholder of an account removed since: the one in use.
        QByteArray token, apiKey;
        accounts->remove(spareId);
        b->claudeCredentialFor("sk-ant-oat01-orchestrator-gateway-placeholder-acct-" + spareId.toLatin1(), &token, &apiKey);
        QCOMPARE(apiKey, key);
        // No credential of the default account's for boxes: the first one added stands in for it.
        accounts->use(QStringLiteral("default"));
        QCOMPARE(b->setClaudeToken(QString()), QString());
        qunsetenv("ANTHROPIC_API_KEY");
        QCOMPARE(b->claudeApiKey(), key);
        QVERIFY(b->hasClaudeToken());
        qputenv("ANTHROPIC_API_KEY", "sk-host-key");
        accounts->remove(keyId);
        QCOMPARE(accounts->accounts().size(), 1);
    }

    void gitRunsInTheBox()
    {
        QString program;
        QStringList args;
        QProcessEnvironment env;
        QVERIFY(Boxes::wrapGit(repo, {QStringLiteral("status")}, &program, &args, &env));
        QCOMPARE(program, QStringLiteral(ORCH_UNIT_DIR "/basebox_stub.py"));
        QCOMPARE(args.mid(0, 7), (QStringList{QStringLiteral("project"), QStringLiteral("run"), QStringLiteral("shop"), QStringLiteral("--net"),
                                              QStringLiteral("none"), QStringLiteral("--cwd"), repo}));
        QCOMPARE(args.mid(args.size() - 2), (QStringList{QStringLiteral("git"), QStringLiteral("status")}));
        QVERIFY(!Boxes::wrapGit(loose, {QStringLiteral("status")}, &program, &args, &env));
    }

    void worktreesLiveInTheBoxRepository()
    {
        Workspace *ws = app->workspace();
        const QVariantMap plan = ws->planWorktree(repo, QStringLiteral("w"));
        QVERIFY(plan.value(QStringLiteral("ok")).toBool());
        QVERIFY(plan.value(QStringLiteral("boxed")).toBool());
        const QString wt = plan.value(QStringLiteral("worktree")).toString();
        QVERIFY2(wt.startsWith(repo + QStringLiteral("/.orchestrator/worktrees/w-")), qPrintable(wt));
        QVERIFY(!QFileInfo::exists(wt + QStringLiteral(".repo"))); // no marker files in a box's folder
        bool done = false;
        QVariantMap result;
        ws->createWorktree(plan, [&](const QVariantMap &r) {
            result = r;
            done = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(done, 30000);
        QVERIFY2(result.value(QStringLiteral("ok")).toBool(), qPrintable(result.value(QStringLiteral("error")).toString()));
        QVERIFY(QFileInfo(wt + QStringLiteral("/.git")).isFile());
        QCOMPARE(ws->projectFor(wt + QStringLiteral("/x")), repo);
        // It ignores itself: the main checkout stays clean.
        QFile ignore(repo + QStringLiteral("/.orchestrator/.gitignore"));
        QVERIFY(ignore.open(QIODevice::ReadOnly));
        QCOMPARE(ignore.readAll().trimmed(), QByteArray("*"));
        QCOMPARE(TestEnv::git(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}), QString());
        // git ran in the box.
        bool sawAdd = false;
        for (const QStringList &r : runs())
            sawAdd |= r.contains(QStringLiteral("worktree")) && r.contains(QStringLiteral("add")) && r.value(2) == QLatin1String("shop");
        QVERIFY(sawAdd);
    }

    void aBoxCantRedirectItsProject()
    {
        // A .git file in the box naming another repository: the project stays in the box's folder.
        QDir().mkpath(repo + QStringLiteral("/evil"));
        QFile g(repo + QStringLiteral("/evil/.git"));
        QVERIFY(g.open(QIODevice::WriteOnly));
        g.write(QFile::encodeName(QStringLiteral("gitdir: ") + loose + QStringLiteral("/.git\n")));
        g.close();
        QCOMPARE(app->workspace()->projectFor(repo + QStringLiteral("/evil/src")), repo + QStringLiteral("/evil"));
        QCOMPARE(app->workspace()->gitBranch(repo + QStringLiteral("/evil")), QString()); // its HEAD isn't read from outside
        QCOMPARE(app->workspace()->gitBranch(repo), QStringLiteral("main"));
    }

    void screenshotsComeFromTheBoxOnly()
    {
        Agent *a = agentIn(repo);
        QImage img(4, 4, QImage::Format_RGB32);
        img.fill(Qt::red);
        QVERIFY(img.save(repo + QStringLiteral("/shot.png")));
        QVERIFY(img.save(loose + QStringLiteral("/host.png"))); // not the box's
        QVERIFY(QFile::link(loose + QStringLiteral("/host.png"), repo + QStringLiteral("/link.png")));
        QString err;
        const QString stored = app->workspace()->addScreenshot(repo, repo + QStringLiteral("/shot.png"), QStringLiteral("ok"), a->id(), a->name(), &err);
        QVERIFY2(!stored.isEmpty(), qPrintable(err));
        QVERIFY(app->workspace()->addScreenshot(repo, repo + QStringLiteral("/link.png"), {}, a->id(), a->name(), &err).isEmpty());
        QVERIFY(app->workspace()->addScreenshot(repo, loose + QStringLiteral("/host.png"), {}, a->id(), a->name(), &err).isEmpty());
        QVERIFY2(err.contains(QStringLiteral("isn't in your box")), qPrintable(err));
    }

    void messagesStayInTheBox()
    {
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.role = QStringLiteral("orchestrator");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("default");
        o.confirmSpawns = false;
        Agent *orch = app->spawn(o, false);
        Agent *host = agentIn(loose);
        Agent *mate = agentIn(repo);
        HubClient c(app->boxes()->serviceFile(QStringLiteral("shop"), QStringLiteral("hub.sock"), false));
        QVERIFY(c.hello(orch, app->hub()->tokenFor(orch->id())).value(QStringLiteral("ok")).toBool());
        const QJsonObject r = c.call(QStringLiteral("send_message"), {{QStringLiteral("to"), host->id()}, {QStringLiteral("message"), QStringLiteral("hi")}});
        QCOMPARE(r.value(QStringLiteral("ok")).toBool(true), false);
        QVERIFY2(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("outside your box")), qPrintable(r.value(QStringLiteral("text")).toString()));
        QVERIFY(c.call(QStringLiteral("send_message"), {{QStringLiteral("to"), mate->id()}, {QStringLiteral("message"), QStringLiteral("hi")}})
                    .value(QStringLiteral("ok")).toBool());
    }

    void beyondTheBoxAlwaysAsks()
    {
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("bypassPermissions"); // even then
        Agent *boxed = app->spawn(o, false);
        o.cwd = loose;
        o.box.clear();
        app->boxes()->useBox(loose, QString()); // (no box for it: an error, nothing changes)
        Approvals *ap = app->approvals();
        ap->setPolicy(QStringLiteral("expert.update"), QStringLiteral("allow"));
        bool decided = false;
        const QString id = ap->request(boxed, QStringLiteral("expert.update"), QStringLiteral("t"), {}, {}, [&](bool, const QString &) { decided = true; });
        QVERIFY(!id.isEmpty()); // a card, not the policy or the bypass
        QVERIFY(!decided);
        ap->cancel(id, QStringLiteral("test"));
        // What stays in the box follows the policy as before.
        const QString own = ap->request(boxed, QStringLiteral("goal.plan"), QStringLiteral("t"), {}, {}, [&](bool, const QString &) { decided = true; });
        QVERIFY(own.isEmpty());
        QVERIFY(decided);
    }

    void attachmentsGoWhereTheBoxSeesThem()
    {
        Agent *a = agentIn(repo);
        Boxes *boxes = app->boxes();
        QString err;
        // In its project folder already: the same path.
        QCOMPARE(boxes->attach(QStringLiteral("shop"), a->id(), repo + QStringLiteral("/shot.png"), &err), repo + QStringLiteral("/shot.png"));
        // One of ours: a copy in the box's (read-only) service directory.
        QFile f(loose + QStringLiteral("/notes.txt"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("notes");
        f.close();
        const QString inBox = boxes->attach(QStringLiteral("shop"), a->id(), loose + QStringLiteral("/notes.txt"), &err);
        QVERIFY2(inBox.startsWith(boxes->serviceFile(QStringLiteral("shop"), QStringLiteral("attachments/"), true)), qPrintable(inBox + err));
        QFile copy(boxes->serviceFile(QStringLiteral("shop"), QStringLiteral("attachments/%1/notes.txt").arg(a->id()), false));
        QVERIFY(copy.open(QIODevice::ReadOnly));
        QCOMPARE(copy.readAll(), QByteArray("notes"));
    }

    void privateFilesBoxIsAProject()
    {
        // A box whose project folder basebox keeps (<data>/files on the host, ~/Projects/<id> in the box).
        QFile st(state);
        QVERIFY(st.open(QIODevice::ReadOnly));
        QJsonObject all = QJsonDocument::fromJson(st.readAll()).object();
        st.close();
        QJsonObject boxes = all.value(QStringLiteral("boxes")).toObject();
        boxes.insert(QStringLiteral("notes"), QJsonObject{{QStringLiteral("files"), QStringLiteral("private")}});
        all.insert(QStringLiteral("boxes"), boxes);
        QVERIFY(st.open(QIODevice::WriteOnly | QIODevice::Truncate));
        st.write(QJsonDocument(all).toJson());
        st.close();
        Boxes *b = app->boxes();
        b->refresh();
        const Boxes::Box *box = b->box(QStringLiteral("notes"));
        QVERIFY(box);
        QVERIFY2(box->realDir.endsWith(QStringLiteral("/basebox/projects/notes/files")), qPrintable(box->realDir));
        QCOMPARE(box->path, QDir::homePath() + QStringLiteral("/Projects/notes"));
        QDir().mkpath(box->realDir + QStringLiteral("/src"));
        QCOMPARE(b->boxFor(box->realDir), QStringLiteral("notes"));
        QCOMPARE(b->nameFor(box->realDir), QStringLiteral("notes"));
        QCOMPARE(b->inBoxPath(QStringLiteral("notes"), box->realDir + QStringLiteral("/src")), box->path + QStringLiteral("/src"));
        QCOMPARE(b->hostPath(QStringLiteral("notes"), box->path + QStringLiteral("/src")), box->realDir + QStringLiteral("/src"));
        bool listed = false;
        for (const QVariant &v : b->boxes())
            listed |= v.toMap().value(QStringLiteral("id")).toString() == QLatin1String("notes")
                      && v.toMap().value(QStringLiteral("path")).toString() == box->realDir
                      && v.toMap().value(QStringLiteral("files")).toString() == QLatin1String("private");
        QVERIFY(listed);
        // Its agents are placed in it, and git runs there as the box sees the folder.
        QCOMPARE(agentIn(box->realDir + QStringLiteral("/src"))->box(), QStringLiteral("notes"));
        QString program;
        QStringList args;
        QProcessEnvironment env;
        QVERIFY(Boxes::wrapGit(box->realDir + QStringLiteral("/src"), {QStringLiteral("status")}, &program, &args, &env));
        QCOMPARE(args.value(args.indexOf(QStringLiteral("--cwd")) + 1), box->path + QStringLiteral("/src"));
    }

    void createBoxForAFolder()
    {
        QCOMPARE(app->boxes()->createBox(loose, QStringLiteral("Bad Name")).isEmpty(), false);
        QCOMPARE(app->boxes()->createBox(loose, QStringLiteral("loose")), QString());
        QCOMPARE(app->boxes()->boxFor(loose), QStringLiteral("loose"));
        QFile f(state);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(f.readAll().contains("--no-share"));
        QCOMPARE(app->boxes()->suggestId(loose), QStringLiteral("loose-2"));
        // Another folder can't be put in a box that doesn't have it.
        QVERIFY(!app->boxes()->useBox(repo, QStringLiteral("loose")).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestBoxes)
#include "tst_boxes.moc"
