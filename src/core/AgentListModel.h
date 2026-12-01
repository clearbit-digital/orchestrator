#pragma once

#include <QAbstractListModel>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

class Agent;

// Flat list of all agents in tree order: each orchestrator is followed by its
// workers (depth 1, 2, …). Standalone agents are roots with depth 0.
class AgentListModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        AgentRole = Qt::UserRole + 1, // Agent* (QObject)
        AgentIdRole,
        NameRole,
        EngineRole,
        RoleRole,
        StatusRole,
        StatusTextRole,
        SummaryRole,
        CwdRole,
        DepthRole,
        ParentIdRole,
        ChildCountRole,
        UnreadRole,
        PendingPermissionsRole,
        LastActivityRole,
        CostRole,
        TitleRole,
    };

    explicit AgentListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return int(m_rows.size()); }

    Q_INVOKABLE Agent *at(int row) const;
    Q_INVOKABLE int indexOf(const QString &agentId) const;
    // Children (direct) of an agent, as a JS array of Agent objects.
    Q_INVOKABLE QList<QObject *> childrenOf(const QString &agentId) const;

    void add(Agent *agent);
    void remove(Agent *agent);
    QList<Agent *> agents() const;

signals:
    void countChanged();

private:
    void rebuild();
    void refreshRow(Agent *agent);
    int depthOf(const Agent *agent) const;

    QList<QPointer<Agent>> m_all;  // insertion order
    QList<Agent *> m_rows;         // tree order
};
