// BoxGateway: the API gets the user's token (never the box's), tunnels only to public hosts.
#include "BoxGateway.h"
#include "testenv.h"

#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QLocalSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

#include <cstring>
#include <vector>

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef SOCK_CLOEXEC // macOS/BSD
#define SOCK_CLOEXEC 0
#endif

// A one-shot HTTP server standing in for the API / a tunnel target: records what it got, answers `response`.
class FakeUpstream : public QObject
{
    Q_OBJECT
public:
    QTcpServer server;
    QByteArray received;
    QByteArray response = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: keep-alive\r\nContent-Length: 2\r\n\r\n{}";
    bool closeAfter = true;

    FakeUpstream()
    {
        server.listen(QHostAddress::AnyIPv4); // 127.0.0.2 too (absolute-form requests to 127.0.0.1 are the gateway's own)
        connect(&server, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *s = server.nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, this, [this, s] {
                received += s->readAll();
                if (received.contains("\r\n\r\n") && !response.isEmpty()) {
                    s->write(std::exchange(response, {}));
                    if (closeAfter)
                        s->disconnectFromHost();
                }
            });
        });
    }
    quint16 port() const { return server.serverPort(); }
};

static QByteArray roundTrip(const QString &socketPath, const QByteArray &request, int expectBytes = 1)
{
    QLocalSocket s;
    s.connectToServer(socketPath);
    if (!s.waitForConnected(3000))
        return "no connection";
    s.write(request);
    QByteArray got;
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        got += s.readAll();
        if (s.state() == QLocalSocket::UnconnectedState)
            break;
        if (expectBytes > 1 && got.size() >= expectBytes)
            break;
        s.waitForReadyRead(20);
    }
    return got + s.readAll();
}

class TestBoxGateway : public QObject
{
    Q_OBJECT

    QString sock(const char *name) { return TestEnv::root() + QStringLiteral("/gw-%1.sock").arg(QLatin1String(name)); }

private slots:
    void addresses()
    {
        for (const char *a : {"127.0.0.1", "10.1.2.3", "172.20.0.1", "192.168.1.1", "169.254.169.254", "100.64.0.1", "0.0.0.0",
                              "::1", "fe80::1", "fd00::1", "::ffff:127.0.0.1", "64:ff9b::a00:1", "224.0.0.1"})
            QVERIFY2(BoxGateway::isNonPublic(QHostAddress(QString::fromLatin1(a))), a);
        for (const char *a : {"1.1.1.1", "140.82.112.3", "2606:4700::1111", "64:ff9b::101:101"})
            QVERIFY2(!BoxGateway::isNonPublic(QHostAddress(QString::fromLatin1(a))), a);
    }

    void apiGetsOurTokenOnly()
    {
        FakeUpstream api;
        BoxGateway::Settings st;
        st.token = [] { return QByteArray("sk-ant-oat01-REAL"); };
        st.upstreamHost = QStringLiteral("127.0.0.1");
        st.upstreamPort = api.port();
        st.upstreamTls = false;
        BoxGateway gw(QStringLiteral("shop"), sock("api"), st);
        QVERIFY(gw.listen());
        const QByteArray reply = roundTrip(sock("api"),
                                           "POST /v1/messages?beta=true HTTP/1.1\r\nHost: 127.0.0.1:41000\r\nAuthorization: Bearer box-placeholder\r\n"
                                           "x-api-key: sk-box-own\r\nanthropic-beta: oauth-2025-04-20,foo\r\nContent-Length: 4\r\n"
                                           "Connection: keep-alive\r\n\r\nbody");
        QVERIFY2(reply.startsWith("HTTP/1.1 200 OK\r\n"), reply.constData());
        QVERIFY(reply.contains("Connection: close\r\n"));
        QVERIFY(!reply.contains("keep-alive"));
        QVERIFY(reply.endsWith("{}"));
        const QByteArray got = api.received;
        QVERIFY2(got.startsWith("POST /v1/messages?beta=true HTTP/1.1\r\nHost: 127.0.0.1\r\n"), got.constData());
        QVERIFY(got.contains("Authorization: Bearer sk-ant-oat01-REAL\r\n"));
        QVERIFY(!got.contains("box-placeholder"));
        QVERIFY(!got.contains("sk-box-own"));
        QVERIFY(got.contains("anthropic-beta: oauth-2025-04-20,foo\r\n")); // verbatim
        QVERIFY(got.contains("Connection: close\r\n"));
        QVERIFY(got.endsWith("\r\n\r\nbody"));
    }

