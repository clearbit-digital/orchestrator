#include "RemoteClient.h"

#include "RemoteProtocol.h"
#include "RemoteTypes.h"
#include "Wire.h"

#include <QCoreApplication>
#include <QDebug>
#include <QJSEngine>
#include <QLocalSocket>
#include <QMetaMethod>
#include <QSysInfo>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>

namespace {
RemoteClient *s_instance = nullptr;
constexpr int kBudgetMs = 6;          // applying incoming data, per event-loop pass
constexpr int kCallTimeoutMs = 15000; // a call waiting for its answer
constexpr int kPrefetchParallel = 2;  // lazy models being fetched at once in the background
} // namespace

RemoteClient::RemoteClient(QObject *parent)
    : QObject(parent)
{
    s_instance = this;
    Wire::registerTypes();
    m_clock.start();
    m_stats = qEnvironmentVariableIsSet("ORCH_REMOTE_STATS");
    m_trace = qEnvironmentVariableIsSet("ORCH_REMOTE_TRACE");
    m_connectTimer.setSingleShot(true);
    connect(&m_connectTimer, &QTimer::timeout, this, [this] {
        if (m_asyncConnect)
            failConnect(m_welcomed ? QStringLiteral("the server didn't send everything in time")
                                   : QStringLiteral("the server didn't answer in time"));
    });
}

RemoteClient::~RemoteClient()
{
    blockSignals(true); // going away: nobody needs to hear about the disconnect
    disconnectFromServer();
    if (s_instance == this)
        s_instance = nullptr;
}

RemoteClient *RemoteClient::instance()
{
    return s_instance;
}

QObject *RemoteClient::root() const
{
    RemoteBase *b = m_objects.value(m_rootId);
    return b ? b->qobject() : nullptr;
}

// ---------------------------------------------------------------------------
// Connection
// ---------------------------------------------------------------------------

QString RemoteClient::connectTo(const QString &socketPath, int timeoutMs, QVariantMap *info)
{
    disconnectFromServer();
    m_path = socketPath;
    m_local = new QLocalSocket(this);
    m_local->connectToServer(socketPath);
    if (!m_local->waitForConnected(qBound(100, timeoutMs, 2000))) {
        const QString err = m_local->errorString();
        delete m_local;
        m_local = nullptr;
        return err.isEmpty() ? QStringLiteral("no server") : err;
    }
    m_sock = m_local;
    connect(m_local, &QLocalSocket::readyRead, this, &RemoteClient::onReadyRead);
    connect(m_local, &QLocalSocket::disconnected, this, &RemoteClient::onDisconnected, Qt::QueuedConnection);
    beginHandshake();
    sendHello();
    waitFor([this] { return m_ready || (m_welcomed && !m_accepted); }, timeoutMs);
    m_handshaking = false;
    if (info)
        *info = m_info;
    if (!m_ready) {
        const QString err = !m_welcomed ? QStringLiteral("the server didn't answer")
                          : !m_accepted ? refusal()
                                        : QStringLiteral("the server didn't send everything in time");
        disconnectFromServer();
        return err;
    }
    finishHandshake();
    return {};
}

void RemoteClient::connectToHost(const QString &host, quint16 port, const QString &pairingCode, int timeoutMs)
{
    disconnectFromServer();
    m_path = host + QLatin1Char(':') + QString::number(port);
    m_pairingCode = pairingCode;
    m_tcp = new QTcpSocket(this);
    m_sock = m_tcp;
    m_tcpConnectMs = -1;
    m_tcpClock.start();
    connect(m_tcp, &QTcpSocket::connected, this, [this] {
        m_tcpConnectMs = int(m_tcpClock.elapsed());
        m_tcp->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        m_tcp->setSocketOption(QAbstractSocket::KeepAliveOption, 1);
        // then the server's Challenge, answered by our Hello (apply)
    });
    connect(m_tcp, &QTcpSocket::readyRead, this, &RemoteClient::onReadyRead);
    connect(m_tcp, &QTcpSocket::disconnected, this, &RemoteClient::onDisconnected, Qt::QueuedConnection);
    connect(m_tcp, &QTcpSocket::errorOccurred, this, [this, sock = m_tcp](QAbstractSocket::SocketError) {
        if (!m_asyncConnect || sock != m_tcp)
            return;
        readFrames(); // a refusal may be the last thing it sent
        continueHandshake();
        if (m_asyncConnect)
            failConnect(m_tcp->errorString());
    }, Qt::QueuedConnection);
    beginHandshake();
    m_asyncConnect = true;
    m_connectTimer.start(qMax(1000, timeoutMs));
    m_tcp->connectToHost(host, port);
}

