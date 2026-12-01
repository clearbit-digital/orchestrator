// The app's hub (JSON lines over the local socket, as the Command Code mod speaks it) and agents:
// authentication, tool access per role, spawn limits, background history loading, queued agents.
// No real CLI is started: `cmd` on PATH is a stub that exits at once.
#include "Agent.h"
#include "AppController.h"
#include "ClaudeAgent.h"
#include "Handover.h"
#include "OrchestrationHub.h"
#include "hubclient.h"
#include "testenv.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QLocalSocket>
#include <QtTest>

class TestApp : public QObject
{
    Q_OBJECT
    AppController *app = nullptr;
    QString repo;
    static QString claudeLog() { return TestEnv::root() + QStringLiteral("/claude-stub.log"); }
    static QString readClaudeLog()
    {
        QFile f(claudeLog());
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    }

    Agent *makeAgent(const QString &role, const QString &parentId = {})
    {
        Agent::Options o;
        o.engine = QStringLiteral("cmd");
        o.role = role;
        o.cwd = repo;
        o.parentId = parentId;
        o.permissionMode = QStringLiteral("ask");
        o.confirmSpawns = false;
        return app->spawn(o, /*start=*/false); // no CLI process
    }

private slots:
    void initTestCase()
    {
        TestEnv::isolateApp();
        // Queued agents really start: give them a `cmd` that does nothing.
        const QString bin = TestEnv::root() + QStringLiteral("/bin");
        QDir().mkpath(bin);
        QFile stub(bin + QStringLiteral("/cmd"));
        QVERIFY(stub.open(QIODevice::WriteOnly));
        stub.write("#!/bin/sh\nexit 0\n");
        stub.close();
        stub.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        // …and a `claude` that is at the 5-hour limit unless it gets the low-priority header.
        QFile claude(bin + QStringLiteral("/claude"));
        QVERIFY(claude.open(QIODevice::WriteOnly));
        QFile src(QStringLiteral(ORCH_UNIT_DIR "/claude_stub.py"));
        QVERIFY(src.open(QIODevice::ReadOnly));
        claude.write(src.readAll().replace("LOG", "'" + QFile::encodeName(claudeLog()) + "'"));
        claude.close();
        claude.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PATH", QFile::encodeName(bin) + ':' + qgetenv("PATH"));
        // A local Ollama with one model pulled (ollamaRunsClaudeCodeOnALocalModel).
        const QString manifest = TestEnv::root() + QStringLiteral("/ollama/manifests/registry.ollama.ai/library/qwen3-coder/30b");
        QDir().mkpath(QFileInfo(manifest).path());
        QFile m(manifest);
        QVERIFY(m.open(QIODevice::WriteOnly));
        m.close();
        qputenv("OLLAMA_MODELS", QFile::encodeName(TestEnv::root() + QStringLiteral("/ollama")));
        qputenv("ORCH_LOWPRI_RETRY_MS", "200");
        qputenv("ORCH_LIMIT_RESET_GRACE_MS", "300");
        app = AppController::instance();
        QVERIFY(!app->hubSocket().isEmpty());
        repo = TestEnv::makeRepo(QStringLiteral("app"));
    }

    // The app's settings are the test's own file, never the developer's: on macOS they once went to the real
    // ~/Library/Preferences plist, and test runs replaced the user's Claude accounts and agent roster.
    void settingsStayInTheTestRoot()
    {
        app->setSetting(QStringLiteral("test/marker"), QStringLiteral("here"));
        QSettings s(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Orchestrator"), QStringLiteral("Orchestrator"));
        QVERIFY2(s.fileName().startsWith(TestEnv::root()), qPrintable(s.fileName()));
        QCOMPARE(s.value(QStringLiteral("test/marker")).toString(), QStringLiteral("here")); // the very file the app writes
        app->removeSetting(QStringLiteral("test/marker"));
    }

    void badTokenIsRejected()
    {
        Agent *a = makeAgent(QStringLiteral("worker"));
        HubClient c(app->hubSocket());
        const QJsonObject r = c.hello(a, QStringLiteral("not-the-token"));
        QCOMPARE(r.value(QStringLiteral("ok")).toBool(true), false);
        QVERIFY(c.waitDisconnected());
        // Unknown agent ids too.
        HubClient d(app->hubSocket());
        QCOMPARE(d.request({{QStringLiteral("type"), QStringLiteral("hello")}, {QStringLiteral("client"), QStringLiteral("mod")},
                            {QStringLiteral("agentId"), QStringLiteral("nobody")}, {QStringLiteral("token"), QString()}})
                     .value(QStringLiteral("ok"))
                     .toBool(true),
                 false);
    }

    void callsBeforeHelloAreIgnored()
    {
        HubClient c(app->hubSocket());
        const QJsonObject r = c.call(QStringLiteral("list_agents"), {}, 1000);
        QVERIFY(r.isEmpty()); // no answer at all
    }

    void oversizedPreAuthInputDisconnects()
    {
        HubClient c(app->hubSocket());
        c.sendRaw(QByteArray(100 * 1024, 'x')); // no newline, no hello
        QVERIFY(c.waitDisconnected());
    }

    void toolsFollowTheRole()
    {
        Agent *orch = makeAgent(QStringLiteral("orchestrator"));
        Agent *worker = makeAgent(QStringLiteral("worker"), orch->id());
        HubClient c(app->hubSocket());
        const QJsonObject hello = c.hello(worker, app->hub()->tokenFor(worker->id()));
        QVERIFY(hello.value(QStringLiteral("ok")).toBool());
        const QStringList tools = toolNames(hello);
        QVERIFY(!tools.contains(QStringLiteral("spawn_agent")));
        QVERIFY(!tools.contains(QStringLiteral("save_workflow")));

        // Tools of other roles are refused even when called by name.
        for (const char *tool : {"spawn_agent", "save_workflow", "save_expert", "add_backlog_items", "goal_set_todos", "made_up_tool"}) {
            const QJsonObject r = c.call(QString::fromLatin1(tool));
            QCOMPARE(r.value(QStringLiteral("ok")).toBool(true), false);
            QVERIFY2(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("isn't available")), tool);
        }
        // The mcp__orchestrator__ prefix doesn't get around it.
        QVERIFY(!c.call(QStringLiteral("mcp__orchestrator__save_workflow")).value(QStringLiteral("ok")).toBool(true));
        // Offered tools work.
        QVERIFY(tools.contains(QStringLiteral("list_agents")));
        QVERIFY(c.call(QStringLiteral("list_agents")).value(QStringLiteral("ok")).toBool());
    }

