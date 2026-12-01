#pragma once

#include <QDateTime>
#include <QObject>
#include <QSet>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class AppController;
class Agent;

// Goals: one long-running objective pursued by a single agent over many turns.
// The agent plans its own todo list (goal_* tools) and the app keeps it going —
// after every turn it is pushed to continue with the next open todo — until it calls
// goal_complete, pauses itself, stalls, or hits the turn cap.   QML: `App.goals`.
//
// Parallel blocks (optional): the goal agent becomes the *lead*. It plans todos in numbered
// blocks; the todos of a block run at the same time, each in a fresh "goal-worker" agent, and a
// block starts only when every earlier block has finished (a blocker = a block of its own). The
// lead briefs each worker (brief + attached file contents + shared context that is identical for
// every worker, so it's prompt-cached once), reviews a combined report after each block and can
// re-plan before the next one starts.
//
// goals: [{id, objective, projectPath, agentId, status: active|paused|done|stopped, statusReason,
//          parallel, maxParallel, workerEngine, workerModel, context, block (current), awaitingLead,
//          todos: [{id, text, status: pending|in_progress|done|failed|dropped, note, byUser,
//                   block, brief, files, agentId, report}], done, total,
//          turns, maxTurns, summary, createdAt, updatedAt}]
class Goals : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(QVariantList goals READ goals NOTIFY goalsChanged)

public:
    explicit Goals(AppController *app);

    QVariantList goals() const;

    // opts: {objective, cwd, engine, model, effort, permissionMode, expertId, maxTurns (default 30),
    //        parallel (bool), maxParallel (default 3), workerEngine, workerModel, workerEffort}.
    // Starts a "goal" agent (made current). Returns the goal id.
    Q_INVOKABLE QString startGoal(const QVariantMap &opts);
    Q_INVOKABLE QVariantMap goal(const QString &id) const;
    Q_INVOKABLE QString goalForAgent(const QString &agentId) const;
    // The goal's agent and every worker that did one of its todos (they may be gone: their spend is in the UsageLedger).
    QStringList agentIds(const QString &goalId) const;
    Q_INVOKABLE void pause(const QString &id);
    Q_INVOKABLE void resume(const QString &id);   // continues right away if the agent is idle
    Q_INVOKABLE void stop(const QString &id);     // ends the goal (agent keeps its session)
    Q_INVOKABLE void deleteGoal(const QString &id);
    Q_INVOKABLE void setMaxTurns(const QString &id, int maxTurns);
    // Switch the agent doing the todos, for the current and upcoming ones (any engine/model, whatever the goal started with).
    // Parallel goals: the worker engine ("" = same as the lead), model and effort; workers already running on that engine
    // switch model too (from their next turn). Other goals: the goal agent's model and effort (its engine can't change mid-session).
    Q_INVOKABLE void setAgent(const QString &id, const QString &engine, const QString &model, const QString &effort = {});
    // The user can add todos too; the agent sees them on its next continue.
    Q_INVOKABLE void addTodo(const QString &id, const QString &text);
    // Start one todo's worker by hand, right now: the block order and the parallel limit don't apply
    // (a failed todo is retried). Works while the goal is paused. Returns "" once started, else why not.
    Q_INVOKABLE QString startTodo(const QString &id, const QString &todoId);

    // ---- agent tools (called by the hub) ------------------------------------
    // tool: goal_status | goal_set_todos | goal_add_todos | goal_update_todo | goal_pause | goal_complete
    bool handleTool(Agent *agent, const QString &tool, const QVariantMap &args, QString *result);
    // Sample data for --demo (never saved). todos: [{text, status}]
    void addDemoGoal(const QString &objective, Agent *agent, const QVariantList &todos, int turns, int maxTurns);
    QString promptFor(const Agent *agent) const;
    // System prompt for a parallel goal's worker: identical for every worker of the goal (cache-friendly).
    QString workerPromptFor(const Agent *worker) const;
    bool isParallel(const Agent *lead) const;
    // The lead (stop_agent) stops a worker: a todo it was doing is marked failed first (so the block goes on and the lead
    // can retry or drop it). Returns a note for the lead about that todo ("" if it wasn't doing one).
    QString stopWorker(Agent *worker);
    // A worker that finished its todo was parked (process stopped, session kept): a message from its team wakes it, and
    // its reply goes to the lead like any worker's report; then it is parked again. False if it isn't such a worker.
    bool wakeWorker(Agent *worker);

    // After an app restart: goals that were active when the app quit. resumeInterrupted() continues
    // them in their agents' sessions and returns those agent ids.
    int interruptedCount() const;
    QStringList resumeInterrupted();
    // After a live handover (Handover.h): a goal whose turn ended just before it (the next step not sent yet) continues.
    void continueAfterHandover();