// Ready for a fresh handshake on the new socket.
void RemoteClient::beginHandshake()
{
    m_buf.clear();
    m_inbox.clear();
    m_replies.clear();
    m_subscribing.clear();
    m_welcomed = m_accepted = m_ready = false;
    m_nonce.clear();
    m_seen.clear();
    m_memo.clear();
    m_info.clear();
    m_handshaking = true;
}

void RemoteClient::sendHello()
{
    QString device = QSysInfo::machineHostName();
    if (device.isEmpty() || device == QLatin1String("localhost"))
        device = QSysInfo::prettyProductName();
    const QVariantMap hello{{QStringLiteral("pid"), QCoreApplication::applicationPid()},
                            {QStringLiteral("exe"), QCoreApplication::applicationFilePath()},
                            {QStringLiteral("device"), device}};
    if (m_tcp) // first, that we know the pairing code (the server reads nothing else before)
        send((Wire::Out(Wire::Auth) << Wire::authProof(m_pairingCode, m_nonce)).frame());
    send((Wire::Out(Wire::Hello) << qint32(Wire::kVersion) << QString::fromLatin1(RemoteProtocol::kHash) << hello).frame());
}

// connectToHost: take in what arrived; done once the snapshot is complete (or we were refused).
void RemoteClient::continueHandshake()
{
    while (m_asyncConnect && !m_inbox.isEmpty() && !m_ready && !(m_welcomed && !m_accepted))
        apply(m_inbox.takeFirst());
    if (!m_asyncConnect)
        return;
    if (m_welcomed && !m_accepted) {
        failConnect(refusal());
    } else if (m_ready) {
        m_asyncConnect = false;
        m_handshaking = false;
        m_connectTimer.stop();
        finishHandshake();
        emit connectFinished({});
    }
}

void RemoteClient::failConnect(const QString &error)
{
    m_asyncConnect = false;
    m_handshaking = false;
    m_connectTimer.stop();
    disconnectFromServer();
    emit connectFinished(error);
}

QString RemoteClient::refusal() const
{
    const QString why = m_info.value(QStringLiteral("error")).toString();
    if (why == QLatin1String("auth"))
        return QStringLiteral("wrong pairing code");
    return QStringLiteral("the server runs a different version");
}

// The snapshot is complete: settle what we had from before (a reconnect) and go live.
void RemoteClient::finishHandshake()
{
    m_connected = true;
    // Reconnected (e.g. to a server that took over from the previous one): what it no longer has goes.
    const QStringList ids = m_objects.keys();
    for (const QString &id : ids)
        if (!m_seen.contains(id))
            removeObject(id);
    // Lazy models we had: fetch them again (their old rows stay up until the new ones are here),
    // the current agent's first.
    QList<RemoteListModel *> again;
    for (RemoteBase *b : std::as_const(m_objects)) {
        if (!b->remoteClass().lazy)
            continue;
        auto *m = static_cast<RemoteListModel *>(b);
        m->setRequested(false);
        if (m->isLoaded())
            again.append(m);
    }
    if (auto *app = qobject_cast<AppController *>(root()); app && app->currentAgent() && app->currentAgent()->transcript())
        again.prepend(app->currentAgent()->transcript());
    emit connectedChanged();
    if (!again.isEmpty()) {
        for (RemoteListModel *m : std::as_const(again))
            m_prefetch.append(m);
        pumpPrefetch();
    }
    if (!m_inbox.isEmpty())
        scheduleProcessing();
}

