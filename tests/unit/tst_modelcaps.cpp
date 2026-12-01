// ModelCaps: effort tables, clamping, permission-mode translation, Command Code bundle parsing.
#include "ModelCaps.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace ModelCaps;

class TestModelCaps : public QObject
{
    Q_OBJECT

    QTemporaryDir m_home;

private slots:
    void initTestCase()
    {
        // Command Code's default model is read from ~/.commandcode/config.json: point HOME at a temp dir.
        QVERIFY(m_home.isValid());
        QDir(m_home.path()).mkpath(QStringLiteral(".commandcode"));
        QFile f(m_home.path() + QStringLiteral("/.commandcode/config.json"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"({"model":"deepseek/deepseek-v4-pro"})");
        f.close();
        qputenv("HOME", QFile::encodeName(m_home.path()));
        qputenv("USERPROFILE", QFile::encodeName(m_home.path()));
    }

    void claudeEfforts_data()
    {
        QTest::addColumn<QString>("model");
        QTest::addColumn<QStringList>("levels");
        const QStringList all{"low", "medium", "high", "xhigh", "max"};
        QTest::newRow("default model") << "" << all;
        QTest::newRow("opus 5.5") << "claude-opus-5-5" << all;
        QTest::newRow("alias") << "sonnet" << all;
        QTest::newRow("opus 4.6: no xhigh") << "claude-opus-4-6" << QStringList{"low", "medium", "high", "max"};
        QTest::newRow("opus 4.5") << "claude-opus-4-5" << QStringList{"low", "medium", "high"};
        QTest::newRow("haiku 4.5: none") << "claude-haiku-4-5-20251001" << QStringList{};
        QTest::newRow("haiku 3.5: none") << "claude-3-5-haiku-20241022" << QStringList{};
        QTest::newRow("haiku 5.5") << "claude-haiku-5-5" << all;
        QTest::newRow("haiku alias") << "haiku" << all;
        QTest::newRow("sonnet 4.5: none") << "claude-sonnet-4-5" << QStringList{};
    }
    void claudeEfforts()
    {
        QFETCH(QString, model);
        QFETCH(QStringList, levels);
        QCOMPARE(effortLevels(QStringLiteral("claude"), model), levels);
    }

    void defaults()
    {
        QCOMPARE(defaultEffort(QStringLiteral("claude"), QStringLiteral("claude-opus-5-5")), QStringLiteral("medium"));
        QCOMPARE(defaultEffort(QStringLiteral("claude"), QStringLiteral("claude-sonnet-5")), QStringLiteral("high"));
        QCOMPARE(defaultEffort(QStringLiteral("claude"), QStringLiteral("haiku")), QStringLiteral("high"));
        QCOMPARE(defaultEffort(QStringLiteral("claude"), QStringLiteral("claude-haiku-4-5")), QString());
        // cmd without a model: the model from Command Code's config (HOME points at the test's temp dir).
        QCOMPARE(effortLevels(QStringLiteral("cmd"), QString()), effortLevels(QStringLiteral("cmd"), QStringLiteral("deepseek/deepseek-v4-pro")));
        QVERIFY(!effortLevels(QStringLiteral("cmd"), QString()).isEmpty());
        QCOMPARE(defaultEffort(QStringLiteral("cmd"), QString()), QStringLiteral("high"));
        // Command Code accepts the short name after the last '/'. DeepSeek V4.1 Flash is low / high / max.
        const QStringList v41 = effortLevels(QStringLiteral("cmd"), QStringLiteral("deepseek/deepseek-v4.1-flash"));
        QCOMPARE(v41, (QStringList{"low", "high", "max"}));
        QCOMPARE(effortLevels(QStringLiteral("cmd"), QStringLiteral("deepseek-v4.1-flash")), v41);
        QCOMPARE(effortLevels(QStringLiteral("cmd"), QStringLiteral("DeepSeek-V4.1-Flash")), v41);
    }

    void clamp()
    {
        QCOMPARE(clampEffort(QStringLiteral("claude"), QStringLiteral("claude-opus-4-6"), QStringLiteral("xhigh")), QStringLiteral("high"));
        QCOMPARE(clampEffort(QStringLiteral("claude"), QStringLiteral("claude-opus-4-5"), QStringLiteral("max")), QStringLiteral("high"));
        QCOMPARE(clampEffort(QStringLiteral("claude"), QStringLiteral("claude-opus-5"), QStringLiteral("MAX")), QStringLiteral("max"));
        QCOMPARE(clampEffort(QStringLiteral("claude"), QStringLiteral("haiku"), QStringLiteral("high")), QStringLiteral("high"));
        QCOMPARE(clampEffort(QStringLiteral("claude"), QStringLiteral("claude-haiku-4-5-20251001"), QStringLiteral("high")), QString());
        QCOMPARE(clampEffort(QStringLiteral("claude"), QStringLiteral("claude-haiku-5-5"), QStringLiteral("xhigh")), QStringLiteral("xhigh"));
        QCOMPARE(clampEffort(QStringLiteral("claude"), QStringLiteral("claude-opus-5"), QString()), QString());
    }

    void translateModes_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<QString>("from");
        QTest::addColumn<QString>("to");
        QTest::addColumn<QString>("model");
        QTest::addColumn<QString>("expected");
        QTest::newRow("claude default -> cmd ask") << "default" << "claude" << "cmd" << "" << "ask";
        QTest::newRow("claude auto -> cmd accept-edits") << "auto" << "claude" << "cmd" << "" << "accept-edits";
        QTest::newRow("claude bypass -> cmd yolo") << "bypassPermissions" << "claude" << "cmd" << "" << "yolo";
        QTest::newRow("cmd yolo -> claude bypass") << "yolo" << "cmd" << "claude" << "" << "bypassPermissions";
        QTest::newRow("cmd ask -> cmd ask") << "ask" << "cmd" << "cmd" << "" << "ask";
        QTest::newRow("auto on haiku -> acceptEdits") << "auto" << "claude" << "claude" << "haiku" << "acceptEdits";
        QTest::newRow("auto on opus 5 stays") << "auto" << "claude" << "claude" << "claude-opus-5" << "auto";
        QTest::newRow("unknown mode") << "sudo" << "claude" << "cmd" << "" << "";
        QTest::newRow("claude default -> codex untrusted") << "default" << "claude" << "codex" << "" << "untrusted";
        QTest::newRow("claude acceptEdits -> codex on-failure") << "acceptEdits" << "claude" << "codex" << "" << "on-failure";
        QTest::newRow("claude auto -> codex on-request") << "auto" << "claude" << "codex" << "" << "on-request";
        QTest::newRow("claude bypass -> codex bypass") << "bypassPermissions" << "claude" << "codex" << "" << "bypass";
        QTest::newRow("claude plan -> codex plan") << "plan" << "claude" << "codex" << "" << "plan";
        QTest::newRow("codex untrusted -> claude default") << "untrusted" << "codex" << "claude" << "opus" << "default";
        QTest::newRow("codex on-failure -> cmd accept-edits") << "on-failure" << "codex" << "cmd" << "" << "accept-edits";
        QTest::newRow("codex on-request on haiku -> acceptEdits") << "on-request" << "codex" << "claude" << "haiku" << "acceptEdits";
        QTest::newRow("codex bypass -> cursor force") << "bypass" << "codex" << "cursor" << "" << "force";
        QTest::newRow("cursor allowlist -> codex on-failure") << "allowlist" << "cursor" << "codex" << "" << "on-failure";
        QTest::newRow("cursor auto-review -> codex on-request") << "auto-review" << "cursor" << "codex" << "" << "on-request";
        QTest::newRow("cmd ask -> codex untrusted") << "ask" << "cmd" << "codex" << "" << "untrusted";
    }
    void codexEffort()
    {
        QCOMPARE(effortLevels(QStringLiteral("codex"), QStringLiteral("gpt-5.4")),
                 QStringList({QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"), QStringLiteral("xhigh")}));
        QCOMPARE(defaultEffort(QStringLiteral("codex"), QStringLiteral("gpt-5.4")), QStringLiteral("medium"));
        QCOMPARE(clampEffort(QStringLiteral("codex"), QStringLiteral("gpt-5.4"), QStringLiteral("max")), QStringLiteral("xhigh"));
    }
    void translateModes()
    {
        QFETCH(QString, mode);
        QFETCH(QString, from);
        QFETCH(QString, to);
        QFETCH(QString, model);
        QFETCH(QString, expected);
        QCOMPARE(translatePermissionMode(mode, from, to, model), expected);
    }

    void contextWindow()
    {
        QCOMPARE(claudeContextWindowGuess(QStringLiteral("claude-opus-5-5")), 1000000);
        QCOMPARE(claudeContextWindowGuess(QStringLiteral("claude-sonnet-4-5")), 200000);
        QCOMPARE(claudeContextWindowGuess(QStringLiteral("claude-sonnet-4-5[1m]")), 1000000);
        QCOMPARE(claudeContextWindowGuess(QStringLiteral("haiku")), 1000000);
        QCOMPARE(claudeContextWindowGuess(QStringLiteral("claude-haiku-5-5")), 1000000);
        QCOMPARE(claudeContextWindowGuess(QStringLiteral("claude-haiku-4-5-20251001")), 200000);
        QCOMPARE(claudeContextWindowGuess(QStringLiteral("claude-3-5-haiku-20241022")), 200000);
        QCOMPARE(claudeContextWindowGuess(QStringLiteral("opus")), 1000000);
    }

    void parseCmdBundle()
    {
        // The shape of Command Code's minified table: effort-list constants, then a Map of [model, constant]
        // (or, for lists used once, [model, ["low", …]] inline).
        const QString bundle = QStringLiteral(
            "var ids={DEEPSEEK_V4_PRO:\"deepseek/deepseek-v4-pro\",K:\"x\"};" // the id appears before the table too
            "var x=1;Ab=[\"low\",\"medium\",\"high\"],$c=[\"high\",\"max\"],zz=[\"low\",\"medium\",\"high\",\"xhigh\",\"max\"];"
            "function f(){};const T=new Map([[\"deepseek/deepseek-v4-pro\",$c],[\"stealth/space-bunny-alpha\",Ab],"
            "[\"Claude-Opus-5\",zz],[\"Qwen/Qwen3.8-Max\",[\"low\",\"medium\",\"xhigh\"]],[\"unknown-const\",Qq]]);more()");
        const QHash<QString, QStringList> t = parseCmdModelTable(bundle);
        QCOMPARE(t.value(QStringLiteral("deepseek/deepseek-v4-pro")), (QStringList{"high", "max"}));
        QCOMPARE(t.value(QStringLiteral("stealth/space-bunny-alpha")), (QStringList{"low", "medium", "high"}));
        QCOMPARE(t.value(QStringLiteral("claude-opus-5")).size(), 5); // ids are lower-cased
        QCOMPARE(t.value(QStringLiteral("qwen/qwen3.8-max")), (QStringList{"low", "medium", "xhigh"})); // inline list
        QVERIFY(!t.contains(QStringLiteral("unknown-const")));
        // A bundle without the anchor model (the CLI changed shape) yields nothing, so the snapshot is used.
        QVERIFY(parseCmdModelTable(QStringLiteral("new Map([[\"a\",b]])")).isEmpty());
    }

    void autoMode()
    {
        QVERIFY(!claudeSupportsAutoMode(QStringLiteral("claude-haiku-4-5")));
        QVERIFY(!claudeSupportsAutoMode(QStringLiteral("claude-opus-4-5")));
        QVERIFY(claudeSupportsAutoMode(QStringLiteral("claude-opus-4-6")));
        learnClaudeModels({QVariantMap{{QStringLiteral("value"), QStringLiteral("custom")}, {QStringLiteral("supportsAutoMode"), false}}});
        QVERIFY(!claudeSupportsAutoMode(QStringLiteral("custom")));
    }
};

QTEST_GUILESS_MAIN(TestModelCaps)
#include "tst_modelcaps.moc"
