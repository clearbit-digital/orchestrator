// UsageLedger: the persisted spend history and its aggregation. No app, no agents: entries are made by hand.
#include "UsageLedger.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <time.h>

namespace {
using Entry = UsageLedger::Entry;

Entry entry(const QString &agent, double cost, qint64 in, qint64 out, qint64 ts, const QString &engine = QStringLiteral("claude"),
            const QString &project = QStringLiteral("/p/one"), const QString &model = QStringLiteral("sonnet"))
{
    Entry e;
    e.timestampMs = ts;
    e.agentId = agent;
    e.agentName = agent + QStringLiteral("-name");
    e.role = QStringLiteral("standalone");
    e.project = project;
    e.engine = engine;
    e.model = model;
    e.costUsd = cost;
    e.inTokens = in;
    e.outTokens = out;
    e.turns = 1;
    return e;
}

qint64 local(int y, int mo, int d, int h, int mi)
{
    return QDateTime(QDate(y, mo, d), QTime(h, mi)).toMSecsSinceEpoch();
}

QVariantMap dayRow(const QVariantMap &summary, const QString &day)
{
    for (const QVariant &v : summary.value(QStringLiteral("days")).toList())
        if (v.toMap().value(QStringLiteral("day")).toString() == day)
            return v.toMap();
    return {};
}
} // namespace

class TestUsageLedger : public QObject
{
    Q_OBJECT
    QTemporaryDir dir;
    QString file() const { return dir.filePath(QStringLiteral("ledger.jsonl")); }

private slots:
    void init() { QFile::remove(file()); }