bool RemoteClient::sockConnected() const
{
    if (m_tcp)
        return m_tcp->state() == QAbstractSocket::ConnectedState;
    return m_local && m_local->state() == QLocalSocket::ConnectedState;
}

void RemoteClient::abortSock()
{
    if (m_tcp)
        m_tcp->abort();
    else if (m_local)
        m_local->abort();
}

void RemoteClient::disconnectFromServer()
{
    m_asyncConnect = false;
    m_connectTimer.stop();
    if (!m_sock)
        return;
    m_sock->disconnect(this);
    abortSock();
    m_sock->deleteLater();
    m_sock = nullptr;
    m_local = nullptr;
    m_tcp = nullptr;
    m_handshaking = false;
    const bool was = m_connected;
    m_connected = false;
    m_ready = false;
    m_subscribing.clear();
    m_prefetch.clear();
    for (RemoteBase *b : std::as_const(m_objects))
        b->dropPendingWrites();
    if (was)
        emit connectedChanged();
}

void RemoteClient::onDisconnected()
{
    if (!m_sock || sockConnected() || (sender() && sender() != m_sock)) // queued: may be about a socket we dropped
        return;
    if (m_asyncConnect) {
        continueHandshake(); // a refusal may be the last thing it sent
        if (m_asyncConnect)
            failConnect(QStringLiteral("the server closed the connection"));
        return;
    }
    disconnectFromServer();
}

void RemoteClient::send(const QByteArray &frame, bool query)
{
    if (!m_sock || !sockConnected())
        return;
    Q_UNUSED(query);
    m_sock->write(frame);
    if (m_tcp)
        m_tcp->flush();
    else
        m_local->flush();
}

void RemoteClient::readFrames()
{
    if (!m_sock)
        return;
    m_buf += m_sock->readAll();
    QByteArray payload;
    bool bad = false;
    while (Wire::takeFrame(m_buf, &payload, &bad))
        m_inbox.append(payload);
    if (bad) {
        qWarning("remote: bad frame from the server; disconnecting");
        m_buf.clear();
        abortSock();
    }
}

void RemoteClient::onReadyRead()
{
    readFrames();
    if (m_asyncConnect)
        continueHandshake();
    else if (!m_waiting && !m_handshaking)
        processInbox();
}

void RemoteClient::scheduleProcessing()
{
    if (m_processQueued)
        return;
    m_processQueued = true;
    QTimer::singleShot(0, this, &RemoteClient::processInbox);
}

void RemoteClient::processInbox()
{
    m_processQueued = false;
    if (m_applying > 0 || m_waiting || m_handshaking)
        return; // whoever is applying / waiting goes on with the inbox
    QElapsedTimer t;
    t.start();
    while (!m_inbox.isEmpty()) {
        apply(m_inbox.takeFirst());
        if (t.elapsed() >= kBudgetMs)
            break;
    }
    if (!m_inbox.isEmpty())
        scheduleProcessing();
}

bool RemoteClient::waitFor(const std::function<bool()> &done, int timeoutMs)
{
    QElapsedTimer t;
    t.start();
    for (;;) {
        if (m_applying == 0) {
            // everything that came before, in order
            while (!m_inbox.isEmpty() && !done())
                apply(m_inbox.takeFirst());
        } else {
            // Called from a handler while a frame is being applied: applying the rest now could
            // re-enter what's running. Take only answers and new objects (which a reply may name).
            for (qsizetype i = 0; i < m_inbox.size() && !done();) {
                const auto type = Wire::Msg(quint8(m_inbox.at(i).at(0)));
                if (type == Wire::Reply || type == Wire::ObjectAdded || type == Wire::Welcome || type == Wire::Ready)
                    apply(m_inbox.takeAt(i));
                else
                    ++i;
            }
        }
        if (done())
            return true;
        if (!m_sock || !sockConnected())
            return false;
        const qint64 left = timeoutMs - t.elapsed();
        if (left <= 0)
            return false;
        m_waiting = true;
        m_sock->waitForReadyRead(int(left));
        m_waiting = false;
        readFrames();
    }
}

