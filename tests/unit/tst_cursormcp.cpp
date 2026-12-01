#include "CursorMcp.h"
#include "testenv.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

static QByteArray readFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}

static void writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(f.write(data), qint64(data.size()));
}

class TestCursorMcp : public QObject
{
    Q_OBJECT

private slots:
    void approvalIdMatchesCursor()
    {
        QCOMPARE(CursorMcp::approvalId(QStringLiteral("/tmp/ocproj"), QStringLiteral("/opt/orch-bridge"),
                                       QStringLiteral("/tmp/ocproj/hub.sock"), QStringLiteral("agent-1"), QStringLiteral("tok-1")),
                 QStringLiteral("orchestrator-e11a547c83de55db"));
        QCOMPARE(CursorMcp::approvalId(QStringLiteral("/tmp/ocproj"), QStringLiteral("/opt/orch-bridge"), QStringLiteral("/tmp/s"),
                                       QStringLiteral("a"), QStringLiteral("quo\"te\\x")),
                 QStringLiteral("orchestrator-e5de93c42518599d"));
        QCOMPARE(CursorMcp::approvalId(QStringLiteral("/tmp/p"), QStringLiteral("/b"), QStringLiteral("/s"), QStringLiteral("id"),
                                       QStringLiteral("line\n")),
                 QStringLiteral("orchestrator-a95a0f54b67ec1c0"));
    }

