#include "ToolHub.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QPointer>
#include <QRandomGenerator>
#include <QTcpSocket>

namespace {

QString L(const char *s) { return QString::fromLatin1(s); }

QString newToken()
{
    QByteArray b(24, 0);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(b.data()), b.size() / 4);
    return QString::fromLatin1(b.toHex());
}

QJsonObject rpcError(const QJsonValue &id, int code, const QString &message)
{
    return {{L("jsonrpc"), L("2.0")}, {L("id"), id}, {L("error"), QJsonObject{{L("code"), code}, {L("message"), message}}}};
}

} // namespace

ToolHub::ToolHub(QObject *parent)
    : QObject(parent)
{
    connect(&m_server, &QTcpServer::newConnection, this, &ToolHub::onConnection);
}

ToolHub::~ToolHub()
{
    // The sockets are the server's children and would signal into a half-destroyed hub.
    m_server.close();
    const QList<QTcpSocket *> socks = m_bufs.keys();
    for (QTcpSocket *s : socks) {
        s->disconnect(this);
        delete s;
    }
}

bool ToolHub::listen()
{
    return m_server.isListening() || m_server.listen(QHostAddress::LocalHost, 0);
}

QJsonObject ToolHub::addSession(const QString &key, const QJsonArray &tools, Handler handler)
{
    removeSession(key);
    Session s{newToken(), tools, std::move(handler)};
    m_byToken.insert(s.token, key);
    const QString url = QStringLiteral("http://127.0.0.1:%1/mcp/%2").arg(port()).arg(s.token);
    m_sessions.insert(key, std::move(s));
    return {{L("type"), L("http")}, {L("url"), url}};
}

void ToolHub::removeSession(const QString &key)
{
    const auto it = m_sessions.find(key);
    if (it == m_sessions.end())
        return;
    m_byToken.remove(it->token);
    m_sessions.erase(it);
}

void ToolHub::setTools(const QString &key, const QJsonArray &tools)
{
    if (auto it = m_sessions.find(key); it != m_sessions.end())
        it->tools = tools;
}

void ToolHub::onConnection()
{
    while (QTcpSocket *sock = m_server.nextPendingConnection()) {
        m_bufs.insert(sock, {});
        connect(sock, &QTcpSocket::readyRead, this, [this, sock] { onData(sock); });
        connect(sock, &QTcpSocket::disconnected, this, [this, sock] {
            m_bufs.remove(sock);
            sock->deleteLater();
        });
    }
}

void ToolHub::respond(QTcpSocket *sock, int status, const QByteArray &body)
{
    static const QHash<int, const char *> reasons{{200, "OK"}, {202, "Accepted"}, {400, "Bad Request"}, {404, "Not Found"},
                                                  {405, "Method Not Allowed"}, {413, "Payload Too Large"}};
    QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reasons.value(status, "OK") + "\r\n";
    if (!body.isEmpty())
        head += "Content-Type: application/json\r\n";
    head += "Content-Length: " + QByteArray::number(body.size()) + "\r\nConnection: keep-alive\r\n\r\n";
    sock->write(head + body);
}

void ToolHub::onData(QTcpSocket *sock)
{
    QByteArray &buf = m_bufs[sock];
    buf += sock->readAll();
    for (;;) {
        const qsizetype headEnd = buf.indexOf("\r\n\r\n");
        if (headEnd < 0) {
            if (buf.size() > 16384) {
                respond(sock, 400);
                sock->disconnectFromHost();
            }
            return;
        }
        const QList<QByteArray> lines = buf.left(headEnd).split('\n');
        const QList<QByteArray> request = lines.value(0).trimmed().split(' ');
        qsizetype length = 0;
        for (const QByteArray &l : lines.mid(1)) {
            const qsizetype colon = l.indexOf(':');
            if (colon > 0 && l.left(colon).trimmed().toLower() == "content-length")
                length = l.mid(colon + 1).trimmed().toLongLong();
        }
        if (length > 32 * 1024 * 1024) {
            respond(sock, 413);
            sock->disconnectFromHost();
            return;
        }
        if (buf.size() < headEnd + 4 + length)
            return;
        const QByteArray body = buf.mid(headEnd + 4, length);
        buf.remove(0, headEnd + 4 + length);

        const QString method = QString::fromLatin1(request.value(0));
        const QString path = QString::fromLatin1(request.value(1));
        const QString prefix = L("/mcp/");
        const QString key = path.startsWith(prefix) ? m_byToken.value(path.mid(prefix.size())) : QString();
        if (key.isEmpty() || !m_sessions.contains(key)) {
            respond(sock, 404);
            continue;
        }
        if (method == QLatin1String("DELETE")) {
            respond(sock, 200);
            continue;
        }
        if (method != QLatin1String("POST")) {
            respond(sock, 405); // no server-initiated stream
            continue;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (!doc.isObject()) {
            respond(sock, 400);
            continue;
        }
        dispatch(m_sessions.value(key), doc.object(), [this, sock = QPointer<QTcpSocket>(sock)](const QJsonObject &obj) {
            if (sock)
                respond(sock, obj.isEmpty() ? 202 : 200, obj.isEmpty() ? QByteArray() : QJsonDocument(obj).toJson(QJsonDocument::Compact));
        });
    }
}

void ToolHub::handleMessage(const QString &sessionKey, const QJsonObject &message, Reply reply)
{
    const auto it = m_sessions.constFind(sessionKey);
    if (it == m_sessions.cend()) {
        reply(message.contains(L("id")) ? rpcError(message.value(L("id")), -32001, L("This session's tools are gone")) : QJsonObject{});
        return;
    }
    dispatch(*it, message, std::move(reply));
}

void ToolHub::dispatch(const Session &session, const QJsonObject &req, Reply reply)
{
    const QString method = req.value(L("method")).toString();
    const QJsonValue id = req.value(L("id"));
    auto result = [&](const QJsonObject &r) { return QJsonObject{{L("jsonrpc"), L("2.0")}, {L("id"), id}, {L("result"), r}}; };

    if (!req.contains(L("id"))) { // a notification
        reply({});
        return;
    }
    if (method == QLatin1String("initialize")) {
        const QString version = req.value(L("params")).toObject().value(L("protocolVersion")).toString(L("2025-03-26"));
        reply(result({{L("protocolVersion"), version},
                      {L("capabilities"), QJsonObject{{L("tools"), QJsonObject{}}}},
                      {L("serverInfo"), QJsonObject{{L("name"), L("agentkit")}, {L("version"), L("1")}}}}));
    } else if (method == QLatin1String("ping")) {
        reply(result({}));
    } else if (method == QLatin1String("tools/list")) {
        reply(result({{L("tools"), session.tools}}));
    } else if (method == QLatin1String("tools/call")) {
        const QJsonObject params = req.value(L("params")).toObject();
        // The session may be removed while the tool runs: answer from a copy of what we need.
        const Handler handler = session.handler;
        auto answered = std::make_shared<bool>(false);
        handler(params.value(L("name")).toString(), params.value(L("arguments")).toObject(),
                [reply, id, answered](bool ok, const QString &text) {
                    if (*answered)
                        return;
                    *answered = true;
                    reply({{L("jsonrpc"), L("2.0")},
                           {L("id"), id},
                           {L("result"), QJsonObject{{L("content"), QJsonArray{QJsonObject{{L("type"), L("text")}, {L("text"), text}}}},
                                                     {L("isError"), !ok}}}});
                });
    } else {
        reply(rpcError(id, -32601, QStringLiteral("Method not found: %1").arg(method)));
    }
}