bool RemoteClient::waitForReply(quint32 seq, int timeoutMs, QVariant *reply)
{
    const bool ok = waitFor([this, seq] { return m_replies.contains(seq); }, timeoutMs);
    if (ok)
        *reply = m_replies.take(seq);
    return ok;
}

// ---------------------------------------------------------------------------
// Applying what the server sends
// ---------------------------------------------------------------------------

RemoteBase *RemoteClient::obtain(const QString &id, const QByteArray &cls)
{
    if (RemoteBase *b = m_objects.value(id))
        return b;
    RemoteBase *b = Remote::createProxy(cls, this, id);
    if (!b) {
        qWarning("remote: no proxy for class %s", cls.constData());
        return nullptr;
    }
    QJSEngine::setObjectOwnership(b->qobject(), QJSEngine::CppOwnership);
    m_objects.insert(id, b);
    if (b->remoteClass().lazy && m_ready) { // a new conversation: fetch it now, it's small
        m_prefetch.append(static_cast<RemoteListModel *>(b));
        QTimer::singleShot(0, this, &RemoteClient::pumpPrefetch);
    }
    return b;
}

void RemoteClient::removeObject(const QString &id)
{
    RemoteBase *b = m_objects.take(id);
    if (!b)
        return;
    QObject *o = b->qobject();
    for (RemoteBase *other : std::as_const(m_objects)) {
        other->forgetObject(o);
        if (other->remoteClass().model)
            static_cast<RemoteListModel *>(other)->forgetRowObject(o);
    }
    o->deleteLater();
}

