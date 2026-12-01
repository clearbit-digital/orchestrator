#pragma once

#include "Agent.h"
#include "OrchestrationHub.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <functional>

class AppController;
class LocalServer;
class QLocalSocket;
class QTimer;

// The client API (../heoagent/PROTOCOL.md): programs outside the app (heoagent first) run agents through the server, one
// JSON object per line over a local socket.
//   • Where: $XDG_RUNTIME_DIR/orchestrator/client.sock for programs on the host (every project, every engine), and
//     <service dir>/client.sock per basebox box (opened with the box's hub socket). A connection's scope is the socket
//     it came in on, never what it says: a box's programs see and run agents in their box; an agent anywhere else
//     starts only once the user approved it (category "client-spawn", never by a bypass mode), and is then watched
//     (its turns' ends, send, stop), never read.
//   • Sessions (create_session): ordinary agents owned by the client's stable id, with the client's tools and prompt
//     (Agent::Options::client*). The hub offers those tools next to its own; a call reaches the client as a tool_call
//     event, and its tool_result answers the agent.
//   • Watched agents (spawn): the client hears when their turns end, and when an orchestrator's team goes idle.
//   • What an owned or watched agent waits on the user for (its permission cards, AskUserQuestion, a plan to approve, a
//     team ask() to "user"): an input_needed event whenever that set changes. The client may answer like the user
//     would (the first answer wins); a box's client hears only that an agent outside its box waits, never what for.
class ClientApi : public QObject
{
    Q_OBJECT
public:
    ClientApi(AppController *app, OrchestrationHub *hub);
    ~ClientApi() override;

    // $XDG_RUNTIME_DIR/orchestrator/client.sock, next to the window's server.sock.
    static QString defaultSocketPath();
    // The host socket: opened by the server (never by --demo or private servers), tests pick their own. A socket file
    // already there is replaced, as server.sock is: the newest server serves (a previous one hands over or has quit).
    bool listen(const QString &path, QString *error = nullptr);
    bool listenForBox(const QString &box, const QString &path, QString *error = nullptr);
    // An extra host-scope socket in a directory shared with other app sandboxes (basebox --add-folder), e.g. heoagent's.
    bool listenShared(const QString &path, QString *error = nullptr);
    QString socketPath() const { return m_path; }

    // ---- for the hub ---------------------------------------------------------
    // The agent's client tools as hub tool definitions ([{name, description, schema, readOnly, alwaysLoad}]).
    static QJsonArray toolDefsOf(const Agent *agent);
    bool isClientTool(const Agent *agent, const QString &tool) const;
    // An agent called one of its client's tools: a tool_call event to the client, answered by its tool_result.
    void callTool(Agent *caller, OrchestrationHub::Conn *conn, const QJsonValue &requestId, const QString &tool,
                  const QJsonObject &args, std::function<void(bool, const QString &)> done);
    // The agent's connection is gone or it cancelled the call: forget it (nobody is answered).
    void dropCalls(std::function<bool(OrchestrationHub::Conn *, const QJsonValue &)> pred);
    // Live handover: tool calls still waiting for a client are answered (clients reconnect to the new instance).
    void prepareHandover();
    // A turn ended (stopReason: done | error | stopped | usageLimit): turn_finished to its owner / watcher.
    void agentTurnEnded(Agent *agent, const QString &finalText, const QString &stopReason, const QString &error = {});
    void agentRemoved(Agent *agent);

private:
    struct Client {
        quint64 serial = 0;
        QLocalSocket *sock = nullptr;
        QByteArray buf;
        QString box;        // the box whose socket it came in on, "" = the host's
        bool hello = false;
        bool closed = false;
        QString clientId;   // stable id of the client's installation: owns sessions, watches spawned agents
        QString name;       // "heoagent"
        QSet<QString> subscribed; // agent ids whose rows / state it gets
    };
    struct Call {
        QString agentId;
        QString clientId;
        quint64 client = 0;                     // the connection it was sent to
        OrchestrationHub::Conn *conn = nullptr; // the agent's hub connection (MCP relay or mod)
        QJsonValue requestId;
        std::function<void(bool, const QString &)> done;
    };

    LocalServer *makeServer(const QString &box, const QString &path, QString *error);
    void onReadyRead(Client *c);
    void onDisconnected(Client *c);
    void handle(Client *c, const QJsonObject &msg);
    void send(Client *c, const QJsonObject &obj);
    void reply(quint64 serial, const QJsonValue &id, const QJsonObject &result);
    void fail(quint64 serial, const QJsonValue &id, const QString &message);
    Client *client(quint64 serial) const;

