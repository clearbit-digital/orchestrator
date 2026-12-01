#include "Credentials.h"

#include <QTemporaryDir>
#include <QtTest>

class TestCredentials : public QObject
{
    Q_OBJECT
private slots:
    void savesPrivatelyAndMapsToEnvironment()
    {
        QTemporaryDir dir;
        Credentials c(dir.filePath(QStringLiteral("creds")));
        QVERIFY(c.environmentFor(QStringLiteral("claude")).isEmpty());
        QCOMPARE(c.set(QStringLiteral("claude-apikey"), QStringLiteral(" sk-ant-api-1 \n")), QString());
        QCOMPARE(c.get(QStringLiteral("claude-apikey")), QStringLiteral("sk-ant-api-1"));
        QCOMPARE(QFileInfo(dir.filePath(QStringLiteral("creds/claude-apikey"))).permissions() & (QFile::ReadGroup | QFile::ReadOther), QFileDevice::Permissions());
        QCOMPARE(c.environmentFor(QStringLiteral("claude")).value(QStringLiteral("ANTHROPIC_API_KEY")), QStringLiteral("sk-ant-api-1"));
        c.set(QStringLiteral("claude-account"), QStringLiteral("tok"));
        QVERIFY(c.environmentFor(QStringLiteral("claude")).contains(QStringLiteral("CLAUDE_CODE_OAUTH_TOKEN")));
        QVERIFY(!c.environmentFor(QStringLiteral("claude")).contains(QStringLiteral("ANTHROPIC_API_KEY")));
        QVERIFY(c.environmentFor(QStringLiteral("claude"), true).contains(QStringLiteral("ANTHROPIC_API_KEY")));
        c.set(QStringLiteral("claude-apikey"), QString());
        QVERIFY(!c.has(QStringLiteral("claude-apikey")));
        QVERIFY(!c.set(QStringLiteral("nope"), QStringLiteral("x")).isEmpty());
    }
};

QTEST_MAIN(TestCredentials)
#include "tst_credentials.moc"
