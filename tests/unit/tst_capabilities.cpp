// Capabilities: which MCP servers / skills exist, and which of them an agent gets (layered selections).
#include "Capabilities.h"
#include "testenv.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

static void put(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(data);
}

static QStringList idsOf(const QVariantList &items)
{
    QStringList out;
    for (const QVariant &v : items)
        out << v.toMap().value(QStringLiteral("id")).toString();
    return out;
}

class TestCapabilities : public QObject
{
    Q_OBJECT

    QString m_cfg, m_home, m_proj;

private slots:
    void initTestCase()
    {
        const QString r = TestEnv::root();
        m_home = r + QStringLiteral("/home");
        m_cfg = m_home + QStringLiteral("/.claude");
        m_proj = r + QStringLiteral("/proj");
        qputenv("HOME", QFile::encodeName(m_home));
        qputenv("CLAUDE_CONFIG_DIR", QFile::encodeName(m_cfg));

        put(m_cfg + QStringLiteral("/.claude.json"),
            QJsonDocument(QJsonObject{{"mcpServers", QJsonObject{{"graft", QJsonObject{{"command", "graft"}, {"args", QJsonArray{"mcp"}}}},
                                                                 {"docs", QJsonObject{{"type", "http"}, {"url", "https://example.test/mcp"}}}}},
                                      {"projects", QJsonObject{{m_proj, QJsonObject{{"mcpServers", QJsonObject{{"local-db", QJsonObject{{"command", "db-mcp"}}}}}}}}}})
                .toJson());
        put(m_proj + QStringLiteral("/.mcp.json"),
            QJsonDocument(QJsonObject{{"mcpServers", QJsonObject{{"graft", QJsonObject{{"command", "graft-project"}}}}}}).toJson());

        put(m_cfg + QStringLiteral("/skills/review/SKILL.md"), "---\nname: review\ndescription: \"Review a diff\"\n---\nbody\n");
        put(m_cfg + QStringLiteral("/skills/folded/SKILL.md"), "---\nname: folded\ndescription: >\n  Spans two\n  lines.\n---\n");
        put(m_cfg + QStringLiteral("/skills/nodir/notes.txt"), "not a skill");
        put(m_cfg + QStringLiteral("/skills/synced/abc-123/docx/SKILL.md"), "---\nname: docx\ndescription: Word files\n---\n");
        put(m_proj + QStringLiteral("/.claude/skills/review/SKILL.md"), "---\nname: review\ndescription: project review\n---\n");
        put(m_proj + QStringLiteral("/.claude/skills/deploy/SKILL.md"), "---\ndescription: Ship it\n---\n"); // name = folder
    }

    void catalogMcp()
    {
        const QVariantMap c = Capabilities::catalog(m_proj, m_proj);
        const QVariantList mcp = c.value(QStringLiteral("mcp")).toList();
        QCOMPARE(idsOf(mcp), (QStringList{"docs", "graft", "local-db"}));
        for (const QVariant &v : mcp) {
            const QVariantMap m = v.toMap();
            if (m.value("id") == "graft") { // .mcp.json overrides the user's server
                QCOMPARE(m.value("source").toString(), QStringLiteral("project"));
                QCOMPARE(m.value("detail").toString(), QStringLiteral("graft-project"));
            }
            if (m.value("id") == "docs")
                QCOMPARE(m.value("detail").toString(), QStringLiteral("https://example.test/mcp"));
        }
        // Another directory only sees the user's servers.
        QCOMPARE(idsOf(Capabilities::catalog(m_home, m_home).value("mcp").toList()), (QStringList{"docs", "graft"}));
    }

    void catalogSkills()
    {
        const QVariantList skills = Capabilities::catalog(m_proj, m_proj).value(QStringLiteral("skills")).toList();
        const QStringList ids = idsOf(skills);
        QVERIFY(ids.contains(Capabilities::kBuiltinSkills));
        QVERIFY(ids.contains("review"));
        QVERIFY(ids.contains("folded"));
        QVERIFY(ids.contains("deploy"));
        QVERIFY(ids.contains("anthropic-skills:docx"));
        QVERIFY(!ids.contains("nodir"));
        QCOMPARE(ids.count("review"), 1); // the project's shadows the user's
        for (const QVariant &v : skills) {
            const QVariantMap m = v.toMap();
            if (m.value("id") == "review")
                QCOMPARE(m.value("description").toString(), QStringLiteral("project review"));
            if (m.value("id") == "folded")
                QCOMPARE(m.value("description").toString(), QStringLiteral("Spans two lines."));
        }
        QCOMPARE(Capabilities::skillPath("deploy", m_proj, m_proj), m_proj + QStringLiteral("/.claude/skills/deploy"));
        QCOMPARE(Capabilities::skillPath("nope", m_proj, m_proj), QString());
    }

    void serverConfigs()
    {
        const QJsonObject c = Capabilities::mcpServerConfigs({"docs", "missing", "local-db"}, m_proj, m_proj);
        QCOMPARE(c.keys(), (QStringList{"docs", "local-db"}));
        QCOMPARE(c.value("local-db").toObject().value("command").toString(), QStringLiteral("db-mcp"));
    }

    void resolveLayers()
    {
        using L = QList<QVariantMap>;
        const QVariantMap none;
        const QVariantMap onlyA{{"mcp", QStringList{"a"}}};
        const QVariantMap all{{"mcp", QStringList{"*"}}};
        const QVariantMap noSkills{{"skills", QStringList{}}};
        const QVariantMap nothing = Capabilities::resolve(L{none, none});                 // nothing chooses: none of either
        QVERIFY(nothing.contains("mcp") && nothing.value("mcp").toStringList().isEmpty());
        QVERIFY(nothing.contains("skills") && nothing.value("skills").toStringList().isEmpty());
        QCOMPARE(Capabilities::resolve(L{none, onlyA}).value("mcp").toStringList(), QStringList{"a"}); // inherited
        QVERIFY(!Capabilities::resolve(L{all, onlyA}).contains("mcp"));                   // "*" above overrides a list below: unrestricted
        QCOMPARE(Capabilities::resolve(L{onlyA, all}).value("mcp").toStringList(), QStringList{"a"}); // and the other way round
        const QVariantMap r = Capabilities::resolve(L{noSkills, onlyA});                  // categories resolve independently
        QCOMPARE(r.value("mcp").toStringList(), QStringList{"a"});
        QVERIFY(r.contains("skills"));
        QVERIFY(r.value("skills").toStringList().isEmpty());                              // [] = none, not "all"
        QVERIFY(Capabilities::restricts(r, "skills"));
    }

    void sanitize()
    {
        const QVariantMap s = Capabilities::sanitize({{"mcp", QStringList{" a ", "a", "", "b"}}, {"bogus", 1}, {"skills", QVariantList{}}});
        QCOMPARE(s.keys(), (QStringList{"mcp", "skills"}));
        QCOMPARE(s.value("mcp").toStringList(), (QStringList{"a", "b"}));
    }
};

QTEST_GUILESS_MAIN(TestCapabilities)
#include "tst_capabilities.moc"