    void appendAndReloadRoundTrip()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        {
            UsageLedger l(file());
            Entry a = entry(QStringLiteral("a1"), 0.5, 1000, 200, now - 5000);
            a.cachedTokens = 700;
            a.role = QStringLiteral("goal");
            QVERIFY(l.record(a));
            QVERIFY(l.record(entry(QStringLiteral("a2"), 0, 300, 50, now, QStringLiteral("cmd"), QStringLiteral("/p/two"), QStringLiteral("m"))));
        }
        UsageLedger back(file());
        QCOMPARE(back.entries().size(), 2);
        const Entry &a = back.entries().at(0);
        QCOMPARE(a.agentId, QStringLiteral("a1"));
        QCOMPARE(a.agentName, QStringLiteral("a1-name"));
        QCOMPARE(a.role, QStringLiteral("goal"));
        QCOMPARE(a.project, QStringLiteral("/p/one"));
        QCOMPARE(a.engine, QStringLiteral("claude"));
        QCOMPARE(a.model, QStringLiteral("sonnet"));
        QCOMPARE(a.costUsd, 0.5);
        QCOMPARE(a.inTokens, qint64(1000));
        QCOMPARE(a.outTokens, qint64(200));
        QCOMPARE(a.cachedTokens, qint64(700));
        QCOMPARE(a.turns, 1);
        QCOMPARE(a.timestampMs, now - 5000);
        QCOMPARE(back.entries().at(1).engine, QStringLiteral("cmd"));
    }

    void corruptLastLineIsTolerated()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        {
            UsageLedger l(file());
            l.record(entry(QStringLiteral("a1"), 1, 10, 10, now));
            l.record(entry(QStringLiteral("a2"), 2, 10, 10, now));
        }
        { // a crash in the middle of the next write
            QFile f(file());
            QVERIFY(f.open(QIODevice::Append));
            f.write("{\"t\":123,\"agent\":\"a3\",\"co");
        }
        UsageLedger l(file());
        QCOMPARE(l.entries().size(), 2);
        // the next entry must not be glued onto the cut-off line
        QVERIFY(l.record(entry(QStringLiteral("a4"), 4, 10, 10, now)));
        UsageLedger again(file());
        QCOMPARE(again.entries().size(), 3);
        QCOMPARE(again.entries().last().agentId, QStringLiteral("a4"));
    }

    void allZeroEntryIsNotRecorded()
    {
        UsageLedger l(file());
        QSignalSpy spy(&l, &UsageLedger::recorded);
        QVERIFY(!l.record(entry(QStringLiteral("a1"), 0, 0, 0, 1000)));
        QCOMPARE(l.entries().size(), 0);
        QCOMPARE(spy.count(), 0);
        QVERIFY(!QFile::exists(file()));
        QVERIFY(l.record(entry(QStringLiteral("a1"), 0, 0, 3, 1000)));
        QCOMPARE(spy.count(), 1);
    }

    void daysBucketByLocalMidnightAcrossDst()
    {
        // Europe/Berlin: 2026-03-29 has 23 hours (clocks 02:00 -> 03:00), 2026-10-25 has 25.
        if (QDateTime(QDate(2026, 3, 30), QTime(0, 0)).toMSecsSinceEpoch() - QDateTime(QDate(2026, 3, 29), QTime(0, 0)).toMSecsSinceEpoch() != 23 * 3600000)
            QSKIP("tz database has no Europe/Berlin");
        UsageLedger l;
        l.record(entry(QStringLiteral("a"), 1, 10, 0, local(2026, 3, 28, 23, 59)));
        l.record(entry(QStringLiteral("a"), 2, 10, 0, local(2026, 3, 29, 0, 0)));
        l.record(entry(QStringLiteral("a"), 4, 10, 0, local(2026, 3, 29, 23, 59)));
        l.record(entry(QStringLiteral("a"), 8, 10, 0, local(2026, 3, 30, 0, 0)));
        const QVariantMap s = l.summary(local(2026, 3, 28, 0, 0), local(2026, 3, 31, 0, 0));
        QCOMPARE(dayRow(s, QStringLiteral("2026-03-28")).value(QStringLiteral("costUsd")).toDouble(), 1.0);
        QCOMPARE(dayRow(s, QStringLiteral("2026-03-29")).value(QStringLiteral("costUsd")).toDouble(), 6.0);
        QCOMPARE(dayRow(s, QStringLiteral("2026-03-30")).value(QStringLiteral("costUsd")).toDouble(), 8.0);
        QCOMPARE(s.value(QStringLiteral("days")).toList().size(), 3);
        QCOMPARE(dayRow(s, QStringLiteral("2026-03-30")).value(QStringLiteral("dayMs")).toLongLong() - dayRow(s, QStringLiteral("2026-03-29")).value(QStringLiteral("dayMs")).toLongLong(),
                 qint64(23 * 3600000));

        // the autumn day is 25 hours long: 00:30 and 23:30 are both that day
        UsageLedger f;
        f.record(entry(QStringLiteral("a"), 1, 10, 0, local(2026, 10, 25, 0, 30)));
        f.record(entry(QStringLiteral("a"), 2, 10, 0, local(2026, 10, 25, 23, 30)));
        f.record(entry(QStringLiteral("a"), 4, 10, 0, local(2026, 10, 26, 0, 30)));
        const QVariantMap fs = f.summary(0, 0);
        QCOMPARE(dayRow(fs, QStringLiteral("2026-10-25")).value(QStringLiteral("costUsd")).toDouble(), 3.0);
        QCOMPARE(dayRow(fs, QStringLiteral("2026-10-26")).value(QStringLiteral("costUsd")).toDouble(), 4.0);
    }

    void emptyDaysInsideTheRangeAreListed()
    {
        UsageLedger l;
        l.record(entry(QStringLiteral("a"), 1, 10, 0, local(2026, 5, 1, 12, 0)));
        l.record(entry(QStringLiteral("a"), 1, 10, 0, local(2026, 5, 4, 12, 0)));
        const QVariantMap s = l.summary(0, local(2026, 5, 5, 0, 0));
        const QVariantList days = s.value(QStringLiteral("days")).toList();
        QCOMPARE(days.size(), 4);
        QCOMPARE(days.at(1).toMap().value(QStringLiteral("costUsd")).toDouble(), 0.0);
        QVERIFY(!days.at(1).toMap().value(QStringLiteral("tokensOnly")).toBool());
    }

    void rangeAndProjectFilter()
    {
        UsageLedger l;
        l.record(entry(QStringLiteral("a"), 1, 100, 10, local(2026, 5, 1, 12, 0), QStringLiteral("claude"), QStringLiteral("/p/one")));
        l.record(entry(QStringLiteral("b"), 2, 200, 20, local(2026, 5, 2, 12, 0), QStringLiteral("claude"), QStringLiteral("/p/two")));
        l.record(entry(QStringLiteral("c"), 4, 400, 40, local(2026, 5, 3, 12, 0), QStringLiteral("claude"), QStringLiteral("/p/one")));
        auto totals = [&](qint64 from, qint64 to, const QString &p) { return l.summary(from, to, p).value(QStringLiteral("totals")).toMap(); };
        QCOMPARE(totals(0, 0, {}).value(QStringLiteral("costUsd")).toDouble(), 7.0);
        QCOMPARE(totals(0, 0, {}).value(QStringLiteral("agentsCount")).toInt(), 3);
        QCOMPARE(totals(0, 0, QStringLiteral("/p/one")).value(QStringLiteral("costUsd")).toDouble(), 5.0);
        QCOMPARE(totals(0, 0, QStringLiteral("/p/one")).value(QStringLiteral("agentsCount")).toInt(), 2);
        QCOMPARE(totals(0, 0, QStringLiteral("/p/two")).value(QStringLiteral("inTokens")).toLongLong(), qint64(200));
        QCOMPARE(totals(0, 0, QStringLiteral("/nowhere")).value(QStringLiteral("agentsCount")).toInt(), 0);
        QCOMPARE(totals(local(2026, 5, 2, 0, 0), local(2026, 5, 3, 0, 0), {}).value(QStringLiteral("costUsd")).toDouble(), 2.0);
        const QVariantMap s = l.summary(0, 0, QStringLiteral("/p/one"));
        QCOMPARE(s.value(QStringLiteral("projects")).toList().size(), 1);
    }

    void topAgentsAreOrderedAndCappedAtTen()
    {
        UsageLedger l;
        const qint64 t = local(2026, 5, 1, 12, 0);
        for (int i = 0; i < 12; ++i)
            l.record(entry(QStringLiteral("agent%1").arg(i, 2, 10, QLatin1Char('0')), i + 1, 10, 10, t)); // cost 1..12
        l.record(entry(QStringLiteral("agent00"), 0.5, 10, 10, t));           // agent00: 1.5 in total, still last of the 12
        // tokens-only agents rank by tokens, after any with cost; equal cost+tokens: by id
        l.record(entry(QStringLiteral("zz-small"), 0, 5, 5, t, QStringLiteral("cmd")));
        l.record(entry(QStringLiteral("zz-big"), 0, 500, 5, t, QStringLiteral("cmd")));
        const QVariantList top = l.summary(0, 0).value(QStringLiteral("agents")).toList();
        QCOMPARE(top.size(), 10);
        QCOMPARE(top.first().toMap().value(QStringLiteral("agentId")).toString(), QStringLiteral("agent11"));
        QCOMPARE(top.at(1).toMap().value(QStringLiteral("agentId")).toString(), QStringLiteral("agent10"));
        QCOMPARE(top.last().toMap().value(QStringLiteral("agentId")).toString(), QStringLiteral("agent02"));
        for (int i = 1; i < top.size(); ++i)
            QVERIFY(top.at(i - 1).toMap().value(QStringLiteral("costUsd")).toDouble() >= top.at(i).toMap().value(QStringLiteral("costUsd")).toDouble());

        UsageLedger u;
        u.record(entry(QStringLiteral("b"), 0, 5, 5, t, QStringLiteral("cmd")));
        u.record(entry(QStringLiteral("a"), 0, 5, 5, t, QStringLiteral("cmd")));
        u.record(entry(QStringLiteral("big"), 0, 900, 5, t, QStringLiteral("cmd")));
        u.record(entry(QStringLiteral("paid"), 0.01, 1, 1, t));
        const QVariantList order = u.summary(0, 0).value(QStringLiteral("agents")).toList();
        QCOMPARE(order.at(0).toMap().value(QStringLiteral("agentId")).toString(), QStringLiteral("paid"));
        QCOMPARE(order.at(1).toMap().value(QStringLiteral("agentId")).toString(), QStringLiteral("big"));
        QCOMPARE(order.at(2).toMap().value(QStringLiteral("agentId")).toString(), QStringLiteral("a"));
        QCOMPARE(order.at(3).toMap().value(QStringLiteral("agentId")).toString(), QStringLiteral("b"));
        QVERIFY(order.at(1).toMap().value(QStringLiteral("tokensOnly")).toBool());
        QVERIFY(!order.at(0).toMap().value(QStringLiteral("tokensOnly")).toBool());
    }

    void costKnownShareCountsOnlyUsdEngines()
    {
        UsageLedger l;
        const qint64 t = local(2026, 5, 1, 12, 0);
        QCOMPARE(l.summary(0, 0).value(QStringLiteral("totals")).toMap().value(QStringLiteral("costKnownShare")).toDouble(), 1.0); // nothing unknown
        l.record(entry(QStringLiteral("a"), 3, 700, 100, t, QStringLiteral("claude")));  // 800 tokens with USD
        l.record(entry(QStringLiteral("b"), 0, 900, 100, t, QStringLiteral("cmd")));     // 1000 without
        l.record(entry(QStringLiteral("c"), 0, 150, 50, t, QStringLiteral("codex")));    // 200 without
        l.record(entry(QStringLiteral("d"), 0, 0, 0, t, QStringLiteral("cursor")));      // ignored: all zero
        const QVariantMap s = l.summary(0, 0);
        QCOMPARE(s.value(QStringLiteral("totals")).toMap().value(QStringLiteral("costKnownShare")).toDouble(), 800.0 / 2000.0);
        // engine rows: claude has USD, the others are tokens only
        for (const QVariant &v : s.value(QStringLiteral("engines")).toList()) {
            const QVariantMap r = v.toMap();
            QCOMPARE(r.value(QStringLiteral("tokensOnly")).toBool(), r.value(QStringLiteral("key")).toString() != QLatin1String("claude"));
        }
        QCOMPARE(s.value(QStringLiteral("models")).toList().size(), 3);
        // a day with only tokens-only spend is flagged
        QVERIFY(!dayRow(s, QStringLiteral("2026-05-01")).value(QStringLiteral("tokensOnly")).toBool()); // it has the claude cost
        UsageLedger only;
        only.record(entry(QStringLiteral("b"), 0, 10, 10, t, QStringLiteral("cmd")));
        QVERIFY(dayRow(only.summary(0, 0), QStringLiteral("2026-05-01")).value(QStringLiteral("tokensOnly")).toBool());
        QCOMPARE(only.summary(0, 0).value(QStringLiteral("totals")).toMap().value(QStringLiteral("costKnownShare")).toDouble(), 0.0);
    }

    void retentionDropsOldEntriesWhenLoadingAndCompacting()
    {
        const qint64 now = local(2027, 6, 1, 12, 0);
        const qint64 day = 86400000;
        {
            UsageLedger l(file());
            l.record(entry(QStringLiteral("old"), 1, 10, 10, now - 401 * day));
            l.record(entry(QStringLiteral("edge"), 1, 10, 10, now - 399 * day));
            l.record(entry(QStringLiteral("new"), 1, 10, 10, now - day));
        }
        {
            UsageLedger l(file()); // the real clock is earlier than these, so it keeps all three; reload(now) applies the retention
            l.reload(now);
            QCOMPARE(l.entries().size(), 2);
            QCOMPARE(l.entries().at(0).agentId, QStringLiteral("edge"));
        }
        // the file itself was rewritten without the old line
        QFile f(file());
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll().count('\n'), 2);
        f.close();

        UsageLedger c(file());
        c.reload(now);
        QCOMPARE(c.compact(now + 10 * day), 1); // "edge" is now 409 days old
        QCOMPARE(c.entries().size(), 1);
        UsageLedger after(file());
        after.reload(now + 10 * day);
        QCOMPARE(after.entries().size(), 1);
        QCOMPARE(after.entries().at(0).agentId, QStringLiteral("new"));
        QCOMPARE(c.compact(now + 10 * day), 0);
    }

    void reloadPicksUpWhatAnotherInstanceWrote()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        UsageLedger a(file());
        a.record(entry(QStringLiteral("a1"), 1, 10, 10, now));
        UsageLedger b(file()); // the server taking over
        QCOMPARE(b.entries().size(), 1);
        a.record(entry(QStringLiteral("a2"), 1, 10, 10, now));
        b.reload();
        b.reload(); // adopting twice adds nothing
        QCOMPARE(b.entries().size(), 2);
    }

    void spendForAgentsSumsTheirEntries()
    {
        UsageLedger l;
        const qint64 t = local(2026, 5, 1, 12, 0);
        l.record(entry(QStringLiteral("a"), 1.5, 100, 10, t));
        l.record(entry(QStringLiteral("a"), 0.5, 50, 5, t));
        l.record(entry(QStringLiteral("b"), 0, 7, 3, t, QStringLiteral("cmd")));
        l.record(entry(QStringLiteral("c"), 9, 9, 9, t));
        const QVariantMap s = l.spendForAgents({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("gone")});
        QCOMPARE(s.value(QStringLiteral("costUsd")).toDouble(), 2.0);
        QCOMPARE(s.value(QStringLiteral("inTokens")).toLongLong(), qint64(157));
        QCOMPARE(s.value(QStringLiteral("outTokens")).toLongLong(), qint64(18));
        QCOMPARE(s.value(QStringLiteral("entries")).toInt(), 3);
        QVERIFY(l.spendForAgents({}).value(QStringLiteral("entries")).toInt() == 0);
    }
};

int main(int argc, char **argv)
{
    qputenv("TZ", "Europe/Berlin"); // DST cases below
    tzset();
    QCoreApplication app(argc, argv);
    TestUsageLedger tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_usageledger.moc"
