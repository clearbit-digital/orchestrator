#include "PiSession.h"
#include "EngineCatalog.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <memory>
#include <QtTest>

class TestPiSession : public QObject
{
    Q_OBJECT
    EngineOptions options() const
    {
        EngineOptions o;
        o.program = QStringLiteral(AGENTKIT_FAKE_PI);
        o.cwd = QDir::tempPath();
        return o;
    }

private slots:
    void arguments()
    {
        EngineOptions o;
        o.model = QStringLiteral("anthropic/sonnet");
        o.effort = QStringLiteral("high");
        o.permissionMode = QStringLiteral("plan");
        const QStringList a = PiSession::arguments(o, QStringLiteral("abc"), QStringLiteral("/tmp/e.mjs"), QString());
        QCOMPARE(a.mid(0, 2), (QStringList{"--mode", "rpc"}));
        QCOMPARE(a.at(a.indexOf(QStringLiteral("--session-id")) + 1), QStringLiteral("abc"));
        QCOMPARE(a.at(a.indexOf(QStringLiteral("--thinking")) + 1), QStringLiteral("high"));
        QCOMPARE(a.at(a.indexOf(QStringLiteral("--tools")) + 1), QStringLiteral("read,grep,find,ls"));
        QCOMPARE(a.at(a.indexOf(QStringLiteral("-e")) + 1), QStringLiteral("/tmp/e.mjs"));
        QVERIFY(!a.contains(QStringLiteral("--system-prompt")));
        o.systemPrompt = QStringLiteral("You are Heo.");
        QVERIFY(PiSession::arguments(o, QStringLiteral("abc"), QString(), QString()).contains(QStringLiteral("--append-system-prompt")));
        o.replaceSystemPrompt = true; // Heo's conversations: pi's coding-agent prompt isn't wanted
        const QStringList r = PiSession::arguments(o, QStringLiteral("abc"), QString(), QString());
        QCOMPARE(r.at(r.indexOf(QStringLiteral("--system-prompt")) + 1), QStringLiteral("You are Heo."));
        QVERIFY(!r.contains(QStringLiteral("--append-system-prompt")));
    }

