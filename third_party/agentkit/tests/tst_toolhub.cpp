#include "ToolHub.h"

#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QtTest>

class TestToolHub : public QObject
{
    Q_OBJECT
    static QJsonDocument json(const char *text) { return QJsonDocument::fromJson(text); }
    static QJsonObject post(QNetworkAccessManager &nam, const QUrl &url, const char *body, int *status = nullptr)
    {
        QNetworkRequest r(url);
        r.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        QNetworkReply *reply = nam.post(r, QByteArray(body));
        QEventLoop loop;
        QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        loop.exec();
        if (status)
            *status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonObject out = QJsonDocument::fromJson(reply->readAll()).object();
        reply->deleteLater();
        return out;
    }

private slots:
    void listsAndCallsTools()
    {
        ToolHub hub;
        QVERIFY(hub.listen());
        QString calledTool;
        QJsonObject calledArgs;
        const QJsonObject server = hub.addSession(
            QStringLiteral("s1"), json(R"([{"name":"echo","description":"Echo","inputSchema":{"type":"object"}}])").array(),
            [&](const QString &tool, const QJsonObject &args, ToolHub::Done done) {
                calledTool = tool;
                calledArgs = args;
                QTimer::singleShot(10, [done] { done(true, QStringLiteral("pong")); }); // answers later
            });
        QCOMPARE(server.value("type").toString(), QStringLiteral("http"));
        const QUrl url(server.value("url").toString());
        QNetworkAccessManager nam;

        const QJsonObject init = post(nam, url, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}})");
        QCOMPARE(init.value("result").toObject().value("protocolVersion").toString(), QStringLiteral("2025-06-18"));
        const QJsonObject list = post(nam, url, R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
        QCOMPARE(list.value("result").toObject().value("tools").toArray().first().toObject().value("name").toString(), QStringLiteral("echo"));
        const QJsonObject call = post(nam, url, R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"echo","arguments":{"x":1}}})");
        QCOMPARE(calledTool, QStringLiteral("echo"));
        QCOMPARE(calledArgs.value("x").toInt(), 1);
        const QJsonObject res = call.value("result").toObject();
        QCOMPARE(res.value("content").toArray().first().toObject().value("text").toString(), QStringLiteral("pong"));
        QVERIFY(!res.value("isError").toBool());
        int status = 0;
        post(nam, url, R"({"jsonrpc":"2.0","method":"notifications/initialized"})", &status);
        QCOMPARE(status, 202);
    }

    void handlesMessagesWithoutHttp()
    {
        ToolHub hub; // not listening: the messages come from the caller (an SDK-hosted server)
        hub.addSession(QStringLiteral("s1"), json(R"([{"name":"echo"}])").array(),
                       [](const QString &, const QJsonObject &, ToolHub::Done done) { done(false, QStringLiteral("nope")); });
        QJsonObject got;
        hub.handleMessage(QStringLiteral("s1"), json(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})").object(), [&](const QJsonObject &r) { got = r; });
        QCOMPARE(got.value("result").toObject().value("tools").toArray().first().toObject().value("name").toString(), QStringLiteral("echo"));
        hub.handleMessage(QStringLiteral("s1"), json(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"echo"}})").object(),
                          [&](const QJsonObject &r) { got = r; });
        QVERIFY(got.value("result").toObject().value("isError").toBool());
        hub.handleMessage(QStringLiteral("s1"), json(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").object(), [&](const QJsonObject &r) { got = r; });
        QVERIFY(got.isEmpty());
        hub.handleMessage(QStringLiteral("gone"), json(R"({"jsonrpc":"2.0","id":4,"method":"tools/list"})").object(), [&](const QJsonObject &r) { got = r; });
        QVERIFY(got.contains("error"));
    }

    void unknownTokenIsNotFound()
    {
        ToolHub hub;
        QVERIFY(hub.listen());
        hub.addSession(QStringLiteral("s1"), {}, [](const QString &, const QJsonObject &, ToolHub::Done) {});
        QNetworkAccessManager nam;
        int status = 0;
        post(nam, QUrl(QStringLiteral("http://127.0.0.1:%1/mcp/nope").arg(hub.port())), R"({"jsonrpc":"2.0","id":1,"method":"ping"})", &status);
        QCOMPARE(status, 404);
    }
};

QTEST_MAIN(TestToolHub)
#include "tst_toolhub.moc"
