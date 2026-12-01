#include "ClaudeSession.h"
#include "EngineCatalog.h"

#include <QSignalSpy>
#include <QtTest>

// An SDK-hosted MCP server with one tool, "echo", that answers a moment later as a slow tool would.
static void echoServer(const QJsonObject &m, std::function<void(const QJsonObject &)> reply)
{
    const QString method = m.value(QStringLiteral("method")).toString();
    const QJsonValue id = m.value(QStringLiteral("id"));
    if (!m.contains(QStringLiteral("id")))
        reply({});
    else if (method == QLatin1String("tools/list"))
        reply({{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{{"tools", QJsonArray{QJsonObject{{"name", "echo"}}}}}}});
    else if (method == QLatin1String("tools/call"))
        QTimer::singleShot(10, [reply, id, m] {
            const QString text = m.value("params").toObject().value("arguments").toObject().value("x").toString();
            reply({{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{{"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", "echo " + text}}}}}}});
        });
    else
        reply({{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{}}});
}

class TestClaudeSession : public QObject
{
    Q_OBJECT
    EngineOptions options() const
    {
        EngineOptions o;
        o.program = QStringLiteral(AGENTKIT_FAKE_CLAUDE);
        o.cwd = QDir::tempPath();
        return o;
    }

private slots:
    void arguments()
    {
        EngineOptions o;
        o.model = QStringLiteral("opus");
        o.permissionMode = QStringLiteral("acceptEdits");
        o.strictMcp = true;
        const QStringList a = ClaudeSession::arguments(o, QStringLiteral("abc"), true, QStringLiteral("/tmp/m.json"), QString());
        QVERIFY(a.contains(QStringLiteral("stream-json")));
        QCOMPARE(a.at(a.indexOf(QStringLiteral("--resume")) + 1), QStringLiteral("abc"));
        QVERIFY(a.contains(QStringLiteral("--strict-mcp-config")));
        QVERIFY(!a.contains(QStringLiteral("--session-id")));
    }

    void replyStreamsIntoRows()
    {
        ClaudeSession s(options());
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("hi"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().at(0).toString(), QStringLiteral("Hello"));
        QCOMPARE(done.first().at(1).toString(), QStringLiteral("done"));
        QCOMPARE(s.rows()->at(0).value(QStringLiteral("kind")).toString(), QStringLiteral("user"));
        bool assistant = false;
        for (int i = 0; i < s.rows()->count(); ++i)
            if (s.rows()->at(i).value(QStringLiteral("kind")).toString() == QLatin1String("assistant")) {
                QCOMPARE(s.rows()->at(i).value(QStringLiteral("text")).toString(), QStringLiteral("Hello"));
                QVERIFY(!s.rows()->at(i).value(QStringLiteral("streaming")).toBool());
                assistant = true;
            }
        QVERIFY(assistant);
        QCOMPARE(s.state().value(QStringLiteral("status")).toString(), QStringLiteral("idle"));
        QCOMPARE(s.state().value(QStringLiteral("model")).toString(), QStringLiteral("fake-model"));
        QVERIFY(s.state().value(QStringLiteral("costUsd")).toDouble() > 0);
        QVERIFY(!s.sessionId().isEmpty());
        s.stop();
    }

    void permissionCardIsAnswered()
    {
        ClaudeSession s(options());
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("perm"));
        QTRY_VERIFY_WITH_TIMEOUT(!s.state().value(QStringLiteral("pendingPermissions")).toList().isEmpty(), 10000);
        const QVariantMap p = s.state().value(QStringLiteral("pendingPermissions")).toList().first().toMap();
        QCOMPARE(p.value(QStringLiteral("toolName")).toString(), QStringLiteral("Bash"));
        QCOMPARE(s.state().value(QStringLiteral("status")).toString(), QStringLiteral("waiting"));
        s.respondPermission(p.value(QStringLiteral("requestId")).toString(), QStringLiteral("allow"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        bool tool = false;
        for (int i = 0; i < s.rows()->count(); ++i) {
            const QJsonObject r = s.rows()->at(i);
            if (r.value(QStringLiteral("kind")).toString() == QLatin1String("tool")) {
                QCOMPARE(r.value(QStringLiteral("toolOutput")).toString(), QStringLiteral("file.txt"));
                QCOMPARE(r.value(QStringLiteral("toolStatus")).toString(), QStringLiteral("done"));
                tool = true;
            }
        }
        QVERIFY(tool);
        s.stop();
    }

    void sdkMcpServerIsServedOverStdio()
    {
        EngineOptions o = options();
        QStringList seen;
        o.sdkMcpServers.insert(QStringLiteral("app"), [&seen](const QJsonObject &m, std::function<void(const QJsonObject &)> reply) {
            seen << m.value(QStringLiteral("method")).toString();
            echoServer(m, reply);
        });
        const QStringList a = ClaudeSession::arguments(o, QStringLiteral("abc"), false, QString(), QString());
        QCOMPARE(QJsonDocument::fromJson(a.at(a.indexOf(QStringLiteral("--mcp-config")) + 1).toUtf8()).object()
                     .value("mcpServers").toObject().value("app").toObject().value("type").toString(),
                 QStringLiteral("sdk"));

        ClaudeSession s(o);
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("mcp"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.at(0).at(0).toString(), QStringLiteral("app:echo"));
        QCOMPARE(seen, (QStringList{"initialize", "notifications/initialized", "tools/list"}));
        s.send(QStringLiteral(R"(mcpcall echo {"x":"hi"})"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 10000);
        QCOMPARE(done.at(1).at(0).toString(), QStringLiteral("echo hi"));
        s.stop();
    }

    void crashEndsTheTurnWithAnError()
    {
        ClaudeSession s(options());
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("die"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 10000);
        QCOMPARE(done.first().at(1).toString(), QStringLiteral("error"));
        QCOMPARE(s.state().value(QStringLiteral("status")).toString(), QStringLiteral("error"));
    }

    void missingProgramIsAnError()
    {
        EngineOptions o = options();
        o.program = QStringLiteral("/nonexistent/claude");
        ClaudeSession s(o);
        QSignalSpy done(&s, &EngineSession::turnFinished);
        s.send(QStringLiteral("hi"));
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 5000);
        QCOMPARE(done.first().at(1).toString(), QStringLiteral("error"));
    }
};

QTEST_MAIN(TestClaudeSession)
#include "tst_claudesession.moc"