    void orchestratorCanCompactItsWorkers()
    {
        Agent *orch = makeAgent(QStringLiteral("orchestrator"));
        Agent *other = makeAgent(QStringLiteral("orchestrator"));
        Agent *mine = makeAgent(QStringLiteral("worker"), orch->id());
        Agent *foreign = makeAgent(QStringLiteral("worker"), other->id());
        HubClient c(app->hubSocket());
        const QJsonObject hello = c.hello(orch, app->hub()->tokenFor(orch->id()));
        QVERIFY(toolNames(hello).contains(QStringLiteral("compact_agent")));
        QVERIFY(hello.value(QStringLiteral("systemPrompt")).toString().contains(QStringLiteral("compact_agent")));
        HubClient w(app->hubSocket());
        QVERIFY(!toolNames(w.hello(mine, app->hub()->tokenFor(mine->id()))).contains(QStringLiteral("compact_agent")));

        auto compact = [&](Agent *a) { return c.call(QStringLiteral("compact_agent"), {{QStringLiteral("agent_id"), a->id()}}); };
        QJsonObject r = compact(foreign);
        QCOMPARE(r.value(QStringLiteral("ok")).toBool(true), false);
        QVERIFY(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("not one of your workers")));
        mine->setStatus(QStringLiteral("stopped"));
        r = compact(mine);
        QCOMPARE(r.value(QStringLiteral("ok")).toBool(true), false);
        QVERIFY(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("stopped")));
        mine->setStatus(QStringLiteral("busy"));
        r = compact(mine);
        QCOMPARE(r.value(QStringLiteral("ok")).toBool(true), false);
        QVERIFY(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("busy")));
    }

    void workerIsCompactedOnlyWhenItGetsItsNextMessage()
    {
        Agent *orch = makeAgent(QStringLiteral("orchestrator"));
        Agent *w = makeAgent(QStringLiteral("worker"), orch->id());
        w->setStatus(QStringLiteral("idle"));
        HubClient c(app->hubSocket());
        c.hello(orch, app->hub()->tokenFor(orch->id()));
        auto compactions = [&] {
            int n = 0;
            for (const auto &it : w->transcript()->items())
                n += it.kind == QLatin1String("system") && it.text.startsWith(QLatin1String("Compacting context"));
            return n;
        };
        auto compact = [&] { return c.call(QStringLiteral("compact_agent"), {{QStringLiteral("agent_id"), w->id()}}); };
        // A small context isn't worth a compaction.
        QJsonObject r = compact();
        QVERIFY(r.value(QStringLiteral("ok")).toBool());
        QVERIFY(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("left as it is")));
        QVERIFY(!w->compactBeforeNext());
        w->addUsage(0, 0, 0, 210000, 1);
        QVERIFY(compact().value(QStringLiteral("ok")).toBool());
        QVERIFY(w->compactBeforeNext());
        QCOMPARE(compactions(), 0); // finished and given nothing more: left alone
        w->pushMessage(QStringLiteral("next task"));
        QVERIFY(!w->compactBeforeNext());
        QCOMPARE(compactions(), 1);
        QTRY_VERIFY(!w->isBusy()); // the compaction and the task ran (the stub `cmd` does nothing)
        // A command instead of instructions drops the request; so does a context that has become small.
        w->noteCompacted();
        w->requestCompactBeforeNext();
        w->pushMessage(QStringLiteral("another task"));
        QVERIFY(!w->compactBeforeNext());
        QCOMPARE(compactions(), 1);
        QTRY_VERIFY(!w->isBusy());
        w->addUsage(0, 0, 0, 210000, 1);
        w->requestCompactBeforeNext();
        w->send(QStringLiteral("/clear"));
        QVERIFY(!w->compactBeforeNext());
        QCOMPARE(compactions(), 1);
    }

    void autoCompactThresholdFollowsTheWindow()
    {
        Agent *orch = makeAgent(QStringLiteral("orchestrator"));
        QCOMPARE(OrchestrationHub::autoCompactThreshold(orch), qint64(200000));
        orch->setContextWindow(1000000);
        QCOMPARE(OrchestrationHub::autoCompactThreshold(orch), qint64(200000));
        orch->setContextWindow(200000);
        QCOMPARE(OrchestrationHub::autoCompactThreshold(orch), qint64(160000));
    }

    void compactIsAskedForOnlyForConversationsTheUserTalksTo()
    {
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.role = QStringLiteral("standalone");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("ask");
        Agent *a = app->spawn(o, /*start=*/false);
        QVERIFY(a->askBeforeCompacting());
        QVERIFY(!makeAgent(QStringLiteral("standalone"))->askBeforeCompacting()); // Command Code compacts itself
        QVERIFY(!a->compactAdvised());
        a->addUsage(0, 0, 0, 210000, 1);
        QVERIFY(a->compactAdvised());
        a->declineCompact();
        QVERIFY(!a->compactAdvised());
        a->addUsage(0, 0, 0, 240000, 1); // grown by less than a step
        QVERIFY(!a->compactAdvised());
        a->addUsage(0, 0, 0, 270000, 1);
        QVERIFY(a->compactAdvised());
        a->noteCompacted();
        a->addUsage(0, 0, 0, 210000, 1);
        QVERIFY(a->compactAdvised()); // a new decline threshold after a compaction
        Agent *orch = makeAgent(QStringLiteral("orchestrator"));
        orch->addUsage(0, 0, 0, 500000, 1);
        QVERIFY(!orch->askBeforeCompacting());
        QVERIFY(!orch->compactAdvised());
    }

    void spawnIsLimited()
    {
        Agent *orch = makeAgent(QStringLiteral("orchestrator"));
        orch->setStatus(QStringLiteral("idle"));
        HubClient c(app->hubSocket());
        QVERIFY(c.hello(orch, app->hub()->tokenFor(orch->id())).value(QStringLiteral("ok")).toBool());
        const QJsonObject spec{{QStringLiteral("name"), QStringLiteral("w")}, {QStringLiteral("engine"), QStringLiteral("cmd")},
                               {QStringLiteral("task"), QStringLiteral("nothing")}};

        // Outside the project (here: the home directory itself) is refused by default.
        QJsonObject outside = spec;
        outside.insert(QStringLiteral("cwd"), QDir::homePath());
        QJsonObject r = c.call(QStringLiteral("spawn_agent"), outside);
        QCOMPARE(r.value(QStringLiteral("ok")).toBool(true), false);
        QVERIFY2(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("outside your project")), qPrintable(r.value(QStringLiteral("text")).toString()));

        // At the global cap nothing starts.
        app->setSetting(QStringLiteral("agents/maxLive"), 1);
        r = c.call(QStringLiteral("spawn_agent"), spec);
        QCOMPARE(r.value(QStringLiteral("ok")).toBool(true), false);
        QVERIFY2(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("limit")), qPrintable(r.value(QStringLiteral("text")).toString()));
        app->setSetting(QStringLiteral("agents/maxLive"), 32);
    }

    void workerModelMenuOffersModelsOutsideTheWhitelist()
    {
        Agent *orch = makeAgent(QStringLiteral("orchestrator"));
        // No whitelist: the menu is the usual per-engine favourites, all allowed.
        const QVariantList free = app->workerModelMenu(orch);
        QVERIFY(!free.isEmpty());
        for (const QVariant &v : free)
            QVERIFY(v.toMap().value(QStringLiteral("allowed")).toBool());

        // A whitelist: what the orchestrator is offered (and sees in its prompt) stays policy-only.
        QVariantMap policy;
        policy.insert(QStringLiteral("claude"), QStringList{QStringLiteral("haiku")});
        orch->setWorkerPolicy(policy);
        const QVariantList allowed = app->workerModelMenu(orch);
        QCOMPARE(allowed.size(), 1);
        QCOMPARE(allowed.first().toMap().value(QStringLiteral("engine")).toString(), QStringLiteral("claude"));
        QCOMPARE(allowed.first().toMap().value(QStringLiteral("model")).toString(), QStringLiteral("haiku"));
        QVERIFY(allowed.first().toMap().value(QStringLiteral("allowed")).toBool());

        // The picker the user confirms with can still offer everything else, flagged,
        // so a whitelist never stops the user from choosing another harness or model.
        const QVariantList all = app->workerModelMenu(orch, true);
        QVERIFY(all.size() > allowed.size());
        bool sawOutsideClaude = false, sawOutsideEngine = false;
        for (const QVariant &v : all) {
            const QVariantMap m = v.toMap();
            const QString engine = m.value(QStringLiteral("engine")).toString();
            const QString model = m.value(QStringLiteral("model")).toString();
            const bool isAllowed = m.value(QStringLiteral("allowed")).toBool();
            QCOMPARE(isAllowed, engine == QLatin1String("claude") && model == QLatin1String("haiku"));
            sawOutsideClaude |= engine == QLatin1String("claude") && !isAllowed;
            sawOutsideEngine |= engine != QLatin1String("claude");
        }
        QVERIFY(sawOutsideClaude);
        QVERIFY(sawOutsideEngine); // cmd (and cursor, when installed) are outside the whitelist too
    }

    void historyLoadsInBackground()
    {
        const QString path = TestEnv::root() + QStringLiteral("/history.jsonl");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        for (int i = 0; i < 200; ++i) {
            const QJsonObject line{{QStringLiteral("type"), i % 2 ? QStringLiteral("assistant") : QStringLiteral("user")},
                                   {QStringLiteral("uuid"), QStringLiteral("u%1").arg(i)},
                                   {QStringLiteral("timestamp"), QStringLiteral("2026-10-04T10:00:00Z")},
                                   {QStringLiteral("message"), QJsonObject{{QStringLiteral("role"), i % 2 ? QStringLiteral("assistant") : QStringLiteral("user")},
                                                                           {QStringLiteral("content"), QStringLiteral("message %1").arg(i)}}}};
            f.write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n');
        }
        f.close();
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = repo;
        o.transcriptPath = path;
        Agent *a = app->spawn(o, /*start=*/false);
        a->restore();
        QCOMPARE(a->status(), QStringLiteral("stopped"));
        QTRY_COMPARE_WITH_TIMEOUT(a->transcript()->count(), 200, 10000);
        QCOMPARE(a->transcript()->items().first().text, QStringLiteral("message 0"));
        QCOMPARE(a->summary(), QStringLiteral("message 199"));
    }

    Agent *queue(const QString &task, Agent *after)
    {
        return app->createAgent({{QStringLiteral("engine"), QStringLiteral("cmd")},
                                 {QStringLiteral("cwd"), repo},
                                 {QStringLiteral("prompt"), task},
                                 {QStringLiteral("startAfter"), after->id()}});
    }

    static QStringList userTexts(Agent *a)
    {
        QStringList out;
        for (const auto &it : a->transcript()->items())
            if (it.kind == QLatin1String("user"))
                out << it.text;
        return out;
    }

    void searchChatsGroupsByAgentAndHonoursScopeAndCap()
    {
        Agent *a = makeAgent(QStringLiteral("standalone"));
        Agent *b = makeAgent(QStringLiteral("standalone"));
        for (int i = 0; i < 3; ++i) {
            TranscriptItem t;
            t.kind = QStringLiteral("assistant");
            t.text = QStringLiteral("Zebra number %1").arg(i);
            a->transcript()->append(t);
        }
        TranscriptItem t;
        t.kind = QStringLiteral("user");
        t.text = QStringLiteral("a ZEBRA too");
        b->transcript()->append(t);

        const QVariantMap r = app->searchChats(QStringLiteral("zebra"));
        QCOMPARE(r.value(QStringLiteral("count")).toInt(), 4);
        QVERIFY(!r.value(QStringLiteral("capped")).toBool());
        const QVariantList groups = r.value(QStringLiteral("groups")).toList();
        QCOMPARE(groups.size(), 2);
        QCOMPARE(groups.at(0).toMap().value(QStringLiteral("agentId")).toString(), a->id());

        const QVariantMap capped = app->searchChats(QStringLiteral("zebra"), {}, 2);
        QCOMPARE(capped.value(QStringLiteral("count")).toInt(), 2);
        QVERIFY(capped.value(QStringLiteral("capped")).toBool());

        QVERIFY(app->searchChats(QStringLiteral("zebra"), QStringLiteral("/nowhere")).value(QStringLiteral("groups")).toList().isEmpty());
        QVERIFY(app->searchChats(QString()).value(QStringLiteral("groups")).toList().isEmpty());
    }

    void exportAllChatsWritesJsonlAndMarkdown()
    {
        Agent *a = makeAgent(QStringLiteral("standalone"));
        TranscriptItem t;
        t.kind = QStringLiteral("user");
        t.text = QStringLiteral("export me");
        a->transcript()->append(t);
        QTemporaryDir out;
        QVERIFY(out.isValid());
        const QString dir = out.path() + QStringLiteral("/chats");
        const int n = app->exportAllChats(QUrl::fromLocalFile(dir).toString());
        QVERIFY(n >= 1);

        QFile f(dir + QStringLiteral("/chats.jsonl"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QList<QByteArray> lines = f.readAll().trimmed().split('\n');
        QCOMPARE(lines.size(), n);
        bool found = false;
        for (const QByteArray &line : lines) {
            const QJsonObject chat = QJsonDocument::fromJson(line).object();
            if (chat.value(QStringLiteral("id")).toString() != a->id())
                continue;
            found = true;
            const QJsonArray msgs = chat.value(QStringLiteral("messages")).toArray();
            QCOMPARE(msgs.last().toObject().value(QStringLiteral("content")).toString(), QStringLiteral("export me"));
        }
        QVERIFY(found);
        QCOMPARE(QDir(dir + QStringLiteral("/markdown")).entryList(QDir::Files).size(), n);
    }

    static QList<UsageLedger::Entry> ledgerEntriesOf(const QString &agentId)
    {
        QList<UsageLedger::Entry> out;
        for (const auto &e : AppController::instance()->usageLedger()->entries())
            if (e.agentId == agentId)
                out << e;
        return out;
    }

    Agent *makeUsageAgent(const QString &role, const QString &backlogId = {})
    {
        Agent::Options o;
        o.engine = QStringLiteral("cmd");
        o.role = role;
        o.cwd = repo;
        o.model = QStringLiteral("test/model-x");
        o.backlogId = backlogId;
        o.permissionMode = QStringLiteral("ask");
        return app->spawn(o, /*start=*/false);
    }

    void addUsageWritesOneLedgerEntryAndSurvivesRemoval()
    {
        Agent *a = makeUsageAgent(QStringLiteral("worker"));
        const QString id = a->id();
        a->addUsage(0, 0, 0, 0, 0); // nothing to record
        QCOMPARE(ledgerEntriesOf(id).size(), 0);
        a->addUsage(0, 0, 0, 0, 1);  // a turn without tokens: its count rides along with the next entry
        QCOMPARE(ledgerEntriesOf(id).size(), 0);
        a->addUsage(0.25, 1200, 340, 900, 0, 800);
        const auto entries = ledgerEntriesOf(id);
        QCOMPARE(entries.size(), 1);
        const UsageLedger::Entry &e = entries.first();
        QCOMPARE(e.engine, QStringLiteral("cmd"));
        QCOMPARE(e.model, QStringLiteral("test/model-x"));
        QCOMPARE(e.project, app->workspace()->projectFor(repo));
        QCOMPARE(e.role, QStringLiteral("worker"));
        QCOMPARE(e.agentName, a->name());
        QCOMPARE(e.costUsd, 0.25);
        QCOMPARE(e.inTokens, qint64(1200));
        QCOMPARE(e.outTokens, qint64(340));
        QCOMPARE(e.cachedTokens, qint64(800));
        QCOMPARE(e.turns, 1);
        QVERIFY(qAbs(e.timestampMs - QDateTime::currentMSecsSinceEpoch()) < 60000);
        QCOMPARE(a->costUsd(), 0.25);

        app->removeAgent(id);
        QVERIFY(!app->agentById(id));
        QCOMPARE(ledgerEntriesOf(id).size(), 1);
        QCOMPARE(app->spendForAgents({id}).value(QStringLiteral("costUsd")).toDouble(), 0.25);
        // and it is in the file a restarted server would read
        UsageLedger fromDisk(app->usageLedger()->path());
        int n = 0;
        for (const auto &d : fromDisk.entries())
            n += d.agentId == id;
        QCOMPARE(n, 1);
    }

    void goalAndBacklogSpendIsTheSumOfTheirAgents()
    {
        Agent *lead = makeUsageAgent(QStringLiteral("goal"));
        Agent *w1 = makeUsageAgent(QStringLiteral("goal-worker"));
        Agent *w2 = makeUsageAgent(QStringLiteral("goal-worker"));
        Agent *other = makeUsageAgent(QStringLiteral("standalone"));
        lead->addUsage(1.0, 1000, 100, 0, 1);
        lead->addUsage(0.5, 500, 50, 0, 1);
        w1->addUsage(0.25, 250, 25, 0, 1);
        w2->addUsage(2.0, 2000, 200, 0, 1);
        other->addUsage(9.0, 9000, 900, 0, 1);
        QCOMPARE(ledgerEntriesOf(lead->id()).first().role, QStringLiteral("goal"));
        QVariantList todos{QVariantMap{{QStringLiteral("text"), QStringLiteral("a")}, {QStringLiteral("status"), QStringLiteral("done")},
                                       {QStringLiteral("block"), 1}, {QStringLiteral("agentId"), w1->id()}},
                           QVariantMap{{QStringLiteral("text"), QStringLiteral("b")}, {QStringLiteral("status"), QStringLiteral("done")},
                                       {QStringLiteral("block"), 1}, {QStringLiteral("agentId"), w2->id()}}};
        app->goals()->addDemoGoal(QStringLiteral("spend goal"), lead, todos, 2, 30);
        const QString goalId = app->goals()->goalForAgent(lead->id());
        QVERIFY(!goalId.isEmpty());
        app->removeAgent(w2->id(), false); // a finished worker is gone, its spend stays
        const QVariantMap g = app->goalSpend(goalId);
        QCOMPARE(g.value(QStringLiteral("costUsd")).toDouble(), 3.75);
        QCOMPARE(g.value(QStringLiteral("inTokens")).toLongLong(), qint64(3750));
        QCOMPARE(g.value(QStringLiteral("outTokens")).toLongLong(), qint64(375));
        QCOMPARE(g.value(QStringLiteral("entries")).toInt(), 4);

        const QString blId = app->backlogs()->createBacklog({{QStringLiteral("name"), QStringLiteral("spend backlog")},
                                                            {QStringLiteral("projectPath"), repo},
                                                            {QStringLiteral("engine"), QStringLiteral("cmd")}});
        QVERIFY(!blId.isEmpty());
        Agent *b1 = makeUsageAgent(QStringLiteral("worker"), blId);
        Agent *b2 = makeUsageAgent(QStringLiteral("worker"), blId);
        b1->addUsage(0.1, 100, 10, 0, 1);
        b1->addUsage(0.2, 200, 20, 0, 1);
        b2->addUsage(0.4, 400, 40, 0, 1);
        QCOMPARE(ledgerEntriesOf(b1->id()).first().role, QStringLiteral("backlog"));
        double sum = 0;
        for (Agent *b : {b1, b2})
            for (const auto &e : ledgerEntriesOf(b->id()))
                sum += e.costUsd;
        const QVariantMap bs = app->backlogSpend(blId);
        QCOMPARE(bs.value(QStringLiteral("costUsd")).toDouble(), sum);
        QCOMPARE(bs.value(QStringLiteral("inTokens")).toLongLong(), qint64(700));
        QCOMPARE(bs.value(QStringLiteral("entries")).toInt(), 3);
        QVERIFY(app->backlogSpend(QStringLiteral("nope")).value(QStringLiteral("entries")).toInt() == 0);
    }

    void dailySpendAlertFiresOncePerDay()
    {
        app->setSetting(QStringLiteral("budget/dailyAlertUsd"), 0);
        app->removeSetting(QStringLiteral("budget/alertedDay"));
        const double before = app->dailySpend().value(QStringLiteral("todayUsd")).toDouble();
        Agent *a = makeUsageAgent(QStringLiteral("standalone"));
        QSignalSpy toasts(app, &AppController::notify);
        auto alerts = [&] {
            int n = 0;
            for (const auto &args : toasts)
                n += args.at(0).toString() == QLatin1String("Daily spend alert");
            return n;
        };
        a->addUsage(1.0, 10, 10, 0, 1);
        QCOMPARE(alerts(), 0);                                        // alert off
        app->setSetting(QStringLiteral("budget/dailyAlertUsd"), before + 3.0);
        a->addUsage(1.0, 10, 10, 0, 1);
        QVERIFY(!app->dailySpend().value(QStringLiteral("over")).toBool());
        QCOMPARE(alerts(), 0);                                        // under the limit
        a->addUsage(2.5, 10, 10, 0, 1);                               // crosses it
        QCOMPARE(alerts(), 1);
        QVERIFY(app->dailySpend().value(QStringLiteral("over")).toBool());
        a->addUsage(1.0, 10, 10, 0, 1);                               // more entries, same day
        a->addUsage(1.0, 10, 10, 0, 1);
        QCOMPARE(alerts(), 1);
        app->checkSpendAlert(QDate::currentDate());
        QCOMPARE(alerts(), 1);
        // The next day has its own total and its own alert.
        const QDate tomorrow = QDate::currentDate().addDays(1);
        app->checkSpendAlert(tomorrow);
        QCOMPARE(alerts(), 1);                                        // nothing spent yet
        UsageLedger::Entry e;
        e.timestampMs = UsageLedger::midnightMs(tomorrow) + 3600000;
        e.agentId = a->id();
        e.engine = QStringLiteral("claude");
        e.costUsd = before + 10;
        app->usageLedger()->record(e);
        app->checkSpendAlert(tomorrow);
        app->checkSpendAlert(tomorrow);
        QCOMPARE(alerts(), 2);
        app->setSetting(QStringLiteral("budget/dailyAlertUsd"), 0);
    }

    void queuedAgentStartsWhenTheTurnEnds()
    {
        Agent *first = makeAgent(QStringLiteral("standalone"));
        first->setStatus(QStringLiteral("busy"));
        app->setCurrentAgent(first);
        Agent *second = queue(QStringLiteral("second task"), first);
        QVERIFY(second);
        QCOMPARE(second->status(), QStringLiteral("queued"));
        QCOMPARE(second->startAfter(), first->id());
        QCOMPARE(app->currentAgent(), first); // you stay where you were
        QVERIFY(userTexts(second).isEmpty());
        // Queued behind the same agent again: the end of the line.
        Agent *third = queue(QStringLiteral("third task"), first);
        QCOMPARE(third->startAfter(), second->id());
        QCOMPARE(AppController::optionsFromEntry(app->rosterEntry(third)).startAfter, second->id()); // survives a restart
        QVERIFY(!third->pushMessage(QStringLiteral("side-channel note"))); // held until it starts
        QCOMPARE(third->queuedCount(), 1);

        // A turn ends but it keeps working (e.g. a goal's next step): still waiting.
        emit first->turnFinished(QStringLiteral("step"));
        QTest::qWait(50);
        QCOMPARE(second->status(), QStringLiteral("queued"));

        first->setStatus(QStringLiteral("idle"));
        emit first->turnFinished(QStringLiteral("done"));
        QTRY_VERIFY(second->status() != QLatin1String("queued"));
        QVERIFY(second->startAfter().isEmpty());
        QCOMPARE(userTexts(second), QStringList{QStringLiteral("second task")});
        QCOMPARE(third->status(), QStringLiteral("queued")); // waits for second's turn

        // What it waited for is removed: it waits for you.
        app->removeAgent(second->id());
        QCOMPARE(third->status(), QStringLiteral("queued"));
        QVERIFY(third->statusText().contains(QLatin1String("removed")));
        third->startQueued();
        QVERIFY(third->status() != QLatin1String("queued"));
        QCOMPARE(userTexts(third).value(0), QStringLiteral("third task"));
        QTRY_COMPARE_WITH_TIMEOUT(third->queuedCount(), 0, 5000); // the held note went to a run
        app->removeAgent(third->id());
        app->removeAgent(first->id());
    }

    void queuedAgentLineMovesUp()
    {
        Agent *lead = makeAgent(QStringLiteral("standalone"));
        lead->setStatus(QStringLiteral("busy"));
        Agent *b = queue(QStringLiteral("b"), lead);
        Agent *c = queue(QStringLiteral("c"), lead);
        QCOMPARE(c->startAfter(), b->id());
        app->removeAgent(b->id());
        QCOMPARE(c->status(), QStringLiteral("queued"));
        QCOMPARE(c->startAfter(), lead->id());
        // A message to a queued agent starts it: the task first.
        c->send(QStringLiteral("and this"));
        QVERIFY(c->status() != QLatin1String("queued"));
        QCOMPARE(userTexts(c), (QStringList{QStringLiteral("c"), QStringLiteral("and this")}));
        // Nothing to wait for (not working): starts right away.
        lead->setStatus(QStringLiteral("idle"));
        Agent *d = queue(QStringLiteral("d"), lead);
        QVERIFY(d->status() != QLatin1String("queued"));
        QCOMPARE(userTexts(d).value(0), QStringLiteral("d"));
        for (Agent *a : {lead, c, d})
            app->removeAgent(a->id());
    }

    // Tools and system prompt head the prompt cache: a conversation keeps the ones it started with, whatever changes.
    void conversationKeepsItsPromptPrefix()
    {
        auto *ws = app->workspace();
        auto *bl = app->backlogs();
        Agent *orch = makeAgent(QStringLiteral("orchestrator"));
        HubClient c(app->hubSocket());
        const QJsonObject first = c.hello(orch, app->hub()->tokenFor(orch->id()));
        QVERIFY(first.value(QStringLiteral("ok")).toBool());
        auto description = [](const QJsonObject &hello, const QString &tool) {
            for (const QJsonValue &v : hello.value(QStringLiteral("tools")).toArray())
                if (v.toObject().value(QStringLiteral("name")).toString() == tool)
                    return v.toObject().value(QStringLiteral("description")).toString();
            return QString();
        };
        QVERIFY(!description(first, QStringLiteral("add_to_backlog")).isEmpty());

        // Backlogs and the project context change; the next run of the same conversation sees the same prefix.
        const QString blId = bl->createBacklog({{QStringLiteral("name"), QStringLiteral("Prefix Probe")},
                                                {QStringLiteral("description"), QStringLiteral("probe backlog")},
                                                {QStringLiteral("projectPath"), repo}});
        QVERIFY(!blId.isEmpty());
        ws->setProjectContext(repo, QStringLiteral("CONTEXT-V2"));
        HubClient c2(app->hubSocket());
        const QJsonObject second = c2.hello(orch, app->hub()->tokenFor(orch->id()));
        QCOMPARE(second.value(QStringLiteral("tools")), first.value(QStringLiteral("tools")));
        QCOMPARE(second.value(QStringLiteral("systemPrompt")), first.value(QStringLiteral("systemPrompt")));
        QVERIFY(!second.value(QStringLiteral("systemPrompt")).toString().contains(QLatin1String("CONTEXT-V2")));
        // ...also once it has its session id (as a first Command Code run reports it), and on disk for a restart.
        orch->setSessionId(QStringLiteral("sess-1"));
        HubClient c3(app->hubSocket());
        QCOMPARE(c3.hello(orch, app->hub()->tokenFor(orch->id())).value(QStringLiteral("systemPrompt")), first.value(QStringLiteral("systemPrompt")));
        const QString file = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/prompt-prefixes/") + orch->id()
                             + QStringLiteral(".json");
        QFile f(file);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject saved = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        QCOMPARE(saved.value(QStringLiteral("sessionId")).toString(), QStringLiteral("sess-1"));
        QCOMPARE(saved.value(QStringLiteral("systemPrompt")), first.value(QStringLiteral("systemPrompt")));
        QCOMPARE(saved.value(QStringLiteral("tools")).toArray().size(), first.value(QStringLiteral("tools")).toArray().size());

        // A new conversation gets the current ones; the backlog list is never in a tool description.
        Agent *other = makeAgent(QStringLiteral("orchestrator"));
        HubClient d(app->hubSocket());
        const QJsonObject fresh = d.hello(other, app->hub()->tokenFor(other->id()));
        QVERIFY(fresh.value(QStringLiteral("systemPrompt")).toString().contains(QLatin1String("CONTEXT-V2")));
        QVERIFY(!description(fresh, QStringLiteral("add_to_backlog")).contains(QLatin1String("Prefix Probe")));
        // The worker menu is in the system prompt only, not repeated in spawn_agent.
        QVERIFY(!description(fresh, QStringLiteral("spawn_agent")).contains(QLatin1String("tier:")));
        // The backlogs come from list_backlogs, and with the retry hint of an unknown one.
        QVERIFY(d.call(QStringLiteral("list_backlogs")).value(QStringLiteral("text")).toString().contains(QLatin1String("\"Prefix Probe\" (id ") + blId));
        const QJsonObject wrong = d.call(QStringLiteral("add_to_backlog"), {{QStringLiteral("backlog"), QStringLiteral("nope")},
                                                                           {QStringLiteral("items"), QJsonArray{QJsonObject{{QStringLiteral("title"), QStringLiteral("t")},
                                                                                                                            {QStringLiteral("details"), QStringLiteral("d")}}}}});
        QCOMPARE(wrong.value(QStringLiteral("ok")).toBool(true), false);
        QVERIFY(wrong.value(QStringLiteral("text")).toString().contains(QLatin1String("probe backlog")));

        app->removeAgent(orch->id());
        QVERIFY(!QFile::exists(file));
        app->removeAgent(other->id());
        bl->deleteBacklog(blId);
        ws->setProjectContext(repo, QString());
    }

    // Composer state lives in the settings: a removed agent takes its draft, attachment paths and
    // sent-message history with it, and what is left for a standing agent is kept.
    void composerStateFollowsTheRoster()
    {
        Agent *stay = makeAgent(QStringLiteral("standalone"));
        Agent *gone = makeAgent(QStringLiteral("standalone"));
        const QString stayKey = QStringLiteral("drafts/%1").arg(stay->id());
        const QString goneKey = QStringLiteral("drafts/%1").arg(gone->id());
        const QString filesKey = QStringLiteral("draftFiles/%1").arg(stay->id());
        const QString histKey = QStringLiteral("history/%1").arg(stay->id());
        const QString goneHist = QStringLiteral("history/%1").arg(gone->id());
        app->setSetting(stayKey, QStringLiteral("half a thought"));
        app->setSetting(goneKey, QStringLiteral("not sent"));
        app->setSetting(filesKey, QStringList{QStringLiteral("/tmp/nope.png")});
        app->setSetting(histKey, QStringList{QStringLiteral("earlier")});
        app->setSetting(goneHist, QStringList{QStringLiteral("earlier still")});
        app->removeSetting(QStringLiteral("does/notExist")); // no crash, no write

        app->removeAgent(gone->id());
        QVERIFY(!app->setting(goneKey).isValid());
        QVERIFY(!app->setting(goneHist).isValid());
        QCOMPARE(app->setting(stayKey).toString(), QStringLiteral("half a thought"));
        QCOMPARE(app->setting(histKey).toStringList(), QStringList{QStringLiteral("earlier")});
        app->removeAgent(stay->id());
    }

    // An open question belongs to the roster: once the agent that asked it (or was asked) is removed,
    // it can never be answered, so it stops counting as waiting on the user. It stays in the feed, closed.
    void removingAnAgentClosesItsQuestions()
    {
        auto ask = [](HubClient &c, int id, const QString &to, const QString &text) {
            c.sendRaw(QJsonDocument(QJsonObject{{QStringLiteral("type"), QStringLiteral("call")},
                                                {QStringLiteral("id"), id},
                                                {QStringLiteral("tool"), QStringLiteral("ask")},
                                                {QStringLiteral("args"), QJsonObject{{QStringLiteral("to"), to}, {QStringLiteral("question"), text}}}})
                          .toJson(QJsonDocument::Compact) + '\n');
        };
        auto stateOf = [&](const QString &text) {
            for (const QVariant &v : app->comms()->toVariantList()) {
                const QVariantMap m = v.toMap();
                if (m.value(QStringLiteral("kind")).toString() == QLatin1String("question") && m.value(QStringLiteral("text")).toString() == text)
                    return m.value(QStringLiteral("state")).toString();
            }
            return QString();
        };

        // A worker asks the user (the call blocks until an answer, so the test doesn't wait for it).
        Agent *orch = makeAgent(QStringLiteral("orchestrator"));
        Agent *worker = makeAgent(QStringLiteral("worker"), orch->id());
        HubClient w(app->hubSocket());
        QVERIFY(w.hello(worker, app->hub()->tokenFor(worker->id())).value(QStringLiteral("ok")).toBool());
        ask(w, 101, QStringLiteral("user"), QStringLiteral("Ship it?"));
        QTRY_COMPARE(app->comms()->openQuestions(), 1);
        QCOMPARE(stateOf(QStringLiteral("Ship it?")), QStringLiteral("pending"));
        app->removeAgent(worker->id());
        QCOMPARE(app->comms()->openQuestions(), 0);
        QCOMPARE(stateOf(QStringLiteral("Ship it?")), QStringLiteral("closed"));

        // A question addressed to an agent closes with it too (the asker is told it stopped answering).
        orch->setStatus(QStringLiteral("busy"));
        Agent *peer = queue(QStringLiteral("later"), orch);
        QCOMPARE(peer->status(), QStringLiteral("queued"));
        HubClient o(app->hubSocket());
        QVERIFY(o.hello(orch, app->hub()->tokenFor(orch->id())).value(QStringLiteral("ok")).toBool());
        ask(o, 102, peer->id(), QStringLiteral("Which file is it in?"));
        QTRY_COMPARE(stateOf(QStringLiteral("Which file is it in?")), QStringLiteral("queued")); // held until it starts
        app->removeAgent(peer->id());
        QCOMPARE(stateOf(QStringLiteral("Which file is it in?")), QStringLiteral("closed"));
        app->removeAgent(orch->id());
    }

    // Pasted / picked files: the server stores the bytes, and the agent gets their paths after the text.
    void attachmentsReachTheAgent()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        const QString path = app->saveAttachment(QStringLiteral("shot.png"), "png bytes");
        QVERIFY(path.startsWith(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/attachments/")));
        QVERIFY(QFileInfo::exists(path));

        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("default");
        Agent *a = app->spawn(o);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        a->sendWithAttachments(QStringLiteral("what is in this"), {path});
        QTRY_VERIFY_WITH_TIMEOUT(readClaudeLog().contains(QStringLiteral("what is in this\n[attached: %1]").arg(path)), 10000);
        const auto &items = a->transcript()->items();
        QVERIFY(std::any_of(items.cbegin(), items.cend(), [&](const TranscriptItem &it) {
            return it.kind == QLatin1String("user") && it.text.endsWith(QStringLiteral("[attached: %1]").arg(path));
        }));
        // @ completion lists the agent's working directory.
        QFile notes(repo + QStringLiteral("/notes.txt"));
        QVERIFY(notes.open(QIODevice::WriteOnly));
        QCOMPARE(a->mentionFiles(QStringLiteral("note")), QStringList({QStringLiteral("notes.txt")}));
    }

    void capabilitiesShapeTheClaudeLaunch()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        // Two MCP servers and two skills installed; the agent is given one of each.
        const QString cfg = TestEnv::root() + QStringLiteral("/claude-cfg");
        auto put = [](const QString &path, const QByteArray &data) {
            QDir().mkpath(QFileInfo(path).path());
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(data);
        };
        put(cfg + QStringLiteral("/.claude.json"), R"({"mcpServers":{"alpha":{"command":"alpha-mcp"},"beta":{"command":"beta-mcp"}}})");
        put(cfg + QStringLiteral("/skills/keep/SKILL.md"), "---\nname: keep\ndescription: kept\n---\n");
        put(cfg + QStringLiteral("/skills/drop/SKILL.md"), "---\nname: drop\ndescription: dropped\n---\n");
        qputenv("CLAUDE_CONFIG_DIR", QFile::encodeName(cfg));
        QFile::remove(claudeLog() + QStringLiteral(".args"));

        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("default");
        o.capabilities = {{QStringLiteral("mcp"), QStringList{QStringLiteral("alpha")}}, {QStringLiteral("skills"), QStringList{QStringLiteral("keep")}}};
        Agent *a = app->spawn(o);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QFile f(claudeLog() + QStringLiteral(".args"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        // This agent's launch: an earlier test's agent may log its own start after the file was removed.
        QJsonArray argv;
        while (!f.atEnd() && argv.isEmpty()) {
            const QByteArray line = f.readLine();
            if (line.contains("-" + a->id().toUtf8() + ".json"))
                argv = QJsonDocument::fromJson(line).array();
        }
        auto after = [&](const QString &flag) {
            for (int i = 0; i + 1 < argv.size(); ++i)
                if (argv.at(i).toString() == flag)
                    return argv.at(i + 1).toString();
            return QString();
        };
        QVERIFY(argv.contains(QStringLiteral("--strict-mcp-config")));
        QFile mcpFile(after(QStringLiteral("--mcp-config")));
        QVERIFY(mcpFile.open(QIODevice::ReadOnly));
        const QStringList servers = QJsonDocument::fromJson(mcpFile.readAll()).object().value(QStringLiteral("mcpServers")).toObject().keys();
        QCOMPARE(servers, (QStringList{QStringLiteral("alpha"), QStringLiteral("orchestrator")})); // not beta
        const QJsonObject settings = QJsonDocument::fromJson(after(QStringLiteral("--settings")).toUtf8()).object();
        QCOMPARE(settings.value(QStringLiteral("skillOverrides")).toObject().value(QStringLiteral("drop")).toString(), QStringLiteral("off"));
        QVERIFY(!settings.value(QStringLiteral("skillOverrides")).toObject().contains(QStringLiteral("keep")));
        QVERIFY(settings.value(QStringLiteral("disableBundledSkills")).toBool());

        // The choice is frozen for the conversation: editing the app default doesn't change what a relaunch gets.
        app->setDefaultCapabilities({{QStringLiteral("mcp"), QStringList{QStringLiteral("beta")}}});
        QCOMPARE(app->hub()->sessionCapabilities(a).value(QStringLiteral("mcp")).toStringList(), QStringList{QStringLiteral("alpha")});

        // Nothing chosen anywhere: no MCP servers (only the team tools) and no skills.
        app->setDefaultCapabilities({});
        QFile::remove(claudeLog() + QStringLiteral(".args"));
        Agent::Options plain;
        plain.engine = QStringLiteral("claude");
        plain.cwd = repo;
        plain.permissionMode = QStringLiteral("default");
        Agent *b = app->spawn(plain);
        QTRY_COMPARE_WITH_TIMEOUT(b->status(), QStringLiteral("idle"), 10000);
        QFile g(claudeLog() + QStringLiteral(".args"));
        QVERIFY(g.open(QIODevice::ReadOnly));
        const QString line = QString::fromUtf8(g.readLine());
        QVERIFY(line.contains(QStringLiteral("--strict-mcp-config")));
        const QJsonArray plainArgv = QJsonDocument::fromJson(line.toUtf8()).array();
        for (int i = 0; i + 1 < plainArgv.size(); ++i) {
            if (plainArgv.at(i).toString() == QLatin1String("--mcp-config")) {
                QFile cf(plainArgv.at(i + 1).toString());
                QVERIFY(cf.open(QIODevice::ReadOnly));
                QCOMPARE(QJsonDocument::fromJson(cf.readAll()).object().value(QStringLiteral("mcpServers")).toObject().keys(), QStringList{QStringLiteral("orchestrator")});
            }
            if (plainArgv.at(i).toString() == QLatin1String("--settings")) {
                const QJsonObject st = QJsonDocument::fromJson(plainArgv.at(i + 1).toString().toUtf8()).object();
                QCOMPARE(st.value(QStringLiteral("skillOverrides")).toObject().value(QStringLiteral("keep")).toString(), QStringLiteral("off"));
                QCOMPARE(st.value(QStringLiteral("skillOverrides")).toObject().value(QStringLiteral("drop")).toString(), QStringLiteral("off"));
                QVERIFY(st.value(QStringLiteral("disableBundledSkills")).toBool());
            }
        }
        QVERIFY(line.contains(QStringLiteral("--settings")));

        // A layered choice: the app default applies to an agent that leaves the category open.
        app->setDefaultCapabilities({{QStringLiteral("skills"), QStringList{QStringLiteral("keep")}}});
        Agent::Options over;
        over.engine = QStringLiteral("claude");
        over.cwd = repo;
        over.capabilities = {{QStringLiteral("skills"), QStringList{QStringLiteral("*")}}};
        QVERIFY(!app->resolveCapabilities(over).contains(QStringLiteral("skills"))); // "*": unrestricted
        QCOMPARE(app->resolveCapabilities(over).value(QStringLiteral("mcp")).toStringList(), QStringList()); // the other category still defaults to none
        plain.capabilities = {};
        QCOMPARE(app->resolveCapabilities(plain).value(QStringLiteral("skills")).toStringList(), QStringList{QStringLiteral("keep")});
        app->setDefaultCapabilities({});
        qunsetenv("CLAUDE_CONFIG_DIR");
    }

    // Claude Code moves the session off its model (Opus 5.5's safeguards -> Opus 4.8): the agent says so (header chip,
    // sidebar), a warning line, a toast; it stays so across restarts until you pick a model. An overload is one turn only.
    void modelFallbackIsShown()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("default");
        Agent *a = app->spawn(o);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QVERIFY(a->modelFallbackFrom().isEmpty());
        QSignalSpy spy(app, &AppController::notify);
        const auto toasts = [&spy] { // the warnings ("finished" toasts may come too)
            QList<QList<QVariant>> out;
            for (const QList<QVariant> &t : std::as_const(spy))
                if (t.at(3).toString() == QLatin1String("warning"))
                    out << t;
            return out;
        };
        const auto warnings = [a] {
            QStringList out;
            for (const TranscriptItem &it : a->transcript()->items())
                if (it.kind == QLatin1String("system") && it.meta.value(QStringLiteral("level")).toString() == QLatin1String("warning"))
                    out << it.text;
            return out;
        };

        a->send(QStringLiteral("[overloaded] one turn"));
        QTRY_COMPARE_WITH_TIMEOUT(a->summary(), QStringLiteral("answered by the fallback model"), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QCOMPARE(warnings(), QStringList{QStringLiteral("Sonnet 5.5 answers this turn: Opus 5.5 is overloaded")});
        QVERIFY(a->modelFallbackFrom().isEmpty()); // over with the turn
        QCOMPARE(a->model(), QStringLiteral("stub"));
        QCOMPARE(toasts().size(), 1);
        QVERIFY(toasts().at(0).at(0).toString().contains(QLatin1String("on Sonnet 5.5 for this turn")));

        a->send(QStringLiteral("[refused] security work"));
        QTRY_COMPARE_WITH_TIMEOUT(a->modelFallbackFrom(), QStringLiteral("claude-opus-5-5"), 10000);
        QCOMPARE(a->modelFallbackTo(), QStringLiteral("claude-opus-4-8"));
        QCOMPARE(a->modelFallbackReason(), QStringLiteral("Opus 5.5's safeguards flagged a request (cyber)"));
        QCOMPARE(a->model(), QStringLiteral("claude-opus-4-8"));
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QVERIFY(!a->modelFallbackFrom().isEmpty()); // for the session, not the turn
        QCOMPARE(warnings().size(), 2);
        QCOMPARE(warnings().last(), QStringLiteral("Switched to Opus 4.8: Opus 5.5's safeguards flagged a request (cyber)"));
        QCOMPARE(toasts().size(), 2);
        QVERIFY(toasts().at(1).at(0).toString().contains(QLatin1String("switched to Opus 4.8")));
        QCOMPARE(toasts().at(1).at(2).toString(), a->id());

        // The roster keeps it: a restored agent still says so.
        const QVariantMap entry = app->rosterEntry(a);
        Agent *b = makeAgent(QStringLiteral("standalone"));
        AppController::restoreModelFallback(b, entry);
        QCOMPARE(b->modelFallbackFrom(), QStringLiteral("claude-opus-5-5"));
        QCOMPARE(b->modelFallbackTo(), QStringLiteral("claude-opus-4-8"));
        app->removeAgent(b->id());

        // Picking a model ends it.
        a->setModel(QStringLiteral("claude-opus-5-5"));
        QVERIFY(a->modelFallbackFrom().isEmpty());
        QVERIFY(app->rosterEntry(a).value(QStringLiteral("modelFallback")).toMap().isEmpty());
        app->removeAgent(a->id());
    }

    void lowPriorityAfterTheSessionLimit()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        app->setSetting(QStringLiteral("claude/autoLowPriority"), false); // by hand here (limitCarriesOnByItself: automatic)
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("default");
        Agent *a = app->spawn(o);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        // Not at the limit yet: nothing to turn on.
        a->send(QStringLiteral("/low-priority"));
        QVERIFY(!app->claudeLowPriority());

        a->send(QStringLiteral("first task"));
        QTRY_VERIFY_WITH_TIMEOUT(a->limitBlocked(), 10000);
        QVERIFY(app->claudeSessionLimited());
        QVERIFY(app->claudeUsage().value(QStringLiteral("limitResetsAt")).toDateTime() > QDateTime::currentDateTime());
        QVERIFY(readClaudeLog().contains(QLatin1String("normal first task")));

        // /low-priority: relaunch with the header, and the stopped turn carries on — here the first
        // lower-priority request finds no capacity, so it is asked again (quietly).
        QFile busy(claudeLog() + QStringLiteral(".busy"));
        QVERIFY(busy.open(QIODevice::WriteOnly));
        busy.close();
        const int limitMessages = int(std::count_if(a->transcript()->items().cbegin(), a->transcript()->items().cend(), [](const TranscriptItem &it) {
            return it.kind == QLatin1String("assistant") && it.text.contains(QLatin1String("session limit"));
        }));
        a->send(QStringLiteral("/low-priority"));
        QVERIFY(app->claudeLowPriority());
        QCOMPARE(app->claudeLowPriorityUntil(), app->claudeUsage().value(QStringLiteral("limitResetsAt")).toDateTime());
        QTRY_COMPARE_WITH_TIMEOUT(readClaudeLog().count(QLatin1String("slow Continue where you left off.")), 2, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(a->summary(), QStringLiteral("done at lower priority"), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QVERIFY(!a->limitBlocked());
        QVERIFY(!QFile::exists(busy.fileName()));
        QCOMPARE(int(std::count_if(a->transcript()->items().cbegin(), a->transcript()->items().cend(), [](const TranscriptItem &it) {
                     return it.kind == QLatin1String("assistant") && it.text.contains(QLatin1String("session limit"));
                 })),
                 limitMessages); // the retry that found no capacity left nothing in the transcript

        // Run again to stop; the weekly limit ends it too.
        a->send(QStringLiteral("/low-priority"));
        QVERIFY(!app->claudeLowPriority());
        app->setClaudeLowPriority(true);
        app->updateClaudeUsage(QJsonObject{{QStringLiteral("status"), QStringLiteral("rejected")},
                                           {QStringLiteral("rateLimitType"), QStringLiteral("seven_day")},
                                           {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addDays(2).toSecsSinceEpoch()}});
        QVERIFY(!app->claudeLowPriority());
        QVERIFY(!app->claudeSessionLimited());
        app->removeAgent(a->id());
        app->setSetting(QStringLiteral("claude/autoLowPriority"), true);
    }

    // At the 5-hour limit lower priority comes on by itself and the stopped turn carries on; without spare capacity it
    // tries again (every 10 minutes; ORCH_LOWPRI_RETRY_MS here). Turned off, the turn carries on when the window resets.
    void limitCarriesOnByItself()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        QCOMPARE(app->setting(QStringLiteral("claude/autoLowPriority"), true).toBool(), true);
        // Saved settings come back as strings after a restart: typed like the default (QML reads "false" as true).
        app->setSetting(QStringLiteral("test/flag"), QStringLiteral("false"));
        QCOMPARE(app->setting(QStringLiteral("test/flag"), true), QVariant(false));
        QFile::remove(claudeLog());
        qputenv("STUB_RESET_AT", QByteArray::number(QDateTime::currentSecsSinceEpoch() + 3000));
        QFile busy(claudeLog() + QStringLiteral(".busy")); // the first lower-priority try finds no capacity
        QVERIFY(busy.open(QIODevice::WriteOnly));
        busy.close();
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("default");
        Agent *a = app->spawn(o);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        a->send(QStringLiteral("auto task"));
        QTRY_VERIFY_WITH_TIMEOUT(app->claudeLowPriority(), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(readClaudeLog().count(QLatin1String("slow Continue where you left off.")), 2, 15000);
        QTRY_COMPARE_WITH_TIMEOUT(a->summary(), QStringLiteral("done at lower priority"), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QVERIFY(!a->limitBlocked());
        QVERIFY(readClaudeLog().contains(QLatin1String("normal auto task")));
        QVERIFY(!QFile::exists(busy.fileName()));
        app->removeAgent(a->id());

        // Off: the limit holds the turn until the window resets, then it carries on at normal priority.
        app->setClaudeLowPriority(false);
        app->setSetting(QStringLiteral("claude/autoLowPriority"), false);
        qputenv("STUB_RESET_AT", QByteArray::number(QDateTime::currentSecsSinceEpoch() + 4));
        Agent *b = app->spawn(o);
        QTRY_COMPARE_WITH_TIMEOUT(b->status(), QStringLiteral("idle"), 10000);
        b->send(QStringLiteral("reset task"));
        QTRY_VERIFY_WITH_TIMEOUT(b->limitBlocked(), 10000);
        QVERIFY(!app->claudeLowPriority());
        QTRY_COMPARE_WITH_TIMEOUT(b->summary(), QStringLiteral("done at normal priority"), 15000);
        QVERIFY(readClaudeLog().contains(QLatin1String("normal Continue where you left off.")));
        QVERIFY(!b->limitBlocked());
        qunsetenv("STUB_RESET_AT");
        app->setSetting(QStringLiteral("claude/autoLowPriority"), true);
        app->removeAgent(b->id());
    }

    // Another Claude account (ClaudeAccounts) takes over at the limit: the stopped turn carries on with it, relaunched on
    // the same session with that account's token; no lower priority, no waiting for the reset.
    void switchesClaudeAccountAtTheLimit()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        ClaudeAccounts *accounts = app->claudeAccounts();
        accounts->clearLimit(QStringLiteral("default")); // the weekly limit of an earlier test
        app->setClaudeLowPriority(false);
        app->setSetting(QStringLiteral("claude/autoLowPriority"), false);
        const QByteArray fresh = "sk-ant-oat01-" + QByteArray(40, 'F');
        qputenv("STUB_FRESH_TOKEN", fresh);
        QFile::remove(claudeLog());
        QCOMPARE(accounts->add(QStringLiteral("Spare"), QString::fromLatin1(fresh)), QString());
        const QString spareId = accounts->accounts().constLast().toMap().value(QStringLiteral("id")).toString();
        QCOMPARE(accounts->active(), QStringLiteral("default"));
        QSignalSpy switched(accounts, &ClaudeAccounts::switched);

        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("default");
        Agent *a = app->spawn(o);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        a->send(QStringLiteral("account task"));
        QTRY_COMPARE_WITH_TIMEOUT(a->summary(), QStringLiteral("done on the other account"), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QVERIFY(readClaudeLog().contains(QLatin1String("normal account task")));
        QVERIFY(readClaudeLog().contains(QLatin1String("fresh Continue where you left off.")));
        QCOMPARE(accounts->active(), spareId);
        QVERIFY(accounts->isLimited(QStringLiteral("default")));
        QCOMPARE(switched.size(), 1);
        QVERIFY(!a->limitBlocked());
        QVERIFY(!app->claudeLowPriority());
        QCOMPARE(app->claudeUsage().value(QStringLiteral("account")).toString(), spareId); // the panel shows the one in use
        QVERIFY(!app->claudeSessionLimited());
        app->removeAgent(a->id());

        // Its limit over, the default account isn't switched back to (no churn); removed, the spare one leaves it in use.
        accounts->clearLimit(QStringLiteral("default"));
        QCOMPARE(accounts->active(), spareId);
        accounts->remove(spareId);
        QCOMPARE(accounts->active(), QStringLiteral("default"));
        qunsetenv("STUB_FRESH_TOKEN");
        app->setSetting(QStringLiteral("claude/autoLowPriority"), true);
    }

    // An agent kept on a Claude account runs there whatever account is in use, and at that account's limit it waits for it
    // (as with a single account) instead of carrying on with another one.
    void pinnedAgentStaysOnItsAccount()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        ClaudeAccounts *accounts = app->claudeAccounts();
        accounts->clearLimit(QStringLiteral("default"));
        accounts->use(QStringLiteral("default"));
        app->setClaudeLowPriority(false);
        app->setSetting(QStringLiteral("claude/autoLowPriority"), false);
        const QByteArray fresh = "sk-ant-oat01-" + QByteArray(40, 'P');
        qputenv("STUB_FRESH_TOKEN", fresh);
        QFile::remove(claudeLog());
        QCOMPARE(accounts->add(QStringLiteral("Spare"), QString::fromLatin1(fresh)), QString());
        const QString spareId = accounts->resolve(QStringLiteral("spare")); // by name, any case
        QVERIFY(!spareId.isEmpty());
        QCOMPARE(accounts->active(), QStringLiteral("default"));

        // createAgent: kept on Spare, though Default is in use.
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("cwd"), repo},
                                     {QStringLiteral("permissionMode"), QStringLiteral("default")}, {QStringLiteral("claudeAccount"), QStringLiteral("Spare")}});
        QVERIFY(a);
        QCOMPARE(a->claudeAccountPin(), spareId);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QCOMPARE(a->claudeAccountInUse(), spareId);
        a->send(QStringLiteral("pinned task"));
        QTRY_COMPARE_WITH_TIMEOUT(a->summary(), QStringLiteral("done on the other account"), 15000);
        QVERIFY(readClaudeLog().contains(QLatin1String("fresh pinned task")));
        QCOMPARE(accounts->active(), QStringLiteral("default"));
        // Its report is about Spare: kept for it (and across restarts), the panel of the one in use untouched.
        QCOMPARE(accounts->usageOf(spareId).value(QStringLiteral("fiveHour")).toDouble(), 0.1);
        QVERIFY(app->setting(QStringLiteral("claude/accountUsage")).toString().contains(spareId));
        QVERIFY(app->claudeUsage().value(QStringLiteral("account")).toString() != spareId);

        // Moved to Default (limited by the stand-in): relaunched there; at the limit it waits, not carrying on with Spare.
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QSignalSpy changed(a, &Agent::claudeAccountChanged);
        a->setClaudeAccountPin(QStringLiteral("default"));
        QVERIFY(changed.size() >= 1);
        QTRY_COMPARE_WITH_TIMEOUT(a->claudeAccountInUse(), QStringLiteral("default"), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        a->send(QStringLiteral("on default"));
        QTRY_VERIFY_WITH_TIMEOUT(a->limitBlocked(), 15000);
        QVERIFY(readClaudeLog().contains(QLatin1String("normal on default")));
        QVERIFY(accounts->isLimited(QStringLiteral("default")));
        QCOMPARE(accounts->active(), spareId); // new agents moved on
        QTest::qWait(300);
        QVERIFY(!readClaudeLog().contains(QLatin1String("fresh Continue where you left off.")));
        QCOMPARE(a->claudeAccountInUse(), QStringLiteral("default"));
        app->removeAgent(a->id());

        accounts->clearLimit(QStringLiteral("default"));
        accounts->remove(spareId);
        accounts->use(QStringLiteral("default"));
        qunsetenv("STUB_FRESH_TOKEN");
        app->setSetting(QStringLiteral("claude/autoLowPriority"), true);
    }

    // Ollama: Claude Code with Ollama's API and the pulled model in place of every Claude one, and no Claude credentials.
    void ollamaRunsClaudeCodeOnALocalModel()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        if (app->boxes()->enabled())
            QSKIP("basebox: Ollama agents run on the host only");
        QVERIFY(app->ollamaAvailable());
        QCOMPARE(app->modelsFor(QStringLiteral("ollama")), (QStringList{QString(), QStringLiteral("qwen3-coder:30b")}));
        QVERIFY(app->effortLevels(QStringLiteral("ollama"), QStringLiteral("qwen3-coder:30b")).isEmpty());
        qputenv("ANTHROPIC_API_KEY", "sk-host-key");
        qputenv("STUB_RESET_AT", "1"); // not at a limit
        qunsetenv("OLLAMA_HOST");
        QFile::remove(claudeLog() + QStringLiteral(".env"));
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("ollama")}, {QStringLiteral("cwd"), repo},
                                     {QStringLiteral("prompt"), QStringLiteral("local task")}});
        QVERIFY(a);
        QCOMPARE(a->engine(), QStringLiteral("ollama"));
        QCOMPARE(a->permissionMode(), QStringLiteral("acceptEdits"));
        QTRY_VERIFY_WITH_TIMEOUT(readClaudeLog().contains(QLatin1String("normal local task")), 10000);
        QFile f(claudeLog() + QStringLiteral(".env"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QJsonObject env = QJsonDocument::fromJson(f.readAll().split('\n').value(0)).object();
        QCOMPARE(env.value(QStringLiteral("ANTHROPIC_BASE_URL")).toString(), QStringLiteral("http://127.0.0.1:11434"));
        QCOMPARE(env.value(QStringLiteral("ANTHROPIC_AUTH_TOKEN")).toString(), QStringLiteral("ollama"));
        QCOMPARE(env.value(QStringLiteral("ANTHROPIC_DEFAULT_SONNET_MODEL")).toString(), QStringLiteral("qwen3-coder:30b"));
        QCOMPARE(env.value(QStringLiteral("CLAUDE_CODE_SUBAGENT_MODEL")).toString(), QStringLiteral("qwen3-coder:30b"));
        QVERIFY(!env.contains(QStringLiteral("ANTHROPIC_API_KEY")));
        QVERIFY(!env.contains(QStringLiteral("CLAUDE_CODE_OAUTH_TOKEN")));
        QCOMPARE(a->costUsd(), 0.0);
        app->removeAgent(a->id());
        qunsetenv("STUB_RESET_AT");
        qunsetenv("ANTHROPIC_API_KEY");
    }

    // Checking an account's usage: one tiny Claude Code call on it, whose rate-limit report updates that account.
    void checksAnAccountsUsage()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the stand-in needs python3");
        ClaudeAccounts *accounts = app->claudeAccounts();
        if (!accounts->canCheckUsage())
            QSKIP("basebox: nothing runs on the host");
        QTemporaryDir dir;
        const QString stub = dir.filePath(QStringLiteral("claude"));
        QFile f(stub);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("#!/usr/bin/env python3\nimport json, os, sys\nsys.stdin.read()\n"
                "if not os.environ.get('CLAUDE_CODE_OAUTH_TOKEN', '').endswith('cccc'): sys.exit(1)\n"
                "print(json.dumps({'type': 'rate_limit_event', 'rate_limit_info': {'status': 'allowed', 'unifiedWindows': "
                "{'five_hour': {'utilization': 0.42, 'resetsAt': 4102444800}, 'seven_day': {'utilization': 0.07, 'resetsAt': 4102444800}}}}))\n");
        f.close();
        f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("ORCH_USAGE_CHECK_PROGRAM", stub.toLocal8Bit());
        QCOMPARE(accounts->add(QStringLiteral("Checked"), QStringLiteral("sk-ant-oat01-") + QString(40, QLatin1Char('c'))), QString());
        const QString id = accounts->resolve(QStringLiteral("Checked"));
        auto row = [&] {
            for (const QVariant &v : accounts->accounts())
                if (v.toMap().value(QStringLiteral("id")).toString() == id)
                    return v.toMap();
            return QVariantMap();
        };
        accounts->checkUsage(id);
        QVERIFY(row().value(QStringLiteral("checking")).toBool());
        QTRY_COMPARE_WITH_TIMEOUT(row().value(QStringLiteral("fiveHour")).toDouble(), 0.42, 10000);
        QCOMPARE(row().value(QStringLiteral("sevenDay")).toDouble(), 0.07);
        QTRY_VERIFY_WITH_TIMEOUT(!row().value(QStringLiteral("checking")).toBool(), 5000);
        QCOMPARE(row().value(QStringLiteral("checkError")).toString(), QString());
        QCOMPARE(accounts->active(), QStringLiteral("default")); // a report, not a switch

        // The usage panel opening asks only the accounts with nothing known yet (and not API keys).
        QCOMPARE(accounts->add(QStringLiteral("Fresh"), QStringLiteral("sk-ant-oat01-") + QString(39, QLatin1Char('x')) + QStringLiteral("cccc")), QString());
        QCOMPARE(accounts->add(QStringLiteral("Key"), QStringLiteral("sk-ant-api03-") + QString(40, QLatin1Char('k'))), QString());
        const QString freshId = accounts->resolve(QStringLiteral("Fresh")), keyId = accounts->resolve(QStringLiteral("Key"));
        accounts->checkMissingUsage();
        auto rowOf = [&](const QString &which) {
            for (const QVariant &v : accounts->accounts())
                if (v.toMap().value(QStringLiteral("id")).toString() == which)
                    return v.toMap();
            return QVariantMap();
        };
        QVERIFY(rowOf(freshId).value(QStringLiteral("checking")).toBool());
        QVERIFY(!rowOf(id).value(QStringLiteral("checking")).toBool()); // already known
        QVERIFY(!rowOf(keyId).value(QStringLiteral("checking")).toBool());
        QTRY_COMPARE_WITH_TIMEOUT(rowOf(freshId).value(QStringLiteral("fiveHour")).toDouble(), 0.42, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!rowOf(QStringLiteral("default")).value(QStringLiteral("checking")).toBool(), 10000);
        accounts->checkMissingUsage(); // nothing left to ask (default's check failed: not retried by itself)
        for (const QVariant &v : accounts->accounts())
            QVERIFY(!v.toMap().value(QStringLiteral("checking")).toBool());
        qunsetenv("ORCH_USAGE_CHECK_PROGRAM");
        accounts->remove(freshId);
        accounts->remove(keyId);
        accounts->remove(id);
    }

    // spawn_agent's account: by name, "auto", or (left out) the account the orchestrator is kept on; usage_status lists them.
    void workersGetTheAccountAskedFor()
    {
        ClaudeAccounts *accounts = app->claudeAccounts();
        accounts->clearLimit(QStringLiteral("default"));
        QCOMPARE(accounts->add(QStringLiteral("Work"), QStringLiteral("sk-ant-oat01-") + QString(40, QLatin1Char('w'))), QString());
        const QString work = accounts->resolve(QStringLiteral("Work"));
        Agent::Options po;
        po.engine = QStringLiteral("cmd");
        po.role = QStringLiteral("orchestrator");
        po.cwd = repo;
        po.permissionMode = QStringLiteral("ask");
        po.confirmSpawns = false;
        po.claudeAccountPin = work;
        Agent *orch = app->spawn(po, false);
        orch->setStatus(QStringLiteral("idle"));
        HubClient c(app->hubSocket());
        QVERIFY(c.hello(orch, app->hub()->tokenFor(orch->id())).value(QStringLiteral("ok")).toBool());
        auto spawnOn = [&](const QString &name, const QString &account) -> Agent * {
            QJsonObject spec{{QStringLiteral("name"), name}, {QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("task"), QStringLiteral("nothing")}};
            if (!account.isNull())
                spec.insert(QStringLiteral("account"), account);
            const QJsonObject r = c.call(QStringLiteral("spawn_agent"), spec);
            if (!r.value(QStringLiteral("ok")).toBool())
                return nullptr;
            for (Agent *a : app->agents()->agents())
                if (a->parentId() == orch->id() && a->name() == name)
                    return a;
            return nullptr;
        };
        Agent *inherited = spawnOn(QStringLiteral("inherits"), QString());
        QVERIFY(inherited);
        QCOMPARE(inherited->claudeAccountPin(), work);
        Agent *spread = spawnOn(QStringLiteral("spread"), QStringLiteral("auto"));
        QVERIFY(spread);
        QCOMPARE(spread->claudeAccountPin(), QString());
        Agent *named = spawnOn(QStringLiteral("named"), QStringLiteral("default"));
        QVERIFY(named);
        QCOMPARE(named->claudeAccountPin(), QStringLiteral("default"));
        const QJsonObject bad = c.call(QStringLiteral("spawn_agent"), {{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("task"), QStringLiteral("x")},
                                                                      {QStringLiteral("account"), QStringLiteral("nope")}});
        QCOMPARE(bad.value(QStringLiteral("ok")).toBool(true), false);
        QVERIFY(bad.value(QStringLiteral("text")).toString().contains(QLatin1String("no Claude account")));
        const QString status = c.call(QStringLiteral("usage_status"), {}).value(QStringLiteral("text")).toString();
        QVERIFY2(status.contains(QLatin1String("- Work:")) && status.contains(QLatin1String("you are kept on it")), qPrintable(status));

        for (Agent *a : {inherited, spread, named, orch})
            app->removeAgent(a->id());
        accounts->remove(work);
        accounts->use(QStringLiteral("default"));
    }

    void workerUsageLimitIsAHandoff()
    {
        Agent::Options po;
        po.engine = QStringLiteral("cmd");
        po.role = QStringLiteral("orchestrator");
        po.cwd = repo;
        po.permissionMode = QStringLiteral("ask");
        po.name = QStringLiteral("orch");
        po.confirmSpawns = false;
        Agent *orch = app->spawn(po, false);

        Agent::Options wo;
        wo.engine = QStringLiteral("cmd");
        wo.role = QStringLiteral("worker");
        wo.parentId = orch->id();
        wo.cwd = repo;
        wo.permissionMode = QStringLiteral("ask");
        wo.name = QStringLiteral("parser");
        wo.model = QStringLiteral("haiku");
        wo.worktreeBranch = QStringLiteral("orch/parser-9");
        Agent *w = app->spawn(wo, false);
        TranscriptItem it;
        it.kind = QStringLiteral("assistant");
        it.text = QStringLiteral("Renamed the parser and left the tests red.");
        w->transcript()->append(it);
        w->setLimitBlocked(true);
        app->hub()->agentTurnFinished(w, QStringLiteral("You've hit your session limit"));

        QString note, kind;
        for (const QVariant &v : app->comms()->toVariantList()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("fromId")).toString() == w->id()) {
                note = m.value(QStringLiteral("text")).toString();
                kind = m.value(QStringLiteral("kind")).toString();
            }
        }
        QCOMPARE(kind, QStringLiteral("limit"));
        QVERIFY(note.contains(QLatin1String("usage limit")));
        QVERIFY(note.contains(QLatin1String("orch/parser-9")));
        QVERIFY(note.contains(QLatin1String("Renamed the parser")));
        QVERIFY(note.contains(QLatin1String("different model")));
        QVERIFY(note.contains(QLatin1String("haiku")));
        QVERIFY(app->hub()->systemPromptFor(orch).contains(QStringLiteral("kind=\"limit\"")));

        const int before = app->comms()->count();
        Agent *goal = makeAgent(QStringLiteral("goal"));
        Agent::Options gwo = wo;
        gwo.role = QStringLiteral("goal-worker");
        gwo.parentId = goal->id();
        gwo.name = QStringLiteral("todo");
        Agent *gw = app->spawn(gwo, false);
        gw->setLimitBlocked(true);
        app->hub()->agentTurnFinished(gw, QStringLiteral("You've hit your session limit"));
        QCOMPARE(app->comms()->count(), before);

        w->setLimitBlocked(false);
        app->hub()->agentTurnFinished(w, QStringLiteral("all tests pass"));
        bool sawEvent = false;
        for (const QVariant &v : app->comms()->toVariantList()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("fromId")).toString() == w->id() && m.value(QStringLiteral("kind")).toString() == QLatin1String("event")
                && m.value(QStringLiteral("text")).toString() == QLatin1String("all tests pass"))
                sawEvent = true;
        }
        QVERIFY(sawEvent);

        app->hub()->agentFailed(w, QStringLiteral("You've hit your usage limit"));
        int limits = 0;
        for (const QVariant &v : app->comms()->toVariantList()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("fromId")).toString() == w->id() && m.value(QStringLiteral("kind")).toString() == QLatin1String("limit"))
                ++limits;
        }
        QCOMPARE(limits, 2);

        app->hub()->agentFailed(w, QStringLiteral("cmd exited with code 1"));
        bool sawFail = false;
        for (const QVariant &v : app->comms()->toVariantList()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("text")).toString().contains(QLatin1String("stopped without a final report")))
                sawFail = true;
        }
        QVERIFY(sawFail);

        app->removeAgent(w->id());
        app->removeAgent(gw->id());
        app->removeAgent(goal->id());
        app->removeAgent(orch->id());
    }

    void claudeWorkerUsageLimitWaitsForTheOrchestrator()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        QFile::remove(claudeLog());
        QFile::remove(claudeLog() + QStringLiteral(".busy"));
        qunsetenv("STUB_RESET_AT");
        app->setClaudeLowPriority(false);
        app->updateClaudeUsage(QJsonObject{{QStringLiteral("status"), QStringLiteral("allowed")}});

        Agent::Options po;
        po.engine = QStringLiteral("claude");
        po.role = QStringLiteral("orchestrator");
        po.cwd = repo;
        po.permissionMode = QStringLiteral("default");
        po.name = QStringLiteral("lead");
        po.confirmSpawns = false;
        Agent *lead = app->spawn(po);
        QTRY_COMPARE_WITH_TIMEOUT(lead->status(), QStringLiteral("idle"), 10000);

        Agent::Options wo;
        wo.engine = QStringLiteral("claude");
        wo.role = QStringLiteral("worker");
        wo.parentId = lead->id();
        wo.cwd = repo;
        wo.permissionMode = QStringLiteral("default");
        wo.model = QStringLiteral("haiku");
        wo.name = QStringLiteral("limiter");
        wo.worktreeBranch = QStringLiteral("orch/limiter-1");
        Agent *w = app->spawn(wo);
        QTRY_COMPARE_WITH_TIMEOUT(w->status(), QStringLiteral("idle"), 10000);
        w->send(QStringLiteral("worker task"));
        QTRY_VERIFY_WITH_TIMEOUT(w->limitBlocked(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(readClaudeLog().contains(QLatin1String("kind=\"limit\"")), 15000);
        QVERIFY(readClaudeLog().contains(QLatin1String("orch/limiter-1")));
        QVERIFY(!readClaudeLog().contains(QLatin1String("finished its turn")));
        QVERIFY(!readClaudeLog().contains(QLatin1String("Continue where you left off.")));
        QTRY_COMPARE_WITH_TIMEOUT(w->statusText(), QStringLiteral("Usage limit"), 10000);
        QTest::qWait(800);
        QVERIFY(w->limitBlocked());
        QVERIFY(!readClaudeLog().contains(QLatin1String("Continue where you left off.")));

        app->removeAgent(w->id());
        app->removeAgent(lead->id());
        app->setClaudeLowPriority(false);
        app->updateClaudeUsage(QJsonObject{{QStringLiteral("status"), QStringLiteral("allowed")}});
    }

    // At the limit with another Claude account free, a worker doesn't carry on its session there (no prompt cache: all of it
    // read again at full price): its orchestrator is told to start a new agent. Told to carry on anyway, it relaunches on
    // the account with usage left; a new worker starts there.
    void workerAtTheLimitIsReplacedNotResumed()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        ClaudeAccounts *accounts = app->claudeAccounts();
        accounts->clearLimit(QStringLiteral("default"));
        accounts->use(QStringLiteral("default"));
        app->setClaudeLowPriority(false);
        app->setSetting(QStringLiteral("claude/autoLowPriority"), false);
        QFile::remove(claudeLog());
        qunsetenv("STUB_RESET_AT");
        const QByteArray fresh = "sk-ant-oat01-" + QByteArray(40, 'G');
        qputenv("STUB_FRESH_TOKEN", fresh);
        QCOMPARE(accounts->add(QStringLiteral("Spare"), QString::fromLatin1(fresh)), QString());
        const QString spareId = accounts->accounts().constLast().toMap().value(QStringLiteral("id")).toString();
        // The default account has more left for longer: the first worker starts there.
        accounts->report(spareId, {{QStringLiteral("status"), QStringLiteral("allowed")},
                                   {QStringLiteral("sevenDay"), 0.97},
                                   {QStringLiteral("sevenDayResetsAt"), QDateTime::currentDateTime().addDays(5)}});

        Agent::Options po;
        po.engine = QStringLiteral("claude");
        po.role = QStringLiteral("orchestrator");
        po.cwd = repo;
        po.permissionMode = QStringLiteral("default");
        po.name = QStringLiteral("lead");
        po.confirmSpawns = false;
        Agent *lead = app->spawn(po);
        QTRY_COMPARE_WITH_TIMEOUT(lead->status(), QStringLiteral("idle"), 10000);
        Agent::Options wo = po;
        wo.role = QStringLiteral("worker");
        wo.parentId = lead->id();
        wo.name = QStringLiteral("swapper");
        wo.worktreeBranch = QStringLiteral("orch/swapper-1");
        auto *w = qobject_cast<ClaudeAgent *>(app->spawn(wo));
        QTRY_COMPARE_WITH_TIMEOUT(w->status(), QStringLiteral("idle"), 10000);
        QCOMPARE(w->launchedAccount(), QStringLiteral("default"));

        w->send(QStringLiteral("worker job"));
        QTRY_VERIFY_WITH_TIMEOUT(w->limitBlocked(), 10000);
        QVERIFY(accounts->isLimited(QStringLiteral("default")));
        QCOMPARE(accounts->active(), spareId);
        QTRY_VERIFY_WITH_TIMEOUT(readClaudeLog().contains(QLatin1String("kind=\"limit\"")), 15000);
        QVERIFY(readClaudeLog().contains(QLatin1String("spawn_agent a new agent")));
        QTest::qWait(500);
        QVERIFY(w->limitBlocked());
        QCOMPARE(w->launchedAccount(), QStringLiteral("default")); // not resumed on the other account by itself

        // A new worker starts on the account with usage left.
        wo.name = QStringLiteral("fresh");
        wo.worktreeBranch = QStringLiteral("orch/fresh-1");
        auto *w2 = qobject_cast<ClaudeAgent *>(app->spawn(wo));
        QTRY_COMPARE_WITH_TIMEOUT(w2->status(), QStringLiteral("idle"), 10000);
        QCOMPARE(w2->launchedAccount(), spareId);

        // Told to carry on anyway: relaunched there first.
        w->send(QStringLiteral("go on anyway"));
        QTRY_VERIFY_WITH_TIMEOUT(readClaudeLog().contains(QLatin1String("fresh go on anyway")), 15000);
        QCOMPARE(w->launchedAccount(), spareId);

        app->removeAgent(w2->id());
        app->removeAgent(w->id());
        app->removeAgent(lead->id());
        accounts->remove(spareId);
        accounts->clearLimit(QStringLiteral("default"));
        qunsetenv("STUB_FRESH_TOKEN");
        app->setSetting(QStringLiteral("claude/autoLowPriority"), true);
    }

    // Workers' accounts: usage spread over the accounts, the one whose constraining window renews soonest used up first.
    void workersSpreadOverClaudeAccounts()
    {
        ClaudeAccounts *accounts = app->claudeAccounts();
        accounts->clearLimit(QStringLiteral("default"));
        QCOMPARE(accounts->pickForWorker({}), accounts->active()); // a single account
        QCOMPARE(accounts->add(QStringLiteral("A"), QStringLiteral("sk-ant-oat01-") + QString(40, QLatin1Char('a'))), QString());
        QCOMPARE(accounts->add(QStringLiteral("B"), QStringLiteral("sk-ant-oat01-") + QString(40, QLatin1Char('b'))), QString());
        const QVariantList all = accounts->accounts();
        const QString def = QStringLiteral("default"), a = all.at(1).toMap().value(QStringLiteral("id")).toString(),
                      b = all.at(2).toMap().value(QStringLiteral("id")).toString();
        const QDateTime now = QDateTime::currentDateTime();
        auto usage = [&](const QString &id, double five, int fiveMins, double week, int weekHours) {
            accounts->report(id, {{QStringLiteral("status"), QStringLiteral("allowed")},
                                  {QStringLiteral("fiveHour"), five}, {QStringLiteral("fiveHourResetsAt"), now.addSecs(fiveMins * 60)},
                                  {QStringLiteral("sevenDay"), week}, {QStringLiteral("sevenDayResetsAt"), now.addSecs(weekHours * 3600)}});
        };
        // Alike: spread over them, the ones with fewer agents working first.
        usage(def, 0.2, 180, 0.3, 100);
        usage(a, 0.2, 180, 0.3, 100);
        usage(b, 0.2, 180, 0.3, 100);
        QCOMPARE(accounts->pickForWorker({{def, 1}, {a, 1}}), b);
        QCOMPARE(accounts->pickForWorker({{def, 1}, {b, 1}}), a);
        // A's 5-hour window renews in 40 minutes with half of it left: use it up first.
        usage(a, 0.5, 40, 0.3, 100);
        QCOMPARE(accounts->pickForWorker({}), a);
        QVERIFY(accounts->urgency(a) > accounts->urgency(b));
        // ... but not with every agent on it already.
        QCOMPARE(accounts->pickForWorker({{a, 6}}) == a, false);
        // Its week nearly used up, it is the constraining window (and B's 5-hour one renews soon): B.
        usage(a, 0.1, 40, 0.99, 100);
        usage(b, 0.6, 30, 0.3, 100);
        QCOMPARE(accounts->urgency(a), 0.0);
        QCOMPARE(accounts->pickForWorker({}), b);
        // Limited accounts aren't picked.
        accounts->report(b, {{QStringLiteral("status"), QStringLiteral("rejected")}, {QStringLiteral("limitType"), QStringLiteral("five_hour")},
                             {QStringLiteral("limitResetsAt"), now.addSecs(1800)}});
        QVERIFY(accounts->isLimited(b));
        QCOMPARE(accounts->pickForWorker({}), def);
        accounts->remove(a);
        accounts->remove(b);
        accounts->use(def);
    }

    // A Claude worker idle past its prompt cache (about an hour) isn't resumed: messages to it are refused, and its
    // orchestrator is told to start a new agent with a handover instead.
    void coldWorkerIsReplacedNotMessaged()
    {
        Agent *orch = makeAgent(QStringLiteral("orchestrator"));
        Agent *sibling = makeAgent(QStringLiteral("worker"), orch->id());
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.role = QStringLiteral("worker");
        o.parentId = orch->id();
        o.cwd = repo;
        o.permissionMode = QStringLiteral("ask");
        o.resumeSessionId = QStringLiteral("11111111-2222-3333-4444-555555555555");
        o.worktreeBranch = QStringLiteral("orch/cold-1");
        Agent *w = app->spawn(o, false);
        w->noteModelAnswered(QDateTime::currentDateTime().addSecs(-20 * 60));
        QVERIFY(!w->promptCacheCold());
        QCOMPARE(app->hub()->coldWorker(orch, w), QString());
        w->noteModelAnswered(QDateTime::currentDateTime().addSecs(-70 * 60));
        QVERIFY(w->promptCacheCold());
        QVERIFY(!sibling->promptCacheCold()); // not Claude: its engine's cache isn't known here

        HubClient c(app->hubSocket());
        QVERIFY(c.hello(orch, app->hub()->tokenFor(orch->id())).value(QStringLiteral("ok")).toBool());
        for (const char *tool : {"send_message", "ask"}) {
            const QJsonObject r = c.call(QString::fromLatin1(tool), {{QStringLiteral("to"), w->id()},
                                                                     {QStringLiteral("message"), QStringLiteral("one more thing")},
                                                                     {QStringLiteral("question"), QStringLiteral("one more thing?")}});
            QCOMPARE(r.value(QStringLiteral("ok")).toBool(true), false);
            const QString text = r.value(QStringLiteral("text")).toString();
            QVERIFY2(text.contains(QStringLiteral("prompt cache has expired")) && text.contains(QStringLiteral("spawn_agent a new agent"))
                         && text.contains(QStringLiteral("orch/cold-1")),
                     qPrintable(text));
        }
        QVERIFY(w->status() != QLatin1String("busy")); // not resumed
        // A sibling is told to go through the orchestrator.
        HubClient s(app->hubSocket());
        QVERIFY(s.hello(sibling, app->hub()->tokenFor(sibling->id())).value(QStringLiteral("ok")).toBool());
        const QJsonObject r = s.call(QStringLiteral("send_message"), {{QStringLiteral("to"), w->id()}, {QStringLiteral("message"), QStringLiteral("hi")}});
        QCOMPARE(r.value(QStringLiteral("ok")).toBool(true), false);
        QVERIFY(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("its orchestrator")));
        // At a limit that resets long after its cache is gone, the report says to start a new agent then.
        app->setSetting(QStringLiteral("claude/autoLowPriority"), false);
        app->setClaudeLowPriority(false);
        app->updateClaudeUsage(QJsonObject{{QStringLiteral("status"), QStringLiteral("rejected")}, {QStringLiteral("rateLimitType"), QStringLiteral("five_hour")},
                                           {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addSecs(3 * 3600).toSecsSinceEpoch()}});
        w->noteModelAnswered();
        QVERIFY(app->hub()->usageLimitReport(w, QString()).contains(QStringLiteral("its prompt cache will have expired")));
        app->updateClaudeUsage(QJsonObject{{QStringLiteral("status"), QStringLiteral("rejected")}, {QStringLiteral("rateLimitType"), QStringLiteral("five_hour")},
                                           {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addSecs(20 * 60).toSecsSinceEpoch()}});
        QVERIFY(app->hub()->usageLimitReport(w, QString()).contains(QStringLiteral("continue once the limit resets")));
        app->setClaudeLowPriority(true);
        QVERIFY(app->hub()->usageLimitReport(w, QString()).contains(QStringLiteral("continue now, at lower priority")));
        app->setSetting(QStringLiteral("claude/autoLowPriority"), true);
        app->claudeAccounts()->clearLimit(QStringLiteral("default"));
        app->setClaudeLowPriority(false);
        app->updateClaudeUsage(QJsonObject{{QStringLiteral("status"), QStringLiteral("allowed")}});
        app->removeAgent(w->id());
        app->removeAgent(sibling->id());
        app->removeAgent(orch->id());
    }

    void streamingUpdatesAreCoalesced()
    {
        TranscriptModel m;
        TranscriptItem it;
        it.kind = QStringLiteral("assistant");
        const QString id = m.append(it);
        QSignalSpy changed(&m, &QAbstractItemModel::dataChanged);
        for (int i = 0; i < 100; ++i)
            m.appendText(id, QStringLiteral("x"));
        QCOMPARE(m.find(id)->text.size(), 100); // the text itself is current at once
        QCOMPARE(changed.size(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(changed.size(), 1, 2000); // views hear about it once
        // Finishing the item reports right away and drops the pending text update.
        m.appendText(id, QStringLiteral("y"));
        m.update(id, [](TranscriptItem &t) { t.streaming = false; });
        QCOMPARE(changed.size(), 2);
        QTest::qWait(300);
        QCOMPARE(changed.size(), 2);
    }
    // An orchestrator's workers come back after a restart and a live handover: even one whose folder is gone (a removed
    // worktree), readable but not resumed, and without its cache counted cold when the roster didn't record its last answer.
    void workersSurviveARestart()
    {
        auto make = [this](const QString &role, const QString &parentId, const QString &session, const QString &cwd) {
            Agent::Options o;
            o.engine = QStringLiteral("claude");
            o.role = role;
            o.cwd = cwd;
            o.parentId = parentId;
            o.resumeSessionId = session;
            o.confirmSpawns = false;
            return app->spawn(o, /*start=*/false);
        };
        const QString gone = TestEnv::root() + QStringLiteral("/worktree-gone");
        QDir().mkpath(gone);
        Agent *orch = make(QStringLiteral("orchestrator"), {}, QStringLiteral("11111111-1111-1111-1111-111111111111"), repo);
        Agent *w1 = make(QStringLiteral("worker"), orch->id(), QStringLiteral("22222222-2222-2222-2222-222222222222"), repo);
        Agent *w2 = make(QStringLiteral("worker"), orch->id(), QStringLiteral("33333333-3333-3333-3333-333333333333"), gone);
        const QString orchId = orch->id(), w1Id = w1->id(), w2Id = w2->id();
        const QStringList ids{orchId, w1Id, w2Id};
        app->saveState();
        // As an older build saved them: no modelAnsweredAt.
        QVariantList roster;
        for (const QVariant &v : QSettings(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Orchestrator"), QStringLiteral("Orchestrator")).value(QStringLiteral("session/agents")).toList())
            if (QVariantMap m = v.toMap(); ids.contains(m.value(QStringLiteral("id")).toString())) {
                m.remove(QStringLiteral("modelAnsweredAt"));
                roster << m;
            }
        QCOMPARE(roster.size(), 3);
        QDir(gone).removeRecursively();
        for (Agent *a : app->agents()->agents()) // a fresh start: nobody there yet
            app->removeAgent(a->id(), false);
        QSettings(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Orchestrator"), QStringLiteral("Orchestrator")).setValue(QStringLiteral("session/agents"), roster);
        app->restoreState();
        for (const QString &id : ids)
            QVERIFY2(app->agentById(id), qPrintable(id));
        QCOMPARE(app->agentById(w1Id)->parentId(), orchId);
        QCOMPARE(app->agentById(w2Id)->parentId(), orchId);
        QVERIFY(app->agentById(w2Id)->statusText().contains(QStringLiteral("is missing")));
        QVERIFY(!app->agentById(w1Id)->promptCacheCold()); // not known: not cold
        QCOMPARE(app->hub()->coldWorker(app->agentById(orchId), app->agentById(w1Id)), QString());
        // "Resume all" leaves out the one without its folder.
        const QStringList resumable = app->lastSession().value(QStringLiteral("names")).toStringList();
        QVERIFY(resumable.contains(app->agentById(w1Id)->name()));
        QVERIFY(!resumable.contains(app->agentById(w2Id)->name()));

        // A live handover to a new instance keeps them too.
        QList<int> fds;
        Handover::Incoming in;
        in.state = app->buildHandover(&fds);
        in.fds = fds;
        in.live = true;
        for (const QString &id : ids)
            app->removeAgent(id, false);
        app->adoptHandover(in);
        for (const QString &id : ids)
            QVERIFY2(app->agentById(id), qPrintable(id));
        QCOMPARE(app->agentById(w2Id)->parentId(), orchId);
        app->dismissLastSession();
        for (const QString &id : ids)
            app->removeAgent(id, false);
    }

    void hostClaudeRunsThroughTheEntrypointProxy()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the claude stand-in needs python3");
        qunsetenv("ANTHROPIC_BASE_URL"); // the user's own gateway would (rightly) be left alone
        QFile::remove(claudeLog() + QStringLiteral(".env"));
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("default");
        Agent *a = app->spawn(o);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QFile f(claudeLog() + QStringLiteral(".env"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        QJsonObject env;
        for (const QByteArray &line : f.readAll().trimmed().split('\n')) {
            const QJsonObject e = QJsonDocument::fromJson(line).object();
            const QString url = e.value(QStringLiteral("ANTHROPIC_BASE_URL")).toString();
            if (url.startsWith(QStringLiteral("http://127.0.0.1:")))
                env = e;
        }
        const QString url = env.value(QStringLiteral("ANTHROPIC_BASE_URL")).toString();
        QVERIFY2(url.startsWith(QStringLiteral("http://127.0.0.1:")), qPrintable(url));
        QVERIFY(env.value(QStringLiteral("NO_PROXY")).toString().contains(QStringLiteral("127.0.0.1")));
    }
};

QTEST_MAIN(TestApp)
#include "tst_app.moc"