    QJsonObject hello(Client *c, const QJsonObject &p, QString *err);
    QJsonObject listEngines(const Client *c) const;
    QJsonObject listProjects(const Client *c) const;
    QJsonObject createSession(Client *c, const QJsonObject &p, QString *err);
    void spawn(Client *c, const QJsonValue &id, const QJsonObject &p);
    Agent *launch(Client *c, Agent::Options o, const QString &isolation, QString *err);
    QJsonObject agentInfo(const Client *c, const QString &agentId) const;
    // respond_permission / answer_question / answer_ask: "" or why not.
    QString answer(const Client *c, Agent *a, const QString &method, const QJsonObject &p);

    // Fills in engine, model, effort and permission mode from the request; "" or why not.
    QString engineOptions(const Client *c, const QJsonObject &p, Agent::Options *o) const;
    // A directory the client named, as the host has it: for a box's client one of its box's folders (or below), named
    // as the box sees it; "" (and *err) if it isn't one.
    QString boxDir(const Client *c, const QString &path, QString *err) const;
    QString hostDir(const QString &path, QString *err) const;
    QString clientPath(const Client *c, const QString &hostPath) const; // a host path as the client sees it
    QStringList boxFolders(const QString &box) const;                   // as the box sees them

    bool inScope(const Client *c, const Agent *a) const { return c->box.isEmpty() || a->box() == c->box; }
    static bool owns(const Client *c, const Agent *a);
    static bool watches(const Client *c, const Agent *a);
    bool teamBusy(const Agent *lead) const;
    QList<Client *> clientsOf(const Agent *a) const; // connected owners and watchers

    QJsonObject stateOf(const Client *c, const Agent *a) const;
    // What the agent waits on the user for: [{requestId, kind: question|permission|plan|ask|spawn, toolName, summary, detail,
    // questions | workers, agent, agentName}], its pending permission cards, its pending ask()s to "user" (the comms
    // message id) and its proposed workers waiting for confirmation (one per batch); then the same of its workers.
    QJsonArray requestsOf(const Agent *a) const;
    QJsonArray ownRequestsOf(const Agent *a) const;
    static QString spawnRequestId(const QString &batchId);
    bool followsLead(const Agent *a) const; // a worker of an owned / watched lead
    // As the client may see them: out of its scope only their kinds; "answerable" for each.
    QJsonArray requestsFor(const Client *c, const Agent *a, const QJsonArray &all) const;
    // The pending request `requestId` of the agent that this client may answer ({} and *err if none).
    QJsonObject answerable(const Client *c, const Agent *a, const QString &requestId, QString *err) const;
    // input_needed to its owner / watcher when its requests changed since the last one.
    void checkRequests(const Agent *a);
    void requestsMaybeChanged();
    // An agent's signals reach the clients interested in it (state, and rows once someone subscribes).
    void track(Agent *a);
    void trackRows(Agent *a);
    void rowsChanged(const QString &agentId, const QString &op, int first, int last);
    void flushStates();
    void checkTeamIdle(const QString &leadId);

    AppController *m_app;
    OrchestrationHub *m_hub;
    LocalServer *m_server = nullptr;
    LocalServer *m_sharedServer = nullptr;
    QString m_path;
    QHash<QString, LocalServer *> m_boxServers;     // box id -> its client socket
    QHash<quint64, Client *> m_clients;              // by serial
    quint64 m_seq = 0;
    QHash<QString, quint64> m_handlers;              // agent id -> connection answering its client tools
    QHash<QString, Call> m_calls;                    // call id -> the agent's waiting tool call
    QHash<QString, quint64> m_approvals;             // approval request id -> client waiting for it (spawn)
    QSet<QString> m_tracked, m_rowsTracked;          // agents whose signals we follow
    QSet<QString> m_dirty;                           // agents whose state changed since the last flush
    QTimer *m_stateTimer = nullptr;
    QSet<QString> m_errorPending;                    // agents that went to "error": a turn end follows unless the hub tells one
    QSet<QString> m_teamWait;                        // orchestrators whose last turn ended with their team busy
    QHash<QString, QString> m_finalText;             // agent id -> final text of its last finished turn
    QSet<QString> m_requestsDirty;                   // agents whose requests may have changed since the last flush
    QHash<QString, QJsonArray> m_requests;           // agent id -> its requests as last told (requestsOf)
    bool m_queueHooked = false;                      // following the spawn queue
};
