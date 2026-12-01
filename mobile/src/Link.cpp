#include "Link.h"

#include "RemoteClient.h"
#include "RemoteProtocol.h"
#include "Wire.h"

#include <QGuiApplication>
#include <QJSEngine>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QSettings>
#include <QUdpSocket>

#include <iterator>

namespace {
Link *s_instance = nullptr;
constexpr int kConnectTimeoutMs = 15000;    // TCP connect + pairing check + the initial snapshot
constexpr int kRetryMs[] = {1000, 2000, 4000, 8000, 15000, 30000};
constexpr int kDiscoverMs = 2500;

QString key(const char *name) { return QStringLiteral("link/") + QLatin1String(name); }
} // namespace

Link::Link(RemoteClient *client, QObject *parent)
    : QObject(parent)
    , m_client(client)
{
    s_instance = this;
    QSettings st;
    m_host = st.value(key("host")).toString();
    m_port = st.value(key("port"), int(Wire::kDefaultPort)).toInt();
    m_code = st.value(key("code")).toString();
    m_serverName = st.value(key("serverName")).toString();
    m_everConnected = st.value(key("connectedOnce"), false).toBool();

    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, &Link::connectNow);
    m_discoverEnd.setSingleShot(true);
    connect(&m_discoverEnd, &QTimer::timeout, this, [this] {
        m_discovering = false;
        emit serversChanged();
    });

    connect(m_client, &RemoteClient::connectFinished, this, &Link::onConnectFinished);
    connect(m_client, &RemoteClient::connectedChanged, this, &Link::onConnectedChanged);
    connect(m_client, &RemoteClient::shutdownReceived, this, &Link::onShutdown);

    // Back in front (Android may have dropped the connection meanwhile): reconnect at once.
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState s) {
        const bool active = s == Qt::ApplicationActive;
        if (m_client->isConnected())
            m_client->setActive(active);
        if (active && paired() && !m_demo && !m_client->isConnected() && !m_client->isConnecting()
            && m_state != QLatin1String("failed"))
            connectNow();
    });
}

Link::~Link()
{
    if (s_instance == this)
        s_instance = nullptr;
}

Link *Link::instance()
{
    return s_instance;
}