void RemoteClient::apply(const QByteArray &payload)
{
    QDataStream in(payload);
    const Wire::Msg type = Wire::begin(in);
    if (m_trace) {
        QDataStream peek(payload);
        Wire::begin(peek);
        QString id;
        if (type != Wire::Reply && type != Wire::Callback && type != Wire::Welcome && type != Wire::Challenge)
            peek >> id;
        if (type == Wire::Reply) {
            quint32 seq = 0;
            QVariant v;
            peek >> seq >> v;
            id = QStringLiteral("#%1 = %2").arg(seq).arg(QDebug::toString(v).left(120));
        }
        qInfo("remote <- %d %s (%lld bytes)", int(type), qPrintable(id), qint64(payload.size()));
    }
    if (type == Wire::ObjectAdded || type == Wire::ObjectRemoved || type == Wire::Welcome || type == Wire::Ready)
        ++m_structure;
    if (type >= Wire::Props && type <= Wire::ModelData && type != Wire::PropEcho) { // whose state changes
        QDataStream peek(payload);
        Wire::begin(peek);
        QString id;
        peek >> id;
        if (RemoteBase *b = m_objects.value(id))
            b->touch();
    }
    ++m_applying;
    const auto rowsFromWire = [this](QList<QVariantList> rows) {
        for (QVariantList &r : rows)
            for (QVariant &v : r)
                v = fromWire(v);
        return rows;
    };
    switch (type) {
    case Wire::Challenge:
        in >> m_nonce;
        if (m_tcp && m_handshaking)
            sendHello();
        break;
    case Wire::Welcome: {
        bool ok = false;
        in >> ok >> m_info;
        m_welcomed = true;
        m_accepted = ok;
        m_connected = ok && !m_asyncConnect; // connectToHost: once the snapshot is complete
        break;
    }
    case Wire::Ready:
        in >> m_rootId;
        m_ready = true;
        break;
    case Wire::ObjectAdded: {
        QString id;
        QByteArray cls;
        QVariantList props;
        in >> id >> cls >> props;
        RemoteBase *b = obtain(id, cls);
        if (!b)
            break;
        m_seen.insert(id);
        if (b->remoteClass().model) {
            QList<qint32> roles;
            QList<QByteArray> names;
            in >> roles >> names;
            static_cast<RemoteListModel *>(b)->setRoles(roles, names);
        }
        for (QVariant &v : props)
            v = fromWire(v);
        b->applyDefinition(props);
        break;
    }
    case Wire::ObjectRemoved: {
        QString id;
        in >> id;
        removeObject(id);
        break;
    }
    case Wire::Props: {
        QString id;
        QList<qint32> idx;
        QVariantList values;
        in >> id >> idx >> values;
        if (RemoteBase *b = m_objects.value(id)) {
            for (QVariant &v : values)
                v = fromWire(v);
            b->applyProps(idx, values);
        }
        break;
    }
    case Wire::PropEcho: {
        QString id;
        qint32 prop = -1;
        QVariant value;
        quint32 seq = 0;
        in >> id >> prop >> value >> seq;
        if (RemoteBase *b = m_objects.value(id))
            b->applyEcho(prop, fromWire(value), seq);
        break;
    }
    case Wire::Signal: {
        QString id;
        qint32 sig = -1;
        QVariantList args;
        in >> id >> sig >> args;
        if (RemoteBase *b = m_objects.value(id)) {
            for (QVariant &v : args)
                v = fromWire(v);
            b->remoteEmit(sig, args);
        }
        break;
    }
    case Wire::ModelReset:
    case Wire::ModelInsert: {
        QString id;
        qint32 first = 0;
        QList<QVariantList> rows;
        in >> id;
        if (type == Wire::ModelInsert)
            in >> first;
        in >> rows;
        RemoteBase *b = m_objects.value(id);
        if (!b || !b->remoteClass().model)
            break;
        auto *m = static_cast<RemoteListModel *>(b);
        if (type == Wire::ModelReset)
            m->applyReset(rowsFromWire(std::move(rows)));
        else
            m->applyInsert(first, rowsFromWire(std::move(rows)));
        break;
    }
    case Wire::ModelRemove:
    case Wire::ModelMove: {
        QString id;
        qint32 first = 0, last = -1, dest = 0;
        in >> id >> first >> last;
        if (type == Wire::ModelMove)
            in >> dest;
        RemoteBase *b = m_objects.value(id);
        if (!b || !b->remoteClass().model)
            break;
        auto *m = static_cast<RemoteListModel *>(b);
        if (type == Wire::ModelRemove)
            m->applyRemove(first, last);
        else
            m->applyMove(first, last, dest);
        break;
    }
    case Wire::ModelData: {
        QString id;
        qint32 row = -1;
        QList<qint32> cols;
        QVariantList values;
        in >> id >> row >> cols >> values;
        RemoteBase *b = m_objects.value(id);
        if (!b || !b->remoteClass().model)
            break;
        for (QVariant &v : values)
            v = fromWire(v);
        static_cast<RemoteListModel *>(b)->applyData(row, cols, values);
        break;
    }
    case Wire::Reply: {
        quint32 seq = 0;
        QVariant value;
        in >> seq >> value;
        if (m_subscribing.remove(seq))
            QTimer::singleShot(0, this, &RemoteClient::pumpPrefetch);
        else
            m_replies.insert(seq, fromWire(value));
        break;
    }
    case Wire::Callback: {
        qint32 id = 0;
        QVariantList args;
        in >> id >> args;
        const QJSValue fn = m_callbacks.take(id);
        QJSEngine *engine = qjsEngine(root());
        if (!fn.isCallable() || !engine)
            break;
        QJSValueList jsArgs;
        for (const QVariant &a : std::as_const(args))
            jsArgs.append(engine->toScriptValue(fromWire(a)));
        const QJSValue r = fn.call(jsArgs);
        if (r.isError())
            qWarning("remote: callback failed: %s", qPrintable(r.toString()));
        break;
    }
    case Wire::Shutdown: {
        QString reason;
        in >> reason;
        emit shutdownReceived(reason);
        break;
    }
    default:
        qWarning("remote: unexpected message %d", int(type));
        break;
    }
    --m_applying;
}

// ---------------------------------------------------------------------------
// Calls
// ---------------------------------------------------------------------------