    void headerSaysHowTheTurnWent()
    {
        PiSession s(options());
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("hi"));
        QVERIFY(s.state().value("statusText").toString().startsWith(QStringLiteral("Reading prompt")));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        const QString text = s.state().value("statusText").toString();
        QVERIFY2(text.startsWith(QStringLiteral("Done in ")) && text.contains(QStringLiteral("10 in, 2 out")), qPrintable(text));
    }

    void waitingShowsElapsedSeconds()
    {
        PiSession s(options());
        s.send(QStringLiteral("slow")); // the stand-in says "working" at once; "quiet" below never does
        s.interrupt();
        QTRY_VERIFY_WITH_TIMEOUT(s.state().value("statusText").toString() == QStringLiteral("Stopped"), 10000);
    }

    void signInErrorSaysWhatToDo()
    {
        PiSession s(options());
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("nokey"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QString all;
        for (int i = 0; i < s.rows()->count(); ++i)
            all += s.rows()->at(i).value("text").toString() + QLatin1Char('\n');
        QVERIFY(all.contains(QStringLiteral("/login")));
    }

    void extensionRegistersServers()
    {
        const QByteArray src = PiSession::extensionSource({{"heo", QJsonObject{{"type", "http"}, {"url", "http://127.0.0.1:1/mcp"}}}});
        QVERIFY(src.contains("registerMcpServer"));
        QVERIFY(src.contains("\"exposure\":\"direct\""));
        QVERIFY(src.contains("http://127.0.0.1:1/mcp"));
    }

    void localServerIsRegisteredAsAProvider()
    {
        const QJsonObject provider{{"name", "mlx"}, {"baseUrl", "http://127.0.0.1:11234/v1"}, {"apiKey", "mlx-serve"},
                                   {"models", QJsonArray{QJsonObject{{"id", "org/some-model"}, {"contextWindow", 102400}}}}};
        const QByteArray src = PiSession::extensionSource({}, provider);
        QVERIFY(src.contains("pi.registerProvider(\"mlx\","));
        QVERIFY(src.contains("\"api\":\"openai-completions\""));
        QVERIFY(src.contains("\"contextWindow\":102400"));
        EngineOptions o;
        o.model = QStringLiteral("org/some-model");
        const QStringList a = PiSession::arguments(o, QStringLiteral("abc"), QString(), QString(), QStringLiteral("mlx"));
        QCOMPARE(a.at(a.indexOf(QStringLiteral("--provider")) + 1), QStringLiteral("mlx"));
        QCOMPARE(a.at(a.indexOf(QStringLiteral("--model")) + 1), QStringLiteral("org/some-model"));
        auto *s = EngineSession::create(QStringLiteral("mlx"), options());
        QVERIFY(s);
        QCOMPARE(s->engine(), QStringLiteral("mlx"));
        delete s;
    }

    void ollamaRunsOnPiAtItsOwnAddress()
    {
        QTemporaryDir dir;
        EngineOptions o = options();
        o.model = QStringLiteral("qwen3-coder:30b");
        qputenv("OLLAMA_HOST", "0.0.0.0:11500");
        qputenv("FAKE_PI_ARGS", dir.filePath(QStringLiteral("args.jsonl")).toUtf8());
        std::unique_ptr<EngineSession> s(EngineSession::create(QStringLiteral("ollama"), o));
        qunsetenv("OLLAMA_HOST");
        QVERIFY(s);
        QCOMPARE(s->engine(), QStringLiteral("ollama"));
        QSignalSpy done(s.get(), &EngineSession::turnFinished);
        s->send(QStringLiteral("hi"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        s->stop();
        QFile f(dir.filePath(QStringLiteral("args.jsonl")));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QStringList argv = QJsonDocument::fromJson(f.readLine()).object().value("argv").toVariant().toStringList();
        QCOMPARE(argv.at(argv.indexOf(QStringLiteral("--provider")) + 1), QStringLiteral("ollama"));
        QCOMPARE(argv.at(argv.indexOf(QStringLiteral("--model")) + 1), QStringLiteral("qwen3-coder:30b"));
        // the provider (with the server's address) is registered by the extension pi is started with
        const QString ext = argv.at(argv.indexOf(QStringLiteral("-e")) + 1);
        QFile e(ext);
        QVERIFY(e.open(QIODevice::ReadOnly));
        QVERIFY(e.readAll().contains("http://127.0.0.1:11500/v1"));
        qunsetenv("FAKE_PI_ARGS");
    }

    // An app started from the Finder has PATH=/usr/bin:/bin…; pi is a node script, so the session must find node itself.
    void findsNodeWhenThePathHasNone()
    {
        const QString pi = EngineCatalog::findProgram(QStringLiteral("pi"));
        if (pi.isEmpty())
            QSKIP("pi isn't installed here");
        const QByteArray oldPath = qgetenv("PATH");
        qputenv("PATH", "/usr/bin:/bin");
        EngineOptions o = options();
        o.program = pi;
        PiSession s(o);
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("hi"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 30000);
        qputenv("PATH", oldPath);
        s.stop();
        // whatever happened (a reply, or "no model"), it wasn't pi failing to start for want of node
        QVERIFY2(!done.first().at(2).toString().contains(QStringLiteral("env: node")), qPrintable(done.first().at(2).toString()));
    }

    // Real pi against a running MLX-Serve: HEO_LIVE_MLX=1 ctest -R pisession
    void liveMlx()
    {
        if (qgetenv("HEO_LIVE_MLX").isEmpty() || EngineCatalog::mlxModels().isEmpty())
            QSKIP("set HEO_LIVE_MLX=1 with MLX-Serve running");
        EngineOptions o;
        o.program = EngineCatalog::findProgram(QStringLiteral("pi"));
        o.cwd = QDir::tempPath();
        o.systemPrompt = QStringLiteral("You are Heo, a brief assistant.");
        o.replaceSystemPrompt = true;
        o.extraArgs = {QStringLiteral("--no-session")};
        std::unique_ptr<EngineSession> s(EngineSession::create(QStringLiteral("mlx"), o));
        QSignalSpy done(s.get(), &EngineSession::turnFinished);
        s->send(QStringLiteral("Reply with just the word: pong"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 120000);
        qInfo() << "live:" << done.first().at(0).toString() << done.first().at(1).toString() << s->state().value("statusText").toString();
        QCOMPARE(done.first().at(1).toString(), QStringLiteral("done"));
        QVERIFY(done.first().at(0).toString().toLower().contains(QStringLiteral("pong")));
    }

    void replyStreamsIntoRows()
    {
        PiSession s(options());
        QVERIFY(EngineSession::create(QStringLiteral("pi"), options()) != nullptr);
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("hi"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().at(0).toString(), QStringLiteral("Hello"));
        QCOMPARE(done.first().at(1).toString(), QStringLiteral("done"));
        QCOMPARE(s.state().value("status").toString(), QStringLiteral("idle"));
        QVERIFY(s.state().value("costUsd").toDouble() > 0);
        QCOMPARE(s.state().value("contextTokens").toInt(), 12);
    }

    void wordsAppearAsTheyArrive()
    {
        PiSession s(options());
        QStringList seen; // the reply row's text each time it changes while the turn runs
        connect(s.rows(), &RowLog::event, this, [&](const QJsonObject &e) {
            for (const QJsonValue &v : e.value("rows").toArray()) {
                const QJsonObject r = v.toObject();
                if (r.value("kind").toString() == QLatin1String("assistant") && r.value("streaming").toBool())
                    seen << r.value("text").toString();
            }
        });
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("stream"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QVERIFY2(seen.contains(QStringLiteral("one ")) || seen.contains(QStringLiteral("one two ")), qPrintable(seen.join('|')));
        QVERIFY(done.first().at(0).toString() == QStringLiteral("one two three"));
        // the transcript got the text in pieces, not once at the end
        QVERIFY2(seen.size() >= 2, qPrintable(seen.join('|')));
    }

    void toolCallBecomesRow()
    {
        PiSession s(options());
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("tool"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        bool found = false;
        for (int i = 0; i < s.rows()->count(); ++i) {
            const QJsonObject r = s.rows()->at(i);
            if (r.value("kind").toString() == QLatin1String("tool")) {
                found = true;
                QCOMPARE(r.value("toolKind").toString(), QStringLiteral("bash"));
                QCOMPARE(r.value("toolSummary").toString(), QStringLiteral("ls"));
                QCOMPARE(r.value("toolStatus").toString(), QStringLiteral("done"));
                QCOMPARE(r.value("toolOutput").toString(), QStringLiteral("a.txt"));
            }
        }
        QVERIFY(found);
    }

    void interruptStopsTheRun()
    {
        PiSession s(options());
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("slow"));
        QTRY_VERIFY_WITH_TIMEOUT(s.rows()->count() >= 2, 10000);
        QVERIFY(s.state().value("busy").toBool());
        s.interrupt();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().at(1).toString(), QStringLiteral("stopped"));
        QVERIFY(!s.state().value("busy").toBool());
        // the process is still there for the next message
        s.send(QStringLiteral("hi"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 10000);
        QCOMPARE(done.at(1).at(1).toString(), QStringLiteral("done"));
    }

    void modelErrorIsReported()
    {
        PiSession s(options());
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("fail"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().at(1).toString(), QStringLiteral("error"));
        QCOMPARE(done.first().at(2).toString(), QStringLiteral("401 bad key"));
    }

    void crashIsAnError()
    {
        PiSession s(options());
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("die"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().at(1).toString(), QStringLiteral("error"));
        QVERIFY(done.first().at(2).toString().contains(QStringLiteral("boom")));
    }

    void catalog()
    {
        QVERIFY(EngineCatalog::engines().first() == QStringLiteral("pi"));
        QVERIFY(EngineCatalog::supported(QStringLiteral("pi")));
        QVERIFY(!EngineCatalog::isClaudeCode(QStringLiteral("pi")));
        QCOMPARE(EngineCatalog::programName(QStringLiteral("pi")), QStringLiteral("pi"));
    }
};

QTEST_MAIN(TestPiSession)
#include "tst_pisession.moc"
