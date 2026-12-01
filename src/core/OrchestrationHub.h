#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <functional>

#include "SpawnQueue.h"

class AppController;
class Agent;
class ClientApi;
class CmdAgent;
class LocalServer;
class QLocalSocket;
class QTimer;

// Local-socket hub that the agents' orchestration tools talk to.
//   • Claude Code reaches it through `orch-bridge mcp` (a stdio MCP server that
//     just relays lines), declared per session with --mcp-config.
//   • Command Code reaches it through a per-session mod
//     (resources/integration/orchestrator-mod.mjs, loaded with --mod).
//
// Every side-dialogue message goes through post(): it is recorded in the comms
// feed and in both transcripts, then routed to the recipient — resolving a
// blocking ask()/wait_for_agents() call if one is waiting, otherwise pushed
// straight into the recipient's session (mid-turn if it is busy).
class OrchestrationHub : public QObject
{
    Q_OBJECT
    friend class ClientApi; // serves client programs' tools and starts their agents through the hub's own machinery
public:
    // One client connection (an orch-bridge MCP relay or a Command Code mod).
    struct Conn {
        QLocalSocket *sock = nullptr;
        QByteArray buf;
        QString agentId;
        QString client; // mcp | mod
        bool authed = false;
        bool closed = false;   // disconnected; deleted on the next event-loop turn
        quint64 serial = 0;    // identifies one connection (= one Command Code run for mods)
        QString box;           // the basebox box it came from (its socket says so), "" = the host socket
    };

    explicit OrchestrationHub(AppController *app);
    ~OrchestrationHub() override;

    bool listen();
    // A socket for the agents of one basebox box (in its service directory, Boxes.h): a connection's box is the socket
    // it came in on, and only agents placed in that box may say hello there (and never on the host socket).
    bool listenForBox(const QString &box, const QString &path, QString *error = nullptr);
    // The client API (../heoagent/PROTOCOL.md): its host socket is opened by the server, its box sockets with the hub's.
    ClientApi *clientApi() const { return m_clientApi; }

    // ---- live handover to another instance (Handover.h) ---------------------
    // Old instance: answer every blocking tool call (asks, waits, approvals); proposed workers stay
    // queued and their outcome is reported as a message.
    void prepareHandover();
    // Socket path, secret, live connections (fds appended) and the mod bookkeeping.
    QJsonObject handoverState(QList<int> *fds);
    // New instance, before anything launches: the same socket path and secret (running bridges and
    // mods use them).
    void adoptIdentity(const QJsonObject &state);
    // ...and once the agents exist, the connections themselves.
    void adoptConnections(const QJsonObject &state, const QList<int> &fds);
    // Proposed workers whose tool call was already answered: the user's decision is reported as a message.
    SpawnQueue::Resolver reportingResolver(const QString &orchestratorId);
    QString socketPath() const { return m_socketPath; }
    QString token() const { return m_token; }
    QString modPath() const { return m_modPath; }

    // fromId/toId: agent ids or "user". kind: message | question | reply | event | task.
    // Returns the comms message id (empty if the recipient is unknown).
    // Arguments by value on purpose: callers pass references into model rows that post() may reallocate.
    QString post(QString fromId, QString toId, QString text,
                 QString kind = QStringLiteral("message"), QString replyTo = {});

    void agentTurnFinished(Agent *agent, const QString &finalText);
    // Context size (tokens) at which an orchestrator is compacted at the end of its turn.
    static qint64 autoCompactThreshold(const Agent *agent);
    // tellClients: client programs watching it hear the turn ended ("stopped"); agentFailed / agentRemoved tell them themselves.
    void agentStopped(Agent *agent, bool tellClients = true);
    // An agent ended without a final report (error, interrupted, failed to start): tell its parent.
    void agentFailed(Agent *agent, const QString &reason);
    void tellParentAboutUsageLimit(Agent *agent, const QString &finalText);
    QString usageLimitReport(const Agent *agent, const QString &finalText) const;
    // Why `caller` mustn't message `target` ("" = it may): an orchestrator's idle worker whose prompt cache has expired
    // (Agent::promptCacheCold) is replaced by a new agent, not resumed.
    QString coldWorker(const Agent *caller, const Agent *target) const;
    // Per-agent credential for the hub socket (HMAC of the agent id with the app secret).
    QString tokenFor(const QString &agentId) const;
    void agentRunEnded(CmdAgent *agent);
    void agentRemoved(Agent *agent);
    // Workers inherit their parent's permission mode (carried over to their engine / model).
    QString inheritedPermissionMode(const Agent *parent, const QString &engine, const QString &model) const;
    // The parent's mode changed from `previous`: its workers follow.
    void parentPermissionModeChanged(Agent *parent, const QString &previous);