QVariant RemoteClient::call(const RemoteBase *obj, int method, const QVariantList &args, RemoteBase::CallMode mode)
{
    if (!m_connected)
        return {};
    QVariantList wire;
    wire.reserve(args.size());
    for (const QVariant &a : args)
        wire.append(toWire(a));
    // what the answer depends on: the object asked, and objects passed along
    QList<QPair<QPointer<QObject>, quint64>> deps;
    QByteArray memoKey;
    if (mode == RemoteBase::AskCached) {
        auto *self = const_cast<RemoteBase *>(obj);
        deps.append({self->qobject(), self->epoch()});
        for (const QVariant &a : args)
            if (auto *b = dynamic_cast<RemoteBase *>(a.value<QObject *>()); b && (a.metaType().flags() & QMetaType::PointerToQObject))
                deps.append({b->qobject(), b->epoch()});
        QDataStream ks(&memoKey, QIODevice::WriteOnly);
        ks << obj->remoteId() << qint32(method) << wire;
        const auto it = m_memo.constFind(memoKey);
        if (it != m_memo.cend() && it->structure == m_structure && m_clock.elapsed() - it->at < 250
            && std::all_of(it->objects.cbegin(), it->objects.cend(), [](const auto &d) {
                   auto *b = dynamic_cast<RemoteBase *>(d.first.data());
                   return b && b->epoch() == d.second;
               }))
            return it->value;
    } else {
        const_cast<RemoteBase *>(obj)->touch(); // it may change (or answer differently) now
    }
    const quint32 seq = ++m_seq;
    const bool wantReply = mode != RemoteBase::Send;
    send((Wire::Out(Wire::Call) << seq << obj->remoteId() << qint32(method) << wire << wantReply).frame(),
         mode == RemoteBase::AskCached);
    if (m_trace)
        qInfo("remote -> call #%u %s.%d %s", seq, qPrintable(obj->remoteId()), method, qPrintable(QDebug::toString(wire).left(160)));
    if (!wantReply)
        return {};
    QElapsedTimer t;
    t.start();
    QVariant reply;
    if (!waitForReply(seq, kCallTimeoutMs, &reply))
        qWarning("remote: no answer from the server for %s method %d", obj->remoteClass().name, method);
    else if (mode == RemoteBase::AskCached) {
        // as fresh as the state we hold now — unless something it depends on changed while we waited
        bool unchanged = true;
        for (const auto &d : std::as_const(deps))
            if (auto *b = dynamic_cast<RemoteBase *>(d.first.data()); !b || b->epoch() != d.second)
                unchanged = false;
        if (unchanged) {
            if (m_memo.size() > 512)
                m_memo.clear();
            m_memo.insert(memoKey, {reply, m_clock.elapsed(), m_structure, deps});
        }
    }
    if (m_stats) {
        // the proxy declares the server's signals and invokables in the same order: same relative index
        const QMetaObject *mo = const_cast<RemoteBase *>(obj)->qobject()->metaObject();
        const QByteArray name = QByteArray(obj->remoteClass().name) + "::" + mo->method(mo->methodOffset() + method).name();
        auto &s = m_callStats[name];
        s.first++;
        s.second += t.nsecsElapsed() / 1000;
    }
    return reply;
}

quint32 RemoteClient::write(RemoteBase *obj, int prop, const QVariant &value)
{
    obj->touch();
    const quint32 seq = ++m_seq;
    send((Wire::Out(Wire::SetProp) << seq << obj->remoteId() << qint32(prop) << toWire(value)).frame());
    return seq;
}

QVariant RemoteClient::callbackArg(const QJSValue &fn)
{
    if (!fn.isCallable())
        return {};
    const int id = ++m_callbackSeq;
    m_callbacks.insert(id, fn);
    return QVariant::fromValue(Wire::CallbackRef{id});
}

