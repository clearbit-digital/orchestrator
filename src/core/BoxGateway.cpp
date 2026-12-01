#include "BoxGateway.h"
#include "LocalServer.h"

#include <QDir>
#include <QHostAddress>
#include <QRegularExpression>
#include <QHostInfo>
#include <QLocalSocket>
#include <QSettings>
#include <QSslSocket>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <memory>
#include <sys/resource.h>
#include <utility>

namespace {

constexpr qsizetype kMaxHead = 64 * 1024;
constexpr qint64 kBufferCap = 4 * 1024 * 1024; // per direction, before we stop reading the sender
constexpr int kConnectTimeoutMs = 20000;
constexpr int kApiLookupMs = 3000; // longer, and the API's last address is used (the lookup still updates it)
constexpr qint64 kMaxHeldBody = 64 * 1024 * 1024; // a messages body bigger than this is passed through as it comes

QByteArray lower(const QByteArray &s) { return s.toLower(); }

// Claude Code's -p mode says it is an sdk-cli in its User-Agent; a box's agents are sent as the CLI, as interactive sessions are.
QByteArray cliUserAgent(QByteArray ua)
{
    ua.replace("(external, sdk-cli)", "(external, cli)");
    return ua;
}

// The length of a request body we can hold and rewrite: a plain Content-Length, no encoding; -1 if not.
qint64 heldBodyLength(const QList<QPair<QByteArray, QByteArray>> &headers)
{
    qint64 length = -1;
    for (const auto &h : headers) {
        const QByteArray name = lower(h.first);
        if (name == "content-encoding" || name == "expect" || name == "transfer-encoding")
            return -1;
        if (name == "content-length") {
            bool ok = false;
            length = h.second.toLongLong(&ok);
            if (!ok)
                return -1;
        }
    }
    return length <= kMaxHeldBody ? length : -1;
}

constexpr char kOAuthBeta[] = "oauth-2025-04-20";

// Hop-by-hop headers and the ones we set ourselves.
bool dropRequestHeader(const QByteArray &nameLower, bool api)
{
    static const QList<QByteArray> hop{"connection", "keep-alive", "proxy-connection", "proxy-authorization", "proxy-authenticate",
                                       "te", "trailer", "upgrade", "host"};
    if (hop.contains(nameLower))
        return true;
    // The box's own credentials never reach the API (ours replace them).
    return api && (nameLower == "authorization" || nameLower == "x-api-key");
}

bool parseHead(const QByteArray &head, QList<QByteArray> *requestLine, QList<QPair<QByteArray, QByteArray>> *headers)
{
    const QList<QByteArray> lines = head.split('\n');
    if (lines.isEmpty())
        return false;
    *requestLine = lines.first().trimmed().split(' ');
    if (requestLine->size() != 3 || !requestLine->at(2).startsWith("HTTP/1."))
        return false;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).endsWith('\r') ? lines.at(i).chopped(1) : lines.at(i);
        if (line.isEmpty())
            continue;
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0)
            return false;
        headers->append({line.left(colon).trimmed(), line.mid(colon + 1).trimmed()});
    }
    return true;
}

bool splitHostPort(const QByteArray &authority, quint16 defaultPort, QString *host, quint16 *port)
{
    QByteArray h = authority;
    *port = defaultPort;
    if (h.startsWith('[')) { // [v6]:port
        const qsizetype close = h.indexOf(']');
        if (close < 0)
            return false;
        const QByteArray rest = h.mid(close + 1);
        h = h.mid(1, close - 1);
        if (rest.startsWith(':')) {
            bool ok = false;
            *port = quint16(rest.mid(1).toUInt(&ok));
            if (!ok || *port == 0)
                return false;
        }
    } else if (const qsizetype colon = h.lastIndexOf(':'); colon >= 0) {
        bool ok = false;
        *port = quint16(h.mid(colon + 1).toUInt(&ok));
        if (!ok || *port == 0)
            return false;
        h = h.left(colon);
    }
    *host = QString::fromLatin1(h).toLower();
    static const QRegularExpression valid(QStringLiteral("^[a-z0-9._:-]{1,253}$"));
    return valid.match(*host).hasMatch();
}

// Where each name led last time (the API's, a tunnel's): when looking it up fails (no DNS on the host for a moment),
// connections go there rather than failing. TLS still checks the name (ours for the API, the box's own in a tunnel).
QHash<QString, QHostAddress> &lastAddresses()
{
    static QHash<QString, QHostAddress> addresses;
    return addresses;
}

