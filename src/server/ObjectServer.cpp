#include "ObjectServer.h"

#include "Handover.h"
#include "PlatformCompat.h"
#include "LocalServer.h"
#include "RemoteProtocol.h"
#include "Wire.h"

#include <QAbstractItemModel>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QMetaMethod>
#include <QMetaProperty>
#include <QNetworkDatagram>
#include <QRandomGenerator>
#include <QSysInfo>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>

#include <algorithm>

#include <sys/socket.h>
#include <unistd.h>

namespace {
constexpr int kChunkRows = 64; // rows per ModelReset / ModelInsert frame (a big transcript arrives in pieces)
constexpr int kMaxArgs = 10;
constexpr int kHelloTimeoutMs = 10000;  // a remote peer has this long to prove it knows the pairing code
constexpr int kMaxHelloBytes = 64 << 10; // and can't send more than this before it has
} // namespace

struct ObjectServer::Client {
    int key = 0;
    QIODevice *io = nullptr;    // the connection: a QLocalSocket, or a QTcpSocket for remote clients
    QTcpSocket *tcp = nullptr;  // remote clients only
    QByteArray buf;
    QByteArray nonce;           // remote: the challenge its Auth has to answer
    QString peer;               // remote: address and device, for the log
    qint64 pid = 0;
    bool authed = false;        // remote: proved it knows the pairing code
    bool ready = false;
    bool snapshotting = false; // getting the initial snapshot: hears about objects exposed meanwhile
    bool active = false;

    bool isConnected() const
    {
        return tcp ? tcp->state() == QAbstractSocket::ConnectedState
                   : static_cast<QLocalSocket *>(io)->state() == QLocalSocket::ConnectedState;
    }
    // after what was written is out
    void close()
    {
        if (tcp) {
            tcp->flush();
            tcp->disconnectFromHost();
        } else {
            auto *s = static_cast<QLocalSocket *>(io);
            s->flush();
            s->disconnectFromServer();
        }
    }
    void abort()
    {
        if (tcp)
            tcp->abort();
        else
            static_cast<QLocalSocket *>(io)->abort();
    }
};

struct ObjectServer::ClassData {
    const QMetaObject *cls = nullptr; // the served class (the object's may be a subclass)
    QByteArray name;
    bool model = false, lazy = false;
    int idProp = -1;                    // CONSTANT QString "id": stable object ids
    int countProp = -1;                 // models: "count" — the UI counts its own rows
    int countNotify = -1;               // its relative signal index
    QHash<int, QList<int>> notifyProps; // relative signal index -> relative property indexes
    QSet<int> constantProps;
};

struct ObjectServer::Entry {
    QString id;
    QObject *obj = nullptr;
    const ClassData *cd = nullptr;
    QVariantList sent; // properties as last sent (wire form)
    QSet<int> dirty;
    bool jsWrapped = false;
    // models
    QList<int> roles;
    QList<QByteArray> roleNames;
    QList<QVariantList> rows; // as last sent, while anyone is subscribed
    QSet<Client *> subs;
};

QString ObjectServer::defaultSocketPath()
{
    return QFileInfo(Handover::controlPath()).absoluteDir().filePath(QStringLiteral("server.sock"));
}

ObjectServer::ObjectServer(QObject *root, QObject *parent)
    : QObject(parent)
    , m_root(root)
    , m_startedAt(QDateTime::currentDateTime())
    , m_exeMtime(QFileInfo(QCoreApplication::applicationFilePath()).lastModified())
    , m_hub(new SignalHub(this))
    , m_relay(new CallbackRelay(this))
{
    Wire::registerTypes();
    for (const char *n : RemoteProtocol::kClasses)
        m_exposedNames.insert(n);
    for (const char *n : RemoteProtocol::kLazyModels)
        m_lazyNames.insert(n);
    QJSEngine::setObjectOwnership(m_relay, QJSEngine::CppOwnership);
    m_relayJs = m_js.newQObject(m_relay);
    m_callbackFactory = m_js.evaluate(QStringLiteral(
        "(function (relay, client, id) { return function () { relay.fire(client, id, Array.prototype.slice.call(arguments)); }; })"));
    qApp->setProperty("orchUiActive", false);
    expose(m_root, QStringLiteral("App"));
}

ObjectServer::~ObjectServer()
{
    shutdown(QStringLiteral("quit"));
    qDeleteAll(m_clients);
    qDeleteAll(m_order);
    qDeleteAll(m_classes);
}

bool ObjectServer::listen(const QString &path)
{
    m_path = path;
    QDir().mkpath(QFileInfo(path).absolutePath());
    QLocalServer::removeServer(path);
    m_server = new LocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server->listen(path)) {
        qWarning("server: cannot listen on %s: %s", qPrintable(path), qPrintable(m_server->errorString()));
        return false;
    }
    connect(m_server, &QLocalServer::newConnection, this, &ObjectServer::onNewConnection);
    return true;
}

