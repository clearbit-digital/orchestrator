// TranscriptModel::toMarkdown — the conversation as markdown: sections, compact tool lines,
// capped outputs, blockquotes, row ranges.
// TranscriptModel::toTrainingJson — structured messages for datasets, nothing cut off.
// TranscriptModel::search — the rows the find bar jumps to; searchHits — snippets for Search all chats.
#include "TranscriptModel.h"

#include <QJsonObject>
#include <QtTest>

namespace {

TranscriptItem item(const QString &kind, const QString &text)
{
    TranscriptItem t;
    t.kind = kind;
    t.text = text;
    return t;
}

TranscriptItem tool(const QString &name, const QString &summary, const QString &output,
                    const QString &status = QStringLiteral("done"))
{
    TranscriptItem t;
    t.kind = QStringLiteral("tool");
    t.toolName = name;
    t.toolSummary = summary;
    t.toolOutput = output;
    t.toolStatus = status;
    return t;
}

} // namespace

class TestTranscript : public QObject
{
    Q_OBJECT

private slots:
    void empty()
    {
        TranscriptModel m;
        QCOMPARE(m.toMarkdown(), QStringLiteral("\n"));
    }

    void rolesAndSections()
    {
        TranscriptModel m;
        m.append(item(QStringLiteral("system"), QStringLiteral("Session started")));
        m.append(item(QStringLiteral("user"), QStringLiteral("Fix the login flow")));
        m.append(item(QStringLiteral("assistant"), QStringLiteral("On it — the cookies are in `session.ts`.")));
        m.append(tool(QStringLiteral("Edit"), QStringLiteral("server/auth/session.ts"), QStringLiteral("edited")));
        m.append(item(QStringLiteral("error"), QStringLiteral("engine exited with 1")));
        m.append(item(QStringLiteral("result"), QString()));

        const QString md = m.toMarkdown();
        QVERIFY(md.contains(QStringLiteral("_Session started_")));
        QVERIFY(md.contains(QStringLiteral("## You\n\nFix the login flow")));
        QVERIFY(md.contains(QStringLiteral("## Assistant\n\nOn it")));
        QVERIFY(md.contains(QStringLiteral("`Edit: server/auth/session.ts`")));
        QVERIFY(md.contains(QStringLiteral("> **Error**: engine exited with 1")));
        QVERIFY(!md.contains(QStringLiteral("## Result")));
        // one heading per speaker run, and exactly one trailing newline
        QCOMPARE(md.count(QStringLiteral("## Assistant")), 1);
        QVERIFY(md.endsWith(QLatin1Char('\n')));
        QVERIFY(!md.endsWith(QStringLiteral("\n\n")));
    }

    void thinkingIsItsOwnSection()
    {
        TranscriptModel m;
        m.append(item(QStringLiteral("thinking"), QStringLiteral("Two surfaces here")));
        m.append(item(QStringLiteral("assistant"), QStringLiteral("Plan first")));
        m.append(item(QStringLiteral("thinking"), QStringLiteral("And a second thought")));
        const QString md = m.toMarkdown();
        QVERIFY(md.contains(QStringLiteral("## Thinking\n\nTwo surfaces here")));
        QCOMPARE(md.count(QStringLiteral("## Thinking")), 2);
    }

    void longToolOutputIsCapped()
    {
        TranscriptModel m;
        QStringList output;
        for (int i = 1; i <= 60; ++i)
            output << QStringLiteral("line %1").arg(i);
        m.append(tool(QStringLiteral("Bash"), QStringLiteral("make test"), output.join(QLatin1Char('\n'))));

        const QString md = m.toMarkdown();
        QVERIFY(md.contains(QStringLiteral("line 1\n")));
        QVERIFY(md.contains(QStringLiteral("line 40\n")));
        QVERIFY(!md.contains(QStringLiteral("line 41")));
        QVERIFY(md.contains(QStringLiteral("… 20 more lines")));
    }

