#pragma once

#include <QDateTime>
#include <QHash>
#include <QJSEngine>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QVariant>

class QHostAddress;
class LocalServer;
class QLocalSocket;
class QTcpServer;
class QUdpSocket;

// Serves a QObject graph (the AppController and everything reachable from it) to UI clients.
//
// Generic, by meta-object: every object of a class in RemoteProtocol::kClasses that a client can
// reach (through a property, a model row, a signal argument or a method's return value) is
// mirrored — its properties are sent once and then whenever their NOTIFY signal fires (coalesced
// per event-loop pass, only values that changed), its other signals are forwarded, list models
// send their rows and every change to them (lazy models only to clients that subscribe), and
// clients call Q_INVOKABLEs / write properties by index. See src/remote/Wire.h for the protocol.
//
// The desktop window connects over a local socket (only our own user can). Phones and tablets connect
// over TCP once remote access is on (listenTcp): they first have to prove they know the pairing code
// (Wire::Challenge / Wire::authProof), and the server answers LAN discovery probes on the same port.
class ObjectServer : public QObject
{
    Q_OBJECT
public:
    explicit ObjectServer(QObject *root, QObject *parent = nullptr);
    ~ObjectServer() override;

    bool listen(const QString &path);
    // Remote access: also serve clients that connect over TCP and know the pairing code.
    bool listenTcp(const QHostAddress &address, quint16 port, const QString &pairingCode);
    // Stop serving over TCP and drop the remote clients (they are told the server goes away).
    void stopTcp();
    QString tcpError() const { return m_tcpError; }
    // connected remote clients: "Pixel 7 at 192.168.1.23"
    QStringList remoteDevices() const;
    QString socketPath() const { return m_path; }
    quint16 tcpPort() const;
    // UIs on this machine (local socket); remote ones are counted separately.
    int clientCount() const;
    int remoteClientCount() const;
    // A UI window on this machine has focus (desktop notifications are only shown otherwise).
    bool uiActive() const { return m_uiActive; }
    // Tells every client why the server goes away ("quit": close too; "replaced": reconnect),
    // then stops serving. Call before the served objects are destroyed.
    void shutdown(const QString &reason);

    static QString defaultSocketPath();

signals:
    void clientsChanged();
    void quitRequested();

private:
    struct Client;
    struct Entry;
    struct ClassData;
    friend class SignalHub;
    friend class CallbackRelay;

    void onNewConnection();
    void onNewTcpConnection();
    void onDiscoveryProbe();
    void onReadyRead(Client *c);
    void onDisconnected(Client *c);
    void handle(Client *c, const QByteArray &payload);
    void sendSnapshot(Client *c);
    void send(Client *c, const QByteArray &frame);
    void broadcast(const QByteArray &frame);

    Entry *expose(QObject *obj, const QString &hint = {});
    const ClassData *classData(const QMetaObject *mo);
    void forget(QObject *obj);
    QByteArray objectAddedFrame(const Entry *e) const;
    QVariant readProp(Entry *e, int index);
    QVariant toWire(const QVariant &v, const QString &hint = {});
    QVariant fromWire(const QVariant &v) const;
    QVariant invoke(Entry *e, int method, const QVariantList &args, Client *c);
    void writeProp(Entry *e, int prop, const QVariant &value);

    void onSignal(QObject *sender, int signalIndex, void **argv);
    void markDirty(Entry *e, const QList<int> &props);
    void flushProps();

    // models
    void hookModel(Entry *e);
    QVariantList readRow(Entry *e, int row);
    void subscribe(Client *c, Entry *e);
    void unsubscribeAll(Client *c);
    void sendRows(const QList<Client *> &to, Entry *e, int first, const QList<QVariantList> &rows, bool reset);
    QList<Client *> subscribers(const Entry *e) const;

    QJSValue callback(Client *c, const QVariant &ref, Entry *target);
    void fireCallback(int clientKey, int id, const QVariantList &args);
    void updateUiActive();

    QObject *m_root;
    LocalServer *m_server = nullptr;
    QString m_path;
    QTcpServer *m_tcp = nullptr;
    QUdpSocket *m_discovery = nullptr;
    QString m_pairingCode; // normalised (Wire::normalizeCode)
    QString m_tcpError;
    QList<Client *> m_clients;
    int m_clientSeq = 0;
    bool m_closing = false;
    bool m_uiActive = false;
    QDateTime m_startedAt;
    QDateTime m_exeMtime;

    QHash<QObject *, Entry *> m_byObj;
    QHash<QString, Entry *> m_byId;
    QList<Entry *> m_order; // exposure order: what a new client gets, in this order
    quint64 m_idSeq = 0;
    QHash<const QMetaObject *, ClassData *> m_classes;
    QSet<QByteArray> m_exposedNames, m_lazyNames;
    QSet<Entry *> m_dirty;
    bool m_flushQueued = false;
    class SignalHub *m_hub;

    QJSEngine m_js;
    class CallbackRelay *m_relay;
    QJSValue m_relayJs, m_callbackFactory;
};

// Receives every signal of every served object (connected by index; see QSignalSpy).
class SignalHub : public QObject
{
public:
    explicit SignalHub(ObjectServer *server) : m_server(server) {}
    int qt_metacall(QMetaObject::Call call, int id, void **argv) override;

private:
    ObjectServer *m_server;
};

// What a client's JS callback (a QJSValue argument) calls on the server side.
class CallbackRelay : public QObject
{
    Q_OBJECT
public:
    explicit CallbackRelay(ObjectServer *server) : m_server(server) {}
    Q_INVOKABLE void fire(int clientKey, int id, const QVariantList &args) { m_server->fireCallback(clientKey, id, args); }

private:
    ObjectServer *m_server;
};