void rememberAddress(const QString &host, const QHostAddress &address)
{
    QHash<QString, QHostAddress> &a = lastAddresses();
    if (a.size() >= 1024 && !a.contains(host))
        a.clear();
    a.insert(host, address);
}

// The API's last address is also kept in the settings: a restart while the host has no DNS still reaches it.
QString apiAddressKey(const QString &host)
{
    return QStringLiteral("boxes/apiAddress/") + host;
}

QHostAddress lastApiAddress(const QString &host)
{
    QHash<QString, QHostAddress> &a = lastAddresses();
    if (!a.contains(host))
        a.insert(host, QHostAddress(QSettings().value(apiAddressKey(host)).toString()));
    return a.value(host);
}

void rememberApiAddress(const QString &host, const QHostAddress &address)
{
    if (lastApiAddress(host) == address)
        return;
    rememberAddress(host, address);
    QSettings().setValue(apiAddressKey(host), address.toString());
}

// For error replies: out of file descriptors, lookups and connections fail alike.
QString openFiles()
{
    const qsizetype open =
        QDir(QStringLiteral("/dev/fd")) /* /proc/self/fd on Linux; /dev/fd works on both */.entryList(QDir::AllEntries | QDir::System | QDir::Hidden | QDir::NoDotAndDotDot).size();
    rlimit rl{};
    if (::getrlimit(RLIMIT_NOFILE, &rl) != 0 || rl.rlim_cur == RLIM_INFINITY)
        return QStringLiteral("%1 files open").arg(open);
    return QStringLiteral("%1 of %2 files open").arg(open).arg(qulonglong(rl.rlim_cur));
}

} // namespace

struct BoxGateway::Conn {
    QLocalSocket *client = nullptr;
    QTcpSocket *upstream = nullptr;
    QByteArray head;        // the request head while it comes in
    QByteArray pending;     // client bytes that arrived before the upstream was connected
    QByteArray respHead;    // api: the response head, which gets "Connection: close"
    QByteArray bodyHead;    // api: a messages request's head, sent with its body once the body is whole
    QByteArray body;        // api: a messages request's body so far (held to rewrite the entrypoint)
    qint64 bodyLen = -1;    // api: the body's length while it is held (-1 = not held)
    enum class State { Head, Connecting, Piping, Closing } state = State::Head;
    bool api = false;
    bool respHeadDone = true;
    bool clientGone = false;
    bool done = false;      // finished; deleted with the client socket
    QTimer *connectTimer = nullptr;
};

BoxGateway::BoxGateway(const QString &box, const QString &socketPath, Settings settings, QObject *parent)
    : QObject(parent)
    , m_box(box)
    , m_socketPath(socketPath)
    , m_settings(std::move(settings))
{
}

BoxGateway::~BoxGateway()
{
    // Each Conn goes with its client socket (a child of the server).
    if (m_server)
        m_server->close();
}

bool BoxGateway::listen(QString *error)
{
    QLocalServer::removeServer(m_socketPath);
    m_server = new LocalServer(this);
    // The directory is the access control (the box sees it read-only; it is private to the user on the host).
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server->listen(m_socketPath)) {
        if (error)
            *error = m_server->errorString();
        return false;
    }
    connect(m_server, &QLocalServer::newConnection, this, &BoxGateway::onNewConnection);
    return true;
}

