#pragma once

// A test client for the app's hub: one connection speaking the Command Code mod's protocol
// (JSON lines: hello with the agent's token, then tool calls).

#include "Agent.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>

// One connection to the hub, speaking the mod's protocol.
class HubClient
{
public:
    explicit HubClient(const QString &path)
    {
        sock.connectToServer(path);
        sock.waitForConnected(3000);
    }
    void sendRaw(const QByteArray &bytes)
    {
        sock.write(bytes);
        sock.flush();
    }
    // Send a request and wait for the response with the same id (empty object on timeout / disconnect).
    QJsonObject request(QJsonObject msg, int timeoutMs = 10000)
    {
        msg.insert(QStringLiteral("id"), ++seq);
        sendRaw(QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n');
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < timeoutMs) {
            while (sock.canReadLine()) {
                const QJsonObject o = QJsonDocument::fromJson(sock.readLine()).object();
                if (o.value(QStringLiteral("type")).toString() == QLatin1String("response") && o.value(QStringLiteral("id")).toInt() == seq)
                    return o;
            }
            if (sock.state() != QLocalSocket::ConnectedState)
                return {};
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            sock.waitForReadyRead(20);
        }
        return {};
    }
    QJsonObject hello(Agent *a, const QString &token)
    {
        return request({{QStringLiteral("type"), QStringLiteral("hello")}, {QStringLiteral("client"), QStringLiteral("mod")},
                        {QStringLiteral("agentId"), a->id()}, {QStringLiteral("token"), token}, {QStringLiteral("pid"), 1}});
    }
    QJsonObject call(const QString &tool, const QJsonObject &args = {}, int timeoutMs = 10000)
    {
        return request({{QStringLiteral("type"), QStringLiteral("call")}, {QStringLiteral("tool"), tool}, {QStringLiteral("args"), args}}, timeoutMs);
    }
    bool waitDisconnected()
    {
        QElapsedTimer t;
        t.start();
        while (sock.state() != QLocalSocket::UnconnectedState && t.elapsed() < 5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            sock.waitForDisconnected(20);
        }
        return sock.state() == QLocalSocket::UnconnectedState;
    }

    QLocalSocket sock;
    int seq = 0;
};

inline QStringList toolNames(const QJsonObject &helloResponse)
{
    QStringList names;
    for (const QJsonValue &v : helloResponse.value(QStringLiteral("tools")).toArray())
        names << v.toObject().value(QStringLiteral("name")).toString();
    return names;
}
