#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QJSValue>
#include <QObject>
#include <QVariant>

class RemoteClient;

// Static description of a proxied class (generated, see tools/proxygen).
struct RemoteClass {
    struct Prop {
        const char *name;
        int notify; // relative signal index of its NOTIFY signal, -1 = none / CONSTANT
        bool constant;
    };
    const char *name;
    bool model;
    bool lazy; // rows are only fetched on demand (subscribe)
    QList<Prop> props;
    int countProp; // models: the "count" property (answered from the local rows), else -1
};

// The mirror behind a proxy: the server object's properties, as last heard (or as we just wrote
// them, until the server confirms), plus the plumbing for calls. Proxies are generated classes
// deriving from RemoteObject / RemoteListModel; their property getters read from here.
class RemoteBase
{
public:
    RemoteBase(RemoteClient *client, const QString &remoteId, int propCount);
    virtual ~RemoteBase() = default;
    virtual QObject *qobject() = 0;
    virtual const RemoteClass &remoteClass() const = 0;

    QString remoteId() const { return m_remoteId; }
    RemoteClient *remoteClient() const { return m_client; }
    bool isDefined() const { return m_defined; }

    // ---- applying what the server sends (RemoteClient) ----
    void applyDefinition(const QVariantList &props);
    void applyProps(const QList<qint32> &indexes, const QVariantList &values);
    void applyEcho(int prop, const QVariant &value, quint32 writeSeq);
    // A proxy went away: drop references to it held in our properties.
    void forgetObject(QObject *gone);
    void dropPendingWrites() { m_pending.clear(); }
    // Emits the signal with this relative index (generated).
    virtual void remoteEmit(int signalIndex, const QVariantList &args) = 0;

    QVariant remoteProp(int index) const { return m_props.value(index); }
    int propIndex(const char *name) const;
    // Moves on whenever this object changes (or we send it something): cached answers about it expire.
    quint64 epoch() const { return m_epoch; }
    void touch() { ++m_epoch; }

    // Send: don't wait (void methods). Ask: wait for the answer. AskCached: a read-only query whose
    // answer is reused while nothing has come from or gone to the server since (≤ 250 ms).
    enum CallMode { Send, Ask, AskCached };

protected:
    QVariant remoteCall(int method, const QVariantList &args, CallMode mode) const;
    // Optimistic: the new value shows at once; the server's answer settles it.
    void remoteWrite(int prop, const QVariant &value);
    QVariant remoteCallbackArg(const QJSValue &fn) const;
    void emitNotifies(const QList<int> &props);

    RemoteClient *m_client;
    QString m_remoteId;
    QVariantList m_props;
    QHash<int, quint32> m_pending; // prop -> our latest write the server hasn't answered yet
    bool m_defined = false;
    quint64 m_epoch = 0;
};

class RemoteObject : public QObject, public RemoteBase
{
    Q_OBJECT
public:
    RemoteObject(RemoteClient *client, const QString &remoteId, int propCount);
    QObject *qobject() override { return this; }
};

// A list model mirrored row by row. Eager models (agents, comms, spawn queue) arrive with the
// snapshot; lazy ones (transcripts) when first needed — RemoteClient also prefetches them in the
// background so switching to an agent finds its conversation already here.
class RemoteListModel : public QAbstractListModel, public RemoteBase
{
    Q_OBJECT
public:
    RemoteListModel(RemoteClient *client, const QString &remoteId, int propCount);
    QObject *qobject() override { return this; }

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override { return m_roleNames; }

    // ---- mirror (RemoteClient) ----
    void setRoles(const QList<qint32> &roles, const QList<QByteArray> &names);
    void applyReset(QList<QVariantList> rows);
    void applyInsert(int first, QList<QVariantList> rows);
    void applyRemove(int first, int last);
    void applyMove(int first, int last, int destination);
    void applyData(int row, const QList<qint32> &columns, const QVariantList &values);
    bool isLoaded() const { return m_loaded; }
    // A proxy went away: rows naming it name nothing instead (normally the server removed them first).
    void forgetRowObject(QObject *gone);
    // Lazy models: fetch the rows. wait: block until they are here (when that's safe).
    void ensureLoaded(bool wait);
    void setRequested(bool on) { m_requested = on; }
    bool requested() const { return m_requested; }

    // ---- local answers (LocalImpl.cpp) ----
    int column(const QByteArray &roleName) const { return m_colOfName.value(roleName, -1); }
    QVariant cell(int row, int column) const;
    QVariantMap rowMap(int row) const;
    // First row whose `roleName` value equals `key` (-1 if none), from an index rebuilt on change.
    int findRow(const QByteArray &roleName, const QString &key) const;
    const QList<QVariantList> &rows() const { return m_rows; }

private:
    void rowsChanged(int countBefore);
    void noteObjectColumns(const QVariantList &row);

    QList<int> m_roleIds;              // column -> role
    QHash<int, int> m_colOfRole;
    QHash<int, QByteArray> m_roleNames;
    QHash<QByteArray, int> m_colOfName;
    QList<QVariantList> m_rows;
    bool m_loaded = false;
    mutable bool m_requested = false;
    mutable QHash<QByteArray, QHash<QString, int>> m_keyIndex; // roleName -> key -> first row
    QList<int> m_objectColumns; // columns that hold objects (only these are checked by forgetRowObject)
};

namespace Remote {
// QVariantList of QObject* (as received) -> QList<QObject*>
QList<QObject *> objectList(const QVariant &v);
} // namespace Remote
