// UiUtil (QML `Ui`): markdown segmentation, HTML escaping, link safety, file URLs, diff, fuzzy match.
#include "UiUtil.h"

#include <QtTest>

class TestUiUtil : public QObject
{
    Q_OBJECT
    UiUtil ui;

private slots:
    void markdownSplitsCodeFences()
    {
        const QVariantList segs = ui.markdown(QStringLiteral("Intro **bold**\n\n```cpp\nint x = 1;\n```\nAfter"));
        QCOMPARE(segs.size(), 3);
        QCOMPARE(segs[0].toMap().value(QStringLiteral("type")).toString(), QStringLiteral("md"));
        QVERIFY(segs[0].toMap().value(QStringLiteral("html")).toString().contains(QStringLiteral("bold")));
        const QVariantMap code = segs[1].toMap();
        QCOMPARE(code.value(QStringLiteral("type")).toString(), QStringLiteral("code"));
        QCOMPARE(code.value(QStringLiteral("lang")).toString(), QStringLiteral("cpp"));
        QCOMPARE(code.value(QStringLiteral("code")).toString(), QStringLiteral("int x = 1;"));
        QCOMPARE(segs[2].toMap().value(QStringLiteral("type")).toString(), QStringLiteral("md"));
    }

    void markdownUnclosedFenceIsCode()
    {
        // While a reply streams in, an open fence is still shown as code.
        const QVariantList segs = ui.markdown(QStringLiteral("~~~\nstill typing"));
        QCOMPARE(segs.size(), 1);
        QCOMPARE(segs[0].toMap().value(QStringLiteral("code")).toString(), QStringLiteral("still typing"));
    }

    void markdownNeverPassesRawHtml()
    {
        const QVariantList segs = ui.markdown(QStringLiteral("<img src=x onerror=alert(1)> <script>bad()</script>"));
        QCOMPARE(segs.size(), 1);
        const QString html = segs[0].toMap().value(QStringLiteral("html")).toString();
        QVERIFY2(!html.contains(QStringLiteral("<script")), qPrintable(html));
        QVERIFY2(!html.contains(QStringLiteral("<img")), qPrintable(html));
    }

    void inlineHtmlEscapes()
    {
        const QString html = ui.inlineHtml(QStringLiteral("a <b>x</b> & `code<>` **strong**"));
        QVERIFY(html.contains(QStringLiteral("&lt;b&gt;")));
        QVERIFY(html.contains(QStringLiteral("&amp;")));
        QVERIFY(html.contains(QStringLiteral("code&lt;&gt;")));
        QVERIFY(html.contains(QStringLiteral("<b>strong</b>")));
        QCOMPARE(ui.escapeHtml(QStringLiteral("<a href=\"x\">")), QStringLiteral("&lt;a href=&quot;x&quot;&gt;"));
    }

    void plainText_data()
    {
        QTest::addColumn<QString>("md");
        QTest::addColumn<QString>("plain");
        QTest::newRow("inline code") << "Using `expiresAt` to refresh" << "Using expiresAt to refresh";
        QTest::newRow("code span keeps markup chars") << "call `__init__` and `a*b*c`" << "call __init__ and a*b*c";
        QTest::newRow("double-backtick span") << "``x ` y``" << "x ` y";
        QTest::newRow("fence dropped, code kept") << "Run:\n```bash\nmake -j8\n# not a heading\n```\nDone." << "Run:\nmake -j8\n# not a heading\nDone.";
        QTest::newRow("unclosed fence") << "```\ncode **here**" << "code **here**";
        QTest::newRow("emphasis") << "**bold**, *it*, _it_, ~~gone~~" << "bold, it, it, gone";
        QTest::newRow("snake_case kept") << "set my_var_name and 2 * 3 * 4" << "set my_var_name and 2 * 3 * 4";
        QTest::newRow("heading") << "## Summary ##\nText" << "Summary\nText";
        QTest::newRow("hash in text kept") << "issue #42 and C#" << "issue #42 and C#";
        QTest::newRow("quote") << "> quoted **line**" << "quoted line";
        QTest::newRow("bullets") << "* one\n+ two\n- three\n1. four" << "- one\n- two\n- three\n1. four";
        QTest::newRow("link") << "see [the docs](https://x.dev/a) or https://y.dev" << "see the docs (https://x.dev/a) or https://y.dev";
        QTest::newRow("bare link text") << "[https://x.dev](https://x.dev) <https://z.dev>" << "https://x.dev https://z.dev";
        QTest::newRow("image") << "![diagram](a.png)" << "diagram";
        QTest::newRow("rule") << "above\n---\nbelow" << "above\n\nbelow";
        QTest::newRow("escapes") << "1\\. not a list \\*star\\*" << "1. not a list *star*";
    }
    void plainText()
    {
        QFETCH(QString, md);
        QFETCH(QString, plain);
        QCOMPARE(ui.plainText(md), plain);
    }

    void webLinks_data()
    {
        QTest::addColumn<QString>("url");
        QTest::addColumn<bool>("web");
        QTest::newRow("https") << "https://example.com/a?b=1#c" << true;
        QTest::newRow("http") << "http://localhost:8080/" << true;
        QTest::newRow("mailto") << "mailto:someone@example.com" << true;
        QTest::newRow("upper-case scheme") << "HTTPS://example.com" << true;
        QTest::newRow("file") << "file:///etc/passwd" << false;
        QTest::newRow("custom scheme") << "steam://run/123" << false;
        QTest::newRow("javascript") << "javascript:alert(1)" << false;
        QTest::newRow("relative path") << "src/main.cpp" << false;
        QTest::newRow("no host") << "https:///path" << false;
        QTest::newRow("empty") << "" << false;
    }
    void webLinks()
    {
        QFETCH(QString, url);
        QFETCH(bool, web);
        QCOMPARE(ui.isWebLink(url), web);
    }

    void fileUrlEncodes()
    {
        const QUrl u = ui.fileUrl(QStringLiteral("/tmp/my shots/#1 100%.png"));
        QCOMPARE(u.scheme(), QStringLiteral("file"));
        QCOMPARE(u.toLocalFile(), QStringLiteral("/tmp/my shots/#1 100%.png")); // round-trips, '#' isn't a fragment
        QVERIFY(u.fragment().isEmpty());
        QVERIFY(ui.fileUrl(QString()).isEmpty());
    }

    void diffLines()
    {
        const QVariantList d = ui.diff(QStringLiteral("a\nb\nc"), QStringLiteral("a\nB\nc"));
        QStringList kinds;
        for (const QVariant &v : d)
            kinds << v.toMap().value(QStringLiteral("t")).toString();
        QVERIFY(kinds.contains(QStringLiteral("del")));
        QVERIFY(kinds.contains(QStringLiteral("add")));
        QCOMPARE(kinds.count(QStringLiteral("ctx")), 2);
    }

    void fuzzy()
    {
        QVERIFY(ui.fuzzyScore(QStringLiteral("orc"), QStringLiteral("orchestrator")) >= 0);
        QCOMPARE(ui.fuzzyScore(QStringLiteral("xyz"), QStringLiteral("orchestrator")), -1);
        QVERIFY(ui.fuzzyScore(QStringLiteral("orch"), QStringLiteral("orchestrator"))
                > ui.fuzzyScore(QStringLiteral("orch"), QStringLiteral("o-r-c-h")));
    }
};

QTEST_MAIN(TestUiUtil)
#include "tst_uiutil.moc"