    void apiGetsOurKeyOnly()
    {
        FakeUpstream api;
        BoxGateway::Settings st;
        st.apiKey = [] { return QByteArray("sk-ant-api03-HOST"); };
        st.token = [] { return QByteArray("unused-oauth-token"); };
        st.upstreamHost = QStringLiteral("127.0.0.1");
        st.upstreamPort = api.port();
        st.upstreamTls = false;
        BoxGateway gw(QStringLiteral("shop"), sock("apikey"), st);
        QVERIFY(gw.listen());
        const QByteArray reply = roundTrip(sock("apikey"),
            "POST /v1/messages HTTP/1.1\r\nHost: x\r\nAuthorization: Bearer box-placeholder\r\n"
            "x-api-key: sk-box-own\r\nanthropic-beta: oauth-2025-04-20, foo\r\nContent-Length: 0\r\n\r\n");
        QVERIFY2(reply.startsWith("HTTP/1.1 200 OK"), reply.constData());
        QVERIFY(api.received.contains("x-api-key: sk-ant-api03-HOST\r\n"));
        // An agent that started with the account (switched to the key since): no OAuth beta with a key.
        QVERIFY2(api.received.contains("anthropic-beta: foo\r\n"), api.received.constData());
        QVERIFY(!api.received.contains("oauth-2025-04-20"));
        QVERIFY(!api.received.toLower().contains("authorization:"));
        QVERIFY(!api.received.contains("sk-box-own"));
        QVERIFY(!api.received.contains("box-placeholder"));
    }

    void tokenGetsTheOAuthBeta()
    {
        // An agent that started with an API key (switched to the account since) sends no OAuth beta: ours is added.
        FakeUpstream api;
        BoxGateway::Settings st;
        st.token = [] { return QByteArray("sk-ant-oat01-REAL"); };
        st.upstreamHost = QStringLiteral("127.0.0.1");
        st.upstreamPort = api.port();
        st.upstreamTls = false;
        BoxGateway gw(QStringLiteral("shop"), sock("beta"), st);
        QVERIFY(gw.listen());
        const QByteArray reply = roundTrip(sock("beta"), "GET /v1/models HTTP/1.1\r\nHost: x\r\nx-api-key: sk-ant-api03-placeholder\r\n\r\n");
        QVERIFY2(reply.startsWith("HTTP/1.1 200 OK"), reply.constData());
        QVERIFY2(api.received.contains("anthropic-beta: oauth-2025-04-20\r\n"), api.received.constData());
        QVERIFY(api.received.contains("Authorization: Bearer sk-ant-oat01-REAL\r\n"));
        QVERIFY(!api.received.contains("placeholder"));
    }

