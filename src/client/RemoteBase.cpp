#include "RemoteBase.h"

#include "RemoteClient.h"
#include "Wire.h"

#include <QSet>

namespace {
bool sameValue(const QVariant &a, const QVariant &b)
{
    return a.metaType() == b.metaType() && a == b;
}
} // namespace

RemoteBase::RemoteBase(RemoteClient *client, const QString &remoteId, int propCount)
    : m_client(client)
    , m_remoteId(remoteId)
{
    m_props.resize(propCount);
}

int RemoteBase::propIndex(const char *name) const
{
    const auto &props = remoteClass().props;
    for (int i = 0; i < props.size(); ++i)
        if (qstrcmp(props.at(i).name, name) == 0)
            return i;
    return -1;
}

void RemoteBase::applyDefinition(const QVariantList &props)
{
    const bool first = !m_defined;
    m_defined = true;
    QList<int> changed;
    for (int i = 0; i < props.size() && i < m_props.size(); ++i) {
        if (m_pending.contains(i) || i == remoteClass().countProp)
            continue;
        if (!first && sameValue(m_props.at(i), props.at(i)))
            continue;
        m_props[i] = props.at(i);
        changed.append(i);
    }
    if (!first) // a redefinition (reconnected): bindings catch up
        emitNotifies(changed);
}

void RemoteBase::applyProps(const QList<qint32> &indexes, const QVariantList &values)
{
    QList<int> changed;
    for (int k = 0; k < indexes.size() && k < values.size(); ++k) {
        const int i = indexes.at(k);
        if (i < 0 || i >= m_props.size() || m_pending.contains(i) || i == remoteClass().countProp)
            continue; // our own newer write wins until the server answers it
        if (sameValue(m_props.at(i), values.at(k)))
            continue;
        m_props[i] = values.at(k);
        changed.append(i);
    }
    emitNotifies(changed);
}

void RemoteBase::applyEcho(int prop, const QVariant &value, quint32 writeSeq)
{
    if (prop < 0 || prop >= m_props.size())
        return;
    const auto it = m_pending.constFind(prop);
    if (it != m_pending.cend() && it.value() != writeSeq)
        return; // a later write of ours is still on its way
    m_pending.remove(prop);
    if (sameValue(m_props.at(prop), value))
        return;
    m_props[prop] = value;
    emitNotifies({prop});
}

void RemoteBase::forgetObject(QObject *gone)
{
    QList<int> changed;
    for (int i = 0; i < m_props.size(); ++i) {
        const QVariant &v = m_props.at(i);
        if ((v.metaType().flags() & QMetaType::PointerToQObject) && v.value<QObject *>() == gone) {
            m_props[i] = QVariant::fromValue<QObject *>(nullptr);
            changed.append(i);
        }
    }
    emitNotifies(changed);
}

void RemoteBase::emitNotifies(const QList<int> &props)
{
    if (props.isEmpty())
        return;
    const auto &cls = remoteClass();
    QList<int> sigs; // each NOTIFY signal once, even when several of its properties changed
    for (int p : props) {
        const int s = p < cls.props.size() ? cls.props.at(p).notify : -1;
        if (s >= 0 && !sigs.contains(s))
            sigs.append(s);
    }
    for (int s : std::as_const(sigs))
        remoteEmit(s, {});
}

QVariant RemoteBase::remoteCall(int method, const QVariantList &args, CallMode mode) const
{
    return m_client->call(this, method, args, mode);
}

void RemoteBase::remoteWrite(int prop, const QVariant &value)
{
    if (prop < 0 || prop >= m_props.size())
        return;
    m_pending.insert(prop, m_client->write(this, prop, value));
    if (sameValue(m_props.at(prop), value))
        return;
    m_props[prop] = value;
    emitNotifies({prop});
}

QVariant RemoteBase::remoteCallbackArg(const QJSValue &fn) const
{
    return m_client->callbackArg(fn);
}

// ---------------------------------------------------------------------------

RemoteObject::RemoteObject(RemoteClient *client, const QString &remoteId, int propCount)
    : QObject(client)
    , RemoteBase(client, remoteId, propCount)
{
}

RemoteListModel::RemoteListModel(RemoteClient *client, const QString &remoteId, int propCount)
    : QAbstractListModel(client)
    , RemoteBase(client, remoteId, propCount)
{
}

int RemoteListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    if (!m_requested && remoteClass().lazy) // someone looks: fetch it (async; RemoteClient may already have)
        const_cast<RemoteListModel *>(this)->ensureLoaded(false);
    return int(m_rows.size());
}

QVariant RemoteListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const int col = m_colOfRole.value(role, -1);
    return col >= 0 ? m_rows.at(index.row()).value(col) : QVariant();
}

void RemoteListModel::setRoles(const QList<qint32> &roles, const QList<QByteArray> &names)
{
    if (roles == m_roleIds)
        return;
    m_roleIds = roles;
    m_colOfRole.clear();
    m_roleNames.clear();
    m_colOfName.clear();
    for (int c = 0; c < roles.size(); ++c) {
        m_colOfRole.insert(roles.at(c), c);
        m_roleNames.insert(roles.at(c), names.value(c));
        m_colOfName.insert(names.value(c), c);
    }
}

void RemoteListModel::noteObjectColumns(const QVariantList &row)
{
    for (int c = 0; c < row.size(); ++c)
        if ((row.at(c).metaType().flags() & QMetaType::PointerToQObject) && !m_objectColumns.contains(c))
            m_objectColumns.append(c);
}

