#include "SpawnQueue.h"
#include "ModelCaps.h"

#include <QJsonObject>

QString SpawnQueue::Proposal::effectivePermissionMode() const
{
    return ModelCaps::translatePermissionMode(permissionMode, proposedEngine, engine, model);
}

SpawnQueue::SpawnQueue(QObject *parent)
    : QAbstractListModel(parent)
{
}

int SpawnQueue::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant SpawnQueue::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
        return {};
    const Proposal &p = m_rows.at(index.row());
    switch (role) {
    case ProposalIdRole: return p.id;
    case BatchIdRole: return p.batchId;
    case OrchestratorIdRole: return p.orchestratorId;
    case OrchestratorNameRole: return p.orchestratorName;
    case NameRole: return p.name;
    case EngineRole: return p.engine;
    case ModelRole: return p.model;
    case TierRole: return tierOf ? tierOf(p.engine, p.model) : QString();
    case ProposedEngineRole: return p.proposedEngine;
    case ProposedModelRole: return p.proposedModel;
    case ChangedRole: return p.engine != p.proposedEngine || p.model != p.proposedModel;
    case TaskRole: return p.task;
    case CwdRole: return p.cwd;
    case IsolationRole: return p.isolation;
    case ReasonRole: return p.reason;
    case StateRole: return p.state;
    case CreatedAtRole: return p.createdAt;
    case PermissionModeRole: return p.effectivePermissionMode();
    case EffortRole: return p.effort;
    case ProposedEffortRole: return p.proposedEffort;
    case AccountRole: return p.account;
    case ProposedAccountRole: return p.proposedAccount;
    }
    return {};
}

QHash<int, QByteArray> SpawnQueue::roleNames() const
{
    return {
        {ProposalIdRole, "proposalId"},
        {BatchIdRole, "batchId"},
        {OrchestratorIdRole, "orchestratorId"},
        {OrchestratorNameRole, "orchestratorName"},
        {NameRole, "name"},
        {EngineRole, "engine"},
        {ModelRole, "model"},
        {TierRole, "tier"},
        {ProposedEngineRole, "proposedEngine"},
        {ProposedModelRole, "proposedModel"},
        {ChangedRole, "changed"},
        {TaskRole, "task"},
        {CwdRole, "cwd"},
        {IsolationRole, "isolation"},
        {ReasonRole, "reason"},
        {StateRole, "state"},
        {CreatedAtRole, "createdAt"},
        {PermissionModeRole, "permissionMode"},
        {EffortRole, "effort"},
        {ProposedEffortRole, "proposedEffort"},
        {AccountRole, "account"},
        {ProposedAccountRole, "proposedAccount"},
    };
}

QVariantMap SpawnQueue::get(int row) const
{
    QVariantMap out;
    if (row < 0 || row >= m_rows.size())
        return out;
    const auto roles = roleNames();
    for (auto it = roles.begin(); it != roles.end(); ++it)
        out.insert(QString::fromUtf8(it.value()), data(index(row), it.key()));
    return out;
}

int SpawnQueue::rowOf(const QString &proposalId) const
{
    for (int i = 0; i < m_rows.size(); ++i)
        if (m_rows.at(i).id == proposalId)
            return i;
    return -1;
}

int SpawnQueue::pendingFor(const QString &orchestratorId) const
{
    int n = 0;
    for (const auto &p : m_rows)
        if (p.state == QLatin1String("pending") && (orchestratorId.isEmpty() || p.orchestratorId == orchestratorId))
            ++n;
    return n;
}

void SpawnQueue::applyChoice(int row, const QString &engine, const QString &model)
{
    Proposal &p = m_rows[row];
    if (!engine.isEmpty())
        p.engine = engine;
    p.model = model;
    p.effort = ModelCaps::clampEffort(p.engine, p.model, p.effort); // keep it valid for the new model
    emit dataChanged(index(row), index(row));
}

void SpawnQueue::applyEffort(int row, const QString &effort)
{
    Proposal &p = m_rows[row];
    p.effort = ModelCaps::clampEffort(p.engine, p.model, effort);
    emit dataChanged(index(row), index(row), {EffortRole});
}

void SpawnQueue::applyAccount(int row, const QString &account)
{
    m_rows[row].account = account;
    emit dataChanged(index(row), index(row), {AccountRole});
}

void SpawnQueue::setAccount(const QString &proposalId, const QString &account)
{
    if (const int row = rowOf(proposalId); row >= 0)
        applyAccount(row, account);
}