    void busAndPermissionsAreQuoted()
    {
        TranscriptModel m;
        TranscriptItem bus;
        bus.kind = QStringLiteral("bus");
        bus.fromName = QStringLiteral("backend");
        bus.toName = QStringLiteral("orchestrator");
        bus.direction = QStringLiteral("in");
        bus.text = QStringLiteral("Done with\nthe callback");
        m.append(bus);
        TranscriptItem perm;
        perm.kind = QStringLiteral("permission");
        perm.toolName = QStringLiteral("Bash");
        perm.permissionState = QStringLiteral("pending");
        perm.toolSummary = QStringLiteral("npm test");
        m.append(perm);

        const QString md = m.toMarkdown();
        QVERIFY(md.contains(QStringLiteral("> **backend → orchestrator**: Done with\n> the callback")));
        QVERIFY(md.contains(QStringLiteral("> Bash (pending) — npm test")));
    }

    void rowRange()
    {
        TranscriptModel m;
        m.append(item(QStringLiteral("user"), QStringLiteral("first")));
        m.append(item(QStringLiteral("assistant"), QStringLiteral("one")));
        m.append(item(QStringLiteral("user"), QStringLiteral("second")));
        m.append(item(QStringLiteral("assistant"), QStringLiteral("two")));

        QCOMPARE(m.toMarkdown(2, 3), QStringLiteral("## You\n\nsecond\n\n## Assistant\n\ntwo\n"));
        QCOMPARE(m.toMarkdown(0, 0), QStringLiteral("## You\n\nfirst\n"));
        // out-of-range rows are clamped, not read
        QCOMPARE(m.toMarkdown(-5, 99), m.toMarkdown());
        QVERIFY(m.toMarkdown(3, 1).isEmpty() || m.toMarkdown(3, 1) == QStringLiteral("\n"));
    }

    void searchFindsEveryKind()
    {
        TranscriptModel m;
        m.append(item(QStringLiteral("user"), QStringLiteral("Fix the login flow")));
        m.append(item(QStringLiteral("assistant"), QStringLiteral("The LOGIN cookie is in session.ts")));
        m.append(tool(QStringLiteral("Bash"), QStringLiteral("make login"), QStringLiteral("done")));
        m.append(tool(QStringLiteral("Edit"), QStringLiteral("server/auth/login.ts"), QStringLiteral("edited")));

        const QVariantList rows = m.search(QStringLiteral("login"));
        QCOMPARE(rows.size(), 4);
        QCOMPARE(rows.at(0).toInt(), 0); // "login" in the prompt
        QCOMPARE(rows.at(1).toInt(), 1); // ... and in the reply (case-insensitive)
        QCOMPARE(rows.at(2).toInt(), 2); // tool name is "Bash": matches the summary
        QCOMPARE(rows.at(3).toInt(), 3); // matches the summary, not the name
    }

    void searchCaseSensitivityAndMisses()
    {
        TranscriptModel m;
        m.append(item(QStringLiteral("user"), QStringLiteral("Alpha")));
        m.append(item(QStringLiteral("assistant"), QStringLiteral("alpha beta")));
        m.append(item(QStringLiteral("error"), QStringLiteral("nothing here")));

        QCOMPARE(m.search(QStringLiteral("alpha"), true).size(), 1);
        QCOMPARE(m.search(QStringLiteral("ALPHA")).size(), 2);
        QVERIFY(m.search(QStringLiteral("gamma")).isEmpty());
        QVERIFY(m.search(QString()).isEmpty());
    }

    void searchIsCapped()
    {
        TranscriptModel m;
        for (int i = 0; i < 2500; ++i)
            m.append(item(QStringLiteral("user"), QStringLiteral("hit %1").arg(i)));

        const QVariantList rows = m.search(QStringLiteral("hit"));
        QCOMPARE(rows.size(), 2000);
        QCOMPARE(rows.last().toInt(), 1999); // the first matches, in order
    }

