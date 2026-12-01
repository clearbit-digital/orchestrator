#include "CommsFilterModel.h"

CommsFilterModel::CommsFilterModel(QObject *parent)
    : QSortFilterProxyModel(parent)
{
    auto changed = [this] { emit countChanged(); };
    connect(this, &QAbstractItemModel::rowsInserted, this, changed);
    connect(this, &QAbstractItemModel::rowsRemoved, this, changed);
    connect(this, &QAbstractItemModel::modelReset, this, changed);
    connect(this, &QAbstractItemModel::layoutChanged, this, changed);
    connect(this, &QAbstractItemModel::dataChanged, this, changed);
}

void CommsFilterModel::setSource(QAbstractItemModel *m)
{
    if (m == sourceModel())
        return;
    setSourceModel(m);
    emit sourceChanged();
    emit countChanged();
}

void CommsFilterModel::setAgentIds(const QStringList &ids)
{
    if (ids == m_ids)
        return;
    beginFilterChange();
    m_ids = ids;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit agentIdsChanged();
    emit countChanged();
}

void CommsFilterModel::setFilterEnabled(bool on)
{
    if (on == m_enabled)
        return;
    beginFilterChange();
    m_enabled = on;
    endFilterChange(QSortFilterProxyModel::Direction::Rows);
    emit filterEnabledChanged();
    emit countChanged();
}

int CommsFilterModel::roleOf(const QByteArray &name) const
{
    if (!sourceModel())
        return -1;
    const auto roles = sourceModel()->roleNames();
    for (auto it = roles.begin(); it != roles.end(); ++it)
        if (it.value() == name)
            return it.key();
    return -1;
}

bool CommsFilterModel::filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const
{
    if (!m_enabled)
        return true;
    const QModelIndex idx = sourceModel()->index(sourceRow, 0, sourceParent);
    const QString from = idx.data(roleOf("fromId")).toString();
    const QString to = idx.data(roleOf("toId")).toString();
    return m_ids.contains(from) || m_ids.contains(to);
}

int CommsFilterModel::openQuestions() const
{
    const int kindRole = roleOf("kind");
    const int stateRole = roleOf("state");
    int n = 0;
    for (int r = 0; r < rowCount(); ++r) {
        const QModelIndex i = index(r, 0);
        if (i.data(kindRole).toString() == QLatin1String("question") && i.data(stateRole).toString() == QLatin1String("pending"))
            ++n;
    }
    return n;
}

QVariantMap CommsFilterModel::rowMap(const QAbstractItemModel *m, const QModelIndex &idx) const
{
    QVariantMap out;
    const auto roles = m->roleNames();
    for (auto it = roles.begin(); it != roles.end(); ++it)
        out.insert(QString::fromUtf8(it.value()), idx.data(it.key()));
    return out;
}

QVariantMap CommsFilterModel::get(int row) const
{
    if (row < 0 || row >= rowCount() || !sourceModel())
        return {};
    return rowMap(sourceModel(), mapToSource(index(row, 0)));
}

QVariantMap CommsFilterModel::findById(const QString &msgId) const
{
    QAbstractItemModel *src = sourceModel();
    if (!src || msgId.isEmpty())
        return {};
    const int idRole = roleOf("msgId");
    for (int r = 0; r < src->rowCount(); ++r) {
        const QModelIndex i = src->index(r, 0);
        if (i.data(idRole).toString() == msgId)
            return rowMap(src, i);
    }
    return {};
}
