#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QJsonArray>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <functional>

// Worker spawns proposed by orchestrators that wait for the user's confirmation.
// QML: `App.spawnQueue`. Each row is one proposed worker; rows from one spawn_agent /
// spawn_agents call share a batchId and are resolved together once every row is decided.
class SpawnQueue : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    struct Proposal {
        QString id;
        QString batchId;
        QString orchestratorId;
        QString orchestratorName;
        QString name;
        QString engine;         // claude | cmd
        QString model;
        QString proposedEngine; // what the orchestrator asked for
        QString proposedModel;
        QString task;
        QString cwd;
        QString isolation;      // "" | worktree
        QString permissionMode; // for proposedEngine / proposedModel
        QString effort;
        QString proposedEffort;
        QString account;        // Claude: the account it stays on (ClaudeAccounts), "" = automatic (the orchestrator's pick)
        QString proposedAccount;
        QString reason;         // orchestrator's rationale for the model choice
        QString role;           // "" = worker of orchestratorId; else a top-level agent (helper's start_agent)
        QString workflowId;
        QString expertId;
        QString state = QStringLiteral("pending"); // pending | accepted | rejected
        QString rejectReason;
        QDateTime createdAt;
        // permissionMode carried over to the engine / model the user picked
        QString effectivePermissionMode() const;
    };

    enum Roles {
        ProposalIdRole = Qt::UserRole + 1,
        BatchIdRole,
        OrchestratorIdRole,
        OrchestratorNameRole,
        NameRole,
        EngineRole,
        ModelRole,
        TierRole,           // tier id of the current model (god|great|medium|ok|bad|"")
        ProposedEngineRole,
        ProposedModelRole,
        ChangedRole,        // engine/model differs from the orchestrator's proposal
        TaskRole,
        CwdRole,
        IsolationRole,
        ReasonRole,
        StateRole,
        CreatedAtRole,
        PermissionModeRole, // what the worker will run with (inherited from the orchestrator)
        EffortRole,         // "" = the model's default
        ProposedEffortRole,
        AccountRole,        // Claude account id, "" = automatic
        ProposedAccountRole,
    };

    explicit SpawnQueue(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    int count() const { return int(m_rows.size()); }

    // ---- QML actions --------------------------------------------------------
    Q_INVOKABLE void setChoice(const QString &proposalId, const QString &engine, const QString &model);
    // "Change for all": every pending proposal of the orchestrator (or the whole queue when empty).
    Q_INVOKABLE void setChoiceForAll(const QString &orchestratorId, const QString &engine, const QString &model);
    // Reasoning effort ("" = the model's default), clamped to what each row's model supports.
    Q_INVOKABLE void setEffort(const QString &proposalId, const QString &effort);
    Q_INVOKABLE void setEffortForAll(const QString &orchestratorId, const QString &effort);
    // The Claude account a proposed worker runs on ("" = automatic).
    Q_INVOKABLE void setAccount(const QString &proposalId, const QString &account);
    Q_INVOKABLE void setAccountForAll(const QString &orchestratorId, const QString &account);
    Q_INVOKABLE void accept(const QString &proposalId);
    Q_INVOKABLE void reject(const QString &proposalId, const QString &reason = {});
    // Accept every pending proposal of the orchestrator (or the whole queue when empty).
    Q_INVOKABLE void acceptAll(const QString &orchestratorId = {});
    Q_INVOKABLE void rejectAll(const QString &orchestratorId = {}, const QString &reason = {});
    Q_INVOKABLE int pendingFor(const QString &orchestratorId) const;
    Q_INVOKABLE QVariantMap get(int row) const;
    const QList<Proposal> &proposals() const { return m_rows; }
    // Re-evaluate the tier column (after the user edited model tiers).
    void refreshTiers();

    // ---- integration --------------------------------------------------------
    using Resolver = std::function<void(const QList<Proposal> &decided)>;
    // Adds the proposals as one batch; `resolve` runs once every row is accepted or rejected.
    QString addBatch(QList<Proposal> proposals, Resolver resolve, bool keepState = false);
    // Drops a batch without resolving it (e.g. the orchestrator's tool call was cancelled).
    void dropBatch(const QString &batchId);
    void dropOrchestrator(const QString &orchestratorId);
    QString orchestratorOf(const QString &batchId) const;
    void setResolver(const QString &batchId, Resolver resolve);
    // Live handover: every batch with its rows (decided ones included), and back.
    QJsonArray toJson() const;
    void restore(const QJsonArray &batches, const std::function<Resolver(const QString &orchestratorId)> &resolverFor);
    std::function<QString(const QString &engine, const QString &model)> tierOf;

signals:
    void countChanged();
    void batchAdded(const QString &orchestratorId, int size);
    void pendingChanged(const QString &orchestratorId);

private:
    int rowOf(const QString &proposalId) const;
    bool pendingOf(int row, const QString &orchestratorId) const; // pending, and the orchestrator's ("" = any)
    void applyChoice(int row, const QString &engine, const QString &model);
    void applyEffort(int row, const QString &effort);
    void applyAccount(int row, const QString &account);
    void decide(int row, const QString &state, const QString &reason = {});
    void maybeResolve(const QString &batchId);

    QList<Proposal> m_rows;
    QHash<QString, Resolver> m_resolvers;
    quint64 m_seq = 0;
};