Link *Link::create(QQmlEngine *, QJSEngine *)
{
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

void Link::start()
{
    if (!paired() || m_demo)
        return;
    // The computer's address may have changed since we last saw it: look for it on this network too,
    // so a new IP fixes itself without the user touching anything.
    discover();
    connectNow();
}

AppController *Link::app() const
{
    return qobject_cast<AppController *>(m_client->root());
}

void Link::setDemo(bool on)
{
    if (on == m_demo)
        return;
    m_demo = on;
    emit demoChanged();
    if (on) {
        m_retry.stop();
        m_client->disconnectFromServer();
        setState(paired() ? QStringLiteral("reconnecting") : QStringLiteral("unpaired"), QStringLiteral("Showing sample data"));
    } else {
        start();
    }
}

QString Link::serverName() const
{
    const QString name = m_client->serverInfo().value(QStringLiteral("name")).toString();
    return name.isEmpty() ? m_host : name;
}

void Link::pair(const QString &host, int port, const QString &code)
{
    m_host = host.trimmed();
    m_port = port > 0 && port < 65536 ? port : Wire::kDefaultPort;
    m_code = Wire::normalizeCode(code);
    m_serverName.clear();   // a different computer than last time, until it says hello
    m_everConnected = false;
    QSettings st;
    st.setValue(key("host"), m_host);
    st.setValue(key("port"), m_port);
    st.setValue(key("code"), m_code);
    st.setValue(key("connectedOnce"), false);
    st.remove(key("serverName"));
    emit pairingChanged();
    if (m_demo) {
        m_demo = false;
        emit demoChanged();
    }
    connectNow();
}

void Link::reconnect()
{
    if (paired() && !m_demo)
        connectNow();
}

void Link::unpair()
{
    m_retry.stop();
    m_client->disconnectFromServer();
    m_host.clear();
    m_code.clear();
    m_everConnected = false;
    QSettings st;
    st.remove(QStringLiteral("link"));
    emit pairingChanged();
    setState(QStringLiteral("unpaired"));
}

void Link::connectNow()
{
    m_retry.stop();
    if (!paired() || m_demo)
        return;
    if (m_state != QLatin1String("reconnecting"))
        setState(QStringLiteral("connecting"));
    m_client->connectToHost(m_host, quint16(m_port), m_code, kConnectTimeoutMs);
}

void Link::onConnectFinished(const QString &error)
{
    if (error.isEmpty()) {
        m_attempt = 0;
        m_latencyMs = m_client->tcpConnectMs();
        if (!m_everConnected) {
            m_everConnected = true;
            QSettings().setValue(key("connectedOnce"), true);
        }
        // Remember the computer's name so discovery can find it again if its address changes.
        const QString name = m_client->serverInfo().value(QStringLiteral("name")).toString();
        if (!name.isEmpty() && name != m_serverName) {
            m_serverName = name;
            QSettings().setValue(key("serverName"), name);
            emit pairingChanged();
        }
        m_client->setActive(qGuiApp->applicationState() == Qt::ApplicationActive);
        emit appChanged();
        setState(QStringLiteral("connected"));
        return;
    }
    const QString why = m_client->serverInfo().value(QStringLiteral("error")).toString();
    if (why == QLatin1String("auth")) {
        setState(QStringLiteral("failed"), QStringLiteral("Wrong PIN. It's in Settings › Phone on the computer."));
        return;
    }
    if (why == QLatin1String("version")) {
        setState(QStringLiteral("failed"), QStringLiteral("The computer runs a different version of Orchestrator. "
                                                          "Build this app from the same source as the server."));
        return;
    }
    // Not there (yet): a server we've reached before is retried, with growing pauses; a new one is
    // probably mistyped, so say so.
    if (m_everConnected) {
        setState(QStringLiteral("reconnecting"), QStringLiteral("Can't reach %1: %2").arg(serverName(), error));
        scheduleRetry();
    } else {
        setState(QStringLiteral("failed"), QStringLiteral("Can't reach %1 on port %2: %3").arg(m_host).arg(m_port).arg(error));
    }
}

void Link::onConnectedChanged()
{
    // lost (network, server restarted): keep the last state on screen and get it back
    if (!m_client->isConnected() && m_state == QLatin1String("connected")) {
        setState(QStringLiteral("reconnecting"), QStringLiteral("Connection to %1 lost").arg(serverName()));
        scheduleRetry(500);
    }
}

void Link::onShutdown(const QString &reason)
{
    // "replaced": a newer server takes over in a moment. "disabled": remote access was switched off
    // (or the pairing PIN changed). "quit": Orchestrator was closed on the computer.
    if (reason == QLatin1String("replaced")) {
        setState(QStringLiteral("reconnecting"), QStringLiteral("%1 is restarting").arg(serverName()));
        scheduleRetry(1000);
    } else if (reason == QLatin1String("disabled")) {
        setState(QStringLiteral("reconnecting"), QStringLiteral("Remote access was turned off on %1").arg(serverName()));
        m_attempt = 3;
        scheduleRetry();
    } else {
        setState(QStringLiteral("reconnecting"), QStringLiteral("Orchestrator was closed on %1").arg(serverName()));
        m_attempt = 3; // check back now and then
        scheduleRetry();
    }
}

void Link::scheduleRetry(int ms)
{
    if (m_demo || !paired())
        return;
    lookForServer(); // its address may have changed: find it again while we wait
    if (ms < 0) {
        constexpr int n = int(std::size(kRetryMs));
        ms = kRetryMs[qMin(m_attempt, n - 1)];
        ++m_attempt;
    }
    m_retry.start(ms);
}

void Link::setState(const QString &state, const QString &message)
{
    if (state == m_state && message == m_message)
        return;
    m_state = state;
    m_message = message;
    emit stateChanged();
}

// ---- discovery ----------------------------------------------------------------------------

void Link::discover()
{
    if (!m_udp) {
        m_udp = new QUdpSocket(this);
        if (!m_udp->bind(QHostAddress::AnyIPv4, 0)) {
            qWarning("link: discovery: %s", qPrintable(m_udp->errorString()));
            delete m_udp;
            m_udp = nullptr;
            return;
        }
        connect(m_udp, &QUdpSocket::readyRead, this, &Link::onDiscoveryReply);
    }
    m_servers.clear();
    m_discovering = true;
    emit serversChanged();
    sendProbes();
    QTimer::singleShot(700, this, [this] { if (m_discovering) sendProbes(); }); // UDP may drop one
    m_discoverEnd.start(kDiscoverMs);
}

void Link::lookForServer()
{
    if (m_discovering || m_demo || !paired())
        return;
    discover();
}

void Link::sendProbes()
{
    const QByteArray probe(Wire::kProbe);
    m_udp->writeDatagram(probe, QHostAddress::Broadcast, Wire::kDefaultPort);
    // directed broadcasts too: some networks drop 255.255.255.255
    for (const QNetworkInterface &nif : QNetworkInterface::allInterfaces()) {
        const auto f = nif.flags();
        if (!(f & QNetworkInterface::IsUp) || !(f & QNetworkInterface::CanBroadcast) || (f & QNetworkInterface::IsLoopBack))
            continue;
        for (const QNetworkAddressEntry &e : nif.addressEntries())
            if (e.ip().protocol() == QAbstractSocket::IPv4Protocol && !e.broadcast().isNull())
                m_udp->writeDatagram(probe, e.broadcast(), Wire::kDefaultPort);
    }
}

void Link::onDiscoveryReply()
{
    bool changed = false;
    QString foundHost;
    QString foundName;
    int foundPort = 0;
    while (m_udp && m_udp->hasPendingDatagrams()) {
        const QNetworkDatagram d = m_udp->receiveDatagram(2048);
        const QJsonObject o = QJsonDocument::fromJson(d.data()).object();
        if (o.value(QStringLiteral("orchestrator")).toInt() != 1)
            continue;
        QHostAddress from = d.senderAddress();
        bool ok = false;
        if (const quint32 v4 = from.toIPv4Address(&ok); ok)
            from = QHostAddress(v4);
        const QString host = from.toString();
        const int port = o.value(QStringLiteral("port")).toInt(Wire::kDefaultPort);
        const QString name = o.value(QStringLiteral("name")).toString(host);
        const bool compatible = o.value(QStringLiteral("hash")).toString() == QLatin1String(RemoteProtocol::kHash);
        // Is this the computer we paired with (it answers to the same name)? Remember the first.
        if (foundHost.isEmpty() && compatible && !m_serverName.isEmpty() && name == m_serverName) {
            foundHost = host;
            foundPort = port;
            foundName = name;
        }
        bool known = false;
        for (const QVariant &s : std::as_const(m_servers)) {
            const QVariantMap m = s.toMap();
            known |= m.value(QStringLiteral("host")).toString() == host && m.value(QStringLiteral("port")).toInt() == port;
        }
        if (known)
            continue;
        m_servers.append(QVariantMap{{QStringLiteral("name"), name},
                                     {QStringLiteral("host"), host},
                                     {QStringLiteral("port"), port},
                                     {QStringLiteral("compatible"), compatible}});
        changed = true;
    }
    if (changed)
        emit serversChanged();
    // Our computer turned up at another address (a new DHCP lease, say): follow it.
    if (!foundHost.isEmpty())
        adoptServer(foundHost, foundPort, foundName);
}

// Move the pairing to `host`: the server we knew is there now. Reconnects unless we're already up.
void Link::adoptServer(const QString &host, int port, const QString &name)
{
    if (m_client->isConnected() || (host == m_host && port == m_port))
        return;
    m_host = host;
    m_port = port > 0 && port < 65536 ? port : Wire::kDefaultPort;
    if (!name.isEmpty())
        m_serverName = name;
    QSettings st;
    st.setValue(key("host"), m_host);
    st.setValue(key("port"), m_port);
    st.setValue(key("serverName"), m_serverName);
    emit pairingChanged();
    connectNow();
}