void RemoteClient::subscribe(RemoteListModel *model, bool wait)
{
    if (!m_connected || !model)
        return;
    quint32 seq = 0;
    if (!model->requested()) {
        seq = ++m_seq;
        model->setRequested(true);
        m_subscribing.insert(seq, model);
        send((Wire::Out(Wire::Subscribe) << seq << model->remoteId()).frame());
    } else {
        for (auto it = m_subscribing.cbegin(); it != m_subscribing.cend(); ++it)
            if (it.value() == model)
                seq = it.key();
    }
    if (wait && seq && m_applying == 0)
        waitFor([this, seq] { return !m_subscribing.contains(seq); }, kCallTimeoutMs);
}

void RemoteClient::prefetch(const QList<RemoteListModel *> &first)
{
    QList<QPointer<RemoteListModel>> order;
    for (RemoteListModel *m : first)
        order.append(m);
    for (RemoteBase *b : std::as_const(m_objects))
        if (b->remoteClass().lazy)
            order.append(static_cast<RemoteListModel *>(b));
    m_prefetch = order;
    pumpPrefetch();
}

void RemoteClient::pumpPrefetch()
{
    while (m_connected && m_subscribing.size() < kPrefetchParallel && !m_prefetch.isEmpty()) {
        RemoteListModel *m = m_prefetch.takeFirst();
        if (m && !m->requested())
            subscribe(m, false);
    }
}

void RemoteClient::setActive(bool active)
{
    send((Wire::Out(Wire::ClientState) << QVariantMap{{QStringLiteral("active"), active}}).frame());
}

void RemoteClient::quitServer()
{
    send(Wire::Out(Wire::QuitServer).frame());
}

QVariant RemoteClient::toWire(const QVariant &v) const
{
    const auto leaf = [this](const QVariant &x) -> std::optional<QVariant> {
        const QMetaType t = x.metaType();
        if (t.flags() & QMetaType::PointerToQObject) {
            auto *b = dynamic_cast<RemoteBase *>(*static_cast<QObject *const *>(x.constData()));
            return b ? QVariant::fromValue(Wire::Ref{b->remoteId(), QByteArray(b->remoteClass().name)}) : QVariant();
        }
        if (t == QMetaType::fromType<QJSValue>()) {
            const QJSValue j = x.value<QJSValue>();
            if (j.isCallable() || j.isUndefined() || j.isNull())
                return QVariant();
            if (j.isQObject())
                return toWire(QVariant::fromValue(j.toQObject()));
            return toWire(j.toVariant());
        }
        if (t == QMetaType::fromType<QList<QObject *>>()) {
            QVariantList out;
            for (QObject *o : x.value<QList<QObject *>>())
                out.append(toWire(QVariant::fromValue(o)));
            return QVariant(out);
        }
        if (t.id() == QMetaType::Nullptr)
            return QVariant();
        if (t.id() == QMetaType::QVariantHash)
            return QVariant(x.toMap());
        return std::nullopt;
    };
    return Wire::transform(v, leaf).value_or(v);
}

QVariant RemoteClient::fromWire(const QVariant &v)
{
    const auto leaf = [this](const QVariant &x) -> std::optional<QVariant> {
        if (x.metaType() != QMetaType::fromType<Wire::Ref>())
            return std::nullopt;
        const Wire::Ref r = x.value<Wire::Ref>();
        RemoteBase *b = obtain(r.id, r.cls);
        return QVariant::fromValue<QObject *>(b ? b->qobject() : nullptr);
    };
    return Wire::transform(v, leaf).value_or(v);
}

QString RemoteClient::stats() const
{
    QList<QPair<QByteArray, QPair<int, qint64>>> rows;
    for (auto it = m_callStats.cbegin(); it != m_callStats.cend(); ++it)
        rows.append({it.key(), it.value()});
    std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.second.second > b.second.second; });
    QString out;
    for (const auto &r : rows)
        out += QStringLiteral("%1 calls=%2 total=%3ms avg=%4us\n")
                   .arg(QString::fromLatin1(r.first)).arg(r.second.first).arg(r.second.second / 1000.0, 0, 'f', 1).arg(r.second.second / qMax(1, r.second.first));
    return out;
}
