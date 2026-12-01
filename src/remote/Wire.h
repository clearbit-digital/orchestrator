#pragma once

#include <QByteArray>
#include <QDataStream>
#include <QMetaType>
#include <QString>
#include <QVariant>

#include <functional>
#include <optional>

// Wire protocol between orchestrator-server and the UI, over a local socket (the desktop window) or
// TCP (phones and tablets, see ObjectServer::listenTcp).
//
// Frame: quint32 payload length, then the payload (QDataStream, Qt_6_8): quint8 Msg + its fields.
// Objects are addressed by stable string ids ("App", "App.workspace", "Agent:claude-3",
// "Agent:claude-3.transcript"), so a UI that reconnects (e.g. after a live handover to a newer
// server) keeps its proxies. Properties, methods and signals are addressed by their index within
// the class (moc's relative index); both ends are built from the same interface (RemoteProtocol::kHash).
namespace Wire {

// Framing and message set. The interface itself is versioned by RemoteProtocol::kHash.
constexpr int kVersion = 1;
constexpr quint32 kMaxFrame = 512u << 20;
// Remote (TCP) access: the default port, also the UDP port the server answers discovery probes on.
constexpr quint16 kDefaultPort = 7420;
// Discovery: a client broadcasts kProbe; servers with remote access on answer with a JSON object
// {"orchestrator": 1, "name": host name, "port": TCP port, "hash": interface hash}.
constexpr char kProbe[] = "orchestrator?1";

enum Msg : quint8 {
    // UI -> server
    Hello = 1,     // qint32 version, QString hash, QVariantMap info
    Call,          // quint32 seq, QString obj, qint32 method, QVariantList args, bool wantReply
    SetProp,       // quint32 seq, QString obj, qint32 prop, QVariant value
    Subscribe,     // quint32 seq, QString obj: send the model's rows (Reply once they are all out)
    ClientState,   // QVariantMap {active: bool}
    QuitServer,    // stop the server and every agent
    Auth,          // QByteArray proof: TCP only, the first message, answers Challenge (authProof)

    // server -> UI
    Welcome = 64,  // bool accepted, QVariantMap info {hash, version, pid, exe, exeMtime, startedAt}
    Ready,         // QString rootId: the initial snapshot is complete
    ObjectAdded,   // QString id, QByteArray class, QVariantList props; models also QList<qint32> roles, QList<QByteArray> roleNames
    ObjectRemoved, // QString id
    Props,         // QString id, QList<qint32> indexes, QVariantList values
    PropEcho,      // QString id, qint32 prop, QVariant value, quint32 writeSeq (answer to SetProp, to its sender)
    Signal,        // QString id, qint32 signal, QVariantList args
    ModelReset,    // QString id, QList<QVariantList> rows (one value per role, in ObjectAdded's role order)
    ModelInsert,   // QString id, qint32 first, QList<QVariantList> rows
    ModelRemove,   // QString id, qint32 first, qint32 last
    ModelMove,     // QString id, qint32 first, qint32 last, qint32 destination (as in beginMoveRows)
    ModelData,     // QString id, qint32 row, QList<qint32> columns, QVariantList values
    Reply,         // quint32 seq, QVariant value
    Callback,      // qint32 callbackId, QVariantList args (a QJSValue argument was called)
    Shutdown,      // QString reason: "quit" (the UI should close too) | "replaced" (reconnect)
    Challenge,     // QByteArray nonce: TCP only, sent on connect; the client answers with Auth, then Hello
};

// An object reference inside a value (QObject* on either side).
struct Ref {
    QString id;
    QByteArray cls;
};
// A JS function passed as an argument: the server calls it back with Callback.
struct CallbackRef {
    qint32 id = 0;
};
// A model cell (string) that grew: only the new text is sent.
struct TextAppend {
    QString suffix;
};

QDataStream &operator<<(QDataStream &s, const Ref &r);
QDataStream &operator>>(QDataStream &s, Ref &r);
QDataStream &operator<<(QDataStream &s, const CallbackRef &r);
QDataStream &operator>>(QDataStream &s, CallbackRef &r);
QDataStream &operator<<(QDataStream &s, const TextAppend &r);
QDataStream &operator>>(QDataStream &s, TextAppend &r);

// Registers the types above so QVariant can stream them (call once per process).
void registerTypes();

// Remote clients prove they know the pairing code without sending it: HMAC-SHA256(code, nonce), hex,
// in an Auth message answering the server's Challenge.
// The code is normalised first (see normalizeCode), so "k7qf2 m9xrt" and "K7QF2-M9XRT" are the same.
QByteArray authProof(const QString &code, const QByteArray &nonce);
QString normalizeCode(const QString &code);
// Constant-time comparison (for proofs).
bool sameBytes(const QByteArray &a, const QByteArray &b);

// Builds one frame.
class Out
{
public:
    explicit Out(Msg type);
    template<typename T>
    Out &operator<<(const T &v)
    {
        m_stream << v;
        return *this;
    }
    QByteArray frame() const;

private:
    QByteArray m_buf;
    QDataStream m_stream;
};

// Splits the next complete frame off `buffer` into *payload. False when it isn't complete yet;
// *bad is set for a frame that can't be valid (the connection should be dropped).
bool takeFrame(QByteArray &buffer, QByteArray *payload, bool *bad);

// Reading a payload: QDataStream s(payload); Msg type = Wire::begin(s); s >> fields…
Msg begin(QDataStream &s);

// Applies `leaf` to every value inside `v` that isn't a list or a map (leaf returns nothing for
// "unchanged"). Returns the rebuilt value, or nothing when nothing changed (no copies made).
using Leaf = std::function<std::optional<QVariant>(const QVariant &)>;
std::optional<QVariant> transform(const QVariant &v, const Leaf &leaf);

} // namespace Wire

Q_DECLARE_METATYPE(Wire::Ref)
Q_DECLARE_METATYPE(Wire::CallbackRef)
Q_DECLARE_METATYPE(Wire::TextAppend)