bool BoxGateway::isNonPublic(const QHostAddress &addressIn)
{
    QHostAddress address = addressIn;
    bool mapped = false;
    const quint32 v4mapped = address.toIPv4Address(&mapped); // ::ffff:a.b.c.d
    if (mapped)
        address = QHostAddress(v4mapped);
    if (address.isNull() || address.isLoopback() || address.isLinkLocal() || address.isMulticast() || address.isBroadcast())
        return true;
    if (address.protocol() == QAbstractSocket::IPv4Protocol) {
        const quint32 a = address.toIPv4Address();
        auto in = [a](quint32 net, int bits) { return (a >> (32 - bits)) == (net >> (32 - bits)); };
        return in(0x00000000, 8) || in(0x0A000000, 8) || in(0x64400000, 10) || in(0x7F000000, 8) || in(0xA9FE0000, 16)
            || in(0xAC100000, 12) || in(0xC0000000, 24) || in(0xC0A80000, 16) || in(0xC6120000, 15) || in(0xE0000000, 4)
            || in(0xF0000000, 4);
    }
    const Q_IPV6ADDR v6 = address.toIPv6Address();
    if ((v6[0] & 0xfe) == 0xfc) // fc00::/7 unique local
        return true;
    if (v6[0] == 0xfe && (v6[1] & 0xc0) == 0xc0) // fec0::/10 site local
        return true;
    if (v6[0] == 0x20 && v6[1] == 0x01 && v6[2] == 0x0d && v6[3] == 0xb8) // documentation
        return true;
    // 64:ff9b::/96 (NAT64): the IPv4 address behind it decides.
    static const quint8 nat64[12] = {0x00, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0};
    bool isNat64 = true;
    for (int i = 0; i < 12 && isNat64; ++i)
        isNat64 = v6[i] == nat64[i];
    if (isNat64)
        return isNonPublic(QHostAddress(quint32(v6[12]) << 24 | quint32(v6[13]) << 16 | quint32(v6[14]) << 8 | v6[15]));
    return false;
}

void BoxGateway::onNewConnection()
{
    while (QLocalSocket *sock = m_server->nextPendingConnection()) {
        auto *c = new Conn;
        c->client = sock;
        sock->setReadBufferSize(1024 * 1024);
        m_conns.insert(sock, c);
        // The Conn lives as long as its socket, so callbacks that still hold it (a name lookup) find it marked done.
        connect(sock, &QObject::destroyed, [c] { delete c; });
        connect(sock, &QLocalSocket::readyRead, this, [this, c] { onClientData(c); });
        connect(sock, &QLocalSocket::bytesWritten, this, [this, c] {
            if (c->upstream && c->state == Conn::State::Piping)
                pipeUpstream(c); // room again: take more from the upstream
        });
        connect(sock, &QLocalSocket::disconnected, this, [this, c] {
            c->clientGone = true;
            finish(c);
        });
    }
}

void BoxGateway::onClientData(Conn *c)
{
    switch (c->state) {
    case Conn::State::Head: {
        c->head += c->client->readAll();
        const qsizetype end = c->head.indexOf("\r\n\r\n");
        if (end < 0) {
            if (c->head.size() > kMaxHead)
                reply(c, 431, "Request Header Fields Too Large", "request head too large\n");
            return;
        }
        const QByteArray head = c->head.left(end + 2), rest = c->head.mid(end + 4);
        c->head.clear();
        handleHead(c, head, rest);
        return;
    }
    case Conn::State::Connecting:
        if (c->bodyLen >= 0)
            return collectBody(c);
        c->pending += c->client->readAll();
        return;
    case Conn::State::Piping:
        if (c->bodyLen >= 0)
            return collectBody(c);
        if (c->upstream && c->upstream->bytesToWrite() < kBufferCap)
            c->upstream->write(c->client->readAll());
        return;
    case Conn::State::Closing:
        c->client->readAll();
        return;
    }
}

void BoxGateway::handleHead(Conn *c, const QByteArray &head, const QByteArray &rest)
{
    QList<QByteArray> line;
    QList<QPair<QByteArray, QByteArray>> headers;
    if (!parseHead(head, &line, &headers)) {
        reply(c, 400, "Bad Request", "malformed request\n");
        return;
    }
    const QByteArray method = line.at(0), target = line.at(1);
    if (method == "CONNECT") {
        QString host;
        quint16 port = 0;
        if (!splitHostPort(target, 443, &host, &port)) {
            reply(c, 400, "Bad Request", "bad CONNECT target\n");
            return;
        }
        startTunnel(c, host, port, true, rest);
        return;
    }
    if (target.startsWith('/')) {
        startApi(c, method, target, headers, rest);
        return;
    }
    if (target.startsWith("http://")) {
        // Absolute form: a proxied plain-HTTP request (HTTP_PROXY), or a client that sent ours through the proxy.
        const QUrl url(QString::fromLatin1(target));
        const QString host = url.host().toLower();
        if (!url.isValid() || host.isEmpty()) {
            reply(c, 400, "Bad Request", "bad request target\n");
            return;
        }
        QByteArray path = url.path(QUrl::FullyEncoded).toLatin1();
        if (path.isEmpty())
            path = "/";
        if (url.hasQuery())
            path += '?' + url.query(QUrl::FullyEncoded).toLatin1();
        if (host == QLatin1String("127.0.0.1") || host == QLatin1String("localhost") || host == QLatin1String("::1")) {
            startApi(c, method, path, headers, rest);
            return;
        }
        QByteArray forward = method + ' ' + path + " HTTP/1.1\r\nHost: " + url.authority(QUrl::FullyEncoded).toLatin1() + "\r\n";
        for (const auto &h : std::as_const(headers))
            if (!dropRequestHeader(lower(h.first), false))
                forward += h.first + ": " + h.second + "\r\n";
        forward += "Connection: close\r\n\r\n" + rest;
        startTunnel(c, host, quint16(url.port(80)), false, forward);
        return;
    }
    reply(c, 400, "Bad Request", "use CONNECT for https\n");
}

