#pragma once

#include <QSortFilterProxyModel>
#include <QStringList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

// Filters the comms feed down to messages that involve a set of agents
// (e.g. one orchestrator team). With `filterEnabled: false` everything passes.
class CommsFilterModel : public QSortFilterProxyModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QAbstractItemModel *source READ sourceModel WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(QStringList agentIds READ agentIds WRITE setAgentIds NOTIFY agentIdsChanged)
    Q_PROPERTY(bool filterEnabled READ filterEnabled WRITE setFilterEnabled NOTIFY filterEnabledChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int openQuestions READ openQuestions NOTIFY countChanged)

public:
    explicit CommsFilterModel(QObject *parent = nullptr);

    void setSource(QAbstractItemModel *m);
    QStringList agentIds() const { return m_ids; }
    void setAgentIds(const QStringList &ids);
    bool filterEnabled() const { return m_enabled; }
    void setFilterEnabled(bool on);
    int count() const { return rowCount(); }
    int openQuestions() const;

    Q_INVOKABLE QVariantMap get(int row) const;
    // Looks a message up in the *source* model (e.g. the question a reply answers).
    Q_INVOKABLE QVariantMap findById(const QString &msgId) const;

signals:
    void sourceChanged();
    void agentIdsChanged();
    void filterEnabledChanged();
    void countChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    int roleOf(const QByteArray &name) const;
    QVariantMap rowMap(const QAbstractItemModel *m, const QModelIndex &idx) const;

    QStringList m_ids;
    bool m_enabled = true;
};