void RemoteListModel::forgetRowObject(QObject *gone)
{
    for (int r = 0; r < m_rows.size(); ++r) {
        for (int c : std::as_const(m_objectColumns)) {
            if (m_rows.at(r).value(c).value<QObject *>() != gone)
                continue;
            m_rows[r][c] = QVariant::fromValue<QObject *>(nullptr);
            emit dataChanged(index(r), index(r), {m_roleIds.at(c)});
        }
    }
}

void RemoteListModel::rowsChanged(int countBefore)
{
    m_keyIndex.clear();
    const int cp = remoteClass().countProp;
    if (cp >= 0 && countBefore != m_rows.size())
        emitNotifies({cp});
}

void RemoteListModel::applyReset(QList<QVariantList> rows)
{
    const int before = int(m_rows.size());
    if (!rows.isEmpty())
        noteObjectColumns(rows.first());
    beginResetModel();
    m_rows = std::move(rows);
    m_loaded = true;
    endResetModel();
    rowsChanged(before);
}

void RemoteListModel::applyInsert(int first, QList<QVariantList> rows)
{
    if (rows.isEmpty())
        return;
    first = qBound(0, first, int(m_rows.size()));
    noteObjectColumns(rows.first());
    const int before = int(m_rows.size());
    beginInsertRows({}, first, first + int(rows.size()) - 1);
    if (first == m_rows.size())
        m_rows.append(std::move(rows));
    else
        for (int i = 0; i < rows.size(); ++i)
            m_rows.insert(first + i, std::move(rows[i]));
    endInsertRows();
    rowsChanged(before);
}

void RemoteListModel::applyRemove(int first, int last)
{
    last = qMin(last, int(m_rows.size()) - 1);
    if (first < 0 || first > last)
        return;
    const int before = int(m_rows.size());
    beginRemoveRows({}, first, last);
    m_rows.remove(first, last - first + 1);
    endRemoveRows();
    rowsChanged(before);
}

void RemoteListModel::applyMove(int first, int last, int destination)
{
    if (first < 0 || last >= m_rows.size() || first > last || (destination >= first && destination <= last + 1))
        return;
    if (!beginMoveRows({}, first, last, {}, destination))
        return;
    const QList<QVariantList> moving = m_rows.mid(first, last - first + 1);
    m_rows.remove(first, last - first + 1);
    const int at = destination > last ? destination - int(moving.size()) : destination;
    for (int i = 0; i < moving.size(); ++i)
        m_rows.insert(at + i, moving.at(i));
    endMoveRows();
    m_keyIndex.clear();
}

void RemoteListModel::applyData(int row, const QList<qint32> &columns, const QVariantList &values)
{
    if (row < 0 || row >= m_rows.size())
        return;
    QVariantList &r = m_rows[row];
    QList<int> roles;
    for (int k = 0; k < columns.size() && k < values.size(); ++k) {
        const int c = columns.at(k);
        if (c < 0 || c >= m_roleIds.size())
            continue;
        if (r.size() <= c)
            r.resize(m_roleIds.size());
        const QVariant &v = values.at(k);
        if (v.metaType() == QMetaType::fromType<Wire::TextAppend>())
            r[c] = QVariant(r.at(c).toString() + v.value<Wire::TextAppend>().suffix);
        else
            r[c] = v;
        if ((v.metaType().flags() & QMetaType::PointerToQObject) && !m_objectColumns.contains(c))
            m_objectColumns.append(c);
        roles.append(m_roleIds.at(c));
    }
    m_keyIndex.clear();
    const QModelIndex idx = index(row);
    emit dataChanged(idx, idx, roles);
}

void RemoteListModel::ensureLoaded(bool wait)
{
    // requested: asked for on this connection (after a reconnect, the rows we have are from before)
    if (!m_client || (m_loaded && m_requested))
        return;
    m_client->subscribe(this, wait);
}

QVariant RemoteListModel::cell(int row, int column) const
{
    if (row < 0 || row >= m_rows.size() || column < 0)
        return {};
    return m_rows.at(row).value(column);
}

QVariantMap RemoteListModel::rowMap(int row) const
{
    QVariantMap out;
    if (row < 0 || row >= m_rows.size())
        return out;
    const QVariantList &r = m_rows.at(row);
    for (int c = 0; c < m_roleIds.size(); ++c)
        out.insert(QString::fromUtf8(m_roleNames.value(m_roleIds.at(c))), r.value(c));
    return out;
}

int RemoteListModel::findRow(const QByteArray &roleName, const QString &key) const
{
    const int col = column(roleName);
    if (col < 0)
        return -1;
    auto it = m_keyIndex.find(roleName);
    if (it == m_keyIndex.end()) {
        QHash<QString, int> idx;
        idx.reserve(m_rows.size());
        for (int r = int(m_rows.size()) - 1; r >= 0; --r) // first row wins
            idx.insert(m_rows.at(r).value(col).toString(), r);
        it = m_keyIndex.insert(roleName, idx);
    }
    return it.value().value(key, -1);
}

QList<QObject *> Remote::objectList(const QVariant &v)
{
    QList<QObject *> out;
    for (const QVariant &x : v.toList())
        if (QObject *o = x.value<QObject *>())
            out.append(o);
    return out;
}