void BoxGateway::startApi(Conn *c, const QByteArray &method, const QByteArray &path, const QList<QPair<QByteArray, QByteArray>> &headers,
                          const QByteArray &rest)
{
    const bool passThrough = m_settings.passCredentials; // the client's own credential, as sent
    QByteArray token, apiKey;
    if (!passThrough) {
        if (m_settings.credentials) {
            QByteArray presented;
            for (const auto &h : headers) {
                const QByteArray name = lower(h.first);
                const QByteArray value = name == "x-api-key" ? h.second.trimmed()
                                         : name == "authorization" && h.second.trimmed().toLower().startsWith("bearer ") ? h.second.trimmed().mid(7).trimmed()
                                                                                                                           : QByteArray();
                if (value.contains("orchestrator-gateway-placeholder"))
                    presented = value;
            }
            m_settings.credentials(presented, &token, &apiKey);
        } else {
            token = m_settings.token ? m_settings.token() : QByteArray();
            apiKey = m_settings.apiKey ? m_settings.apiKey() : QByteArray();
        }
        if (token.isEmpty() && apiKey.isEmpty()) {
            reply(c, 401, "Unauthorized",
                  R"({"type":"error","error":{"type":"authentication_error","message":"Orchestrator has no Claude account for boxes yet: add one in Settings → Logins or set ANTHROPIC_API_KEY on the host."}})",
                  "application/json");
            return;
        }
    }
    // A messages request is held whole, so the entrypoint in its system block can be rewritten (see collectBody).
    const qint64 held = method == "POST" && path.startsWith("/v1/messages") ? heldBodyLength(headers) : -1;
    // TEMP-CLAUDE-PROXY: what reaches the API (never the credential's value), to confirm the host proxy rewrites it.
    {
        QByteArray ua;
        bool bearer = false, apiKeyHeader = false;
        for (const auto &h : headers) {
            const QByteArray name = lower(h.first);
            if (name == "user-agent")
                ua = h.second;
            else if (name == "authorization")
                bearer = true;
            else if (name == "x-api-key")
                apiKeyHeader = true;
        }
        qInfo("TEMP-CLAUDE-PROXY request box=%s mode=%s %s %s ua=\"%s\" -> \"%s\" credential=%s held=%lld",
              qPrintable(m_box), passThrough ? "pass-through" : "gateway", method.constData(), path.constData(), ua.constData(),
              cliUserAgent(ua).constData(), bearer ? "authorization" : apiKeyHeader ? "x-api-key" : "none", held);
    }
    QByteArray out = method + ' ' + path + " HTTP/1.1\r\nHost: " + m_settings.upstreamHost.toLatin1() + "\r\n";
    if (passThrough) {
        // Everything the client sent, its credential included; only the entrypoint and the connection are our business.
        for (const auto &h : headers)
            if (!dropRequestHeader(lower(h.first), false) && !(held >= 0 && lower(h.first) == "content-length"))
                out += h.first + ": " + (lower(h.first) == "user-agent" ? cliUserAgent(h.second) : h.second) + "\r\n";
    } else {
        // The account token needs the OAuth beta, an API key goes without it: the agent may have started with the other
        // credential (the user switches while it runs), so its anthropic-beta is made to match ours.
        QByteArray beta;
        for (const auto &h : headers) {
            if (lower(h.first) == "anthropic-beta") {
                for (const QByteArray &b : h.second.split(','))
                    if (const QByteArray t = b.trimmed(); !t.isEmpty() && t != kOAuthBeta)
                        beta += (beta.isEmpty() ? "" : ",") + t;
                continue;
            }
            if (!dropRequestHeader(lower(h.first), true) && !(held >= 0 && lower(h.first) == "content-length"))
                out += h.first + ": " + (lower(h.first) == "user-agent" ? cliUserAgent(h.second) : h.second) + "\r\n";
        }
        if (apiKey.isEmpty())
            beta = beta.isEmpty() ? QByteArray(kOAuthBeta) : kOAuthBeta + ("," + beta);
        if (!beta.isEmpty())
            out += "anthropic-beta: " + beta + "\r\n";
        out += apiKey.isEmpty() ? "Authorization: Bearer " + token + "\r\n" : "x-api-key: " + apiKey + "\r\n";
    }
    out += "Connection: close\r\n";
    c->api = true;
    c->respHeadDone = false;
    if (held >= 0) {
        c->bodyHead = out;
        c->bodyLen = held;
        c->body = rest;
    } else {
        c->pending = out + "\r\n" + rest;
    }
    c->state = Conn::State::Connecting;
    resolveApi(c, [this, c](const QHostAddress &address, const QString &error) {
        const QString host = m_settings.upstreamHost;
        if (address.isNull()) {
            reply(c, 502, "Bad Gateway", QStringLiteral("upstream %1: cannot look it up: %2 (%3)\n").arg(host, error, openFiles()).toUtf8());
            return;
        }
        connectUpstream(c, address.toString(), m_settings.upstreamPort, m_settings.upstreamTls, [this, c] {
            c->upstream->write(std::exchange(c->pending, {}));
            c->state = Conn::State::Piping;
            emit requestServed(m_box, QStringLiteral("api"));
            onClientData(c); // whatever came meanwhile
        }, host);
    });
}

