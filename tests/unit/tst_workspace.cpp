// Workspace: async git worktree/branch operations, atomic saves of experts/products, screenshot intake.
#include "AppController.h"
#include "Workspace.h"
#include "testenv.h"

#include <QImage>
#include <QSignalSpy>
#include <QtTest>

#include <optional>

using TestEnv::git;

// Start an async call and spin the event loop until its callback has delivered a result.
template<typename T, typename Start>
static T await(Start start)
{
    std::optional<T> result;
    start([&result](const T &r) { result = r; });
    QElapsedTimer t;
    t.start();
    while (!result && t.elapsed() < 60000)
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 20);
    return result.value_or(T());
}

static void commitFile(const QString &dir, const QString &file, const QByteArray &content)
{
    QFile f(dir + QLatin1Char('/') + file);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(content);
    f.close();
    git(dir, {QStringLiteral("add"), file});
    git(dir, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), file});
}

class TestWorkspace : public QObject
{
    Q_OBJECT
    AppController *app = nullptr;
    Workspace *ws = nullptr;

    QVariantMap newWorktree(const QString &repo, const QString &name)
    {
        return await<QVariantMap>([&](auto cb) { ws->createWorktree(repo, name, cb); });
    }
    QVariantMap branch(const QString &repo, const QString &name)
    {
        for (const QVariant &v : ws->branches(repo))
            if (v.toMap().value(QStringLiteral("branch")).toString() == name)
                return v.toMap();
        return {};
    }

private slots:
    void initTestCase()
    {
        TestEnv::isolateApp();
        app = AppController::instance();
        ws = app->workspace();
        QVERIFY(ws);
    }