    void searchHitsCarryTurnAndSnippet()
    {
        TranscriptModel m;
        m.append(item(QStringLiteral("system"), QStringLiteral("login mentioned before any prompt")));
        m.append(item(QStringLiteral("user"), QStringLiteral("hello")));
        m.append(item(QStringLiteral("user"), QStringLiteral("line one\n") + QString(100, u'x') + QStringLiteral(" NeedLe ") + QString(100, u'y')));
        m.append(tool(QStringLiteral("Bash"), QStringLiteral("ls"), QStringLiteral("needle in output")));

        const QVariantList hits = m.searchHits(QStringLiteral("needle"), 10);
        QCOMPARE(hits.size(), 2);
        const QVariantMap a = hits.at(0).toMap();
        QCOMPARE(a.value(QStringLiteral("row")).toInt(), 2);
        QCOMPARE(a.value(QStringLiteral("turn")).toInt(), 2);
        const QString snip = a.value(QStringLiteral("snippet")).toString();
        QVERIFY(!snip.contains(u'\n'));
        QVERIFY(snip.startsWith(u'…') && snip.endsWith(u'…'));
        QCOMPARE(snip.mid(a.value(QStringLiteral("matchStart")).toInt(), a.value(QStringLiteral("matchLength")).toInt()).toLower(),
                 QStringLiteral("needle"));
        QCOMPARE(hits.at(1).toMap().value(QStringLiteral("row")).toInt(), 3);
        QCOMPARE(m.searchHits(QStringLiteral("login"), 10).at(0).toMap().value(QStringLiteral("turn")).toInt(), 0);
        QCOMPARE(m.searchHits(QStringLiteral("needle"), 1).size(), 1);
    }

    void trainingJson()
    {
        TranscriptModel m;
        m.append(item(QStringLiteral("system"), QStringLiteral("Session started")));
        m.append(item(QStringLiteral("user"), QStringLiteral("List the files")));
        m.append(item(QStringLiteral("thinking"), QStringLiteral("ls will do")));
        TranscriptItem t = tool(QStringLiteral("Bash"), QStringLiteral("ls"), QStringLiteral("a\nb"));
        t.toolInput = QStringLiteral("{\n  \"command\": \"ls\"\n}");
        m.append(t);
        QString longOut;
        for (int i = 0; i < 100; ++i)
            longOut += QStringLiteral("line %1\n").arg(i);
        m.append(tool(QStringLiteral("Read"), QStringLiteral("big.txt"), longOut));
        m.append(item(QStringLiteral("assistant"), QStringLiteral("Two files: a and b.")));
        TranscriptItem bus = item(QStringLiteral("bus"), QStringLiteral("status?"));
        bus.fromName = QStringLiteral("lead");
        bus.toName = QStringLiteral("me");
        bus.direction = QStringLiteral("in");
        m.append(bus);
        m.append(item(QStringLiteral("error"), QStringLiteral("boom")));
        m.append(item(QStringLiteral("result"), QString()));

        const QJsonArray a = m.toTrainingJson();
        QCOMPARE(a.size(), 6); // system, error and result are left out
        QCOMPARE(a[0].toObject().value(QStringLiteral("role")).toString(), QStringLiteral("user"));
        QCOMPARE(a[0].toObject().value(QStringLiteral("content")).toString(), QStringLiteral("List the files"));
        QCOMPARE(a[1].toObject().value(QStringLiteral("type")).toString(), QStringLiteral("thinking"));
        const QJsonObject call = a[2].toObject();
        QCOMPARE(call.value(QStringLiteral("type")).toString(), QStringLiteral("tool_call"));
        QCOMPARE(call.value(QStringLiteral("input")).toObject().value(QStringLiteral("command")).toString(), QStringLiteral("ls"));
        QCOMPARE(call.value(QStringLiteral("output")).toString(), QStringLiteral("a\nb"));
        QCOMPARE(a[3].toObject().value(QStringLiteral("output")).toString(), longOut); // not capped like the markdown
        QCOMPARE(a[4].toObject().value(QStringLiteral("role")).toString(), QStringLiteral("assistant"));
        const QJsonObject msg = a[5].toObject();
        QCOMPARE(msg.value(QStringLiteral("role")).toString(), QStringLiteral("user"));
        QCOMPARE(msg.value(QStringLiteral("type")).toString(), QStringLiteral("agent_message"));
        QCOMPARE(msg.value(QStringLiteral("from")).toString(), QStringLiteral("lead"));
    }
};

QTEST_GUILESS_MAIN(TestTranscript)
#include "tst_transcript.moc"