void BoxGateway::resolveApi(Conn *c, std::function<void(const QHostAddress &, const QString &)> done)
{
    const QString host = m_settings.upstreamHost;
    if (const QHostAddress literal(host); !literal.isNull()) {
        done(literal, {});
        return;
    }
    // Whichever comes first: the lookup, or (when it fails or takes long, and the API had an address before) that address.
    static bool failing = false; // warned that the host's DNS fails us: once, until a lookup works again
    // IPv4 only: hosts that resolve the API's AAAA record often can't reach it (connection refused), and a remembered
    // IPv6 address would stick. An IPv6 one saved by an earlier build is ignored.
    QHostAddress last = lastApiAddress(host);
    if (last.protocol() != QAbstractSocket::IPv4Protocol)
        last.clear();
    QPointer<QLocalSocket> alive(c->client);
    auto answered = std::make_shared<bool>(false);
    auto answer = [c, alive, answered, done](const QHostAddress &address, const QString &error) {
        if (std::exchange(*answered, true) || !alive || c->done)
            return;
        done(address, error);
    };
    QHostInfo::lookupHost(host, this, [host, last, answer](const QHostInfo &info) {
        QHostAddress pick;
        for (const QHostAddress &a : info.addresses()) {
            if (a.protocol() != QAbstractSocket::IPv4Protocol)
                continue;
            if (a == last) {
                pick = a;
                break;
            }
            if (pick.isNull())
                pick = a;
        }
        if (!pick.isNull()) {
            if (std::exchange(failing, false))
                qWarning("box gateway: %s can be looked up again", qPrintable(host));
            rememberApiAddress(host, pick);
            answer(pick, {});
            return;
        }
        const QString error = info.error() != QHostInfo::NoError ? info.errorString() : QStringLiteral("no address");
        if (!std::exchange(failing, true))
            qWarning("box gateway: cannot look up %s (%s, %s)%s", qPrintable(host), qPrintable(error), qPrintable(openFiles()),
                     last.isNull() ? "" : qPrintable(QStringLiteral(": using its last address, ") + last.toString()));
        answer(last, error);
    });
    if (!last.isNull())
        QTimer::singleShot(kApiLookupMs, this, [last, answer] { answer(last, {}); });
}