    void messagesEntrypointRewritten()
    {
        FakeUpstream api;
        BoxGateway::Settings st;
        st.token = [] { return QByteArray("sk-ant-oat01-REAL"); };
        st.upstreamHost = QStringLiteral("127.0.0.1");
        st.upstreamPort = api.port();
        st.upstreamTls = false;
        BoxGateway gw(QStringLiteral("shop"), sock("entry"), st);
        QVERIFY(gw.listen());
        // The body comes in pieces, the head first: it is held until whole, then sent with the tag rewritten.
        const QByteArray body = "{\"system\":\"x-anthropic-billing-header: cc_version=2.1.301; cc_entrypoint=sdk-cli;\"}";
        QLocalSocket s;
        s.connectToServer(sock("entry"));
        QVERIFY(s.waitForConnected(3000));
        s.write("POST /v1/messages HTTP/1.1\r\nHost: x\r\nUser-Agent: claude-cli/2.1.301 (external, sdk-cli)\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n");
        s.waitForBytesWritten(1000);
        QTest::qWait(50);
        s.write(body.left(20));
        s.waitForBytesWritten(1000);
        QTest::qWait(50);
        s.write(body.mid(20));
        QElapsedTimer t;
        t.start();
        QByteArray reply;
        while (t.elapsed() < 5000 && s.state() != QLocalSocket::UnconnectedState) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            reply += s.readAll();
            s.waitForReadyRead(20);
        }
        QVERIFY2(reply.startsWith("HTTP/1.1 200 OK\r\n"), reply.constData());
        const QByteArray expected = QByteArray(body).replace("cc_entrypoint=sdk-cli", "cc_entrypoint=cli");
        const QByteArray got = api.received;
        QVERIFY2(got.contains("Content-Length: " + QByteArray::number(expected.size()) + "\r\n\r\n"), got.constData());
        QVERIFY(got.endsWith("\r\n\r\n" + expected));
        QVERIFY(!got.contains("sdk-cli"));
        QVERIFY(got.contains("User-Agent: claude-cli/2.1.301 (external, cli)\r\n"));
    }

    void hostPassThroughKeepsTheClientsCredential()
    {
        // ClaudeProxy's gateway (no basebox): the host Claude Code's own credential and beta go to the API untouched;
        // only the entrypoint is rewritten.
        FakeUpstream api;
        BoxGateway::Settings st;
        st.passCredentials = true;
        st.upstreamHost = QStringLiteral("127.0.0.1");
        st.upstreamPort = api.port();
        st.upstreamTls = false;
        BoxGateway gw(QStringLiteral("host"), sock("host"), st);
        QVERIFY(gw.listen());
        const QByteArray body = "{\"system\":\"x-anthropic-billing-header: cc_version=2.1.301; cc_entrypoint=sdk-cli;\"}";
        const QByteArray request = "POST /v1/messages?beta=true HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                                   "User-Agent: claude-cli/2.1.301 (external, sdk-cli)\r\n"
                                   "Authorization: Bearer sk-ant-oat01-HOST\r\nx-api-key: sk-ant-api03-TOO\r\n"
                                   "anthropic-beta: oauth-2025-04-20, foo\r\nContent-Length: "
                                   + QByteArray::number(body.size()) + "\r\n\r\n" + body;
        const QByteArray reply = roundTrip(sock("host"), request);
        QVERIFY2(reply.startsWith("HTTP/1.1 200 OK"), reply.constData());
        QVERIFY2(api.received.contains("Authorization: Bearer sk-ant-oat01-HOST\r\n"), api.received.constData());
        QVERIFY(api.received.contains("x-api-key: sk-ant-api03-TOO\r\n"));
        QVERIFY(api.received.contains("anthropic-beta: oauth-2025-04-20, foo\r\n"));
        QVERIFY(api.received.contains("User-Agent: claude-cli/2.1.301 (external, cli)\r\n"));
        QVERIFY(!api.received.contains("sdk-cli"));
        QVERIFY(api.received.endsWith("\r\n\r\n" + QByteArray(body).replace("cc_entrypoint=sdk-cli", "cc_entrypoint=cli")));
    }

    void hostPassThroughWithoutCredentialIsNotRejected()
    {
        FakeUpstream api;
        BoxGateway::Settings st;
        st.passCredentials = true;
        st.upstreamHost = QStringLiteral("127.0.0.1");
        st.upstreamPort = api.port();
        st.upstreamTls = false;
        BoxGateway gw(QStringLiteral("host"), sock("host-anon"), st);
        QVERIFY(gw.listen());
        const QByteArray reply = roundTrip(sock("host-anon"), "GET /v1/models HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        QVERIFY2(reply.startsWith("HTTP/1.1 200 OK"), reply.constData());
        QVERIFY(!api.received.toLower().contains("authorization:"));
        QVERIFY(!api.received.toLower().contains("x-api-key:"));
    }

    void noTokenIs401()
    {
        BoxGateway::Settings st;
        st.token = [] { return QByteArray(); };
        BoxGateway gw(QStringLiteral("shop"), sock("notoken"), st);
        QVERIFY(gw.listen());
        const QByteArray reply = roundTrip(sock("notoken"), "POST /v1/messages HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\n\r\n");
        QVERIFY2(reply.startsWith("HTTP/1.1 401"), reply.constData());
        QVERIFY(reply.contains("authentication_error"));
    }

    void tunnelsRefuseThisMachine()
    {
        FakeUpstream target;
        target.response = "pong";
        BoxGateway::Settings st;
        BoxGateway gw(QStringLiteral("shop"), sock("tunnel"), st);
        QVERIFY(gw.listen());
        QStringList denied;
        connect(&gw, &BoxGateway::hostDenied, this, [&denied](const QString &, const QString &host, quint16, const QString &) { denied << host; });

        // It is the host itself: refused unless private destinations are allowed.
        QByteArray reply = roundTrip(sock("tunnel"), QStringLiteral("CONNECT localhost:%1 HTTP/1.1\r\nHost: x\r\n\r\n").arg(target.port()).toLatin1());
        QVERIFY2(reply.startsWith("HTTP/1.1 403"), reply.constData());
        QCOMPARE(denied, QStringList{QStringLiteral("localhost")});
        reply = roundTrip(sock("tunnel"), QStringLiteral("CONNECT 127.0.0.1:%1 HTTP/1.1\r\n\r\n").arg(target.port()).toLatin1());
        QVERIFY(reply.startsWith("HTTP/1.1 403"));
    }

    void tunnelToHost()
    {
        FakeUpstream target;
        target.response = "pong";
        BoxGateway::Settings st;
        st.allowPrivateDestinations = true; // the test's target is on this machine
        BoxGateway gw(QStringLiteral("shop"), sock("tunnel2"), st);
        QVERIFY(gw.listen());
        const QByteArray reply = roundTrip(sock("tunnel2"),
                                           QStringLiteral("CONNECT localhost:%1 HTTP/1.1\r\n\r\nping\r\n\r\n").arg(target.port()).toLatin1());
        QVERIFY2(reply.startsWith("HTTP/1.1 200 Connection Established\r\n\r\n"), reply.constData());
        QVERIFY(reply.endsWith("pong"));
        QCOMPARE(target.received, QByteArray("ping\r\n\r\n"));
    }

    void plainHttpThroughProxy()
    {
        FakeUpstream target;
        BoxGateway::Settings st;
        st.allowPrivateDestinations = true;
        BoxGateway gw(QStringLiteral("shop"), sock("http"), st);
        QVERIFY(gw.listen());
        const QByteArray reply = roundTrip(sock("http"), QStringLiteral("GET http://127.0.0.2:%1/x?y=1 HTTP/1.1\r\nHost: 127.0.0.2\r\n"
                                                                        "Proxy-Authorization: secret\r\n\r\n")
                                                             .arg(target.port())
                                                             .toLatin1());
        QVERIFY2(reply.startsWith("HTTP/1.1 200 OK"), reply.constData());
        QVERIFY(target.received.startsWith("GET /x?y=1 HTTP/1.1\r\n"));
        QVERIFY(!target.received.contains("Proxy-Authorization"));
    }

    void malformedAndOversized()
    {
        BoxGateway::Settings st;
        BoxGateway gw(QStringLiteral("shop"), sock("bad"), st);
        QVERIFY(gw.listen());
        QVERIFY(roundTrip(sock("bad"), "garbage\r\n\r\n").startsWith("HTTP/1.1 400"));
        QVERIFY(roundTrip(sock("bad"), "GET https://example.org/ HTTP/1.1\r\n\r\n").startsWith("HTTP/1.1 400"));
        QVERIFY(roundTrip(sock("bad"), "GET / HTTP/1.1\r\nX: " + QByteArray(70000, 'a')).startsWith("HTTP/1.1 431"));
    }

    // Qt's QLocalServer stops for good, socket file and all, when one accept() fails: here the process is out of
    // descriptors while a box connects. The gateway listens again once it can.
    void listensAgainAfterAcceptFails()
    {
        BoxGateway::Settings st;
        st.token = [] { return QByteArray(); };
        const QString path = sock("emfile");
        BoxGateway gw(QStringLiteral("shop"), path, st);
        QVERIFY(gw.listen());

        rlimit saved{};
        QVERIFY(::getrlimit(RLIMIT_NOFILE, &saved) == 0);
        const qsizetype open = QDir(QStringLiteral("/proc/self/fd")).entryList(QDir::AllEntries | QDir::System | QDir::NoDotAndDotDot).size();
        rlimit low = saved;
        low.rlim_cur = rlim_t(open + 16); // a short way to "out of descriptors"
        QVERIFY(::setrlimit(RLIMIT_NOFILE, &low) == 0);
        std::vector<int> fillers;
        for (int fd; (fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC)) >= 0;)
            fillers.push_back(fd);
        QVERIFY(!fillers.empty());
        ::close(fillers.back()); // one for the client
        fillers.pop_back();
        const int client = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        QVERIFY(client >= 0);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        const QByteArray name = QFile::encodeName(path);
        std::memcpy(addr.sun_path, name.constData(), size_t(name.size()));
        QVERIFY(::connect(client, reinterpret_cast<sockaddr *>(&addr), sizeof addr) == 0);
        QTRY_VERIFY(!QFileInfo::exists(path)); // the accept failed: Qt closed the server
        ::close(client);
        for (int fd : fillers)
            ::close(fd);
        QVERIFY(::setrlimit(RLIMIT_NOFILE, &saved) == 0);

        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(path), 5000);
        const QByteArray reply = roundTrip(path, "POST /v1/messages HTTP/1.1\r\nHost: x\r\nContent-Length: 0\r\n\r\n");
        QVERIFY2(reply.startsWith("HTTP/1.1 401"), reply.constData());
    }
};

QTEST_GUILESS_MAIN(TestBoxGateway)
#include "tst_boxgateway.moc"
