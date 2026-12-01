// The code index of a basebox box's project (Boxes, BoxFs): the box's own git lists its files (run through basebox:
// basebox_stub.py), nothing a link of the box's leads to outside its folder is read into the index or any answer, a boxed
// agent's paths can't `..` out of its box, a FIFO hangs nothing, and a host project is indexed as before.
#include "Agent.h"
#include "AppController.h"
#include "Boxes.h"
#include "CodeIndex.h"
#include "testenv.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QtTest>

#include <memory>
#include <sys/stat.h>

static void writeFile(const QString &path, const QByteArray &text)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(text);
}

static QByteArray readFile(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

static bool waitFor(const std::function<bool()> &cond, int ms = 30000)
{
    QElapsedTimer t;
    t.start();
    while (!cond() && t.elapsed() < ms)
        QTest::qWait(20);
    return cond();
}

class TestBoxIndex : public QObject
{
    Q_OBJECT
    AppController *app = nullptr;
    QString repo, secretRepo, secret, hostRepo, state, prompts;

    QList<QStringList> runs() const
    {
        QList<QStringList> out;
        for (const QByteArray &l : readFile(state + QStringLiteral(".runs")).split('\n'))
            if (!l.trimmed().isEmpty()) {
                QStringList argv;
                for (const QJsonValue &v : QJsonDocument::fromJson(l).array())
                    argv << v.toString();
                out << argv;
            }
        return out;
    }
    // `git ls-files` ran sealed in box `id` with `cwd` (as the box sees it).
    bool gitRanInBox(const QString &id, const QString &cwd) const
    {
        for (const QStringList &r : runs()) {
            const qsizetype c = r.indexOf(QStringLiteral("--cwd")), dash = r.indexOf(QStringLiteral("--"));
            if (r.mid(0, 5) == QStringList{QStringLiteral("project"), QStringLiteral("run"), id, QStringLiteral("--net"), QStringLiteral("none")}
                && c > 0 && r.value(c + 1) == cwd && dash > 0 && r.mid(dash + 1, 2) == QStringList{QStringLiteral("git"), QStringLiteral("ls-files")})
                return true;
        }
        return false;
    }
    Agent *agentIn(const QString &cwd)
    {
        Agent::Options o;
        o.engine = QStringLiteral("claude");
        o.role = QStringLiteral("standalone");
        o.cwd = cwd;
        o.permissionMode = QStringLiteral("default");
        return app->spawn(o, /*start=*/false);
    }
    struct Answer {
        bool done = false, ok = false;
        QString text;
    };
    // A code tool called by `a`, as the hub does it.
    Answer call(Agent *a, const QString &tool, const QJsonObject &args)
    {
        auto r = std::make_shared<Answer>();
        app->codeIndex()->callTool(a, tool, args, [r](bool ok, const QString &text) {
            r->done = true;
            r->ok = ok;
            r->text = text;
        });
        waitFor([r] { return r->done; });
        return *r;
    }
    QStringList indexed(const QString &project)
    {
        QVariantMap g;
        waitFor([&] { g = app->codeIndex()->graph(project); return g.value(QStringLiteral("indexed")).toBool() && !g.value(QStringLiteral("layingOut")).toBool(); });
        QStringList paths;
        for (const QVariant &n : g.value(QStringLiteral("nodes")).toList())
            paths << n.toMap().value(QStringLiteral("path")).toString();
        return paths;
    }

private slots:
    void initTestCase()
    {
        // The box's git (the stub runs it with BASEBOX_PROJECT set) also lists paths outside the tree, as a box's git may.
        const QString realGit = QStandardPaths::findExecutable(QStringLiteral("git"));
        QVERIFY(!realGit.isEmpty());
        const QString bin = TestEnv::root() + QStringLiteral("/bin");
        secretRepo = TestEnv::root() + QStringLiteral("/repos/hostsecret");
        secret = secretRepo + QStringLiteral("/hostsecret.cpp");
        writeFile(bin + QStringLiteral("/git"),
                  "#!/bin/sh\nif [ -n \"$BASEBOX_PROJECT\" ] && [ \"$1\" = ls-files ]; then\n  '" + QFile::encodeName(realGit)
                      + "' \"$@\" || exit $?\n  printf '%s\\0%s\\0' '../hostsecret/hostsecret.cpp' '" + QFile::encodeName(secret)
                      + "'\n  exit 0\nfi\nexec '" + QFile::encodeName(realGit) + "' \"$@\"\n");
        QFile(bin + QStringLiteral("/git")).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PATH", QFile::encodeName(bin) + ':' + qgetenv("PATH"));

        // The host's: a repository outside every box, with a file the box must never see.
        QCOMPARE(TestEnv::makeRepo(QStringLiteral("hostsecret")), secretRepo);
        writeFile(secret, "int hostSecretToken()\n{\n    return 42;\n}\n");
        TestEnv::git(secretRepo, {QStringLiteral("add"), QStringLiteral(".")});
        TestEnv::git(secretRepo, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("secret")});

        // The box's project: code, links to the host's file and repository, a tracked file that became a FIFO, and a
        // tree whose git doesn't work (a .git naming nothing: it is walked instead) with the same traps.
        repo = TestEnv::makeRepo(QStringLiteral("boxed"));
        writeFile(repo + QStringLiteral("/src/main.cpp"), "int boxedEntryPoint()\n{\n    return 1;\n}\n");
        writeFile(repo + QStringLiteral("/pipe.cpp"), "int pipeFunction()\n{\n    return 2;\n}\n");
        QVERIFY(QFile::link(secret, repo + QStringLiteral("/leak.cpp")));
        QVERIFY(QFile::link(secretRepo, repo + QStringLiteral("/linked")));
        TestEnv::git(repo, {QStringLiteral("add"), QStringLiteral(".")});
        TestEnv::git(repo, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("box")});
        QVERIFY(QFile::remove(repo + QStringLiteral("/pipe.cpp")));
        QCOMPARE(::mkfifo(QFile::encodeName(repo + QStringLiteral("/pipe.cpp")).constData(), 0600), 0);
        const QString walk = repo + QStringLiteral("/walk");
        writeFile(walk + QStringLiteral("/.git"), "gitdir: /nonexistent\n");
        writeFile(walk + QStringLiteral("/walked.cpp"), "int walkedFunction()\n{\n    return 3;\n}\n");
        QVERIFY(QFile::link(secret, walk + QStringLiteral("/leak2.cpp")));
        QVERIFY(QFile::link(secretRepo, walk + QStringLiteral("/linkdir")));
        QCOMPARE(::mkfifo(QFile::encodeName(walk + QStringLiteral("/fifo.cpp")).constData(), 0600), 0);

        // A host project (no box).
        hostRepo = TestEnv::makeRepo(QStringLiteral("hostproj"));
        writeFile(hostRepo + QStringLiteral("/lib.cpp"), "int hostLibraryCall()\n{\n    return 7;\n}\n");
        TestEnv::git(hostRepo, {QStringLiteral("add"), QStringLiteral(".")});
        TestEnv::git(hostRepo, {QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("lib")});

        state = TestEnv::root() + QStringLiteral("/basebox-state.json");
        writeFile(state, QJsonDocument(QJsonObject{{QStringLiteral("boxes"), QJsonObject{{QStringLiteral("shop"), QJsonObject{{QStringLiteral("files"), repo}}}}}})
                             .toJson());
        qputenv("ORCH_BASEBOX", ORCH_UNIT_DIR "/basebox_stub.py");
        qputenv("BASEBOX_STUB_STATE", QFile::encodeName(state));
        TestEnv::isolateApp();
        // The cheap model: writes down every prompt it gets.
        prompts = TestEnv::root() + QStringLiteral("/prompts.log");
        const QString stub = TestEnv::root() + QStringLiteral("/cheap.py");
        writeFile(stub, "#!/usr/bin/env python3\nimport json, sys\np = sys.stdin.read()\nopen('" + QFile::encodeName(prompts)
                            + "', 'a').write(p + '\\n')\nprint(json.dumps({'type': 'result', 'subtype': 'success', 'is_error': False, "
                              "'result': 'ANSWER (stub)', 'total_cost_usd': 0, 'usage': {'input_tokens': 1, 'output_tokens': 1}}))\n");
        QFile(stub).setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("ORCH_CHEAP_MODEL_PROGRAM", QFile::encodeName(stub));
        app = AppController::instance();
        app->setSetting(QStringLiteral("codeIndex/engine"), QStringLiteral("claude"));
        app->setSetting(QStringLiteral("codeIndex/model"), QStringLiteral("haiku"));
        QVERIFY(app->boxes()->enabled());
        QCOMPARE(Boxes::boxForPath(repo), QStringLiteral("shop"));
    }

    void boxGitListsTheTree()
    {
        bool ok = false;
        const QString out = app->codeIndex()->runToolSync(repo, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("boxedEntryPoint")}}, &ok);
        QVERIFY2(ok && out.contains(QStringLiteral("src/main.cpp")), qPrintable(out));
        // `basebox project run shop --net none --cwd <repo> ... -- git ls-files ...`: the box's git, never the host's.
        QVERIFY(gitRanInBox(QStringLiteral("shop"), repo));
        const QStringList files = indexed(repo);
        QVERIFY2(files.contains(QStringLiteral("src/main.cpp")), qPrintable(files.join(QLatin1Char(' '))));
        QVERIFY2(files.contains(QStringLiteral("walk/walked.cpp")), qPrintable(files.join(QLatin1Char(' '))));
    }

    void linksOutOfTheBoxAreNeverRead()
    {
        // Not through the link, the link to the host's repository, nor the box's git naming the file (`..`, absolute).
        const QStringList files = indexed(repo);
        for (const QString &f : files)
            QVERIFY2(!f.contains(QStringLiteral("hostsecret")) && !f.contains(QStringLiteral("leak")) && !f.startsWith(QStringLiteral("linked")),
                     qPrintable(f));
        bool ok = false;
        const QString search = app->codeIndex()->runToolSync(repo, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("hostSecretToken")}}, &ok);
        QVERIFY2(!search.contains(QStringLiteral("hostSecretToken()")) && !search.contains(QStringLiteral("return 42")), qPrintable(search));

        // A boxed agent asking for the link: refused, nothing of the host's file in the answer or in the model's prompt.
        Agent *a = agentIn(repo);
        QCOMPARE(a->box(), QStringLiteral("shop"));
        for (const QString &p : {QStringLiteral("leak.cpp"), repo + QStringLiteral("/leak.cpp"), QStringLiteral("linked/hostsecret.cpp")}) {
            const Answer outline = call(a, QStringLiteral("file_outline"), {{QStringLiteral("path"), p}});
            QVERIFY2(outline.done && !outline.ok && !outline.text.contains(QStringLiteral("hostSecretToken")), qPrintable(outline.text));
        }
        const Answer refused = call(a, QStringLiteral("ask_files"), {{QStringLiteral("paths"), QJsonArray{QStringLiteral("leak.cpp")}},
                                                                     {QStringLiteral("question"), QStringLiteral("What does it return?")}});
        QVERIFY2(refused.done && !refused.ok && refused.text.contains(QStringLiteral("leak.cpp: not a file")), qPrintable(refused.text));
        const Answer mixed = call(a, QStringLiteral("ask_files"),
                                  {{QStringLiteral("paths"), QJsonArray{QStringLiteral("src/main.cpp"), QStringLiteral("linked/hostsecret.cpp"), QStringLiteral("walk/leak2.cpp")}},
                                   {QStringLiteral("question"), QStringLiteral("What do they return?")}});
        QVERIFY2(mixed.ok && mixed.text.contains(QStringLiteral("ANSWER (stub)")), qPrintable(mixed.text));
        QVERIFY2(mixed.text.contains(QStringLiteral("hostsecret.cpp: not a file")) && mixed.text.contains(QStringLiteral("leak2.cpp: not a file")),
                 qPrintable(mixed.text));
        // Summaries of the link (as if queued from the page): no call reads it.
        app->codeIndex()->summarizeFile(repo, QStringLiteral("leak.cpp"));
        QVERIFY(waitFor([this] { return !app->codeIndex()->busy(); }));
        const QByteArray sent = readFile(prompts);
        QVERIFY2(sent.contains("boxedEntryPoint"), sent.constData());
        QVERIFY2(!sent.contains("hostSecretToken"), sent.constData());
        app->removeAgent(a->id());
    }

    void dotDotOutOfTheBoxIsRefused()
    {
        Agent *a = agentIn(repo + QStringLiteral("/src"));
        QCOMPARE(a->box(), QStringLiteral("shop"));
        const QJsonObject question{{QStringLiteral("question"), QStringLiteral("x")}};
        for (const QString &p : {QStringLiteral("../../hostsecret/hostsecret.cpp"), QStringLiteral("../walk/../../hostsecret/hostsecret.cpp"),
                                 repo + QStringLiteral("/../hostsecret/hostsecret.cpp"), secret}) {
            const Answer outline = call(a, QStringLiteral("file_outline"), {{QStringLiteral("path"), p}});
            QVERIFY2(outline.done && !outline.ok && outline.text.contains(QStringLiteral("outside your box")), qPrintable(p + QStringLiteral(": ") + outline.text));
            QJsonObject args = question;
            args.insert(QStringLiteral("paths"), QJsonArray{p});
            const Answer ask = call(a, QStringLiteral("ask_files"), args);
            QVERIFY2(ask.done && !ask.ok && ask.text.contains(QStringLiteral("outside your box")), qPrintable(p + QStringLiteral(": ") + ask.text));
            const Answer map = call(a, QStringLiteral("code_map"), {{QStringLiteral("path"), p}});
            QVERIFY2(map.done && !map.ok && map.text.contains(QStringLiteral("outside your box")), qPrintable(p + QStringLiteral(": ") + map.text));
        }
        QVERIFY(!readFile(prompts).contains("hostSecretToken"));
        // `..` that stays in the box is a path like any other.
        const Answer inside = call(a, QStringLiteral("file_outline"), {{QStringLiteral("path"), QStringLiteral("../src/main.cpp")}});
        QVERIFY2(inside.ok && inside.text.contains(QStringLiteral("boxedEntryPoint")), qPrintable(inside.text));
        const Answer rootRelative = call(a, QStringLiteral("file_outline"), {{QStringLiteral("path"), QStringLiteral("src/main.cpp")}});
        QVERIFY2(rootRelative.ok, qPrintable(rootRelative.text));
        app->removeAgent(a->id());
    }

    void fifosHangNothing()
    {
        // pipe.cpp is tracked, so the box's git lists it, but it is a FIFO now: left out, not waited on.
        QVERIFY(!indexed(repo).contains(QStringLiteral("pipe.cpp")));
        Agent *a = agentIn(repo);
        const Answer ask = call(a, QStringLiteral("ask_files"), {{QStringLiteral("paths"), QJsonArray{QStringLiteral("pipe.cpp")}},
                                                                 {QStringLiteral("question"), QStringLiteral("x")}});
        QVERIFY2(ask.done && !ask.ok && ask.text.contains(QStringLiteral("not a file")), qPrintable(ask.text));
        // A summary queued for it (a file that became a FIFO after it was queued) isn't read either.
        app->codeIndex()->summarizeFile(repo, QStringLiteral("pipe.cpp"));
        QVERIFY(waitFor([this] { return !app->codeIndex()->busy(); }));
        app->removeAgent(a->id());

        // The tree without a working git is walked through BoxFs: its file, not the FIFO, the link or the linked repository.
        const QString walk = repo + QStringLiteral("/walk");
        QCOMPARE(app->codeIndex()->treeRootFor(walk), walk);
        bool ok = false;
        const QString out = app->codeIndex()->runToolSync(walk, QStringLiteral("code_map"), {}, &ok);
        QVERIFY2(ok, qPrintable(out));
        QVERIFY(gitRanInBox(QStringLiteral("shop"), walk));
        const QStringList files = indexed(walk);
        QCOMPARE(files, QStringList{QStringLiteral("walked.cpp")});
    }

    void hostProjectsAsBefore()
    {
        bool ok = false;
        const QString out = app->codeIndex()->runToolSync(hostRepo, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("hostLibraryCall")}}, &ok);
        QVERIFY2(ok && out.contains(QStringLiteral("lib.cpp")), qPrintable(out));
        for (const QStringList &r : runs()) // its git ran on the host
            QVERIFY2(!r.join(QLatin1Char(' ')).contains(hostRepo), qPrintable(r.join(QLatin1Char(' '))));
        // A host agent's paths are the host's.
        Agent *a = agentIn(hostRepo);
        QCOMPARE(a->box(), QString());
        const Answer outline = call(a, QStringLiteral("file_outline"), {{QStringLiteral("path"), hostRepo + QStringLiteral("/lib.cpp")}});
        QVERIFY2(outline.ok && outline.text.contains(QStringLiteral("hostLibraryCall")), qPrintable(outline.text));
        const Answer ask = call(a, QStringLiteral("ask_files"), {{QStringLiteral("paths"), QJsonArray{QStringLiteral("lib.cpp")}},
                                                                 {QStringLiteral("question"), QStringLiteral("What does it return?")}});
        QVERIFY2(ask.ok && ask.text.contains(QStringLiteral("ANSWER (stub)")), qPrintable(ask.text));
        QVERIFY(readFile(prompts).contains("hostLibraryCall"));
        app->removeAgent(a->id());
    }
};

QTEST_MAIN(TestBoxIndex)
#include "tst_boxindex.moc"
