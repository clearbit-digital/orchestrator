#pragma once

// Serves an app's own tools to agent CLIs as an MCP server, and every tools/call comes back to the app as a callback.
// Two transports, same sessions: 127.0.0.1 (streamable HTTP, JSON replies; the CLI is started with the entry from
// `addSession` in its MCP config), or messages handed over by the caller (`handleMessage`: Claude Code's SDK-hosted
// servers, carried on its stdin/stdout, for a CLI that doesn't share our loopback, such as one in another sandbox).
// One hub serves many sessions; each has its own path with an unguessable token, and its own tool list.

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QTcpServer>

#include <functional>

class QTcpSocket;

class ToolHub : public QObject
{
    Q_OBJECT
public:
    using Done = std::function<void(bool ok, const QString &text)>;
    // Called on the event loop for each tools/call; `done` may be called later, once.
    using Handler = std::function<void(const QString &tool, const QJsonObject &args, Done done)>;
    // The JSON-RPC reply to a message; an empty object for a notification.
    using Reply = std::function<void(const QJsonObject &reply)>;

    explicit ToolHub(QObject *parent = nullptr);
    ~ToolHub() override;

    bool listen(); // 127.0.0.1, any port
    // A session's tools: [{name, description, inputSchema}]. Returns the MCP server entry for the CLI's config
    // ({"type":"http","url":...}).
    QJsonObject addSession(const QString &sessionKey, const QJsonArray &tools, Handler handler);
    void removeSession(const QString &sessionKey);
    void setTools(const QString &sessionKey, const QJsonArray &tools);
    // Answers one MCP JSON-RPC message for the session, as its HTTP endpoint would (`reply` may come later, once).
    void handleMessage(const QString &sessionKey, const QJsonObject &message, Reply reply);
    quint16 port() const { return m_server.serverPort(); }

private:
    struct Session {
        QString token;
        QJsonArray tools;
        Handler handler;
    };
    struct Conn {
        QByteArray buf;
    };
    void onConnection();
    void onData(QTcpSocket *sock);
    void respond(QTcpSocket *sock, int status, const QByteArray &body = {});
    static void dispatch(const Session &session, const QJsonObject &req, Reply reply);

    QTcpServer m_server;
    QHash<QString, Session> m_sessions; // by session key
    QHash<QString, QString> m_byToken;  // token -> session key
    QHash<QTcpSocket *, QByteArray> m_bufs;
};