    // Command Code push channel. Returns false if no mod is connected for the agent.
    bool pushToMod(const QString &agentId, const QString &text);
    void answerModPermission(const QString &agentId, const QString &requestId, bool allow, const QString &message);
    void modPermissionModeChanged(const QString &agentId, const QString &mode);
    bool requestModCompact(const QString &agentId);

    // Full appended system prompt: role + team workflow + worktree + project context.
    QString systemPromptFor(const Agent *agent) const;
    // The appended system prompt and team tools of the agent's current conversation. Both head the prompt cache, so
    // they are computed when a conversation starts and then reused for as long as it continues (relaunches, resumes,
    // every Command Code run, btw forks, a restart or handover): any change would make the model re-read the whole
    // conversation uncached. Edited settings (project context, workflows, worker models, …) apply to new conversations.
    QString sessionSystemPrompt(const Agent *agent);
    QJsonArray sessionToolDefs(const Agent *agent);
    // Its expert's plugin directory (skills) as it was when the conversation started; "" when it has no skills.
    QString sessionExpertDir(const Agent *agent);
    // The MCP servers / skills the conversation was started with (AppController::resolveCapabilities; a category missing = unrestricted, as for conversations that predate it):
    // they shape the tool list and skill listing in the cached prefix too.
    QVariantMap sessionCapabilities(const Agent *agent);
    // A new conversation starts: it gets the current prompt and tools.
    void resetSessionPrefix(const Agent *agent);
    // The conversation goes on under a new session id (rewound, or a first Command Code run) or was cleared (empty id).
    void agentSessionIdChanged(const Agent *agent);
    // Smart dispatch: propose porting `source`'s change to sibling subprojects (always via the user's approval).
    // done (optional) receives the outcome once the user decided.
    void dispatchChange(Agent *source, const QStringList &targets, const QString &summary, const QString &details,
                        std::function<void(bool, const QString &)> done, Conn *conn = nullptr, const QJsonValue &requestId = {});
    QString rolePromptFor(const Agent *agent) const;

private:
    void maybeCompactOrchestrator(Agent *agent);
    struct Waiter {
        quint64 id = 0;
        QString callerId;
        Conn *conn = nullptr;
        QJsonValue requestId;       // MCP request id / mod call id (for cancellation)
        QString questionId;         // ask(): question message id
        QStringList watch;          // wait_for_agents(): agent ids
        bool isWait = false;
        std::function<void(bool, const QString &)> done;
        qint64 deadline = 0;
    };
    struct Inflight {
        QString msgId;
        QString text;
        quint64 serial = 0; // mod connection (run) it was handed to
    };

    void onNewConnection();
    void onReadyRead(Conn *c);
    void onDisconnected(Conn *c);
    void handleLine(Conn *c, const QJsonObject &msg);
    void handleMcp(Conn *c, const QJsonObject &msg);
    void handleMod(Conn *c, const QJsonObject &msg);
    void sendJson(Conn *c, const QJsonObject &obj);
    void respondToCall(Conn *c, const QJsonValue &requestId, bool ok, const QString &text); // MCP or mod tool call
    Conn *addConnection(QLocalSocket *sock, const QString &box = {});

