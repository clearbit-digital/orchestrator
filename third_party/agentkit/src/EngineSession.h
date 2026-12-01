#pragma once

// One conversation with an agent CLI (Claude Code, Codex, Cursor Agent) run as a child process of the calling app,
// whatever sandbox that app is in. App-independent: options come in as plain data, everything the UI needs goes out
// as signals (the transcript as JSON rows, the state as a map). Subclasses speak one CLI's protocol.

#include "RowLog.h"

#include <QMap>
#include <QObject>
#include <QProcessEnvironment>
#include <QVariantMap>

#include <functional>

// An MCP server hosted by the app itself: gets each JSON-RPC message, answers through `reply` (an empty object for a
// notification), maybe later.
using SdkMcpServer = std::function<void(const QJsonObject &message, std::function<void(const QJsonObject &reply)> reply)>;

struct EngineOptions
{
    QString program;            // the CLI to run ("" = the engine's usual name, found on PATH)
    QString cwd;                // working directory of the agent
    QString model, effort, permissionMode;
    QString name;               // shown in the CLI's own session list
    QString systemPrompt;       // appended to the CLI's own
    bool replaceSystemPrompt = false; // pi: use systemPrompt instead of its coding-agent prompt (its rules, docs hint and tool list)
    QString resumeSessionId;    // continue this CLI session
    QString allowedTools;       // CLI --allowedTools value
    QJsonObject mcpServers;     // extra MCP servers: name -> {type, command, args, env} / {type:"http", url}
    // MCP servers served over the CLI's own stdin/stdout (Claude Code only): they work wherever the CLI runs, even in
    // another sandbox with its own loopback and files.
    QMap<QString, SdkMcpServer> sdkMcpServers;
    bool strictMcp = false;     // use no MCP servers but mcpServers and sdkMcpServers
    QStringList extraArgs;      // appended to the command line
    QMap<QString, QString> env; // added to the environment (credentials: ANTHROPIC_API_KEY, …)
};

class EngineSession : public QObject
{
    Q_OBJECT
public:
    explicit EngineSession(const EngineOptions &options, QObject *parent = nullptr);
    ~EngineSession() override;

    const EngineOptions &options() const { return m_opts; }
    RowLog *rows() { return &m_rows; }
    QString sessionId() const { return m_sessionId; }
    // status: idle | starting | busy | waiting | stopped | error. Also: statusText, busy, alive, contextTokens, costUsd,
    // model, effort, pendingPermissions (requestId, itemId, toolName, toolKind, toolSummary, toolDetail, text).
    QVariantMap state() const;
    QString status() const { return m_status; }
    QString lastAssistantText() const { return m_lastAssistant; }

    virtual QString engine() const = 0;
    // Queues the message; starts the CLI first when it isn't running.
    virtual void send(const QString &text) = 0;
    virtual void interrupt() = 0;
    virtual void stop() = 0;
    // decision: allow | allowAlways | deny
    virtual void respondPermission(const QString &requestId, const QString &decision, const QString &message = {}) = 0;
    virtual void answerQuestion(const QString &requestId, const QVariantMap &answers) = 0;
    // Ends the CLI now (SIGTERM, then SIGKILL after 1.5 s), for the app quitting or the conversation being deleted.
    virtual void shutdown() = 0;

    // A session for `engine` (claude | codex | cursor | ollama); nullptr if this kit can't drive it (yet).
    static EngineSession *create(const QString &engine, const EngineOptions &options, QObject *parent = nullptr);

signals:
    void stateChanged();
    void sessionIdChanged();
    // stopReason: done | error | stopped | usageLimit
    void turnFinished(const QString &finalText, const QString &stopReason, const QString &error);
    void exited(int code);

protected:
    void setStatus(const QString &status, const QString &text);
    void setSessionId(const QString &id);
    void addUsage(double costUsd, qint64 contextTokens);
    void setModelValue(const QString &model);
    void setPending(const QVariantList &pending);
    void setLastAssistant(const QString &text) { m_lastAssistant = text; }

    EngineOptions m_opts;
    RowLog m_rows;
    QString m_sessionId;

private:
    QString m_status = QStringLiteral("idle"), m_statusText = QStringLiteral("Ready");
    qint64 m_contextTokens = 0;
    double m_costUsd = 0;
    QString m_model, m_lastAssistant;
    QVariantList m_pending;
};
