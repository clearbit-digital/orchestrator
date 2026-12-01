#pragma once

#include <QHash>
#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <functional>

class AppController;
class Agent;

// User approval for agent-initiated app changes (screen capture, expert/workflow updates,
// backlog items, project context, model settings, …).  QML: `App.approvals`.
//
// A request shows up as a "permission" item in the agent's transcript:
//   toolName = category id, toolKind = "approval", toolSummary = title, text = summary,
//   toolDetail = {category, categoryLabel, …detail (e.g. before/after text for a diff)},
//   requestId = "app-N"  — answered with agent.respondPermission(requestId, "allow"|"allowAlways"|"deny").
// "allowAlways" = "Don't ask again": sets that category's policy to "allow".
//
// policies: [{id, label, description, policy: ask|allow|deny, defaultPolicy}]
class Approvals : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(QVariantList policies READ policies NOTIFY policiesChanged)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY pendingChanged)

public:
    explicit Approvals(AppController *app);

    QVariantList policies() const;
    int pendingCount() const { return int(m_pending.size()); }

    Q_INVOKABLE QString policy(const QString &category) const;
    Q_INVOKABLE void setPolicy(const QString &category, const QString &policy); // ask | allow | deny
    Q_INVOKABLE void resetPolicies();

    using Done = std::function<void(bool allowed, const QString &message)>;
    // Ask the user (or apply the stored policy). `done` runs exactly once, possibly synchronously.
    // Returns the request id when a card was shown ("" when decided by policy).
    QString request(Agent *agent, const QString &category, const QString &title, const QString &summary,
                    const QVariantMap &detail, Done done);
    // Called from Agent::respondPermission for "app-" request ids.
    bool resolve(const QString &requestId, const QString &decision, const QString &message);
    // Drop a pending request without asking any further (e.g. the tool call was cancelled).
    void cancel(const QString &requestId, const QString &reason);
    // Allow everything this agent has waiting (it went to bypass); an explicit "deny" policy is not overridden.
    void approveForAgent(const QString &agentId);
    void cancelForAgent(const QString &agentId, const QString &reason);

signals:
    void policiesChanged();
    void pendingChanged();

private:
    struct Pending {
        QString agentId, category, itemId;
        Done done;
    };
    void markItem(const Pending &p, const QString &state, const QString &note);

    AppController *m_app;
    QHash<QString, Pending> m_pending;
    quint64 m_seq = 0;
};
