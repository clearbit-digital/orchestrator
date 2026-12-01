#pragma once

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class AppController;
class Agent;

// Backlogs: typed work queues worked through by an expert (see Workspace experts).  QML: `App.backlogs`.
//
// backlogs (summaries): [{id, name, description, projectPath, expertId, expertName, mode ("fresh"|"single"),
//                         concurrency, engine (claude|cmd|cursor|codex), model, effort ("" = the engine's default), running, active (agents still working),
//                         counts: {proposed, todo, running, done, failed, skipped}, total (without proposed)}]
// items(backlogId):     [{id, title, details, status: proposed|todo|running|done|failed|skipped, proposedBy, agentId, result,
//                         attempts, updatedAt}]
// Items agents add are "proposed": they wait for the user's approval (the agent isn't blocked) and never run before it.
class Backlogs : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(QVariantList backlogs READ backlogs NOTIFY backlogsChanged)
    // Agents working on an item right now (any backlog): the sidebar lists these, finished ones leave it.
    Q_PROPERTY(QStringList runningAgentIds READ runningAgentIds NOTIFY backlogsChanged)

public:
    explicit Backlogs(AppController *app);

    QVariantList backlogs() const;
    QStringList runningAgentIds() const;

    // map: {name, description, projectPath, expertId, mode, concurrency, engine, model, effort}. Returns the id.
    Q_INVOKABLE QString createBacklog(const QVariantMap &backlog);
    Q_INVOKABLE void updateBacklog(const QString &id, const QVariantMap &changes);
    Q_INVOKABLE void deleteBacklog(const QString &id);
    Q_INVOKABLE QVariantMap backlog(const QString &id) const;
    Q_INVOKABLE QVariantList items(const QString &id) const;

    // items: [{title, details}] (or plain strings). Returns the number added.
    Q_INVOKABLE int addItems(const QString &id, const QVariantList &items);
    // From an agent: added as "proposed" until the user approves them. Returns the number added.
    int proposeFromAgent(const QString &id, const QVariantList &items, const QString &agentName);
    Q_INVOKABLE void approveItem(const QString &id, const QString &itemId);
    Q_INVOKABLE int approveAll(const QString &id);
    Q_INVOKABLE void rejectItem(const QString &id, const QString &itemId);
    Q_INVOKABLE int rejectAll(const QString &id);
    Q_INVOKABLE void updateItem(const QString &id, const QString &itemId, const QVariantMap &changes);
    Q_INVOKABLE void removeItem(const QString &id, const QString &itemId);
    Q_INVOKABLE void moveItem(const QString &id, const QString &itemId, int toIndex);
    Q_INVOKABLE void retryItem(const QString &id, const QString &itemId);
    Q_INVOKABLE void skipItem(const QString &id, const QString &itemId);

    Q_INVOKABLE void start(const QString &id);
    Q_INVOKABLE void pause(const QString &id);
    // Pause and stop the agents working on it now; their items go back to to-do and continue in the same sessions next time.
    Q_INVOKABLE void stop(const QString &id);
    // Run one specific item now (even when the backlog is paused).
    Q_INVOKABLE void runItem(const QString &id, const QString &itemId);

    // AI helper: an agent explores the project and proposes items for this backlog (add_backlog_items tool).
    Q_INVOKABLE QObject *proposeItems(const QString &id, const QString &engine, const QString &model, const QString &hint);

    // Agents that worked for the backlog: its items' agents, the single-mode agent and any live agent of it.
    QStringList agentIds(const QString &id) const;

    // Lookup by id or (case-insensitive) name, for tools.
    QString resolve(const QString &idOrName) const;

    // After an app restart: items that were running continue in their own sessions (not from scratch),
    // and backlogs that were running start again. Returns the agent ids it continued.
    // After a live handover (Handover.h): watch the agents of running items again.
    void reattachRunning();
    int interruptedCount() const;
    QStringList resumeInterrupted();

signals:
    void backlogsChanged();
    void itemsChanged(const QString &backlogId);

private:
    struct Item {
        QString id, title, details, status = QStringLiteral("todo"), agentId, result;
        QString proposedBy;     // agent name, for items an agent proposed
        QString resumeAgentId;  // was running when the app quit: continue in this agent's session
        QString stoppedAgentId; // stopped by the user mid-item: continue in this agent's session when it runs again
        int attempts = 0;
        QDateTime updatedAt;
    };
    struct Backlog {
        QString id, name, description, projectPath, expertId, mode = QStringLiteral("fresh");
        QString engine = QStringLiteral("claude");
        QString model, effort; // empty = the engine's default
        int concurrency = 1;
        bool running = false;
        bool resumeOnRestart = false; // was running when the app quit
        QList<Item> items;
        QString singleAgentId; // mode "single": the long-lived agent
    };

    int add(Backlog &b, const QVariantList &items, const QString &proposedBy);
    void load();
    void save(const Backlog &b) const;
    void attach(const QString &backlogId, const QString &itemId, Agent *agent);
    QString dir() const;
    Backlog *find(const QString &id);
    const Backlog *find(const QString &id) const;
    Item *findItem(Backlog &b, const QString &itemId);
    QVariantMap summary(const Backlog &b) const;
    static QVariantMap itemMap(const Item &it);
    void pump(const QString &id);
    void launch(Backlog &b, Item &it);
    void applyRunSettings(const Backlog &b, Agent *agent);
    QString itemPrompt(const Backlog &b, const Item &it) const;
    void onAgentTurn(const QString &backlogId, const QString &itemId, Agent *agent, const QString &finalText);
    static bool hasTodo(const Backlog &b);
    void compactThenPump(const QString &backlogId, Agent *agent); // single mode: /compact between items
    void onAgentFailed(const QString &backlogId, const QString &itemId, const QString &error);
    void changed(const Backlog &b);

    AppController *m_app;
    QList<Backlog> m_backlogs;
    quint64 m_seq = 0;
};