signals:
    void goalsChanged();
    void goalChanged(const QString &id);

private:
    struct Todo {
        QString id, text, status = QStringLiteral("pending"), note;
        bool byUser = false;
        // parallel blocks
        int block = 1;
        QString brief;
        QStringList files;
        QString agentId; // the worker doing it
        QString report;  // the worker's final report
    };
    struct Goal {
        QString id, objective, projectPath, agentId, status = QStringLiteral("active"), statusReason, summary;
        QList<Todo> todos;
        int turns = 0, maxTurns = 30, stalledTurns = 0;
        QString lastProgressKey;
        QDateTime createdAt, updatedAt;
        bool interruptedByRestart = false; // was active when the app quit: "Resume all" continues it
        // parallel blocks
        bool parallel = false;
        int maxParallel = 3;
        QString workerEngine, workerModel, workerEffort;
        QString context;           // shared brief for every worker (goal_set_context)
        QStringList contextFiles;  // attached to every worker, identically
        bool awaitingLead = false; // a block report went to the lead; next block starts after its turn
    };

    Goal *find(const QString &id);
    const Goal *find(const QString &id) const;
    Goal *byAgent(const QString &agentId);
    QVariantMap toMap(const Goal &g) const;
    QString statusText(const Goal &g) const;
    void watch(Agent *a, const QString &goalId);
    void onTurnFinished(const QString &goalId, bool interrupted = false);
    // The agent's turn ended at a usage limit: carry on (the goal, or the worker's todo) once it resets.
    void waitForLimitReset(const QString &goalId, Agent *a, const QString &todoId);
    QSet<QString> m_limitWaits; // agent ids with a wait armed
    void continueGoal(Goal &g, const QString &why);
    // parallel blocks
    const Goal *goalOf(const Agent *lead) const;
    int currentBlock(const Goal &g) const;
    void pumpParallel(Goal &g);
    void launchTodo(const QString &goalId, const QString &todoId, int delayMs, bool manual = false);
    void watchWorker(Agent *a, const QString &goalId, const QString &todoId);
    void onWorkerDone(const QString &goalId, const QString &todoId, const QString &report, bool ok);
    bool isTodoTurn(const QString &goalId, const QString &todoId, const QString &agentId) const;
    const Todo *doneTodoOf(const Agent *w, QString *goalId = nullptr) const; // the todo it finished (it is parked between messages)
    // A worker's turn after its todo (answering the lead, a sibling or the user): forwarded to the lead.
    void followUpFinished(Agent *w, const QString &text);
    void park(Agent *w); // stop its process once it has nothing left to do
    void reportBlock(Goal &g, int block);
    QString workerTask(const Goal &g, const Todo &t) const;
    QString attachFiles(const Goal &g, const QStringList &files, int budget) const;
    void setStatus(Goal &g, const QString &status, const QString &reason = {});
    void changed(const Goal &g);
    void load();
    void save(const Goal &g) const;
    QString dir() const;

    void attachAgents();

    AppController *m_app;
    QList<Goal> m_goals;
    QSet<QString> m_watched; // agent ids already connected (watch() must not double-connect)
    bool m_persist = true;
};