bool ObjectServer::listenTcp(const QHostAddress &address, quint16 port, const QString &pairingCode)
{
    stopTcp();
    m_pairingCode = Wire::normalizeCode(pairingCode);
    bool digits = false;
    m_pairingCode.toUInt(&digits);
    if (m_pairingCode.size() != 6 || !digits) {
        m_tcpError = QStringLiteral("the pairing PIN must be 6 digits");
        qWarning("server: remote access needs a 6-digit pairing PIN");
        return false;
    }
    m_tcp = new QTcpServer(this);
    if (!m_tcp->listen(address, port)) {
        m_tcpError = QStringLiteral("port %1: %2").arg(port).arg(m_tcp->errorString());
        qWarning("server: remote access: cannot listen on %s port %u: %s", qPrintable(address.toString()), port,
                 qPrintable(m_tcp->errorString()));
        delete m_tcp;
        m_tcp = nullptr;
        return false;
    }
    connect(m_tcp, &QTcpServer::newConnection, this, &ObjectServer::onNewTcpConnection);
    // LAN discovery: answer probes on the same port (UDP)
    m_discovery = new QUdpSocket(this);
    if (m_discovery->bind(QHostAddress::AnyIPv4, m_tcp->serverPort(), QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        connect(m_discovery, &QUdpSocket::readyRead, this, &ObjectServer::onDiscoveryProbe);
    } else {
        qWarning("server: LAN discovery is off (UDP port %u: %s)", m_tcp->serverPort(), qPrintable(m_discovery->errorString()));
        delete m_discovery;
        m_discovery = nullptr;
    }
    return true;
}

void ObjectServer::stopTcp()
{
    m_tcpError.clear();
    if (m_tcp) {
        m_tcp->close();
        m_tcp->deleteLater();
        m_tcp = nullptr;
    }
    if (m_discovery) {
        m_discovery->close();
        m_discovery->deleteLater();
        m_discovery = nullptr;
    }
    // "disabled": remote access was turned off (phones say so instead of waiting for the server)
    const QByteArray bye = (Wire::Out(Wire::Shutdown) << QStringLiteral("disabled")).frame();
    for (Client *c : std::as_const(m_clients)) {
        if (!c->tcp)
            continue;
        if (c->ready)
            send(c, bye);
        c->close(); // onDisconnected() cleans up
    }
}

QStringList ObjectServer::remoteDevices() const
{
    QStringList out;
    for (const Client *c : std::as_const(m_clients))
        if (c->tcp && c->ready)
            out << c->peer;
    return out;
}

quint16 ObjectServer::tcpPort() const
{
    return m_tcp ? m_tcp->serverPort() : 0;
}

int ObjectServer::clientCount() const
{
    return int(std::count_if(m_clients.cbegin(), m_clients.cend(), [](const Client *c) { return !c->tcp; }));
}

int ObjectServer::remoteClientCount() const
{
    return int(m_clients.size()) - clientCount();
}

void ObjectServer::shutdown(const QString &reason)
{
    if (m_closing)
        return;
    flushProps();
    m_closing = true;
    const QByteArray bye = (Wire::Out(Wire::Shutdown) << reason).frame();
    for (Client *c : std::as_const(m_clients)) {
        c->io->disconnect(this);
        if (c->ready)
            c->io->write(bye);
        c->close();
    }
    for (Entry *e : std::as_const(m_order)) {
        disconnect(e->obj, nullptr, this, nullptr);
        disconnect(e->obj, nullptr, m_hub, nullptr);
    }
    if (m_server) {
        m_server->close();
        QLocalServer::removeServer(m_path);
    }
    if (m_tcp)
        m_tcp->close();
    if (m_discovery)
        m_discovery->close();
}

// ---------------------------------------------------------------------------
// Connections
// ---------------------------------------------------------------------------

void ObjectServer::onNewConnection()
{
    while (QLocalSocket *s = m_server->nextPendingConnection()) {
        if (m_closing) {
            s->deleteLater();
            continue;
        }
        // only our own user (the socket's permissions say so too)
        uid_t peer = 0;
        if (!platform::peerUid(int(s->socketDescriptor()), &peer) || peer != ::getuid()) {
            qWarning("server: refusing a connection from another user");
            s->abort();
            s->deleteLater();
            continue;
        }
        auto *c = new Client;
        c->key = ++m_clientSeq;
        c->io = s;
        s->setParent(this);
        m_clients.append(c);
        connect(s, &QLocalSocket::readyRead, this, [this, c] { onReadyRead(c); });
        connect(s, &QLocalSocket::disconnected, this, [this, c] { onDisconnected(c); }, Qt::QueuedConnection);
        emit clientsChanged();
    }
}

void ObjectServer::onNewTcpConnection()
{
    while (QTcpSocket *s = m_tcp->nextPendingConnection()) {
        if (m_closing) {
            s->abort();
            s->deleteLater();
            continue;
        }
        s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        s->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
        auto *c = new Client;
        c->key = ++m_clientSeq;
        c->io = s;
        c->tcp = s;
        QHostAddress peer = s->peerAddress();
        if (bool v4 = false; peer.protocol() == QAbstractSocket::IPv6Protocol) {
            const quint32 a = peer.toIPv4Address(&v4); // ::ffff:192.168.1.23 -> 192.168.1.23
            if (v4)
                peer = QHostAddress(a);
        }
        c->peer = peer.toString();
        quint32 nonce[8];
        QRandomGenerator::system()->fillRange(nonce);
        c->nonce = QByteArray(reinterpret_cast<const char *>(nonce), sizeof nonce);
        s->setParent(this);
        m_clients.append(c);
        connect(s, &QTcpSocket::readyRead, this, [this, c] { onReadyRead(c); });
        connect(s, &QTcpSocket::disconnected, this, [this, c] { onDisconnected(c); }, Qt::QueuedConnection);
        send(c, (Wire::Out(Wire::Challenge) << c->nonce).frame());
        QTimer::singleShot(kHelloTimeoutMs, s, [this, c] {
            if (m_clients.contains(c) && !c->ready) {
                qInfo("server: remote %s didn't say hello in time", qPrintable(c->peer));
                c->abort();
            }
        });
        emit clientsChanged();
    }
}

// LAN discovery: a phone looking for servers broadcasts Wire::kProbe; say who we are.
void ObjectServer::onDiscoveryProbe()
{
    while (m_discovery && m_discovery->hasPendingDatagrams()) {
        const QNetworkDatagram d = m_discovery->receiveDatagram(256);
        if (d.data() != QByteArray(Wire::kProbe) || m_closing)
            continue;
        // only on the local network (no use as a reflector if the port is reachable from the internet)
        QHostAddress from = d.senderAddress();
        if (bool ok = false; from.protocol() == QAbstractSocket::IPv6Protocol) {
            const QHostAddress v4(from.toIPv4Address(&ok));
            if (ok)
                from = v4;
        }
        if (!from.isPrivateUse() && !from.isLinkLocal() && !from.isLoopback())
            continue;
        const QJsonObject me{{QStringLiteral("orchestrator"), 1},
                             {QStringLiteral("name"), QSysInfo::machineHostName()},
                             {QStringLiteral("port"), int(m_tcp->serverPort())},
                             {QStringLiteral("hash"), QString::fromLatin1(RemoteProtocol::kHash)}};
        m_discovery->writeDatagram(d.makeReply(QJsonDocument(me).toJson(QJsonDocument::Compact)));
    }
}

void ObjectServer::onReadyRead(Client *c)
{
    c->buf += c->io->readAll();
    if (c->tcp && !c->ready && c->buf.size() > kMaxHelloBytes) {
        qWarning("server: dropping remote %s: too much data before its hello", qPrintable(c->peer));
        c->buf.clear();
        c->abort();
        return;
    }
    QByteArray payload;
    bool bad = false;
    while (m_clients.contains(c) && Wire::takeFrame(c->buf, &payload, &bad))
        handle(c, payload);
    if (bad) {
        qWarning("server: dropping a client that sent a bad frame");
        c->abort();
    }
}

void ObjectServer::onDisconnected(Client *c)
{
    if (!m_clients.removeOne(c))
        return;
    if (c->tcp && c->ready)
        qInfo("server: remote UI %s disconnected", qPrintable(c->peer));
    else if (c->pid)
        qInfo("server: UI pid %lld disconnected", c->pid);
    unsubscribeAll(c);
    c->io->deleteLater();
    delete c;
    updateUiActive();
    emit clientsChanged();
}

void ObjectServer::send(Client *c, const QByteArray &frame)
{
    if (c->isConnected())
        c->io->write(frame);
}

void ObjectServer::broadcast(const QByteArray &frame)
{
    for (Client *c : std::as_const(m_clients))
        if (c->ready)
            send(c, frame);
}

void ObjectServer::handle(Client *c, const QByteArray &payload)
{
    QDataStream in(payload);
    const Wire::Msg type = Wire::begin(in);
    if (c->tcp && !c->authed) {
        // a remote peer: nothing is read before it proves it knows the pairing code
        QByteArray proof;
        if (type == Wire::Auth)
            in >> proof;
        if (type != Wire::Auth || !Wire::sameBytes(proof, Wire::authProof(m_pairingCode, c->nonce))) {
            qWarning("server: refused remote %s: wrong pairing code", qPrintable(c->peer));
            send(c, (Wire::Out(Wire::Welcome) << false << QVariantMap{{QStringLiteral("error"), QStringLiteral("auth")}}).frame());
            c->buf.clear(); // whatever else it sent goes unread
            c->close();
            return;
        }
        c->authed = true;
        return;
    }
    if (!c->ready && type != Wire::Hello)
        return; // nothing before a hello with the right interface
    switch (type) {
    case Wire::Hello: {
        qint32 version = 0;
        QString hash;
        QVariantMap info;
        in >> version >> hash >> info;
        const bool ok = version == Wire::kVersion && hash == QLatin1String(RemoteProtocol::kHash);
        QVariantMap mine{{QStringLiteral("hash"), QString::fromLatin1(RemoteProtocol::kHash)},
                         {QStringLiteral("version"), Wire::kVersion},
                         {QStringLiteral("pid"), qint64(::getpid())},
                         {QStringLiteral("exe"), QCoreApplication::applicationFilePath()},
                         {QStringLiteral("exeMtime"), m_exeMtime},
                         {QStringLiteral("startedAt"), m_startedAt},
                         {QStringLiteral("name"), QSysInfo::machineHostName()}};
        if (!ok)
            mine.insert(QStringLiteral("error"), QStringLiteral("version"));
        send(c, (Wire::Out(Wire::Welcome) << ok << mine).frame());
        c->pid = info.value(QStringLiteral("pid")).toLongLong();
        if (c->tcp) {
            c->peer = info.value(QStringLiteral("device")).toString() + QStringLiteral(" at ") + c->peer;
            qInfo("server: remote UI %s %s", qPrintable(c->peer), ok ? "connected" : "refused (different version)");
        } else {
            qInfo("server: UI pid %lld %s", c->pid, ok ? "connected" : "refused (different version)");
        }
        if (ok)
            sendSnapshot(c);
        else
            c->close();
        if (ok && c->tcp)
            emit clientsChanged(); // a phone is here now (remoteDevices)
        break;
    }
    case Wire::Call: {
        quint32 seq = 0;
        QString id;
        qint32 method = -1;
        QVariantList args;
        bool wantReply = false;
        in >> seq >> id >> method >> args >> wantReply;
        Entry *e = m_byId.value(id);
        QVariant result;
        if (e)
            result = invoke(e, method, args, c);
        else
            qWarning("server: call to unknown object %s", qPrintable(id));
        if (wantReply && m_clients.contains(c)) {
            const QVariant wire = toWire(result);
            flushProps(); // the call's effects reach the client before its answer
            send(c, (Wire::Out(Wire::Reply) << seq << wire).frame());
        }
        break;
    }
    case Wire::SetProp: {
        quint32 seq = 0;
        QString id;
        qint32 prop = -1;
        QVariant value;
        in >> seq >> id >> prop >> value;
        Entry *e = m_byId.value(id);
        if (!e)
            break;
        writeProp(e, prop, value);
        flushProps();
        // the value it has now (the write may have been refused or adjusted): ends the client's optimism
        send(c, (Wire::Out(Wire::PropEcho) << id << prop << readProp(e, prop) << seq).frame());
        break;
    }
    case Wire::Subscribe: {
        quint32 seq = 0;
        QString id;
        in >> seq >> id;
        if (Entry *e = m_byId.value(id); e && e->cd->model)
            subscribe(c, e);
        send(c, (Wire::Out(Wire::Reply) << seq << QVariant()).frame());
        break;
    }
    case Wire::ClientState: {
        QVariantMap state;
        in >> state;
        c->active = state.value(QStringLiteral("active")).toBool();
        updateUiActive();
        break;
    }
    case Wire::QuitServer:
        if (c->tcp) { // the server and its agents belong to the machine they run on
            qWarning("server: ignoring a quit request from remote %s", qPrintable(c->peer));
            break;
        }
        emit quitRequested();
        break;
    default:
        qWarning("server: unexpected message %d", int(type));
        break;
    }
}

void ObjectServer::sendSnapshot(Client *c)
{
    flushProps(); // everyone else is up to date: the snapshot and later diffs line up
    c->snapshotting = true;
    const qsizetype known = m_order.size();
    for (qsizetype i = 0; i < known; ++i)
        send(c, objectAddedFrame(m_order.at(i)));
    // Rows can bring new objects to light: expose() sends those to us too (we're snapshotting),
    // and m_order grows, so new eager models get subscribed here as well.
    for (qsizetype i = 0; i < m_order.size(); ++i) {
        Entry *e = m_order.at(i);
        if (e->cd->model && !e->cd->lazy)
            subscribe(c, e);
    }
    c->snapshotting = false;
    c->ready = true;
    send(c, (Wire::Out(Wire::Ready) << m_byObj.value(m_root)->id).frame());
}

void ObjectServer::updateUiActive()
{
    bool active = false;
    for (const Client *c : std::as_const(m_clients))
        active |= c->active && !c->tcp; // a phone in someone's hand doesn't make the desktop's notifications redundant
    if (active == m_uiActive)
        return;
    m_uiActive = active;
    qApp->setProperty("orchUiActive", active);
}

// ---------------------------------------------------------------------------
// Objects
// ---------------------------------------------------------------------------

const ObjectServer::ClassData *ObjectServer::classData(const QMetaObject *mo)
{
    if (auto it = m_classes.constFind(mo); it != m_classes.cend())
        return it.value();
    const QMetaObject *cls = mo;
    while (cls && !m_exposedNames.contains(cls->className()))
        cls = cls->superClass();
    ClassData *cd = nullptr;
    if (cls) {
        cd = new ClassData;
        cd->cls = cls;
        cd->name = cls->className();
        cd->model = cls->inherits(&QAbstractItemModel::staticMetaObject);
        cd->lazy = m_lazyNames.contains(cd->name);
        for (int i = cls->propertyOffset(); i < cls->propertyCount(); ++i) {
            const QMetaProperty p = cls->property(i);
            const int rel = i - cls->propertyOffset();
            if (p.isConstant())
                cd->constantProps.insert(rel);
            if (qstrcmp(p.name(), "id") == 0 && p.isConstant() && p.metaType().id() == QMetaType::QString)
                cd->idProp = rel;
            if (cd->model && qstrcmp(p.name(), "count") == 0) {
                cd->countProp = rel;
                if (p.hasNotifySignal())
                    cd->countNotify = p.notifySignalIndex() - cls->methodOffset();
                continue;
            }
            if (p.hasNotifySignal() && p.notifySignalIndex() >= cls->methodOffset())
                cd->notifyProps[p.notifySignalIndex() - cls->methodOffset()].append(rel);
        }
    }
    m_classes.insert(mo, cd);
    return cd;
}

ObjectServer::Entry *ObjectServer::expose(QObject *obj, const QString &hint)
{
    if (!obj || m_closing)
        return nullptr;
    if (Entry *e = m_byObj.value(obj))
        return e;
    const ClassData *cd = classData(obj->metaObject());
    if (!cd)
        return nullptr;
    // Stable ids survive a reconnect (the UI keeps its proxies): by "id" property, else by the path
    // that reached it through CONSTANT properties.
    QString id;
    if (cd->idProp >= 0)
        id = QString::fromLatin1(cd->name) + QLatin1Char(':') + cd->cls->property(cd->cls->propertyOffset() + cd->idProp).read(obj).toString();
    else
        id = hint;
    if (id.isEmpty() || m_byId.contains(id))
        id = QStringLiteral("#%1").arg(++m_idSeq);

    auto *e = new Entry;
    e->id = id;
    e->obj = obj;
    e->cd = cd;
    m_byObj.insert(obj, e);
    m_byId.insert(id, e);
    m_order.append(e);

    connect(obj, &QObject::destroyed, this, [this, obj] { forget(obj); });
    const QMetaObject *cls = cd->cls;
    for (int i = cls->methodOffset(); i < cls->methodCount(); ++i)
        if (cls->method(i).methodType() == QMetaMethod::Signal)
            QMetaObject::connect(obj, i, m_hub, QObject::staticMetaObject.methodCount(), Qt::DirectConnection);
    if (cd->model)
        hookModel(e);

    const int n = cls->propertyCount() - cls->propertyOffset();
    e->sent.reserve(n);
    for (int i = 0; i < n; ++i)
        e->sent.append(readProp(e, i));
    if (cd->model) {
        auto *m = static_cast<QAbstractItemModel *>(obj);
        const QHash<int, QByteArray> names = m->roleNames();
        QList<int> roles = names.keys();
        std::sort(roles.begin(), roles.end());
        e->roles = roles;
        for (int r : std::as_const(roles))
            e->roleNames.append(names.value(r));
    }
    const QByteArray added = objectAddedFrame(e);
    for (Client *c : std::as_const(m_clients))
        if (c->ready || c->snapshotting)
            send(c, added);
    if (cd->model && !cd->lazy) {
        const QList<Client *> clients = m_clients;
        for (Client *c : clients)
            if (c->ready)
                subscribe(c, e);
    }
    return e;
}

QVariant ObjectServer::readProp(Entry *e, int index)
{
    const ClassData *cd = e->cd;
    if (index == cd->countProp)
        return {};
    const QMetaProperty p = cd->cls->property(cd->cls->propertyOffset() + index);
    QString hint;
    if (cd->constantProps.contains(index) && (p.metaType().flags() & QMetaType::PointerToQObject))
        hint = e->id + QLatin1Char('.') + QString::fromLatin1(p.name());
    return toWire(p.read(e->obj), hint);
}

QByteArray ObjectServer::objectAddedFrame(const Entry *e) const
{
    Wire::Out out(Wire::ObjectAdded);
    out << e->id << e->cd->name << e->sent;
    if (e->cd->model)
        out << e->roles << e->roleNames;
    return out.frame();
}

void ObjectServer::forget(QObject *obj)
{
    Entry *e = m_byObj.take(obj);
    if (!e)
        return;
    m_byId.remove(e->id);
    m_order.removeOne(e);
    m_dirty.remove(e);
    if (!m_closing)
        broadcast((Wire::Out(Wire::ObjectRemoved) << e->id).frame());
    delete e;
}

QVariant ObjectServer::toWire(const QVariant &v, const QString &hint)
{
    const auto leaf = [this, &hint](const QVariant &x) -> std::optional<QVariant> {
        const QMetaType t = x.metaType();
        if (t.flags() & QMetaType::PointerToQObject) {
            Entry *e = expose(*static_cast<QObject *const *>(x.constData()), hint);
            return e ? QVariant::fromValue(Wire::Ref{e->id, e->cd->name}) : QVariant();
        }
        if (t == QMetaType::fromType<QList<QObject *>>()) {
            QVariantList out;
            for (QObject *o : x.value<QList<QObject *>>())
                if (Entry *e = expose(o))
                    out.append(QVariant::fromValue(Wire::Ref{e->id, e->cd->name}));
            return QVariant(out);
        }
        if (t == QMetaType::fromType<QJSValue>()) {
            const QVariant plain = x.value<QJSValue>().toVariant();
            return toWire(plain);
        }
        if (t.id() == QMetaType::Nullptr || t.id() == QMetaType::QVariantHash)
            return t.id() == QMetaType::Nullptr ? QVariant() : QVariant(x.toMap());
        return std::nullopt;
    };
    return Wire::transform(v, leaf).value_or(v);
}

QVariant ObjectServer::fromWire(const QVariant &v) const
{
    const auto leaf = [this](const QVariant &x) -> std::optional<QVariant> {
        if (x.metaType() == QMetaType::fromType<Wire::Ref>()) {
            Entry *e = m_byId.value(x.value<Wire::Ref>().id);
            return QVariant::fromValue<QObject *>(e ? e->obj : nullptr);
        }
        return std::nullopt;
    };
    return Wire::transform(v, leaf).value_or(v);
}

QVariant ObjectServer::invoke(Entry *e, int method, const QVariantList &args, Client *c)
{
    const QMetaObject *cls = e->cd->cls;
    const int abs = cls->methodOffset() + method;
    if (method < 0 || abs >= cls->methodCount()) {
        qWarning("server: %s has no method %d", e->cd->name.constData(), method);
        return {};
    }
    const QMetaMethod m = cls->method(abs);
    const int n = m.parameterCount();
    if (n != args.size() || n > kMaxArgs) {
        qWarning("server: %s::%s called with %d arguments", e->cd->name.constData(), m.name().constData(), int(args.size()));
        return {};
    }
    // the return value: a QVariant method writes into `ret` itself, any other type into its storage
    const QMetaType rt = m.returnMetaType();
    const bool returnsVariant = rt.id() == QMetaType::QVariant;
    QVariant ret;
    if (rt.isValid() && rt.id() != QMetaType::Void && !returnsVariant)
        ret = QVariant(rt);
    std::vector<QVariant> store(n);
    std::vector<QObject *> objs(n, nullptr);
    std::vector<QJSValue> fns(n);
    void *argv[kMaxArgs + 1] = {};
    argv[0] = returnsVariant ? static_cast<void *>(&ret) : ret.isValid() ? ret.data() : nullptr;
    for (int i = 0; i < n; ++i) {
        const QMetaType pt = m.parameterMetaType(i);
        QVariant a = fromWire(args.at(i));
        if (pt.id() == QMetaType::QVariant) {
            store[i] = a;
            argv[i + 1] = &store[i];
        } else if (pt.flags() & QMetaType::PointerToQObject) {
            QObject *o = a.value<QObject *>();
            objs[i] = o && o->metaObject()->inherits(pt.metaObject()) ? o : nullptr;
            argv[i + 1] = &objs[i];
        } else if (pt == QMetaType::fromType<QJSValue>()) {
            fns[i] = callback(c, a, e);
            argv[i + 1] = &fns[i];
        } else {
            if (a.metaType() != pt && !a.convert(pt))
                a = QVariant(pt);
            store[i] = a;
            argv[i + 1] = store[i].data();
        }
    }
    QMetaObject::metacall(e->obj, QMetaObject::InvokeMetaMethod, abs, argv);
    return ret;
}

void ObjectServer::writeProp(Entry *e, int prop, const QVariant &value)
{
    const QMetaObject *cls = e->cd->cls;
    if (prop < 0 || cls->propertyOffset() + prop >= cls->propertyCount())
        return;
    const QMetaProperty p = cls->property(cls->propertyOffset() + prop);
    QVariant v = fromWire(value);
    if (p.metaType().flags() & QMetaType::PointerToQObject) {
        QObject *o = v.value<QObject *>();
        if (o && !o->metaObject()->inherits(p.metaType().metaObject()))
            o = nullptr;
        v = QVariant(p.metaType(), &o);
    }
    if (!p.write(e->obj, v))
        qWarning("server: could not write %s::%s", e->cd->name.constData(), p.name());
}

// ---------------------------------------------------------------------------
// Signals and property updates
// ---------------------------------------------------------------------------

int SignalHub::qt_metacall(QMetaObject::Call call, int id, void **argv)
{
    id = QObject::qt_metacall(call, id, argv);
    if (id < 0 || call != QMetaObject::InvokeMetaMethod)
        return id;
    m_server->onSignal(sender(), senderSignalIndex(), argv);
    return -1;
}

void ObjectServer::onSignal(QObject *sender, int signalIndex, void **argv)
{
    if (m_closing)
        return;
    Entry *e = m_byObj.value(sender);
    if (!e)
        return;
    const int rel = signalIndex - e->cd->cls->methodOffset();
    if (auto it = e->cd->notifyProps.constFind(rel); it != e->cd->notifyProps.cend()) {
        markDirty(e, it.value());
        return;
    }
    if (rel == e->cd->countNotify) // a model's own countChanged: the UI counts its rows itself
        return;
    const QMetaMethod m = sender->metaObject()->method(signalIndex);
    QVariantList args;
    for (int i = 0; i < m.parameterCount(); ++i)
        args.append(toWire(QVariant(m.parameterMetaType(i), argv[i + 1])));
    flushProps(); // in order: what changed before the signal is there when it arrives
    broadcast((Wire::Out(Wire::Signal) << e->id << qint32(rel) << args).frame());
}

void ObjectServer::markDirty(Entry *e, const QList<int> &props)
{
    for (int p : props)
        e->dirty.insert(p);
    m_dirty.insert(e);
    if (!m_flushQueued) {
        m_flushQueued = true;
        QMetaObject::invokeMethod(this, &ObjectServer::flushProps, Qt::QueuedConnection);
    }
}

void ObjectServer::flushProps()
{
    m_flushQueued = false;
    if (m_closing)
        return;
    while (!m_dirty.isEmpty()) {
        const QSet<Entry *> dirty = std::exchange(m_dirty, {});
        for (Entry *e : dirty) {
            if (!m_byObj.contains(e->obj) || m_byObj.value(e->obj) != e)
                continue;
            const QSet<int> props = std::exchange(e->dirty, {});
            QList<qint32> idx;
            QVariantList values;
            for (int p : props) {
                QVariant v = readProp(e, p);
                if (v == e->sent.at(p) && v.metaType() == e->sent.at(p).metaType())
                    continue;
                e->sent[p] = v;
                idx.append(p);
                values.append(v);
            }
            if (!idx.isEmpty())
                broadcast((Wire::Out(Wire::Props) << e->id << idx << values).frame());
        }
    }
}

// ---------------------------------------------------------------------------
// Models
// ---------------------------------------------------------------------------

QList<ObjectServer::Client *> ObjectServer::subscribers(const Entry *e) const
{
    QList<Client *> out;
    for (Client *c : m_clients)
        if (e->subs.contains(c))
            out.append(c);
    return out;
}

QVariantList ObjectServer::readRow(Entry *e, int row)
{
    auto *m = static_cast<QAbstractItemModel *>(e->obj);
    const QModelIndex idx = m->index(row, 0);
    QVariantList out;
    out.reserve(e->roles.size());
    for (int r : std::as_const(e->roles))
        out.append(toWire(m->data(idx, r)));
    return out;
}

void ObjectServer::sendRows(const QList<Client *> &to, Entry *e, int first, const QList<QVariantList> &rows, bool reset)
{
    if (to.isEmpty())
        return;
    for (qsizetype i = 0; i < rows.size() || (reset && i == 0); i += kChunkRows) {
        const QList<QVariantList> chunk = rows.mid(i, kChunkRows);
        const QByteArray f = reset && i == 0 ? (Wire::Out(Wire::ModelReset) << e->id << chunk).frame()
                                             : (Wire::Out(Wire::ModelInsert) << e->id << qint32(first + i) << chunk).frame();
        for (Client *c : to)
            send(c, f);
    }
}

void ObjectServer::subscribe(Client *c, Entry *e)
{
    if (e->subs.contains(c))
        return;
    if (e->subs.isEmpty()) { // start tracking what the clients have
        auto *m = static_cast<QAbstractItemModel *>(e->obj);
        const int n = m->rowCount();
        e->rows.clear();
        e->rows.reserve(n);
        for (int r = 0; r < n; ++r)
            e->rows.append(readRow(e, r));
    }
    e->subs.insert(c);
    sendRows({c}, e, 0, e->rows, true);
}

void ObjectServer::unsubscribeAll(Client *c)
{
    for (Entry *e : std::as_const(m_order)) {
        if (e->subs.remove(c) && e->subs.isEmpty())
            e->rows.clear();
    }
}

void ObjectServer::hookModel(Entry *e)
{
    auto *m = static_cast<QAbstractItemModel *>(e->obj);
    connect(m, &QAbstractItemModel::rowsInserted, this, [this, e](const QModelIndex &parent, int first, int last) {
        if (parent.isValid() || e->subs.isEmpty() || m_closing)
            return;
        QList<QVariantList> rows;
        for (int r = first; r <= last; ++r)
            rows.append(readRow(e, r));
        for (int i = 0; i < rows.size(); ++i)
            e->rows.insert(first + i, rows.at(i));
        flushProps();
        sendRows(subscribers(e), e, first, rows, false);
    });
    connect(m, &QAbstractItemModel::rowsRemoved, this, [this, e](const QModelIndex &parent, int first, int last) {
        if (parent.isValid() || e->subs.isEmpty() || m_closing)
            return;
        e->rows.remove(first, last - first + 1);
        flushProps();
        const QByteArray f = (Wire::Out(Wire::ModelRemove) << e->id << qint32(first) << qint32(last)).frame();
        for (Client *c : subscribers(e))
            send(c, f);
    });
    connect(m, &QAbstractItemModel::rowsMoved, this, [this, e](const QModelIndex &parent, int start, int end, const QModelIndex &dparent, int dest) {
        if (parent.isValid() || dparent.isValid() || e->subs.isEmpty() || m_closing)
            return;
        const QList<QVariantList> moving = e->rows.mid(start, end - start + 1);
        e->rows.remove(start, end - start + 1);
        const int at = dest > end ? dest - (end - start + 1) : dest;
        for (int i = 0; i < moving.size(); ++i)
            e->rows.insert(at + i, moving.at(i));
        flushProps();
        const QByteArray f = (Wire::Out(Wire::ModelMove) << e->id << qint32(start) << qint32(end) << qint32(dest)).frame();
        for (Client *c : subscribers(e))
            send(c, f);
    });
    const auto reset = [this, e] {
        if (e->subs.isEmpty() || m_closing)
            return;
        auto *m = static_cast<QAbstractItemModel *>(e->obj);
        e->rows.clear();
        for (int r = 0; r < m->rowCount(); ++r)
            e->rows.append(readRow(e, r));
        flushProps();
        sendRows(subscribers(e), e, 0, e->rows, true);
    };
    connect(m, &QAbstractItemModel::modelReset, this, reset);
    connect(m, &QAbstractItemModel::layoutChanged, this, reset);
    connect(m, &QAbstractItemModel::dataChanged, this, [this, e](const QModelIndex &tl, const QModelIndex &br, const QList<int> &roles) {
        if (e->subs.isEmpty() || m_closing || tl.parent().isValid())
            return;
        auto *m = static_cast<QAbstractItemModel *>(e->obj);
        QList<QByteArray> frames;
        for (int r = qMax(0, tl.row()); r <= br.row() && r < e->rows.size(); ++r) {
            QList<qint32> cols;
            QVariantList values;
            QVariantList &row = e->rows[r];
            const QModelIndex idx = m->index(r, 0);
            for (int col = 0; col < e->roles.size(); ++col) {
                if (!roles.isEmpty() && !roles.contains(e->roles.at(col)))
                    continue;
                QVariant v = toWire(m->data(idx, e->roles.at(col)));
                const QVariant &old = row.at(col);
                if (v.metaType() == old.metaType() && v == old)
                    continue;
                // streaming text: send what was added
                if (v.metaType().id() == QMetaType::QString && old.metaType().id() == QMetaType::QString) {
                    const QString &s = *static_cast<const QString *>(v.constData());
                    const QString &o = *static_cast<const QString *>(old.constData());
                    if (o.size() >= 64 && s.size() > o.size() && s.startsWith(o)) {
                        cols.append(col);
                        values.append(QVariant::fromValue(Wire::TextAppend{s.mid(o.size())}));
                        row[col] = v;
                        continue;
                    }
                }
                row[col] = v;
                cols.append(col);
                values.append(v);
            }
            if (!cols.isEmpty())
                frames.append((Wire::Out(Wire::ModelData) << e->id << qint32(r) << cols << values).frame());
        }
        if (frames.isEmpty())
            return;
        flushProps();
        for (Client *c : subscribers(e))
            for (const QByteArray &f : std::as_const(frames))
                send(c, f);
    });
}

// ---------------------------------------------------------------------------
// JS callbacks
// ---------------------------------------------------------------------------

QJSValue ObjectServer::callback(Client *c, const QVariant &ref, Entry *target)
{
    if (ref.metaType() != QMetaType::fromType<Wire::CallbackRef>())
        return {};
    if (!target->jsWrapped) { // some methods find their engine through qjsEngine(this)
        QJSEngine::setObjectOwnership(target->obj, QJSEngine::CppOwnership);
        m_js.newQObject(target->obj);
        target->jsWrapped = true;
        if (Entry *root = m_byObj.value(m_root); root && !root->jsWrapped) {
            QJSEngine::setObjectOwnership(m_root, QJSEngine::CppOwnership);
            m_js.newQObject(m_root);
            root->jsWrapped = true;
        }
    }
    return m_callbackFactory.call({m_relayJs, QJSValue(c->key), QJSValue(ref.value<Wire::CallbackRef>().id)});
}

void ObjectServer::fireCallback(int clientKey, int id, const QVariantList &args)
{
    for (Client *c : std::as_const(m_clients)) {
        if (c->key != clientKey)
            continue;
        QVariantList wire;
        for (const QVariant &a : args)
            wire.append(toWire(a));
        flushProps();
        send(c, (Wire::Out(Wire::Callback) << qint32(id) << wire).frame());
    }
}