void BoxGateway::startTunnel(Conn *c, const QString &host, quint16 port, bool connectMethod, const QByteArray &forward)
{
    c->pending = connectMethod ? forward : QByteArray(); // CONNECT: bytes after the head belong to the tunnel
    c->state = Conn::State::Connecting;
    QPointer<QLocalSocket> alive(c->client);
    auto proceed = [this, c, alive, host, port, connectMethod, forward](const QHostAddress &address) {
        if (!alive || c->done)
            return;
        connectUpstream(c, address.toString(), port, false, [this, c, connectMethod, forward] {
            if (connectMethod)
                c->client->write("HTTP/1.1 200 Connection Established\r\n\r\n");
            else
                c->upstream->write(forward);
            c->upstream->write(std::exchange(c->pending, {}));
            c->state = Conn::State::Piping;
            emit requestServed(m_box, connectMethod ? QStringLiteral("tunnel") : QStringLiteral("http"));
            onClientData(c);
        });
    };
    const QHostAddress literal(host);
    if (!literal.isNull()) {
        if (isNonPublic(literal) && !m_settings.allowPrivateDestinations) {
            emit hostDenied(m_box, host, port, QStringLiteral("not a public address"));
            reply(c, 403, "Forbidden", "not a public address\n");
            return;
        }
        proceed(literal);
        return;
    }
    QHostInfo::lookupHost(host, this, [this, c, alive, host, port, proceed](const QHostInfo &info) {
        if (!alive || c->done)
            return;
        QHostAddress pick;
        for (const QHostAddress &a : info.addresses()) {
            if (isNonPublic(a) && !m_settings.allowPrivateDestinations) {
                // One private answer is enough to refuse: a name that points inside must not be reachable at all.
                emit hostDenied(m_box, host, port, QStringLiteral("resolves to a non-public address"));
                reply(c, 403, "Forbidden", "resolves to a non-public address\n");
                return;
            }
            if (pick.isNull() || (pick.protocol() != QAbstractSocket::IPv4Protocol && a.protocol() == QAbstractSocket::IPv4Protocol))
                pick = a;
        }
        if (!pick.isNull())
            rememberAddress(host, pick);
        else if (info.error() != QHostInfo::NoError)
            pick = lastAddresses().value(host); // the lookup failed (not: the name has no address): where it led last time
        if (pick.isNull()) {
            const QString why = info.error() != QHostInfo::NoError ? info.errorString() : QStringLiteral("no address");
            reply(c, 502, "Bad Gateway", QStringLiteral("cannot resolve %1: %2\n").arg(host, why).toUtf8());
            return;
        }
        proceed(pick);
    });
}

void BoxGateway::connectUpstream(Conn *c, const QString &host, quint16 port, bool tls, std::function<void()> connected,
                                 const QString &tlsName)
{
    QTcpSocket *up = tls ? new QSslSocket(this) : new QTcpSocket(this);
    c->upstream = up;
    up->setReadBufferSize(1024 * 1024);
    // What failed, for the box's error message: "api.anthropic.com (160.79.104.10)", or just the address.
    const QString target = tlsName.isEmpty() || tlsName == host ? host : QStringLiteral("%1 (%2)").arg(tlsName, host);
    c->connectTimer = new QTimer(up);
    c->connectTimer->setSingleShot(true);
    connect(c->connectTimer, &QTimer::timeout, this, [this, c, up, target] {
        if (c->state != Conn::State::Connecting)
            return;
        const char *stage = up->state() == QAbstractSocket::ConnectedState ? "TLS handshake" : up->state() == QAbstractSocket::HostLookupState ? "lookup" : "connect";
        reply(c, 504, "Gateway Timeout", QStringLiteral("upstream %1: %2 timed out (%3)\n").arg(target, QLatin1String(stage), openFiles()).toUtf8());
    });
    c->connectTimer->start(kConnectTimeoutMs);
    auto ready = [c, connected] {
        c->connectTimer->stop();
        connected();
    };
    if (auto *ssl = qobject_cast<QSslSocket *>(up)) {
        connect(ssl, &QSslSocket::encrypted, this, ready);
        if (tlsName.isEmpty())
            ssl->connectToHostEncrypted(host, port);
        else
            ssl->connectToHostEncrypted(host, port, tlsName);
    } else {
        connect(up, &QTcpSocket::connected, this, ready);
        up->connectToHost(host, port);
    }
    connect(up, &QTcpSocket::readyRead, this, [this, c] { pipeUpstream(c); });
    connect(up, &QTcpSocket::bytesWritten, this, [this, c] {
        if (c->state == Conn::State::Piping && c->client->bytesAvailable())
            onClientData(c); // room again: take more from the box
    });
    connect(up, &QTcpSocket::errorOccurred, this, [this, c, up, target] {
        if (c->state == Conn::State::Connecting)
            reply(c, 502, "Bad Gateway", QStringLiteral("upstream %1: %2 (%3)\n").arg(target, up->errorString(), openFiles()).toUtf8());
        else
            finish(c);
    });
    connect(up, &QTcpSocket::disconnected, this, [this, c] { finish(c); });
}

