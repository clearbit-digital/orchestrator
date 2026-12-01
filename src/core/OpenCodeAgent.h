#pragma once

#include "Agent.h"
#include "AgentProcess.h"

#include <QHash>
#include <QJsonObject>

// Drives OpenCode headless runs (`opencode run --standalone --format json`), one
// process per run, continuing the same session with `--session <id>`.
//
// Every run gets a private server (`--standalone`) with the team tools injected
// through OPENCODE_CONFIG_CONTENT as the MCP server "orchestrator" (the
// orch-bridge command, with ORCH_SOCKET / ORCH_AGENT_ID / ORCH_TOKEN in its
// environment). OpenCode names those tools mcp__orchestrator__<tool>, like
// Claude Code, so the role prompts apply unchanged.
//
// OpenCode has no permission prompts in headless runs: the mode decides.
//   allow  auto-approve tool calls (--auto), the default
//   plan   read-only planning (--agent plan)
class OpenCodeAgent : public Agent
{
    Q_OBJECT
public:
    OpenCodeAgent(const QString &id, const Options &opts, QObject *parent = nullptr);
    ~OpenCodeAgent() override;

    void start() override;
    bool loadHistory() override;
    void send(const QString &text) override;
    void interrupt() override;
    void stop() override;
    void releaseProcess() override;
    void resume() override;
    void setModel(const QString &model) override;
    void deliver(const QString &text) override;
    QVariantMap interactiveCommand() const override;
    void handleReadOutput() override { onStdout(); }
    bool turnInFlight() const override { return m_proc && !m_interrupted && !m_stopRequested; }
    bool hasLiveWork() const override { return m_proc || outageRetryPending(); }
    void continueAfterOutage() override;
    QJsonObject handoverState(QList<int> *fds) override;
    void adoptState(const QJsonObject &state, const QList<int> &fds) override;
    QStringList pendingUserMessages() const override;
    QStringList pendingDeliveries() const override;

    bool isRunning() const { return m_proc != nullptr; }

private:
    void startRun(const QString &prompt);
    void connectProcess();
    void submit(const QString &text);
    void onStdout();
    void handleLine(const QJsonObject &o);
    void handleToolUse(const QJsonObject &part);
    void handleStepFinish(const QJsonObject &part);
    void finishRun(int exitCode);
    void flushPending();
    void endText();

    AgentProcess *m_proc = nullptr;
    QByteArray m_buf;
    QString m_stderrTail;
    bool m_stopRequested = false;
    bool m_interrupted = false;
    bool m_gotResult = false;
    bool m_gotError = false;
    QString m_errorText;
    QString m_finalText;
    QString m_transientError;
    QStringList m_pending;                 // messages waiting for the next run
    bool m_clearAfterRun = false;          // /clear arrived during a run
    QHash<QString, QString> m_userItems;   // text -> queued user item id

    // This run's usage, summed over its step_finish events.
    double m_runCost = 0;
    qint64 m_runIn = 0;
    qint64 m_runOut = 0;
    qint64 m_runCached = 0;

    QString m_textItem;
    QString m_thinkingItem;
    QHash<QString, QString> m_toolItems;   // part/call id -> item id
};