void SpawnQueue::setAccountForAll(const QString &orchestratorId, const QString &account)
{
    for (int i = 0; i < m_rows.size(); ++i)
        if (pendingOf(i, orchestratorId))
            applyAccount(i, account);
}

bool SpawnQueue::pendingOf(int row, const QString &orchestratorId) const
{
    const Proposal &p = m_rows.at(row);
    return p.state == QLatin1String("pending") && (orchestratorId.isEmpty() || p.orchestratorId == orchestratorId);
}

void SpawnQueue::setChoice(const QString &proposalId, const QString &engine, const QString &model)
{
    if (const int row = rowOf(proposalId); row >= 0)
        applyChoice(row, engine, model);
}

void SpawnQueue::setChoiceForAll(const QString &orchestratorId, const QString &engine, const QString &model)
{
    for (int i = 0; i < m_rows.size(); ++i)
        if (pendingOf(i, orchestratorId))
            applyChoice(i, engine, model);
}

void SpawnQueue::setEffort(const QString &proposalId, const QString &effort)
{
    if (const int row = rowOf(proposalId); row >= 0)
        applyEffort(row, effort);
}

void SpawnQueue::setEffortForAll(const QString &orchestratorId, const QString &effort)
{
    for (int i = 0; i < m_rows.size(); ++i)
        if (pendingOf(i, orchestratorId))
            applyEffort(i, effort);
}

void SpawnQueue::accept(const QString &proposalId)
{
    const int row = rowOf(proposalId);
    if (row >= 0)
        decide(row, QStringLiteral("accepted"));
}

void SpawnQueue::reject(const QString &proposalId, const QString &reason)
{
    const int row = rowOf(proposalId);
    if (row >= 0)
        decide(row, QStringLiteral("rejected"), reason);
}

void SpawnQueue::acceptAll(const QString &orchestratorId)
{
    QStringList ids;
    for (const auto &p : std::as_const(m_rows))
        if (p.state == QLatin1String("pending") && (orchestratorId.isEmpty() || p.orchestratorId == orchestratorId))
            ids << p.id;
    for (const QString &id : ids)
        accept(id);
}

void SpawnQueue::rejectAll(const QString &orchestratorId, const QString &reason)
{
    QStringList ids;
    for (const auto &p : std::as_const(m_rows))
        if (p.state == QLatin1String("pending") && (orchestratorId.isEmpty() || p.orchestratorId == orchestratorId))
            ids << p.id;
    for (const QString &id : ids)
        reject(id, reason);
}

void SpawnQueue::decide(int row, const QString &state, const QString &reason)
{
    if (m_rows[row].state != QLatin1String("pending"))
        return;
    m_rows[row].state = state;
    m_rows[row].rejectReason = reason;
    emit dataChanged(index(row), index(row), {StateRole});
    const QString orch = m_rows[row].orchestratorId;
    maybeResolve(m_rows[row].batchId);
    emit pendingChanged(orch);
}

void SpawnQueue::maybeResolve(const QString &batchId)
{
    QList<Proposal> batch;
    for (const auto &p : std::as_const(m_rows)) {
        if (p.batchId != batchId)
            continue;
        if (p.state == QLatin1String("pending"))
            return;
        batch << p;
    }
    Resolver resolve = m_resolvers.take(batchId);
    // Remove the decided rows before resolving (resolving spawns agents and may re-enter).
    for (int i = int(m_rows.size()) - 1; i >= 0; --i)
        if (m_rows.at(i).batchId == batchId) {
            beginRemoveRows({}, i, i);
            m_rows.removeAt(i);
            endRemoveRows();
        }
    emit countChanged();
    if (resolve)
        resolve(batch);
}

QString SpawnQueue::addBatch(QList<Proposal> proposals, Resolver resolve, bool keepState)
{
    if (proposals.isEmpty())
        return {};
    const QString batchId = QStringLiteral("sb%1").arg(++m_seq);
    const int first = int(m_rows.size());
    beginInsertRows({}, first, first + int(proposals.size()) - 1);
    for (Proposal &p : proposals) {
        p.id = QStringLiteral("sp%1").arg(++m_seq);
        p.batchId = batchId;
        if (!keepState || p.state.isEmpty())
            p.state = QStringLiteral("pending");
        p.createdAt = QDateTime::currentDateTime();
        m_rows << p;
    }
    endInsertRows();
    m_resolvers.insert(batchId, std::move(resolve));
    emit countChanged();
    emit pendingChanged(proposals.first().orchestratorId);
    emit batchAdded(proposals.first().orchestratorId, int(proposals.size()));
    return batchId;
}

