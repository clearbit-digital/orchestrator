// CliLogin: the host's Codex / Cursor sign-in reaches a box's home, a fresher copy of the same account comes back,
// and a box can't push another account's login to the host.
#include "BoxFs.h"
#include "CliLogin.h"
#include "testenv.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

static QByteArray codexAuth(const QString &account, const QString &refresh, const QString &lastRefresh)
{
    const QJsonObject tokens{{QStringLiteral("access_token"), QStringLiteral("at-") + refresh},
                             {QStringLiteral("refresh_token"), refresh},
                             {QStringLiteral("id_token"), QStringLiteral("x")},
                             {QStringLiteral("account_id"), account}};
    return QJsonDocument(QJsonObject{{QStringLiteral("auth_mode"), QStringLiteral("chatgpt")},
                                     {QStringLiteral("tokens"), tokens},
                                     {QStringLiteral("last_refresh"), lastRefresh}})
        .toJson(QJsonDocument::Compact);
}

static QByteArray cursorAuth(const QString &sub, qint64 exp)
{
    const QByteArray claims = QJsonDocument(QJsonObject{{QStringLiteral("sub"), sub}, {QStringLiteral("exp"), double(exp)}})
                                  .toJson(QJsonDocument::Compact)
                                  .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
    return QJsonDocument(QJsonObject{{QStringLiteral("accessToken"), QString::fromLatin1("h." + claims + ".s")},
                                     {QStringLiteral("refreshToken"), QStringLiteral("r")}})
        .toJson(QJsonDocument::Compact);
}

static void put(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(data);
}

static QByteArray get(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

class TestCliLogin : public QObject
{
    Q_OBJECT
    QString m_home;

private slots:
    void init()
    {
        TestEnv::isolateApp();
        const QString base = TestEnv::root() + QStringLiteral("/login-") + QString::number(QDateTime::currentMSecsSinceEpoch());
        qputenv("CODEX_HOME", QFile::encodeName(base + QStringLiteral("/host-codex")));
        qputenv("XDG_CONFIG_HOME", QFile::encodeName(base + QStringLiteral("/host-config")));
        m_home = base + QStringLiteral("/box-home");
        QDir().mkpath(m_home);
        BoxFs::clearRoots();
        BoxFs::addRoot(m_home);
    }

    void codexReachesTheBoxAndComesBack()
    {
        const QString box = m_home + QStringLiteral("/.codex/auth.json");
        QCOMPARE(CliLogin::sync(QStringLiteral("codex"), m_home), CliLogin::Sync::None); // not signed in: nothing
        QVERIFY(!QFile::exists(box));

        const QByteArray host = codexAuth(QStringLiteral("acct"), QStringLiteral("r1"), QStringLiteral("2026-10-01T00:00:00Z"));
        put(CliLogin::hostPath(QStringLiteral("codex")), host);
        QVERIFY(CliLogin::signedIn(QStringLiteral("codex")));
        QCOMPARE(CliLogin::sync(QStringLiteral("codex"), m_home), CliLogin::Sync::ToBox);
        QCOMPARE(get(box), host);
        QCOMPARE(CliLogin::sync(QStringLiteral("codex"), m_home), CliLogin::Sync::None);

        // Codex refreshed in the box: the newer token goes to the host.
        const QByteArray refreshed = codexAuth(QStringLiteral("acct"), QStringLiteral("r2"), QStringLiteral("2026-10-20T00:00:00Z"));
        put(box, refreshed);
        QCOMPARE(CliLogin::sync(QStringLiteral("codex"), m_home), CliLogin::Sync::ToHost);
        QCOMPARE(get(CliLogin::hostPath(QStringLiteral("codex"))), refreshed);

        // An older copy (or a broken one) in the box is replaced by the host's.
        put(box, host);
        QCOMPARE(CliLogin::sync(QStringLiteral("codex"), m_home), CliLogin::Sync::ToBox);
        QCOMPARE(get(box), refreshed);

        // Another account, however "fresh", never reaches the host.
        put(box, codexAuth(QStringLiteral("attacker"), QStringLiteral("rx"), QStringLiteral("2030-01-01T00:00:00Z")));
        QCOMPARE(CliLogin::sync(QStringLiteral("codex"), m_home), CliLogin::Sync::ToBox);
        QCOMPARE(get(CliLogin::hostPath(QStringLiteral("codex"))), refreshed);
        QCOMPARE(get(box), refreshed);

        // Signed out: the box's copy of that account goes, another's stays.
        CliLogin::removeFromHome(QStringLiteral("codex"), m_home, QStringLiteral("someone-else"));
        QVERIFY(QFile::exists(box));
        CliLogin::removeFromHome(QStringLiteral("codex"), m_home, QStringLiteral("acct"));
        QVERIFY(!QFile::exists(box));
    }

    void cursorUsesTheTokenExpiry()
    {
        const QString box = m_home + QStringLiteral("/.config/cursor/auth.json");
        const QByteArray host = cursorAuth(QStringLiteral("user|1"), 1000);
        put(CliLogin::hostPath(QStringLiteral("cursor")), host);
        QCOMPARE(CliLogin::sync(QStringLiteral("cursor"), m_home), CliLogin::Sync::ToBox);
        QCOMPARE(get(box), host);
        const QByteArray newer = cursorAuth(QStringLiteral("user|1"), 2000);
        put(box, newer);
        QCOMPARE(CliLogin::sync(QStringLiteral("cursor"), m_home), CliLogin::Sync::ToHost);
        QCOMPARE(get(CliLogin::hostPath(QStringLiteral("cursor"))), newer);
    }

    void aLinkInTheBoxIsReplacedNotFollowed()
    {
        const QString victim = TestEnv::root() + QStringLiteral("/victim-") + QString::number(QDateTime::currentMSecsSinceEpoch());
        put(victim, "keep");
        QDir().mkpath(m_home + QStringLiteral("/.codex"));
        QVERIFY(QFile::link(victim, m_home + QStringLiteral("/.codex/auth.json")));
        put(CliLogin::hostPath(QStringLiteral("codex")), codexAuth(QStringLiteral("acct"), QStringLiteral("r1"), QStringLiteral("2026-10-01T00:00:00Z")));
        QCOMPARE(CliLogin::sync(QStringLiteral("codex"), m_home), CliLogin::Sync::ToBox);
        QCOMPARE(get(victim), QByteArray("keep"));
    }

    void cleanupTestCase() { BoxFs::clearRoots(); }
};

QTEST_GUILESS_MAIN(TestCliLogin)
#include "tst_clilogin.moc"
