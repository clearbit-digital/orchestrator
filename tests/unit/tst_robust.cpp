// Long unattended runs: an agent never stays stuck (interrupts always work, silent turns are caught,
// a crashed CLI carries on), API outages are waited out instead of ending the turn, and goals treat
// your interrupt as "wait" (no next pass) and give their workers the lead's permission mode.
// `claude` and `cmd` on PATH are stand-ins (claude_flaky_stub.py, cmd_flaky_stub.py) told what to do per message.
#include "Agent.h"
#include "AppController.h"
#include "AgentListModel.h"
#include "AgentProcess.h"
#include "AgentUtil.h"
#include "CommsModel.h"
#include "Goals.h"
#include "OrchestrationHub.h"
#include "hubclient.h"
#include "testenv.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QtTest>

class TestRobust : public QObject
{
    Q_OBJECT
    AppController *app = nullptr;
    QString repo;

    static QString path(const char *name) { return TestEnv::root() + QLatin1Char('/') + QLatin1String(name); }
    static QString read(const QString &file)
    {
        QFile f(file);
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    }
    static int count(const QString &file, const QString &needle) { return int(read(file).count(needle)); }
    // What the stand-in does with its next messages / runs.
    static void setMode(const QString &file, const QStringList &lines)
    {
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(lines.join(QLatin1Char('\n')).toUtf8());
    }
    static void installStub(const QString &bin, const QString &name, const char *source, const QString &log, const QString &mode)
    {
        QFile src(QLatin1String(ORCH_UNIT_DIR "/") + QLatin1String(source));
        QVERIFY(src.open(QIODevice::ReadOnly));
        QFile out(bin + QLatin1Char('/') + name);
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write(src.readAll().replace("LOG", "'" + QFile::encodeName(log) + "'").replace("MODE", "'" + QFile::encodeName(mode) + "'"));
        out.close();
        out.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
    Agent *claude()
    {
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("default");
        Agent *a = app->spawn(o);
        [&] { QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000); }();
        return a;
    }
    static int itemsWith(Agent *a, const QString &kind, const QString &text)
    {
        return int(std::count_if(a->transcript()->items().cbegin(), a->transcript()->items().cend(),
                                 [&](const TranscriptItem &it) { return it.kind == kind && it.text.contains(text); }));
    }

private slots:
    void initTestCase()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("python3")).isEmpty())
            QSKIP("the stand-ins need python3");
        TestEnv::isolateApp();
        const QString bin = TestEnv::root() + QStringLiteral("/bin");
        QDir().mkpath(bin);
        installStub(bin, QStringLiteral("claude"), "claude_flaky_stub.py", path("claude.log"), path("claude.mode"));
        installStub(bin, QStringLiteral("cmd"), "cmd_flaky_stub.py", path("cmd.log"), path("cmd.mode"));
        qputenv("PATH", QFile::encodeName(bin) + ':' + qgetenv("PATH"));
        qputenv("ORCH_OUTAGE_RETRY_MS", "150");
        qputenv("ORCH_INTERRUPT_GRACE_MS", "400");
        qputenv("ORCH_WATCHDOG_TICK_MS", "100");
        qputenv("ORCH_STALL_MS", "1500");
        app = AppController::instance();
        repo = TestEnv::makeRepo(QStringLiteral("robust"));
    }

    void claudeOutageIsWaitedOut()
    {
        setMode(path("claude.mode"), {QStringLiteral("outage"), QStringLiteral("outage")});
        Agent *a = claude();
        QSignalSpy finished(a, &Agent::turnFinished);
        a->send(QStringLiteral("build it"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        QCOMPARE(a->summary(), QStringLiteral("ok: Continue where you left off."));
        QCOMPARE(count(path("claude.log"), QStringLiteral("msg Continue where you left off.")), 2);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 5000);
        QCOMPARE(itemsWith(a, QStringLiteral("assistant"), QStringLiteral("API Error")), 1); // the repeat stays out of the transcript
        QCOMPARE(itemsWith(a, QStringLiteral("system"), QStringLiteral("Working again")), 1);
        app->removeAgent(a->id());
    }

    void removingARunningAgentDoesNotBlock()
    {
        // The CLI is stuck and ignores its closed stdin: finishing it off (terminate after 1.5 s) must not freeze the app.
        setMode(path("claude.mode"), {QStringLiteral("hang")});
        Agent *a = claude();
        a->send(QStringLiteral("stuck job"));
        QTRY_COMPARE_WITH_TIMEOUT(count(path("claude.log"), QStringLiteral("msg stuck job")), 1, 5000);
        QElapsedTimer t;
        t.start();
        app->removeAgent(a->id());
        QVERIFY2(t.elapsed() < 400, qPrintable(QStringLiteral("removeAgent took %1 ms").arg(t.elapsed())));
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QVERIFY2(t.elapsed() < 400, qPrintable(QStringLiteral("deleting the agent took %1 ms").arg(t.elapsed())));
    }

    void claudeInterruptAlwaysWorks()
    {
        setMode(path("claude.mode"), {QStringLiteral("hang")});
        Agent *a = claude();
        const int starts = count(path("claude.log"), QStringLiteral("start"));
        QSignalSpy finished(a, &Agent::turnFinished);
        QSignalSpy interrupted(a, &Agent::userInterrupted);
        a->send(QStringLiteral("long job"));
        QTRY_COMPARE_WITH_TIMEOUT(count(path("claude.log"), QStringLiteral("msg long job")), 1, 5000);
        QVERIFY(a->isBusy());
        a->interrupt(); // the stand-in ignores it: the process is restarted
        QCOMPARE(interrupted.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
        QVERIFY(a->turnInterrupted());
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        QCOMPARE(count(path("claude.log"), QStringLiteral("start")), starts + 1);
        QCOMPARE(itemsWith(a, QStringLiteral("system"), QStringLiteral("didn't respond to the interrupt")), 1);
        // Same session, still usable; a new message means the interrupt is over.
        a->send(QStringLiteral("next"));
        QTRY_COMPARE_WITH_TIMEOUT(a->summary(), QStringLiteral("ok: next"), 10000);
        QVERIFY(!a->turnInterrupted());
        app->removeAgent(a->id());
    }

    void claudeSilentTurnIsCaught()
    {
        setMode(path("claude.mode"), {QStringLiteral("hang")});
        Agent *a = claude();
        QSignalSpy finished(a, &Agent::turnFinished);
        QSignalSpy interrupted(a, &Agent::userInterrupted);
        a->send(QStringLiteral("quiet job"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        QCOMPARE(interrupted.count(), 0); // not yours: a goal / parent carries on
        QVERIFY(!a->turnInterrupted());
        QCOMPARE(itemsWith(a, QStringLiteral("system"), QStringLiteral("looks stuck")), 1);
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 10000);
        app->removeAgent(a->id());
    }

    void claudeCrashMidTurnCarriesOn()
    {
        setMode(path("claude.mode"), {QStringLiteral("crash")});
        Agent *a = claude();
        QSignalSpy finished(a, &Agent::turnFinished);
        a->send(QStringLiteral("fragile"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        QCOMPARE(a->summary(), QStringLiteral("ok: Continue where you left off."));
        QTRY_COMPARE_WITH_TIMEOUT(a->status(), QStringLiteral("idle"), 5000);
        app->removeAgent(a->id());
    }

    void cmdWorkerUsageLimitTellsTheOrchestrator()
    {
        setMode(path("cmd.mode"), {QStringLiteral("limit"), QStringLiteral("ok")});
        Agent::Options po;
        po.engine = QStringLiteral("cmd");
        po.role = QStringLiteral("orchestrator");
        po.cwd = repo;
        po.permissionMode = QStringLiteral("ask");
        po.name = QStringLiteral("lead");
        Agent *lead = app->spawn(po);
        QTRY_COMPARE_WITH_TIMEOUT(lead->status(), QStringLiteral("idle"), 10000);

        Agent::Options wo;
        wo.engine = QStringLiteral("cmd");
        wo.role = QStringLiteral("worker");
        wo.parentId = lead->id();
        wo.cwd = repo;
        wo.permissionMode = QStringLiteral("ask");
        wo.model = QStringLiteral("stealth/space-bunny-alpha");
        wo.name = QStringLiteral("parser");
        wo.worktreeBranch = QStringLiteral("orch/parser-1");
        Agent *w = app->spawn(wo);
        QTRY_COMPARE_WITH_TIMEOUT(w->status(), QStringLiteral("idle"), 10000);
        w->send(QStringLiteral("rename the parser"));
        QTRY_VERIFY_WITH_TIMEOUT(w->limitBlocked(), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(w->status(), QStringLiteral("idle"), 5000);
        QCOMPARE(w->statusText(), QStringLiteral("Usage limit"));

        QString note;
        for (const QVariant &v : app->comms()->toVariantList()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("fromId")).toString() == w->id() && m.value(QStringLiteral("kind")).toString() == QLatin1String("limit"))
                note = m.value(QStringLiteral("text")).toString();
        }
        QVERIFY(note.contains(QLatin1String("usage limit")));
        QVERIFY(note.contains(QLatin1String("orch/parser-1")));
        QVERIFY(note.contains(QLatin1String("renamed the parser")));
        QVERIFY(note.contains(QLatin1String("different model")));
        QVERIFY(note.contains(QLatin1String("merge")));
        QVERIFY(!note.contains(QLatin1String("finished its turn")));
        QCOMPARE(itemsWith(w, QStringLiteral("system"), QStringLiteral("told lead")), 1);

        QTest::qWait(500);
        QCOMPARE(count(path("cmd.log"), QStringLiteral("Continue where you left off.")), 0);
        QVERIFY(w->limitBlocked());
        app->removeAgent(w->id());
        app->removeAgent(lead->id());
    }

    void cmdOutageIsWaitedOut()
    {
        setMode(path("cmd.mode"), {QStringLiteral("outage"), QStringLiteral("outage")});
        Agent::Options o;
        o.engine = QStringLiteral("cmd");
        o.cwd = repo;
        o.permissionMode = QStringLiteral("ask");
        Agent *a = app->spawn(o);
        QSignalSpy finished(a, &Agent::turnFinished);
        a->send(QStringLiteral("cmd job"));
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        QCOMPARE(count(path("cmd.log"), QStringLiteral("Continue where you left off.")), 2);
        QVERIFY(a->summary().startsWith(QLatin1String("ok: ")));
        QCOMPARE(a->status(), QStringLiteral("idle"));
        QCOMPARE(itemsWith(a, QStringLiteral("error"), QStringLiteral("Unable to connect")), 1);
        app->removeAgent(a->id());
    }

    void interruptPausesTheGoal()
    {
        setMode(path("claude.mode"), {QStringLiteral("hang")});
        const QString gid = app->goals()->startGoal({{QStringLiteral("objective"), QStringLiteral("Make it robust")},
                                                     {QStringLiteral("engine"), QStringLiteral("claude")},
                                                     {QStringLiteral("cwd"), repo}});
        QVERIFY(!gid.isEmpty());
        Agent *lead = app->agentById(app->goals()->goal(gid).value(QStringLiteral("agentId")).toString());
        QVERIFY(lead);
        QTRY_COMPARE_WITH_TIMEOUT(count(path("claude.log"), QStringLiteral("msg GOAL: Make it robust")), 1, 10000);
        lead->interrupt();
        QCOMPARE(app->goals()->goal(gid).value(QStringLiteral("status")).toString(), QStringLiteral("paused"));
        QTRY_COMPARE_WITH_TIMEOUT(lead->status(), QStringLiteral("idle"), 10000);
        QTest::qWait(1500);
        QCOMPARE(count(path("claude.log"), QStringLiteral("[Goal — turn")), 0); // no next pass
        QCOMPARE(app->goals()->goal(gid).value(QStringLiteral("turns")).toInt(), 0);
        // Resuming carries on.
        app->goals()->resume(gid);
        QTRY_VERIFY_WITH_TIMEOUT(count(path("claude.log"), QStringLiteral("[Goal — turn")) >= 1, 10000);
        app->goals()->stop(gid);
        app->removeAgent(lead->id());
    }

    void orphansOfADeadServerAreEnded()
    {
        // A process tree a killed server left behind (registry of a server that no longer runs) …
        QProcess orphan;
        orphan.start(QStringLiteral("sh"), {QStringLiteral("-c"), QStringLiteral("sleep 60 & wait")});
        QVERIFY(orphan.waitForStarted());
        QFile stat(QStringLiteral("/proc/%1/stat").arg(orphan.processId()));
        QVERIFY(stat.open(QIODevice::ReadOnly));
        const QByteArray st = stat.readAll();
        const qint64 start = st.mid(st.lastIndexOf(')') + 2).split(' ').at(19).toLongLong();
        const QString reg = AgentUtil::runtimeDir() + QStringLiteral("/procs-999999999.json");
        QVERIFY(AgentUtil::writeFileAtomic(reg, QJsonDocument(QJsonObject{
            {QStringLiteral("owner"), 999999999.0}, {QStringLiteral("ownerStart"), 1.0},
            {QStringLiteral("procs"), QJsonArray{QJsonObject{{QStringLiteral("pid"), double(orphan.processId())}, {QStringLiteral("start"), double(start)}}}}}).toJson()));
        QCOMPARE(AgentProcess::reapOrphans(), 1);
        QVERIFY(orphan.waitForFinished(5000));
        QVERIFY(!QFile::exists(reg));
    }

    void straysOfASessionAreEndedBeforeItResumes()
    {
        // A CLI still running a session that no registry knows of (not our child: it outlived the server that started
        // it), with what it started; and one of ours on the same session, which stays.
        const QString sid = QStringLiteral("5e55f00d-0000-4000-8000-%1").arg(QCoreApplication::applicationPid(), 12, 10, QLatin1Char('0'));
        const QString pidFile = path("stray.pid");
        QProcess launcher;
        launcher.start(QStringLiteral("sh"), {QStringLiteral("-c"), QStringLiteral("sh -c 'sleep 60 & wait' -p %1 & echo $! > %2").arg(sid, pidFile)});
        QVERIFY(launcher.waitForFinished(5000));
        QFile f(pidFile);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const qint64 stray = f.readAll().trimmed().toLongLong();
        QVERIFY(stray > 0);
        auto childOf = [](qint64 pid) {
            QFile c(QStringLiteral("/proc/%1/task/%1/children").arg(pid));
            return c.open(QIODevice::ReadOnly) ? c.readAll().trimmed().toLongLong() : 0;
        };
        QTRY_VERIFY_WITH_TIMEOUT(childOf(stray) > 0, 5000);
        const qint64 strayChild = childOf(stray);
        QProcess mine;
        mine.start(QStringLiteral("sh"), {QStringLiteral("-c"), QStringLiteral("sleep 60"), QStringLiteral("-p"), sid});
        QVERIFY(mine.waitForStarted());

        QCOMPARE(AgentProcess::endStrays({QStringLiteral("some-other-session")}), 0);
        QVERIFY(QFile::exists(QStringLiteral("/proc/%1").arg(stray)));
        QCOMPARE(AgentProcess::endStrays({sid}), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(QStringLiteral("/proc/%1").arg(stray)), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(QStringLiteral("/proc/%1").arg(strayChild)), 5000);
        QCOMPARE(mine.state(), QProcess::Running);
        mine.kill();
        mine.waitForFinished(3000);
    }

    void goalWorkersFollowTheLeadsMode()
    {
        const QString gid = app->goals()->startGoal({{QStringLiteral("objective"), QStringLiteral("Parallel work")},
                                                     {QStringLiteral("engine"), QStringLiteral("claude")},
                                                     {QStringLiteral("cwd"), repo},
                                                     {QStringLiteral("parallel"), true},
                                                     {QStringLiteral("workerEngine"), QStringLiteral("cmd")},
                                                     {QStringLiteral("permissionMode"), QStringLiteral("bypassPermissions")}});
        Agent *lead = app->agentById(app->goals()->goal(gid).value(QStringLiteral("agentId")).toString());
        QVERIFY(lead);
        QCOMPARE(lead->permissionMode(), QStringLiteral("bypassPermissions"));
        QString result;
        QVERIFY(app->goals()->handleTool(lead, QStringLiteral("goal_set_todos"),
                                         {{QStringLiteral("todos"), QVariantList{QVariantMap{{QStringLiteral("text"), QStringLiteral("one")}, {QStringLiteral("block"), 1}},
                                                                                 QVariantMap{{QStringLiteral("text"), QStringLiteral("two")}, {QStringLiteral("block"), 1}}}}},
                                         &result));
        auto workers = [&] {
            QList<Agent *> ws;
            for (Agent *w : app->agents()->agents())
                if (w->parentId() == lead->id() && w->role() == QLatin1String("goal-worker"))
                    ws << w;
            return ws;
        };
        QTRY_COMPARE_WITH_TIMEOUT(workers().size(), 2, 15000); // the first block starts after the lead's turn
        for (Agent *w : workers())
            QCOMPARE(w->permissionMode(), QStringLiteral("yolo")); // bypass, in Command Code's terms
        lead->setPermissionMode(QStringLiteral("acceptEdits"));
        for (Agent *w : workers())
            QCOMPARE(w->permissionMode(), QStringLiteral("accept-edits"));
        lead->setPermissionMode(QStringLiteral("plan")); // the lead re-planning doesn't stop the workers
        for (Agent *w : workers())
            QCOMPARE(w->permissionMode(), QStringLiteral("accept-edits"));
        app->goals()->stop(gid);
        app->removeAgent(lead->id());
    }

    void startTodoSkipsBlocksAndTheLimit()
    {
        // The lead plans, block 1's worker sticks (so block 2 stays closed and the parallel cap of 1 is full).
        setMode(path("claude.mode"), {QStringLiteral("ok"), QStringLiteral("hang")});
        const QString gid = app->goals()->startGoal({{QStringLiteral("objective"), QStringLiteral("Manual run")},
                                                     {QStringLiteral("engine"), QStringLiteral("claude")},
                                                     {QStringLiteral("cwd"), repo},
                                                     {QStringLiteral("parallel"), true},
                                                     {QStringLiteral("maxParallel"), 1}});
        Agent *lead = app->agentById(app->goals()->goal(gid).value(QStringLiteral("agentId")).toString());
        QVERIFY(lead);
        QString result;
        QVERIFY(app->goals()->handleTool(lead, QStringLiteral("goal_set_todos"),
                                         {{QStringLiteral("todos"), QVariantList{QVariantMap{{QStringLiteral("text"), QStringLiteral("first")}, {QStringLiteral("block"), 1}},
                                                                                 QVariantMap{{QStringLiteral("text"), QStringLiteral("second")}, {QStringLiteral("block"), 2}}}}},
                                         &result));
        auto todo = [&](int i) { return app->goals()->goal(gid).value(QStringLiteral("todos")).toList().value(i).toMap(); };
        const QString todoB = todo(1).value(QStringLiteral("id")).toString();
        QTRY_COMPARE_WITH_TIMEOUT(todo(0).value(QStringLiteral("status")).toString(), QStringLiteral("in_progress"), 15000);
        QCOMPARE(todo(1).value(QStringLiteral("status")).toString(), QStringLiteral("pending")); // blocked, and the cap is full

        // Start the blocked todo by hand: no block gate, no cap.
        QVERIFY2(app->goals()->startTodo(gid, todoB).isEmpty(), "startTodo refused");
        QCOMPARE(todo(1).value(QStringLiteral("status")).toString(), QStringLiteral("in_progress"));
        QTRY_VERIFY_WITH_TIMEOUT(!todo(1).value(QStringLiteral("agentId")).toString().isEmpty(), 10000);
        QTRY_COMPARE_WITH_TIMEOUT(count(path("claude.log"), QStringLiteral("msg [Goal todo 2 · block 2]")), 1, 10000);
        int workers = 0;
        for (Agent *a : app->agents()->agents())
            workers += a->role() == QLatin1String("goal-worker") && a->parentId() == lead->id();
        QCOMPARE(workers, 2); // one worker for block 1's todo, plus the one started by hand — not a third
        QCOMPARE(todo(0).value(QStringLiteral("status")).toString(), QStringLiteral("in_progress")); // block 1's todo goes on
        QVERIFY2(!app->goals()->startTodo(gid, todoB).isEmpty(), "startTodo while running"); // already running
        QVERIFY2(!app->goals()->startTodo(gid, QStringLiteral("nope")).isEmpty(), "unknown todo");
        QTRY_COMPARE_WITH_TIMEOUT(todo(1).value(QStringLiteral("status")).toString(), QStringLiteral("done"), 10000); // finishes, while block 1 is still stuck

        // A paused goal doesn't schedule anything by itself, but a start by hand still works.
        app->goals()->pause(gid);
        QVERIFY(app->goals()->handleTool(lead, QStringLiteral("goal_add_todos"),
                                         {{QStringLiteral("todos"), QVariantList{QVariantMap{{QStringLiteral("text"), QStringLiteral("third")}, {QStringLiteral("block"), 3}}}}},
                                         &result));
        QCOMPARE(app->goals()->startTodo(gid, todo(2).value(QStringLiteral("id")).toString()), QString());
        QTRY_COMPARE_WITH_TIMEOUT(todo(2).value(QStringLiteral("status")).toString(), QStringLiteral("done"), 10000);
        QCOMPARE(app->goals()->goal(gid).value(QStringLiteral("status")).toString(), QStringLiteral("paused")); // still not running by itself

        app->goals()->stop(gid);
        QList<Agent *> gone;
        for (Agent *a : app->agents()->agents())
            if (a == lead || (a->role() == QLatin1String("goal-worker") && a->parentId() == lead->id()))
                gone << a;
        for (Agent *a : std::as_const(gone))
            app->removeAgent(a->id());
    }

    void goalLeadCompactsBetweenBlocksWhenLarge()
    {
        setMode(path("claude.mode"), {});
        setMode(path("cmd.mode"), {});
        // Runs a two-block goal whose lead already holds `context` tokens; returns once block 2's worker has been started.
        auto runGoal = [&](const QString &name, qint64 context, int blockTwoRuns) {
            const QString gid = app->goals()->startGoal({{QStringLiteral("objective"), name},
                                                         {QStringLiteral("engine"), QStringLiteral("claude")},
                                                         {QStringLiteral("cwd"), repo},
                                                         {QStringLiteral("parallel"), true},
                                                         {QStringLiteral("maxParallel"), 1},
                                                         {QStringLiteral("workerEngine"), QStringLiteral("cmd")}});
            Agent *lead = app->agentById(app->goals()->goal(gid).value(QStringLiteral("agentId")).toString());
            QVERIFY(lead);
            lead->addUsage(0, 0, 0, context);
            QString result;
            QVERIFY(app->goals()->handleTool(lead, QStringLiteral("goal_set_todos"),
                                             {{QStringLiteral("todos"), QVariantList{QVariantMap{{QStringLiteral("text"), name + QStringLiteral(" one")}, {QStringLiteral("block"), 1}},
                                                                                     QVariantMap{{QStringLiteral("text"), name + QStringLiteral(" two")}, {QStringLiteral("block"), 2}}}}},
                                             &result));
            QTRY_COMPARE_WITH_TIMEOUT(count(path("cmd.log"), name + QStringLiteral(" two")), blockTwoRuns, 20000);
            QTest::qWait(1500); // the compaction (if any) is asked for right after the block starts
            app->goals()->stop(gid);
            QList<Agent *> gone;
            for (Agent *a : app->agents()->agents())
                if (a == lead || (a->role() == QLatin1String("goal-worker") && a->parentId() == lead->id()))
                    gone << a;
            for (Agent *a : std::as_const(gone))
                app->removeAgent(a->id());
        };
        runGoal(QStringLiteral("SmallLead"), 100000, 1);
        QCOMPARE(count(path("claude.log"), QStringLiteral("msg /compact")), 0); // under 150k: left alone
        runGoal(QStringLiteral("BigLead"), 200000, 1);
        QCOMPARE(count(path("claude.log"), QStringLiteral("msg /compact")), 1);
        // The later tests count messages in the shared logs.
        QFile::remove(path("claude.log"));
        QFile::remove(path("cmd.log"));
    }

    void goalLeadAndWorkersAreATeam()
    {
        // Block 1's worker finishes at once (and is parked); block 2's worker is mid-todo, waiting out an API outage.
        setMode(path("claude.mode"), {});
        setMode(path("cmd.mode"), {QStringLiteral("ok"), QStringLiteral("outage"), QStringLiteral("outage"), QStringLiteral("outage"),
                                   QStringLiteral("outage"), QStringLiteral("outage"), QStringLiteral("outage"), QStringLiteral("outage")});
        const QString gid = app->goals()->startGoal({{QStringLiteral("objective"), QStringLiteral("Team work")},
                                                     {QStringLiteral("engine"), QStringLiteral("claude")},
                                                     {QStringLiteral("cwd"), repo},
                                                     {QStringLiteral("parallel"), true},
                                                     {QStringLiteral("maxParallel"), 1},
                                                     {QStringLiteral("workerEngine"), QStringLiteral("cmd")}});
        Agent *lead = app->agentById(app->goals()->goal(gid).value(QStringLiteral("agentId")).toString());
        QVERIFY(lead);
        QString result;
        QVERIFY(app->goals()->handleTool(lead, QStringLiteral("goal_set_todos"),
                                         {{QStringLiteral("todos"), QVariantList{QVariantMap{{QStringLiteral("text"), QStringLiteral("first part")}, {QStringLiteral("block"), 1}},
                                                                                 QVariantMap{{QStringLiteral("text"), QStringLiteral("second part")}, {QStringLiteral("block"), 2}}}}},
                                         &result));
        auto todo = [&](int i) { return app->goals()->goal(gid).value(QStringLiteral("todos")).toList().value(i).toMap(); };
        QTRY_COMPARE_WITH_TIMEOUT(count(path("cmd.log"), QStringLiteral("[Goal todo 2 · block 2]")), 1, 20000);
        QTRY_COMPARE_WITH_TIMEOUT(todo(0).value(QStringLiteral("status")).toString(), QStringLiteral("done"), 5000);
        Agent *w1 = app->agentById(todo(0).value(QStringLiteral("agentId")).toString());
        Agent *w2 = app->agentById(todo(1).value(QStringLiteral("agentId")).toString());
        QVERIFY(w1 && w2);
        QTRY_COMPARE_WITH_TIMEOUT(w1->status(), QStringLiteral("stopped"), 5000); // parked: one todo per worker
        QCOMPARE(todo(1).value(QStringLiteral("status")).toString(), QStringLiteral("in_progress"));
        auto busItems = [](Agent *a, Agent *from, const QString &kind) {
            return int(std::count_if(a->transcript()->items().cbegin(), a->transcript()->items().cend(), [&](const TranscriptItem &it) {
                return it.kind == QLatin1String("bus") && it.meta.value(QStringLiteral("fromId")).toString() == from->id()
                    && it.meta.value(QStringLiteral("msgKind")).toString() == kind;
            }));
        };

        // The lead has the orchestrator's team tools (the goal starts its workers, so no spawning).
        HubClient leadConn(app->hubSocket());
        const QStringList leadTools = toolNames(leadConn.hello(lead, app->hub()->tokenFor(lead->id())));
        for (const char *t : {"goal_status", "send_message", "ask", "reply", "list_agents", "get_agent_output", "stop_agent"})
            QVERIFY2(leadTools.contains(QLatin1String(t)), t);
        for (const char *t : {"spawn_agent", "spawn_agents", "wait_for_agents"})
            QVERIFY2(!leadTools.contains(QLatin1String(t)), t);
        const QString team = leadConn.call(QStringLiteral("list_agents")).value(QStringLiteral("text")).toString();
        QVERIFY2(team.contains(w1->id()) && team.contains(w2->id()), qPrintable(team));
        QVERIFY(app->goals()->handleTool(lead, QStringLiteral("goal_status"), {}, &result));
        QVERIFY2(result.contains(QStringLiteral("worker id ") + w2->id()), qPrintable(result));

        // A worker messages its lead.
        HubClient workerConn(app->hubSocket());
        const QStringList workerTools = toolNames(workerConn.hello(w2, app->hub()->tokenFor(w2->id())));
        for (const char *t : {"send_message", "ask", "reply", "list_agents"})
            QVERIFY2(workerTools.contains(QLatin1String(t)), t);
        for (const char *t : {"stop_agent", "get_agent_output", "goal_status", "spawn_agent"})
            QVERIFY2(!workerTools.contains(QLatin1String(t)), t);
        QJsonObject r = workerConn.call(QStringLiteral("send_message"), {{QStringLiteral("to"), QStringLiteral("lead")},
                                                                        {QStringLiteral("message"), QStringLiteral("Blocked on the schema")}});
        QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(r.value(QStringLiteral("text")).toString()));
        QCOMPARE(busItems(lead, w2, QStringLiteral("message")), 1);
        QTRY_COMPARE_WITH_TIMEOUT(count(path("claude.log"), QStringLiteral("Blocked on the schema")), 1, 10000); // pushed into the lead's session

        // The lead stops a worker mid-todo: the todo fails (the lead retries or drops it), and messages to it wait.
        r = leadConn.call(QStringLiteral("stop_agent"), {{QStringLiteral("agent_id"), w2->id()}});
        QVERIFY2(r.value(QStringLiteral("ok")).toBool() && r.value(QStringLiteral("text")).toString().contains(QStringLiteral("marked failed")),
                 qPrintable(r.value(QStringLiteral("text")).toString()));
        QCOMPARE(todo(1).value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
        QVERIFY(todo(1).value(QStringLiteral("report")).toString().contains(QStringLiteral("Stopped by the lead")));
        QTRY_COMPARE_WITH_TIMEOUT(w2->status(), QStringLiteral("stopped"), 5000);
        r = leadConn.call(QStringLiteral("send_message"), {{QStringLiteral("to"), w2->id()}, {QStringLiteral("message"), QStringLiteral("Carry on")}});
        QVERIFY2(r.value(QStringLiteral("text")).toString().contains(QStringLiteral("waits until it is resumed")), qPrintable(r.value(QStringLiteral("text")).toString()));
        QCOMPARE(w2->status(), QStringLiteral("stopped"));

        // A worker that finished its todo wakes up when the lead messages it; its answer goes to the lead, then it is parked again.
        setMode(path("cmd.mode"), {});
        r = leadConn.call(QStringLiteral("send_message"), {{QStringLiteral("to"), w1->id()}, {QStringLiteral("message"), QStringLiteral("Which file did you change?")}});
        QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(r.value(QStringLiteral("text")).toString()));
        QTRY_COMPARE_WITH_TIMEOUT(count(path("cmd.log"), QStringLiteral("Which file did you change?")), 1, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(busItems(lead, w1, QStringLiteral("event")), 1, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(w1->status(), QStringLiteral("stopped"), 5000);
        QCOMPARE(todo(0).value(QStringLiteral("status")).toString(), QStringLiteral("done"));

        app->goals()->stop(gid);
        for (Agent *a : {w1, w2, lead})
            app->removeAgent(a->id());
    }
};

QTEST_MAIN(TestRobust)
#include "tst_robust.moc"
