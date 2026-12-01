#include "CursorUsage.h"

#include <QJsonDocument>
#include <QtTest>

class TestCursorUsage : public QObject
{
    Q_OBJECT

private slots:
    void hitLimit()
    {
        const QJsonObject period = QJsonDocument::fromJson(
            "{\"billingCycleEnd\":\"1792301792000\",\"planUsage\":{"
            "\"totalSpend\":12820,\"includedSpend\":2000,\"bonusSpend\":10820,\"limit\":2000,"
            "\"remainingBonus\":false,\"autoPercentUsed\":24.7,\"apiPercentUsed\":37.8,\"totalPercentUsed\":25.9},"
            "\"displayMessage\":\"You've hit your usage limit\"}").object();
        const QJsonObject plan = QJsonDocument::fromJson("{\"planInfo\":{\"planName\":\"Pro\"}}").object();
        const QJsonObject stripe = QJsonDocument::fromJson("{\"subscriptionStatus\":\"active\"}").object();
        const QVariantMap u = CursorUsage::parse(period, plan, stripe);
        QCOMPARE(u.value(QStringLiteral("plan")).toString(), QStringLiteral("Pro"));
        QCOMPARE(u.value(QStringLiteral("planStatus")).toString(), QStringLiteral("active"));
        QCOMPARE(u.value(QStringLiteral("includedPercent")).toDouble(), 100.0);
        QCOMPARE(u.value(QStringLiteral("includedSpendCents")).toDouble(), 2000.0);
        QCOMPARE(u.value(QStringLiteral("bonusSpendCents")).toDouble(), 10820.0);
        QCOMPARE(u.value(QStringLiteral("limitCents")).toDouble(), 2000.0);
        QCOMPARE(u.value(QStringLiteral("autoPercent")).toDouble(), 24.7);
        QCOMPARE(u.value(QStringLiteral("apiPercent")).toDouble(), 37.8);
        QCOMPARE(u.value(QStringLiteral("totalPercent")).toDouble(), 25.9);
        QVERIFY(u.value(QStringLiteral("limited")).toBool());
        QCOMPARE(u.value(QStringLiteral("message")).toString(), QStringLiteral("You've hit your usage limit"));
        QVERIFY(u.value(QStringLiteral("resetsAt")).toDateTime().isValid());
    }

    void bonusStillOpen()
    {
        const QJsonObject period = QJsonDocument::fromJson(
            "{\"planUsage\":{\"includedSpend\":2000,\"limit\":2000,\"remainingBonus\":true,\"bonusSpend\":400}}").object();
        const QVariantMap u = CursorUsage::parse(period, {}, {});
        QCOMPARE(u.value(QStringLiteral("includedPercent")).toDouble(), 100.0);
        QVERIFY(!u.value(QStringLiteral("limited")).toBool());
    }

    void onDemand()
    {
        const QJsonObject period = QJsonDocument::fromJson(
            "{\"planUsage\":{\"totalPercentUsed\":10},"
            "\"spendLimitUsage\":{\"individualLimit\":5000,\"individualUsed\":1250}}").object();
        const QVariantMap u = CursorUsage::parse(period, {}, {});
        QCOMPARE(u.value(QStringLiteral("onDemandPercent")).toDouble(), 25.0);
        QVERIFY(!u.contains(QStringLiteral("includedPercent")));
    }

    void empty()
    {
        QVERIFY(CursorUsage::parse({}, {}, {}).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestCursorUsage)
#include "tst_cursorusage.moc"