    void mergesWithoutClobbering()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("mcp-merge"));
        const QString sub = repo + QStringLiteral("/sub");
        QDir().mkpath(sub);
        const QByteArray original =
            "{\n"
            "  \"mcpServers\": {\n"
            "    \"zebra\": {\n"
            "      \"args\": [\"keep me\"],\n"
            "      \"command\": \"z-tool\"\n"
            "    }\n"
            "  }\n"
            "}\n";
        const QString mcp = repo + QStringLiteral("/.cursor/mcp.json");
        writeFile(mcp, original);
        const QString cfg = TestEnv::root() + QStringLiteral("/cursor-cfg-merge");
        const QString data = TestEnv::root() + QStringLiteral("/cursor-data-merge");
        writeFile(cfg + QStringLiteral("/cli-config.json"),
                  "{\"permissions\":{\"allow\":[\"Shell(ls)\"],\"deny\":[\"Shell(rm)\"]}}\n");
        QString err;
        QVERIFY2(CursorMcp::installOrchestrator(sub, QStringLiteral("/opt/orch-bridge"), QStringLiteral("/tmp/hub.sock"),
                                                QStringLiteral("agent-1"), QStringLiteral("tok-secret"), cfg, data, &err),
                 qPrintable(err));
        const QByteArray merged = readFile(mcp);
        QVERIFY(merged.contains("\"args\": [\"keep me\"]"));
        QVERIFY(merged.contains("\"command\": \"z-tool\""));
        QVERIFY(merged.contains("${env:ORCH_TOKEN}"));
        QVERIFY(!merged.contains("tok-secret"));
        QVERIFY(!QFile::exists(sub + QStringLiteral("/.cursor/mcp.json")));
        QCOMPARE(CursorMcp::projectRoot(sub), repo);

        const QByteArray once = merged;
        QVERIFY2(CursorMcp::installOrchestrator(sub, QStringLiteral("/opt/orch-bridge"), QStringLiteral("/tmp/hub.sock"),
                                                QStringLiteral("agent-1"), QStringLiteral("tok-secret"), cfg, data, &err),
                 qPrintable(err));
        QCOMPARE(readFile(mcp), once);

        const QString id = CursorMcp::approvalId(repo, QStringLiteral("/opt/orch-bridge"), QStringLiteral("/tmp/hub.sock"),
                                                 QStringLiteral("agent-1"), QStringLiteral("tok-secret"));
        const QDir projects(data + QStringLiteral("/projects"));
        const QStringList names = projects.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        QCOMPARE(names.size(), 1);
        const QJsonArray approvals = QJsonDocument::fromJson(readFile(projects.filePath(names.at(0) + QStringLiteral("/mcp-approvals.json")))).array();
        QCOMPARE(approvals.size(), 1);
        QCOMPARE(approvals.at(0).toString(), id);

        const QJsonObject cli = QJsonDocument::fromJson(readFile(repo + QStringLiteral("/.cursor/cli.json"))).object();
        const QJsonArray allow = cli.value(QStringLiteral("permissions")).toObject().value(QStringLiteral("allow")).toArray();
        QCOMPARE(allow.size(), 2);
        QCOMPARE(allow.at(0).toString(), QStringLiteral("Shell(ls)"));
        QCOMPARE(allow.at(1).toString(), QStringLiteral("Mcp(orchestrator:*)"));
        const QJsonArray deny = cli.value(QStringLiteral("permissions")).toObject().value(QStringLiteral("deny")).toArray();
        QCOMPARE(deny.size(), 1);
        QCOMPARE(deny.at(0).toString(), QStringLiteral("Shell(rm)"));
    }

    void refusesToClobber()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("mcp-refuse"));
        const QString mcp = repo + QStringLiteral("/.cursor/mcp.json");
        const QByteArray foreign = "{\"mcpServers\":{\"orchestrator\":{\"command\":\"my-server\"}}}\n";
        writeFile(mcp, foreign);
        QString err;
        QVERIFY(!CursorMcp::installOrchestrator(repo, QStringLiteral("/opt/orch-bridge"), QStringLiteral("/tmp/hub.sock"),
                                                QStringLiteral("agent-1"), QStringLiteral("tok"), TestEnv::root() + QStringLiteral("/no-cfg"),
                                                TestEnv::root() + QStringLiteral("/no-data"), &err));
        QVERIFY(err.contains(QStringLiteral("left unchanged")));
        QCOMPARE(readFile(mcp), foreign);

        const QByteArray broken = "{\n";
        writeFile(mcp, broken);
        QVERIFY(!CursorMcp::installOrchestrator(repo, QStringLiteral("/opt/orch-bridge"), QStringLiteral("/tmp/hub.sock"),
                                                QStringLiteral("agent-1"), QStringLiteral("tok"), TestEnv::root() + QStringLiteral("/no-cfg"),
                                                TestEnv::root() + QStringLiteral("/no-data2"), &err));
        QCOMPARE(readFile(mcp), broken);
        QVERIFY(!QFile::exists(TestEnv::root() + QStringLiteral("/no-data2/projects")));
    }

    void nestedAllowAndExistingApprovals()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("mcp-nested"));
        const QString sub = repo + QStringLiteral("/sub");
        QDir().mkpath(sub);
        const QString cfg = TestEnv::root() + QStringLiteral("/cursor-cfg-nested");
        const QString data = TestEnv::root() + QStringLiteral("/cursor-data-nested");
        writeFile(cfg + QStringLiteral("/cli-config.json"), "{\"permissions\":{\"allow\":[\"Shell(ls)\",\"Shell(git status)\"]}}\n");
        const QByteArray nested = "{\"version\":1,\"permissions\":{\"allow\":[\"Shell(pwd)\"],\"deny\":[\"Shell(rm)\"]}}\n";
        writeFile(sub + QStringLiteral("/.cursor/cli.json"), nested);
        const QString slugDir = data + QStringLiteral("/projects/placeholder");
        writeFile(slugDir + QStringLiteral("/mcp-approvals.json"), "[\n  \"keep-me\"\n]\n");
        QString err;
        QVERIFY2(CursorMcp::installOrchestrator(sub, QStringLiteral("/opt/orch-bridge"), QStringLiteral("/sock"), QStringLiteral("id"),
                                                QStringLiteral("tok"), cfg, data, &err),
                 qPrintable(err));
        QVERIFY(!QFile::exists(repo + QStringLiteral("/.cursor/cli.json")));
        const QJsonObject cli = QJsonDocument::fromJson(readFile(sub + QStringLiteral("/.cursor/cli.json"))).object();
        QCOMPARE(cli.value(QStringLiteral("version")).toInt(), 1);
        const QJsonObject perms = cli.value(QStringLiteral("permissions")).toObject();
        const QJsonArray allow = perms.value(QStringLiteral("allow")).toArray();
        QCOMPARE(allow.size(), 2);
        QCOMPARE(allow.at(0).toString(), QStringLiteral("Shell(pwd)"));
        QCOMPARE(allow.at(1).toString(), QStringLiteral("Mcp(orchestrator:*)"));
        QCOMPARE(perms.value(QStringLiteral("deny")).toArray().at(0).toString(), QStringLiteral("Shell(rm)"));

        const QDir projects(data + QStringLiteral("/projects"));
        int files = 0;
        bool kept = false;
        for (const QString &name : projects.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QJsonArray ids = QJsonDocument::fromJson(readFile(projects.filePath(name + QStringLiteral("/mcp-approvals.json")))).array();
            if (name == QLatin1String("placeholder")) {
                QCOMPARE(ids.size(), 1);
                QCOMPARE(ids.at(0).toString(), QStringLiteral("keep-me"));
                continue;
            }
            ++files;
            QCOMPARE(ids.size(), 1);
            QVERIFY(ids.at(0).toString().startsWith(QStringLiteral("orchestrator-")));
            kept = true;
        }
        QCOMPARE(files, 1);
        QVERIFY(kept);
    }

    void refreshesRootAllowFromGlobal()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("mcp-root-allow"));
        const QString cfg = TestEnv::root() + QStringLiteral("/cursor-cfg-root");
        const QString data = TestEnv::root() + QStringLiteral("/cursor-data-root");
        writeFile(cfg + QStringLiteral("/cli-config.json"), "{\"permissions\":{\"allow\":[\"Shell(ls)\",\"Shell(pwd)\"]}}\n");
        const QString cliPath = repo + QStringLiteral("/.cursor/cli.json");
        writeFile(cliPath, "{\"version\":1,\"permissions\":{\"allow\":[\"Shell(echo)\"],\"deny\":[\"Shell(rm)\"]}}\n");
        QString err;
        QVERIFY2(CursorMcp::installOrchestrator(repo, QStringLiteral("/opt/orch-bridge"), QStringLiteral("/sock"), QStringLiteral("id"),
                                                QStringLiteral("tok"), cfg, data, &err),
                 qPrintable(err));
        const QJsonObject cli = QJsonDocument::fromJson(readFile(cliPath)).object();
        QCOMPARE(cli.value(QStringLiteral("version")).toInt(), 1);
        const QJsonArray allow = cli.value(QStringLiteral("permissions")).toObject().value(QStringLiteral("allow")).toArray();
        QStringList got;
        for (const QJsonValue &v : allow)
            got << v.toString();
        QCOMPARE(got, QStringList({QStringLiteral("Shell(echo)"), QStringLiteral("Shell(ls)"), QStringLiteral("Shell(pwd)"),
                                   QStringLiteral("Mcp(orchestrator:*)")}));
        const QByteArray frozen = readFile(cliPath);
        QVERIFY2(CursorMcp::installOrchestrator(repo, QStringLiteral("/opt/orch-bridge"), QStringLiteral("/sock"), QStringLiteral("id"),
                                                QStringLiteral("tok"), cfg, data, &err),
                 qPrintable(err));
        QCOMPARE(readFile(cliPath), frozen);
    }

    void badApprovalListWritesNothing()
    {
        const QString repo = TestEnv::makeRepo(QStringLiteral("mcp-bad-approval"));
        const QString data = TestEnv::root() + QStringLiteral("/cursor-data-bad");
        const QString root = CursorMcp::projectRoot(repo);
        QString slug;
        bool dash = false;
        for (const QChar c : root) {
            const bool ok = c.isDigit() || (c >= QLatin1Char('A') && c <= QLatin1Char('Z')) || (c >= QLatin1Char('a') && c <= QLatin1Char('z'));
            if (ok) {
                slug += c;
                dash = false;
            } else if (!dash && !slug.isEmpty()) {
                slug += QLatin1Char('-');
                dash = true;
            }
        }
        const QString approval = data + QStringLiteral("/projects/") + slug + QStringLiteral("/mcp-approvals.json");
        writeFile(approval, "{\"not\":\"array\"}\n");
        QString err;
        QVERIFY(!CursorMcp::installOrchestrator(repo, QStringLiteral("/opt/orch-bridge"), QStringLiteral("/sock"), QStringLiteral("id"),
                                                QStringLiteral("tok"), TestEnv::root() + QStringLiteral("/cursor-cfg-missing"), data, &err));
        QVERIFY(!QFile::exists(repo + QStringLiteral("/.cursor/mcp.json")));
        QCOMPARE(readFile(approval), QByteArray("{\"not\":\"array\"}\n"));
    }
};

QTEST_GUILESS_MAIN(TestCursorMcp)
#include "tst_cursormcp.moc"
