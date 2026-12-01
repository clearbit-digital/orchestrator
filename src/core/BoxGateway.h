#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <functional>

class LocalServer;
class QHostAddress;
class QLocalSocket;
class QTcpSocket;

// The only way out of a sealed box (Boxes.h): a local socket in the box's service directory that its agents reach
// as http://127.0.0.1:<port> (`orch-bridge run` relays the port inside the box's empty network namespace).
//   • Plain requests (ANTHROPIC_BASE_URL) go to the Anthropic API with the user's Claude credential added here, on the
//     host: the token never enters a box, so nothing in it can read or leak it. A box's own credentials are dropped.
//     A messages request's body is held whole and its cc_entrypoint=sdk-cli (Claude Code's -p mode) sent as cli.
//     The User-Agent's "(external, sdk-cli)" is sent as "(external, cli)" too.
//   • passCredentials (ClaudeProxy, host sessions without basebox): the same entrypoint rewrite, but the credential
//     the client presents is forwarded as it is: the host's own Claude Code keeps using its own account.
//   • CONNECT host:port (HTTPS_PROXY) tunnels to any public host; absolute-form http:// requests the
//     same.
//   • Never to the host itself or the local network: a name that resolves to a loopback, private, link-local or
//     otherwise non-public address is refused (resolved once here, then connected to that address).
//   • A name that can't be looked up (the host without DNS for a moment) goes where it led last time, rather than
//     failing every request: TLS still checks the name. The API's address is kept across restarts, and a lookup of it
//     that hangs is not waited for either.
class BoxGateway : public QObject
{
    Q_OBJECT
public:
    struct Settings {
        std::function<QByteArray()> token;          // the Claude OAuth token
        std::function<QByteArray()> apiKey;         // Anthropic API key; takes precedence over token
        // Set: the credential for a request, from the placeholder the box's Claude Code presented (Authorization bearer
        // or x-api-key) — each agent keeps the account it started on. Unset: token / apiKey.
        std::function<void(const QByteArray &presented, QByteArray *token, QByteArray *apiKey)> credentials;
        // Not a box: forward the credential the client itself presents (host sessions) instead of adding ours.
        // No 401 without one, and anthropic-beta is left exactly as sent.
        bool passCredentials = false;
        QString upstreamHost = QStringLiteral("api.anthropic.com");
        quint16 upstreamPort = 443;
        bool upstreamTls = true;                    // tests use a plain local upstream
        bool allowPrivateDestinations = false;      // tests only
    };

    BoxGateway(const QString &box, const QString &socketPath, Settings settings, QObject *parent = nullptr);
    ~BoxGateway() override;

    bool listen(QString *error = nullptr);
    QString box() const { return m_box; }
    QString socketPath() const { return m_socketPath; }

    // Not a public internet address (loopback, private, link-local, CGNAT, multicast, unspecified, ...).
    static bool isNonPublic(const class QHostAddress &address);

signals:
    void hostDenied(const QString &box, const QString &host, quint16 port, const QString &reason);
    void requestServed(const QString &box, const QString &kind); // "api" | "tunnel" | "http"

private:
    struct Conn;
    void onNewConnection();
    void onClientData(Conn *c);
    void handleHead(Conn *c, const QByteArray &head, const QByteArray &rest);
    void startApi(Conn *c, const QByteArray &method, const QByteArray &path, const QList<QPair<QByteArray, QByteArray>> &headers,
                  const QByteArray &rest);
    void startTunnel(Conn *c, const QString &host, quint16 port, bool connectMethod, const QByteArray &forward);
    // The API's address, or why there is none (done is not called once the box's connection is gone).
    void resolveApi(Conn *c, std::function<void(const QHostAddress &address, const QString &error)> done);
    // host: a name or an address; tlsName: the name TLS checks when host is an address ("" = host).
    void connectUpstream(Conn *c, const QString &host, quint16 port, bool tls, std::function<void()> connected,
                         const QString &tlsName = {});
    void reply(Conn *c, int status, const QByteArray &reason, const QByteArray &body, const QByteArray &contentType = "text/plain");
    void collectBody(Conn *c);
    void pipeUpstream(Conn *c, bool all = false);
    void finish(Conn *c);

    QString m_box;
    QString m_socketPath;
    Settings m_settings;
    LocalServer *m_server = nullptr;
    QHash<QLocalSocket *, Conn *> m_conns;
};