    void callTool(Agent *caller, Conn *conn, const QJsonValue &requestId, const QString &tool,
                  const QJsonObject &args, std::function<void(bool ok, const QString &text)> done);
    QJsonArray toolDefs(const Agent *agent) const; // [{name, description, schema, readOnly}] = hubToolDefs + a client's tools
    QJsonArray hubToolDefs(const Agent *agent) const; // role tools + common tools
    QJsonArray roleToolDefs(const Agent *agent) const;
    static QString slugName(const QString &s);
    Agent *resolveTarget(const Agent *caller, const QString &to, QString *error) const;
    QList<Agent *> teamOf(const Agent *agent) const;
    QString describeAgent(const Agent *a) const;
    QString nameOf(const QString &id) const;
    QString envelope(const QString &fromId, const QString &text, const QString &kind, const QString &msgId) const;
    bool routeToWaiter(const QString &toId, const QString &fromId, const QString &text, const QString &kind,
                       const QString &msgId, const QString &replyTo);
    void cancelWaiters(std::function<bool(const Waiter &)> pred, const QString &reason, bool respond);
    void checkDeadlines();
    void requeueInflight(const QString &agentId, quint64 serial = 0);
public:
    QStringList inflightTexts(const QString &agentId) const;
private:
    bool prepareWorker(Agent *caller, const QJsonObject &spec, SpawnQueue::Proposal *p, QString *err) const;
    QString launchWorker(Agent *caller, const SpawnQueue::Proposal &p, bool *ok);
    void spawnWorkers(Agent *caller, Conn *conn, const QJsonValue &requestId, const QList<QJsonObject> &specs,
                      std::function<void(bool, const QString &)> done);
    void dropSpawnBatches(std::function<bool(Conn *, const QJsonValue &)> pred);
    // Runaway protection: live-agent caps (global and per orchestrator) and a spawn rate limit.
    // "" when `count` more workers may be started by `caller`, else why not.
    QString spawnLimitError(Agent *caller, int count, bool countRequest);
    // Whether a worker of `caller` may work in `dir` (setting orchestrator/workerCwdScope).
    bool workerCwdAllowed(Agent *caller, const QString &dir) const;
    // Each Claude account with its usage, for usage_status (several accounts only).
    QString claudeAccountsText(Agent *caller) const;
    QString workerMenuText(Agent *orchestrator) const;
    QString backlogListText() const;
    struct SessionPrefix {
        QString sessionId; // conversation it belongs to
        QString systemPrompt;
        QJsonArray tools;
        QString expertDir; // snapshot of the expert's plugin directory
        QVariantMap capabilities; // resolved MCP / skill selection
    };
    SessionPrefix sessionPrefix(const Agent *agent);
    SessionPrefix *storedSessionPrefix(const QString &agentId); // in memory, else saved; null if none
    QString sessionPrefixFile(const QString &agentId, const QString &suffix = QStringLiteral(".json")) const;
    void saveSessionPrefix(const QString &agentId) const;
    void pruneSessionPrefixes(); // files of agents that no longer exist
    // Ask the user (per approval policy) before applying an agent-initiated change.
    void withApproval(Agent *caller, Conn *conn, const QJsonValue &requestId, const QString &category, const QString &title,
                      const QString &summary, const QVariantMap &detail, std::function<void(bool, const QString &)> done,
                      std::function<QString(bool *ok)> apply);
    // Same, for a change that completes later: `apply` gets the callback to finish the call with.
    void withApprovalAsync(Agent *caller, Conn *conn, const QJsonValue &requestId, const QString &category, const QString &title,
                           const QString &summary, const QVariantMap &detail, std::function<void(bool, const QString &)> done,
                           std::function<void(std::function<void(bool, const QString &)> finish)> apply);
    void dropApprovals(std::function<bool(Conn *, const QJsonValue &)> pred);
    void handleProposal(Agent *caller, Conn *conn, const QJsonValue &requestId, const QString &tool, const QJsonObject &args,
                        std::function<void(bool, const QString &)> done);
    bool handleHelperTool(Agent *caller, Conn *conn, const QJsonValue &requestId, const QString &tool, const QJsonObject &args,
                          std::function<void(bool, const QString &)> done);

    AppController *m_app;
    ClientApi *m_clientApi = nullptr;
    LocalServer *m_server = nullptr;
    QHash<QString, LocalServer *> m_boxServers; // box id -> its socket
    QTimer *m_deadlineTimer = nullptr;
    QString m_socketPath;
    QString m_modPath;
    QString m_token;
    QHash<QLocalSocket *, Conn *> m_conns;
    QHash<QString, Conn *> m_modConns;                   // agentId -> mod connection
    QHash<QString, QMap<QString, Inflight>> m_inflight;  // agentId -> deliveries handed to the mod
    QHash<QString, QPair<Conn *, QJsonValue>> m_modPerms; // permission request id -> (conn, mod request id)
    QList<Waiter> m_waiters;
    QHash<QString, QPair<Conn *, QJsonValue>> m_spawnBatches; // spawn-queue batch -> originating tool call
    QHash<QString, QPair<Conn *, QJsonValue>> m_approvalCalls; // approval request id -> originating tool call
    QHash<QString, QList<qint64>> m_spawnTimes; // orchestrator id -> recent spawn requests (ms), for the rate limit
    QHash<QString, SessionPrefix> m_sessionPrefixes; // agent id -> its conversation's prompt + tools (saved as files too)
    quint64 m_seq = 0;
};