    void createWorktreeAndAheadBehind()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("ab"));
        const QVariantMap wt = newWorktree(repo, QStringLiteral("Feature One"));
        QVERIFY2(wt.value(QStringLiteral("ok")).toBool(), qPrintable(wt.value(QStringLiteral("error")).toString()));
        const QString branchName = wt.value(QStringLiteral("branch")).toString();
        QVERIFY(branchName.startsWith(QStringLiteral("orch/feature-one-")));
        QVERIFY(QFileInfo(wt.value(QStringLiteral("path")).toString()).isDir());

        commitFile(wt.value(QStringLiteral("path")).toString(), QStringLiteral("a.txt"), "a\n");
        commitFile(repo, QStringLiteral("m.txt"), "m\n");
        const QVariantMap b = branch(repo, branchName);
        QCOMPARE(b.value(QStringLiteral("ahead")).toInt(), 1);
        QCOMPARE(b.value(QStringLiteral("behind")).toInt(), 1);
        QCOMPARE(b.value(QStringLiteral("merged")).toBool(), false);
        QCOMPARE(b.value(QStringLiteral("subject")).toString(), QStringLiteral("a.txt"));
        QCOMPARE(QFileInfo(b.value(QStringLiteral("worktreePath")).toString()).canonicalFilePath(),
                 QFileInfo(wt.value(QStringLiteral("worktree")).toString()).canonicalFilePath());

        // The async refresh reports the same.
        QSignalSpy ready(ws, &Workspace::branchesReady);
        ws->refreshBranches(repo);
        QVERIFY(ready.wait(30000));
        QCOMPARE(ready.first().at(1).toList().size(), 1);
    }

    void isolatedAgentStartsAfterGit()
    {
        // createAgent with isolation returns at once: branch, worktree and project are known before git runs.
        const QString repo = TestEnv::makeRepo(QStringLiteral("iso"));
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("cmd")}, {QStringLiteral("cwd"), repo},
                                     {QStringLiteral("name"), QStringLiteral("iso")}, {QStringLiteral("isolation"), QStringLiteral("worktree")}});
        QVERIFY(a);
        QVERIFY(a->worktreeBranch().startsWith(QStringLiteral("orch/iso-")));
        QCOMPARE(a->projectPath(), repo);
        QCOMPARE(a->status(), QStringLiteral("starting"));
        // Started once the worktree exists (idle, or an error if Command Code isn't installed here).
        QTRY_VERIFY_WITH_TIMEOUT(a->status() != QLatin1String("starting"), 30000);
        QVERIFY(QFileInfo(a->cwd()).isDir());
        QVERIFY(!branch(repo, a->worktreeBranch()).isEmpty());
        app->removeAgent(a->id());
    }

    void createWorktreeOutsideGit()
    {
        const QString plain = TestEnv::root() + QStringLiteral("/plain");
        QDir().mkpath(plain);
        const QVariantMap wt = newWorktree(plain, QStringLiteral("x"));
        QVERIFY(!wt.value(QStringLiteral("ok")).toBool());
        QVERIFY(wt.value(QStringLiteral("error")).toString().contains(QStringLiteral("not inside a git repository")));
    }

    void mergeCleansUp()
    {
        app->setSetting(QStringLiteral("worktrees/autoCleanup"), true);
        const QString repo = TestEnv::makeRepo(QStringLiteral("merge"));
        const QVariantMap wt = newWorktree(repo, QStringLiteral("m"));
        commitFile(wt.value(QStringLiteral("path")).toString(), QStringLiteral("feature.txt"), "f\n");
        bool cleaned = false;
        const QString err = await<QString>([&](auto cb) {
            ws->mergeBranch(repo, wt.value(QStringLiteral("branch")).toString(), [cb, &cleaned](const QString &e, bool c) {
                cleaned = c;
                cb(e);
            });
        });
        QCOMPARE(err, QString());
        QVERIFY(cleaned);
        QVERIFY(QFileInfo::exists(repo + QStringLiteral("/feature.txt")));
        QVERIFY(!QFileInfo::exists(wt.value(QStringLiteral("worktree")).toString()));
        QVERIFY(ws->branches(repo).isEmpty());
    }

    void mergeConflictIsAborted()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("conflict"));
        commitFile(repo, QStringLiteral("c.txt"), "base\n");
        const QVariantMap wt = newWorktree(repo, QStringLiteral("c"));
        commitFile(wt.value(QStringLiteral("path")).toString(), QStringLiteral("c.txt"), "theirs\n");
        commitFile(repo, QStringLiteral("c.txt"), "ours\n");
        const QString err = await<QString>([&](auto cb) {
            ws->mergeBranch(repo, wt.value(QStringLiteral("branch")).toString(), [cb](const QString &e, bool) { cb(e); });
        });
        QVERIFY(!err.isEmpty());
        QVERIFY(!QFileInfo::exists(repo + QStringLiteral("/.git/MERGE_HEAD")));
        QCOMPARE(git(repo, {QStringLiteral("status"), QStringLiteral("--porcelain")}), QString());
        // The branch and its worktree are kept for the user to resolve.
        QVERIFY(!branch(repo, wt.value(QStringLiteral("branch")).toString()).isEmpty());
    }

    void onlyAgentBranches()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("guard"));
        QVERIFY(!await<QString>([&](auto cb) { ws->deleteBranch(repo, QStringLiteral("main"), true, cb); }).isEmpty());
        QVERIFY(!await<QString>([&](auto cb) {
                     ws->mergeBranch(repo, QStringLiteral("main"), [cb](const QString &e, bool) { cb(e); });
                 }).isEmpty());
    }

    void deleteUnmergedNeedsForce()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("delete"));
        const QVariantMap wt = newWorktree(repo, QStringLiteral("d"));
        const QString name = wt.value(QStringLiteral("branch")).toString();
        commitFile(wt.value(QStringLiteral("path")).toString(), QStringLiteral("d.txt"), "d\n");
        // Without force the worktree goes but `git branch -d` refuses the unmerged branch.
        QVERIFY(!await<QString>([&](auto cb) { ws->deleteBranch(repo, name, false, cb); }).isEmpty());
        QVERIFY(!branch(repo, name).isEmpty());
        QCOMPARE(await<QString>([&](auto cb) { ws->deleteBranch(repo, name, true, cb); }), QString());
        QVERIFY(branch(repo, name).isEmpty());
    }

    void removeMissingWorktreePrunes()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("prune"));
        const QVariantMap wt = newWorktree(repo, QStringLiteral("p"));
        const QString path = wt.value(QStringLiteral("worktree")).toString();
        QVERIFY(QDir(path).removeRecursively()); // deleted behind git's back
        QCOMPARE(await<QString>([&](auto cb) { ws->removeWorktree(path, false, cb); }), QString());
        QVERIFY(!git(repo, {QStringLiteral("worktree"), QStringLiteral("list")}).contains(path));
    }

    void cleanupMergedRemovesOnlyMerged()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("cleanup"));
        const QVariantMap merged = newWorktree(repo, QStringLiteral("merged"));
        const QVariantMap open = newWorktree(repo, QStringLiteral("open"));
        commitFile(open.value(QStringLiteral("path")).toString(), QStringLiteral("o.txt"), "o\n");
        const QVariantMap r = await<QVariantMap>([&](auto cb) { ws->cleanupMerged(repo, cb); });
        QCOMPARE(r.value(QStringLiteral("removed")).toStringList(), QStringList{merged.value(QStringLiteral("branch")).toString()});
        QVERIFY(!branch(repo, open.value(QStringLiteral("branch")).toString()).isEmpty());
    }

    void expertSkillsSurviveAndDedupe()
    {
        const QString longName = QStringLiteral("A very long skill name that gets truncated by slug ");
        const QVariantList skills{QVariantMap{{QStringLiteral("name"), longName + QStringLiteral("one")}, {QStringLiteral("body"), QStringLiteral("first")}},
                                  QVariantMap{{QStringLiteral("name"), longName + QStringLiteral("two")}, {QStringLiteral("body"), QStringLiteral("second")}}};
        const QString id = ws->saveExpert({{QStringLiteral("name"), QStringLiteral("Tester")}, {QStringLiteral("prompt"), QStringLiteral("Be thorough.")},
                                           {QStringLiteral("skills"), skills}});
        QVERIFY(!id.isEmpty());
        const QVariantMap e = ws->expert(id);
        QCOMPARE(e.value(QStringLiteral("skills")).toStringList().size(), 2); // no collision after truncation
        QCOMPARE(e.value(QStringLiteral("prompt")).toString(), QStringLiteral("Be thorough."));

        // Saving without "skills" keeps them; saving with a new list replaces them.
        QCOMPARE(ws->saveExpert({{QStringLiteral("id"), id}, {QStringLiteral("name"), QStringLiteral("Tester")}}), id);
        QCOMPARE(ws->expert(id).value(QStringLiteral("skills")).toStringList().size(), 2);
        ws->saveExpert({{QStringLiteral("id"), id}, {QStringLiteral("name"), QStringLiteral("Tester")},
                        {QStringLiteral("skills"), QVariantList{QVariantMap{{QStringLiteral("name"), QStringLiteral("solo")}, {QStringLiteral("body"), QStringLiteral("x")}}}}});
        QCOMPARE(ws->expert(id).value(QStringLiteral("skills")).toStringList(), QStringList{QStringLiteral("solo")});
        QVERIFY(!QFileInfo::exists(ws->expertDir(id) + QStringLiteral("/.skills-new")));
        QVERIFY(!QFileInfo::exists(ws->expertDir(id) + QStringLiteral("/.skills-old")));
        ws->deleteExpert(id);
    }

    void expertHasNoEngineOrModel()
    {
        // An expert is a preprompt + skills: it works with any engine and model, so none of that is stored.
        const QString id = ws->saveExpert({{QStringLiteral("name"), QStringLiteral("Anywhere")}, {QStringLiteral("engine"), QStringLiteral("cmd")},
                                           {QStringLiteral("tier"), QStringLiteral("great")}, {QStringLiteral("model"), QStringLiteral("claude-opus-5-5")},
                                           {QStringLiteral("effort"), QStringLiteral("high")}, {QStringLiteral("permissionMode"), QStringLiteral("plan")},
                                           {QStringLiteral("isolation"), QStringLiteral("worktree")}});
        QVERIFY(!id.isEmpty());
        QVariantMap e = ws->expert(id);
        for (const char *k : {"engine", "tier", "model", "effort", "permissionMode"})
            QVERIFY2(!e.contains(QLatin1String(k)), k);
        QCOMPARE(e.value(QStringLiteral("isolation")).toString(), QStringLiteral("worktree"));

        // An expert saved by an older version still loads, without the engine and model settings.
        const QString legacy = QStringLiteral("legacy-expert");
        QVERIFY(QDir().mkpath(ws->expertDir(legacy)));
        QFile f(ws->expertDir(legacy) + QStringLiteral("/expert.json"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"name":"Legacy","engine":"cmd","model":"haiku","tier":"ok","permissionMode":"plan","effort":"low"})");
        f.close();
        const QString other = ws->saveExpert({{QStringLiteral("name"), QStringLiteral("Another")}}); // reloads the experts
        e = ws->expert(legacy);
        QCOMPARE(e.value(QStringLiteral("name")).toString(), QStringLiteral("Legacy"));
        for (const char *k : {"engine", "tier", "model", "effort", "permissionMode"})
            QVERIFY2(!e.contains(QLatin1String(k)), k);
        ws->deleteExpert(id);
        ws->deleteExpert(legacy);
        ws->deleteExpert(other);
    }

    void expertRunsOnTheEngineAndModelItIsGiven()
    {
        const QString id = ws->saveExpert({{QStringLiteral("name"), QStringLiteral("Any runner")}, {QStringLiteral("prompt"), QStringLiteral("Be brief.")}});
        const QString repo = TestEnv::makeRepo(QStringLiteral("expert-any"));
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("cmd")}, {QStringLiteral("model"), QStringLiteral("some/model")},
                                     {QStringLiteral("cwd"), repo}, {QStringLiteral("expertId"), id}});
        QVERIFY(a);
        QCOMPARE(a->engine(), QStringLiteral("cmd"));
        QCOMPARE(a->model(), QStringLiteral("some/model"));
        QCOMPARE(a->name(), QStringLiteral("Any runner"));
        ws->deleteExpert(id);
    }

    void expertAndProjectKeepTheirCapabilities()
    {
        const QVariantMap caps{{QStringLiteral("mcp"), QStringList{QStringLiteral("graft")}}, {QStringLiteral("skills"), QStringList{QStringLiteral("*")}}};
        const QString id = ws->saveExpert({{QStringLiteral("name"), QStringLiteral("Scoped")}, {QStringLiteral("capabilities"), caps}});
        QVERIFY(!id.isEmpty());
        QCOMPARE(ws->expert(id).value(QStringLiteral("capabilities")).toMap().value(QStringLiteral("mcp")).toStringList(), QStringList{QStringLiteral("graft")});
        // A save that doesn't mention them (the AI builder) keeps the choice; an empty map clears it.
        QCOMPARE(ws->saveExpert({{QStringLiteral("id"), id}, {QStringLiteral("name"), QStringLiteral("Scoped")}}), id);
        QVERIFY(ws->expert(id).value(QStringLiteral("capabilities")).toMap().contains(QStringLiteral("mcp")));
        ws->saveExpert({{QStringLiteral("id"), id}, {QStringLiteral("name"), QStringLiteral("Scoped")}, {QStringLiteral("capabilities"), QVariantMap()}});
        QVERIFY(ws->expert(id).value(QStringLiteral("capabilities")).toMap().isEmpty());
        ws->deleteExpert(id);

        // Project defaults carry them next to engine / model, and can hold them alone.
        const QString repo = TestEnv::makeRepo(QStringLiteral("caps"));
        ws->setProjectDefaults(repo, {{QStringLiteral("capabilities"), caps}});
        const QVariantMap d = ws->projectDefaults(repo);
        QVERIFY(!d.contains(QStringLiteral("engine")));
        QCOMPARE(d.value(QStringLiteral("capabilities")).toMap().value(QStringLiteral("skills")).toStringList(), QStringList{QStringLiteral("*")});
        ws->setProjectDefaults(repo, {});
        QVERIFY(ws->projectDefaults(repo).isEmpty());
    }

    void corruptProductsAreKept()
    {
        QVERIFY(!ws->saveProduct({{QStringLiteral("name"), QStringLiteral("P")}}).isEmpty());
        QStringList files;
        QDirIterator it(TestEnv::root() + QStringLiteral("/data"), {QStringLiteral("products.json")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext())
            files << it.next();
        QCOMPARE(files.size(), 1);
        QFile f(files.first());
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("[{\"id\": \"broken\""); // as if a write had been cut off
        f.close();

        // Loading (here: a second Workspace, as at start-up) keeps a copy aside and tells the user.
        QSignalSpy notes(app, &AppController::notify);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("is not valid JSON")));
        auto *fresh = new Workspace(app);
        QVERIFY(fresh->products().isEmpty());
        delete fresh;
        QCOMPARE(notes.size(), 1);
        const QStringList backups = QDir(QFileInfo(files.first()).path()).entryList({QStringLiteral("products.json.corrupt-*")}, QDir::Files);
        QCOMPARE(backups.size(), 1);
    }

    void screenshotIntake()
    {
        Agent::Options o;
        o.engine = QStringLiteral("cmd");
        o.role = QStringLiteral("standalone");
        o.cwd = TestEnv::makeRepo(QStringLiteral("shots"));
        Agent *a = app->spawn(o, /*start=*/false);
        QVERIFY(a);
        QImage img(8, 8, QImage::Format_RGB32);
        img.fill(Qt::red);
        const QString inside = o.cwd + QStringLiteral("/shot.png");
        QVERIFY(img.save(inside));
        // Temp files are allowed (agents often write captures there), so use a separate temp dir.
        const QByteArray oldTmp = qgetenv("TMPDIR");
        qputenv("TMPDIR", QFile::encodeName(TestEnv::root() + QStringLiteral("/tmp")));
        QDir().mkpath(QDir::tempPath());
        const QString outsideDir = TestEnv::root() + QStringLiteral("/elsewhere");
        QDir().mkpath(outsideDir);
        const QString outside = outsideDir + QStringLiteral("/secret.png");
        QVERIFY(img.save(outside));
        const QString fake = o.cwd + QStringLiteral("/notes.png");
        QFile ff(fake);
        QVERIFY(ff.open(QIODevice::WriteOnly));
        ff.write("not an image");
        ff.close();

        QString err;
        const QString stored = ws->addScreenshot(o.cwd, inside, QStringLiteral("cap"), a->id(), a->name(), &err);
        QVERIFY2(!stored.isEmpty(), qPrintable(err));
        // Same caption within the same second: a second file, not a failed copy.
        const QString again = ws->addScreenshot(o.cwd, inside, QStringLiteral("cap"), a->id(), a->name(), &err);
        QVERIFY2(!again.isEmpty() && again != stored, qPrintable(err));
        QVERIFY(ws->addScreenshot(o.cwd, outside, QStringLiteral("x"), a->id(), a->name(), &err).isEmpty());
        QVERIFY(err.contains(QStringLiteral("outside your working directory")));
        QVERIFY(ws->addScreenshot(o.cwd, fake, QStringLiteral("x"), a->id(), a->name(), &err).isEmpty());
        QVERIFY(err.contains(QStringLiteral("Not an image")));
        qputenv("TMPDIR", oldTmp);
    }
};

QTEST_MAIN(TestWorkspace)
#include "tst_workspace.moc"
