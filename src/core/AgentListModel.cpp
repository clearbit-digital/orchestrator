#include "AgentListModel.h"
#include "Agent.h"

AgentListModel::AgentListModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int AgentListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant AgentListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};
    Agent *a = m_rows.at(index.row());
    if (!a)
        return {};
    switch (role) {
    case AgentRole: return QVariant::fromValue<QObject *>(a);
    case AgentIdRole: return a->id();
    case NameRole: return a->name();
    case EngineRole: return a->engine();
    case RoleRole: return a->role();
    case StatusRole: return a->status();
    case StatusTextRole: return a->statusText();
    case SummaryRole: return a->summary();
    case CwdRole: return a->cwd();
    case DepthRole: return depthOf(a);
    case ParentIdRole: return a->parentId();
    case ChildCountRole: {
        int n = 0;
        for (const auto &p : m_all)
            if (p && p->parentId() == a->id())
                ++n;
        return n;
    }
    case UnreadRole: return a->unreadCount();
    case PendingPermissionsRole: return a->pendingPermissions();
    case LastActivityRole: return a->lastActivity();
    case CostRole: return a->costUsd();
    case TitleRole: return a->title();
    }
    return {};
}

QHash<int, QByteArray> AgentListModel::roleNames() const
{
    return {
        {AgentRole, "agent"},
        {AgentIdRole, "agentId"},
        {NameRole, "name"},
        {EngineRole, "engine"},
        {RoleRole, "agentRole"},
        {StatusRole, "status"},
        {StatusTextRole, "statusText"},
        {SummaryRole, "summary"},
        {CwdRole, "cwd"},
        {DepthRole, "depth"},
        {ParentIdRole, "parentId"},
        {ChildCountRole, "childCount"},
        {UnreadRole, "unread"},
        {PendingPermissionsRole, "pendingPermissions"},
        {LastActivityRole, "lastActivity"},
        {CostRole, "cost"},
        {TitleRole, "title"},
    };
}

Agent *AgentListModel::at(int row) const
{
    return (row >= 0 && row < m_rows.size()) ? m_rows.at(row) : nullptr;
}

int AgentListModel::indexOf(const QString &agentId) const
{
    for (int i = 0; i < m_rows.size(); ++i)
        if (m_rows.at(i) && m_rows.at(i)->id() == agentId)
            return i;
    return -1;
}

QList<QObject *> AgentListModel::childrenOf(const QString &agentId) const
{
    QList<QObject *> out;
    for (const auto &p : m_all)
        if (p && p->parentId() == agentId)
            out << p.data();
    return out;
}

QList<Agent *> AgentListModel::agents() const
{
    QList<Agent *> out;
    for (const auto &p : m_all)
        if (p)
            out << p.data();
    return out;
}

void AgentListModel::add(Agent *agent)
{
    m_all.append(agent);
    auto refresh = [this, agent] { refreshRow(agent); };
    connect(agent, &Agent::nameChanged, this, refresh);
    connect(agent, &Agent::statusChanged, this, refresh);
    connect(agent, &Agent::summaryChanged, this, refresh);
    connect(agent, &Agent::unreadCountChanged, this, refresh);
    connect(agent, &Agent::pendingPermissionsChanged, this, refresh);
    connect(agent, &Agent::lastActivityChanged, this, refresh);
    connect(agent, &Agent::usageChanged, this, refresh);
    connect(agent, &Agent::roleChanged, this, refresh);
    connect(agent, &Agent::titleChanged, this, refresh);
    connect(agent, &QObject::destroyed, this, [this] { rebuild(); });
    rebuild();
}

void AgentListModel::remove(Agent *agent)
{
    m_all.removeAll(agent);
    disconnect(agent, nullptr, this, nullptr);
    rebuild();
}

int AgentListModel::depthOf(const Agent *agent) const
{
    int depth = 0;
    QString pid = agent->parentId();
    while (!pid.isEmpty() && depth < 16) {
        const Agent *parent = nullptr;
        for (const auto &p : m_all)
            if (p && p->id() == pid) {
                parent = p.data();
                break;
            }
        if (!parent)
            break;
        ++depth;
        pid = parent->parentId();
    }
    return depth;
}

void AgentListModel::rebuild()
{
    QList<Agent *> live;
    for (const auto &p : m_all)
        if (p)
            live << p.data();

    QList<Agent *> ordered;
    std::function<void(const QString &)> addChildren = [&](const QString &parentId) {
        for (Agent *a : live)
            if (a->parentId() == parentId && !ordered.contains(a)) {
                ordered << a;
                addChildren(a->id());
            }
    };
    for (Agent *a : live) {
        bool parentKnown = false;
        for (Agent *b : live)
            if (b->id() == a->parentId())
                parentKnown = true;
        if (!parentKnown && !ordered.contains(a)) {
            ordered << a;
            addChildren(a->id());
        }
    }

    if (ordered == m_rows) {
        if (!m_rows.isEmpty())
            emit dataChanged(index(0), index(int(m_rows.size()) - 1));
        return;
    }
    beginResetModel();
    m_rows = ordered;
    endResetModel();
    emit countChanged();
}

void AgentListModel::refreshRow(Agent *agent)
{
    const int row = int(m_rows.indexOf(agent));
    if (row < 0)
        return;
    emit dataChanged(index(row), index(row));
    // parent's childCount may depend on this row
    if (!agent->parentId().isEmpty()) {
        const int prow = indexOf(agent->parentId());
        if (prow >= 0)
            emit dataChanged(index(prow), index(prow), {ChildCountRole});
    }
}