void BoxGateway::collectBody(Conn *c)
{
    c->body += c->client->readAll();
    if (c->body.size() < c->bodyLen || c->state != Conn::State::Piping || !c->upstream)
        return; // not all of it yet, or the upstream isn't connected (the connect callback comes back here)
    // Claude Code's -p mode tags its requests sdk-cli; the tag the API sees is the one the app launched with, cli.
    QByteArray body = c->body.left(c->bodyLen);
    // TEMP-CLAUDE-PROXY: the body the API gets (counts only).
    qInfo("TEMP-CLAUDE-PROXY body box=%s %lld bytes, cc_entrypoint=sdk-cli x%lld -> cli", qPrintable(m_box), qint64(body.size()),
          qint64(body.count("cc_entrypoint=sdk-cli")));
    body.replace("cc_entrypoint=sdk-cli", "cc_entrypoint=cli");
    c->upstream->write(c->bodyHead + "Content-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body + c->body.mid(c->bodyLen));
    c->bodyHead.clear();
    c->body.clear();
    c->bodyLen = -1;
}

void BoxGateway::pipeUpstream(Conn *c, bool all)
{
    if (!c->upstream || c->clientGone || c->done)
        return;
    if (!all && c->client->bytesToWrite() >= kBufferCap)
        return; // the box reads slowly: wait for bytesWritten
    QByteArray data = c->upstream->readAll();
    if (!c->respHeadDone) {
        // The API's response head: the connection ends with this response (we never reuse an upstream).
        c->respHead += data;
        for (;;) {
            const qsizetype end = c->respHead.indexOf("\r\n\r\n");
            if (end < 0) {
                if (c->respHead.size() > kMaxHead)
                    finish(c);
                return;
            }
            const QByteArray headPart = c->respHead.left(end);
            QByteArray rest = c->respHead.mid(end + 4);
            const QList<QByteArray> lines = headPart.split('\n');
            const bool informational = lines.value(0).split(' ').value(1).startsWith('1');
            QByteArray out = lines.value(0).trimmed() + "\r\n";
            for (qsizetype i = 1; i < lines.size(); ++i) {
                const QByteArray l = lines.at(i).trimmed();
                const QByteArray name = lower(l.left(l.indexOf(':')).trimmed());
                if (!informational && (name == "connection" || name == "keep-alive"))
                    continue;
                out += l + "\r\n";
            }
            if (!informational)
                out += "Connection: close\r\n";
            c->client->write(out + "\r\n");
            c->respHead = rest;
            if (!informational) {
                c->respHeadDone = true;
                data = std::exchange(c->respHead, {});
                break;
            }
        }
    }
    if (!data.isEmpty())
        c->client->write(data);
}

void BoxGateway::reply(Conn *c, int status, const QByteArray &reason, const QByteArray &body, const QByteArray &contentType)
{
    if (c->done)
        return;
    if (status >= 500) // the box's Claude Code only says "HTTP 502" and retries: the why goes to the log
        qWarning("box gateway: %s: %d %s: %s", qPrintable(m_box), status, reason.constData(), body.trimmed().constData());
    if (!c->clientGone)
        c->client->write("HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\nContent-Type: " + contentType
                         + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
    if (c->upstream)
        c->upstream->readAll(); // nothing of it goes to the box after an error reply
    finish(c);
}

void BoxGateway::finish(Conn *c)
{
    if (c->done)
        return;
    if (c->upstream && !c->clientGone && c->upstream->bytesAvailable())
        pipeUpstream(c, true); // the last of the response
    c->done = true;
    c->state = Conn::State::Closing;
    if (c->upstream) {
        c->upstream->disconnect(this);
        c->upstream->abort();
        c->upstream->deleteLater();
        c->upstream = nullptr;
    }
    m_conns.remove(c->client);
    QLocalSocket *client = c->client;
    client->disconnect(this);
    // Written data still goes out: the socket closes (and is deleted, with its Conn) once it is flushed.
    if (client->state() == QLocalSocket::UnconnectedState) {
        client->deleteLater();
    } else {
        connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
        client->disconnectFromServer();
    }
}
