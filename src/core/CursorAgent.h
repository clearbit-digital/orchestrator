#pragma once

#include "Agent.h"

#include <QHash>
#include <QJsonObject>
#include "AgentProcess.h"

// Drives Cursor Agent headless runs (`agent -p --output-format stream-json`), one
// process per run, continuing the same chat with `--resume <id>`.
// An orchestrator gets the team tools from the project's .cursor/mcp.json: the
// orch-bridge command, with ORCH_SOCKET / ORCH_AGENT_ID / ORCH_TOKEN filled from
// this process's environment (the token is not written in the file). Other Cursor
// sessions in that project don't have those variables, so the bridge does not
// serve them. Nothing can be pushed mid-run: wait_for_agents blocks until a
// worker reports, and anything that arrives meanwhile is delivered on the next
// run. There are no permission prompts — the mode decides:
//   allowlist    edits allowed, shell only for allow-listed commands; team tools are allow-listed
//   auto-review  Cursor's classifier runs safe tool calls
//   plan         read-only planning (--mode plan); team tools still run when allow-listed
//   force        run everything (--force)
class CursorAgent : public Agent
{
    Q_OBJECT
public:
    CursorAgent(const QString &id, const Options &opts, QObject *parent = nullptr);
    ~CursorAgent() override;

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
    void connectProcess(); // m_proc's signals (a launched or an adopted run)
    void submit(const QString &text);
    void onStdout();
    void handleLine(const QJsonObject &o);
    void handleToolCall(const QJsonObject &ev);
    void handleResult(const QJsonObject &res);
    void finishRun(int exitCode);
    void flushPending();
    void endText();

    AgentProcess *m_proc = nullptr;
    QByteArray m_buf;
    QString m_stderrTail;
    bool m_stopRequested = false;
    bool m_interrupted = false;
    bool m_gotResult = false;
    bool m_sawDelta = false;               // this run streamed partial text
    QString m_finalText;
    QString m_transientError;              // this run failed on an API outage / network error (retried)
    QStringList m_pending;                 // messages waiting for the next run
    bool m_clearAfterRun = false;          // /clear arrived during a run
    QHash<QString, QString> m_userItems;   // text -> queued user item id

    QString m_textItem;
    QString m_thinkingItem;
    QHash<QString, QString> m_toolItems;   // call id -> item id
};