void SpawnQueue::dropBatch(const QString &batchId)
{
    m_resolvers.remove(batchId);
    QString orch;
    for (int i = int(m_rows.size()) - 1; i >= 0; --i)
        if (m_rows.at(i).batchId == batchId) {
            orch = m_rows.at(i).orchestratorId;
            beginRemoveRows({}, i, i);
            m_rows.removeAt(i);
            endRemoveRows();
        }
    emit countChanged();
    if (!orch.isEmpty())
        emit pendingChanged(orch);
}

void SpawnQueue::dropOrchestrator(const QString &orchestratorId)
{
    QSet<QString> batches;
    for (const auto &p : std::as_const(m_rows))
        if (p.orchestratorId == orchestratorId)
            batches.insert(p.batchId);
    for (const QString &b : batches)
        dropBatch(b);
}

void SpawnQueue::refreshTiers()
{
    if (!m_rows.isEmpty())
        emit dataChanged(index(0), index(int(m_rows.size()) - 1), {TierRole});
}

QString SpawnQueue::orchestratorOf(const QString &batchId) const
{
    for (const auto &p : m_rows)
        if (p.batchId == batchId)
            return p.orchestratorId;
    return {};
}

void SpawnQueue::setResolver(const QString &batchId, Resolver resolve)
{
    if (m_resolvers.contains(batchId))
        m_resolvers.insert(batchId, std::move(resolve));
}

QJsonArray SpawnQueue::toJson() const
{
    QJsonArray out;
    QStringList seen;
    for (const auto &first : m_rows) {
        if (seen.contains(first.batchId))
            continue;
        seen << first.batchId;
        QJsonArray rows;
        for (const auto &p : m_rows)
            if (p.batchId == first.batchId)
                rows << QJsonObject{{QStringLiteral("orchestratorId"), p.orchestratorId}, {QStringLiteral("orchestratorName"), p.orchestratorName},
                                    {QStringLiteral("name"), p.name}, {QStringLiteral("engine"), p.engine}, {QStringLiteral("model"), p.model},
                                    {QStringLiteral("proposedEngine"), p.proposedEngine}, {QStringLiteral("proposedModel"), p.proposedModel},
                                    {QStringLiteral("task"), p.task}, {QStringLiteral("cwd"), p.cwd}, {QStringLiteral("isolation"), p.isolation},
                                    {QStringLiteral("permissionMode"), p.permissionMode}, {QStringLiteral("effort"), p.effort},
                                    {QStringLiteral("proposedEffort"), p.proposedEffort},
                                    {QStringLiteral("account"), p.account}, {QStringLiteral("proposedAccount"), p.proposedAccount}, {QStringLiteral("reason"), p.reason},
                                    {QStringLiteral("role"), p.role}, {QStringLiteral("workflowId"), p.workflowId},
                                    {QStringLiteral("expertId"), p.expertId}, {QStringLiteral("state"), p.state},
                                    {QStringLiteral("rejectReason"), p.rejectReason}};
        out << rows;
    }
    return out;
}

void SpawnQueue::restore(const QJsonArray &batches, const std::function<Resolver(const QString &)> &resolverFor)
{
    for (const auto &b : batches) {
        QList<Proposal> props;
        for (const auto &v : b.toArray()) {
            const QJsonObject o = v.toObject();
            Proposal p;
            auto str = [&o](const char *k) { return o.value(QLatin1String(k)).toString(); };
            p.orchestratorId = str("orchestratorId");
            p.orchestratorName = str("orchestratorName");
            p.name = str("name");
            p.engine = str("engine");
            p.model = str("model");
            p.proposedEngine = str("proposedEngine");
            p.proposedModel = str("proposedModel");
            p.task = str("task");
            p.cwd = str("cwd");
            p.isolation = str("isolation");
            p.permissionMode = str("permissionMode");
            p.effort = str("effort");
            p.proposedEffort = str("proposedEffort");
            p.account = str("account");
            p.proposedAccount = str("proposedAccount");
            p.reason = str("reason");
            p.role = str("role");
            p.workflowId = str("workflowId");
            p.expertId = str("expertId");
            p.state = str("state");
            p.rejectReason = str("rejectReason");
            props << p;
        }
        if (props.isEmpty())
            continue;
        const QString orch = props.first().orchestratorId;
        const QString batchId = addBatch(props, resolverFor(orch), true);
        maybeResolve(batchId); // every row was already decided
    }
}
