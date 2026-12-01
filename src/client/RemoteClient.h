#pragma once

#include "RemoteBase.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJSValue>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QVariantMap>

class QIODevice;
class QLocalSocket;
class QTcpSocket;

// The UI's connection to orchestrator-server, and the mirror of everything it serves. The desktop
// window connects over the server's local socket (connectTo, blocking); phones and tablets over TCP
// (connectToHost, in the background), proving they know the server's pairing code.
//
// Every served object has a proxy here (generated, RemoteTypes.h) holding its properties; models
// hold their rows. The server pushes every change, so reads are local and as fast as before the
// split. Calls: void methods are sent without waiting; methods that return something wait for the
// answer (a local-socket round trip; whatever the server sent before it is applied first, so the
// state matches what the call saw). Property writes show at once and are confirmed by the server.
//
// Incoming data is applied in order, a few milliseconds' worth per event-loop pass, so a burst
// (a big transcript arriving) never blocks a frame for long.
class RemoteClient : public QObject
{
    Q_OBJECT
public:
    explicit RemoteClient(QObject *parent = nullptr);
    ~RemoteClient() override;
    static RemoteClient *instance();

    // Blocking: connect, say hello and take in the initial snapshot. Returns "" when connected;
    // else an error. *info: the server's description ({hash, pid, exe, exeMtime, …}) when it answered,
    // also when it refused us (interface mismatch: info["hash"] differs).
    QString connectTo(const QString &socketPath, int timeoutMs, QVariantMap *info = nullptr);
    // Non-blocking, over TCP (remote access): connect, prove we know the pairing code, take in the
    // snapshot. connectFinished("") once connected, else with what went wrong; serverInfo()["error"]
    // says why the server refused ("auth": wrong pairing code, "version": different interface).
    void connectToHost(const QString &host, quint16 port, const QString &pairingCode, int timeoutMs);
    bool isConnecting() const { return m_asyncConnect; }
    // connectToHost: how long the TCP connect took (about one network round trip), -1 before that
    int tcpConnectMs() const { return m_tcpConnectMs; }
    void disconnectFromServer();
    bool isConnected() const { return m_connected; }
    QString socketPath() const { return m_path; }
    QVariantMap serverInfo() const { return m_info; }

    QObject *root() const;
    RemoteBase *find(const QString &id) const { return m_objects.value(id); }
    // Lazy models first in this order (e.g. the agents most recently active), the rest after.
    void prefetch(const QList<RemoteListModel *> &first);

    // ---- used by the proxies ----
    QVariant call(const RemoteBase *obj, int method, const QVariantList &args, RemoteBase::CallMode mode);
    quint32 write(RemoteBase *obj, int prop, const QVariant &value);
    QVariant callbackArg(const QJSValue &fn);
    void subscribe(RemoteListModel *model, bool wait);
    void setActive(bool active);
    void quitServer();
    QVariant toWire(const QVariant &v) const;
    QVariant fromWire(const QVariant &v);

    // ORCH_REMOTE_STATS=1: per-method count / time of the calls that waited for an answer.
    QString stats() const;

signals:
    void connectedChanged();
    void connectFinished(const QString &error);
    // The server is going away: "quit" (the user quit Orchestrator: close the UI) | "replaced"
    void shutdownReceived(const QString &reason);

private:
    void onReadyRead();
    void onDisconnected();
    bool sockConnected() const;
    void abortSock();
    void beginHandshake();
    void sendHello();
    void continueHandshake();
    void failConnect(const QString &error);
    void finishHandshake();
    QString refusal() const;
    void readFrames();
    void processInbox();
    void scheduleProcessing();
    void apply(const QByteArray &payload);
    bool waitForReply(quint32 seq, int timeoutMs, QVariant *reply);
    bool waitFor(const std::function<bool()> &done, int timeoutMs);
    // query: a read-only question (AskCached), which leaves cached answers valid
    void send(const QByteArray &frame, bool query = false);
    RemoteBase *obtain(const QString &id, const QByteArray &cls);
    void removeObject(const QString &id);
    void pumpPrefetch();

    QIODevice *m_sock = nullptr;     // m_local or m_tcp
    QLocalSocket *m_local = nullptr;
    QTcpSocket *m_tcp = nullptr;
    QString m_path;
    QString m_pairingCode;           // TCP: what we prove we know
    QByteArray m_nonce;              // TCP: the server's challenge
    bool m_asyncConnect = false;     // connectToHost in progress
    QTimer m_connectTimer;
    QElapsedTimer m_tcpClock;
    int m_tcpConnectMs = -1;
    QVariantMap m_info;
    bool m_connected = false;
    bool m_handshaking = false;
    bool m_welcomed = false, m_accepted = false, m_ready = false;
    QString m_rootId;
    QByteArray m_buf;
    QList<QByteArray> m_inbox;
    int m_applying = 0;      // > 0 while a frame is being applied (signals out to QML)
    bool m_waiting = false;  // inside waitForReadyRead: readyRead must not process
    bool m_processQueued = false;
    quint32 m_seq = 0;
    QHash<quint32, QVariant> m_replies;

    QHash<QString, RemoteBase *> m_objects;
    QSet<QString> m_seen; // ids defined since the last (re)connect
    QHash<int, QJSValue> m_callbacks;
    int m_callbackSeq = 0;

    // lazy models
    QHash<quint32, QPointer<RemoteListModel>> m_subscribing; // seq -> model
    QList<QPointer<RemoteListModel>> m_prefetch;
    int m_prefetchInFlight = 0;

    // Answers of read-only queries (AskCached). One is reused while the object asked and the objects
    // passed along haven't changed (nothing about them came from the server, nothing went to them),
    // nothing was created or removed, and it is at most 250 ms old.
    struct Memo {
        QVariant value;
        qint64 at = 0;
        quint64 structure = 0;
        QList<QPair<QPointer<QObject>, quint64>> objects; // object -> its epoch when asked
    };
    QHash<QByteArray, Memo> m_memo;
    quint64 m_structure = 0; // objects added / removed, (re)connected
    QElapsedTimer m_clock;

    bool m_stats = false;
    bool m_trace = false; // ORCH_REMOTE_TRACE=1: log every message from the server
    QHash<QByteArray, QPair<int, qint64>> m_callStats; // "Class::method" -> count, µs
};

namespace Remote {
template<typename T>
T *singleton()
{
    return qobject_cast<T *>(RemoteClient::instance()->root());
}
inline QObject *object(const QString &id)
{
    RemoteBase *b = RemoteClient::instance()->find(id);
    return b ? b->qobject() : nullptr;
}
} // namespace Remote
