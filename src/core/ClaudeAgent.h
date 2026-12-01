#pragma once

#include "Agent.h"

#include <QHash>
#include <QJsonObject>
#include "AgentProcess.h"

namespace AgentUtil { struct ModelFallback; }

// Drives `claude -p --input-format stream-json --output-format stream-json`.
// One long-lived process per session; user and side-channel messages are
// written to stdin (Claude Code injects them mid-turn after the current tool
// result), permission prompts arrive as `can_use_tool` control requests.
class ClaudeAgent : public Agent
{
    Q_OBJECT
public:
    ClaudeAgent(const QString &id, const Options &opts, QObject *parent = nullptr);
    ~ClaudeAgent() override;

    void start() override;
    bool loadHistory() override;
    void send(const QString &text) override;
    void interrupt() override;
    void stop() override;
    // App.claudeLowPriority switched: relaunch with / without the low-priority header (once idle);
    // switched on, a turn the 5-hour limit stopped carries on. `why` goes into the transcript.
    void lowPriorityChanged(bool on, const QString &why);
    // The 5-hour window reset, or another Claude account took over (ClaudeAccounts): a turn the limit stopped (and lower
    // priority didn't get through) carries on; on another account, relaunched with it. `note` goes into the transcript
    // ("" = the limit reset). False if the limit isn't holding this agent up.
    bool continueAfterLimitReset(const QString &note = {});
    // The Claude account (ClaudeAccounts) its process runs on; it stays there until relaunched.
    QString launchedAccount() const { return m_launchedAccount; }
    bool hasProcess() const { return m_proc != nullptr; }
    bool waitForExit(int msecs) override;
    void terminateProcess(bool force) override;
    void releaseProcess() override;
    void resume() override;
    void respondPermission(const QString &requestId, const QString &decision, const QString &message = {}) override;
    void setModel(const QString &model) override;
    void setEffort(const QString &effort) override;
    void setClaudeAccountPin(const QString &id) override;
    void answerToolQuestion(const QString &requestId, const QVariantMap &answers) override;
    QStringList pendingUserMessages() const override;
    QStringList pendingDeliveries() const override;
    void previewRewind(const QString &itemId) override;
    void rewind(const QString &itemId, bool conversation, bool files) override;
    void setPermissionMode(const QString &mode) override;
    void deliver(const QString &text) override;
    QVariantMap interactiveCommand() const override;
    void handleReadOutput() override { onStdout(); }
    bool turnInFlight() const override;
    bool hasLiveWork() const override;
    void continueAfterOutage() override;
    QJsonObject handoverState(QList<int> *fds) override;
    void adoptState(const QJsonObject &state, const QList<int> &fds) override;

private:
    void launch();
    QStringList btwPrefixArgs() const override;
    QString claudeAccount() const override { return m_launchedAccount; }
    // The account its next launch runs on: the same one while it isn't limited (its prompt cache is there), else a
    // worker's pick (ClaudeAccounts::pickForWorker), else the one in use.
    QString accountForLaunch() const;
    void connectProcess(); // m_proc's signals (a launched or an adopted process)
    // Relaunch the CLI on the same session (to apply launch-time options such as effort).
    void restartProcess();
    void writeUser(const QString &text);
    void writeJson(const QJsonObject &obj);
    void controlRequest(const QString &subtype, const QJsonObject &extra = {});
    // Control request whose control_response is handed to `done` (response body, or an error).
    void controlRequest(const QString &subtype, const QJsonObject &extra, std::function<void(const QJsonObject &, const QString &)> done);
    QString parentEntryOf(const QString &entryId) const; // previous chain entry in the transcript file
    void rewindConversation(const QString &itemId, const QString &text, const QString &summaryPrefix);
    void onStdout();
    void handle(const QJsonObject &msg);
    void handleStreamEvent(const QJsonObject &ev);
    void handleAssistant(const QJsonObject &msg);
    void handleUser(const QJsonObject &msg);
    void handleResult(const QJsonObject &msg);
    void handleControlRequest(const QJsonObject &msg);
    void updateBusyState();
    void denyAllPending(const QString &why);
    // The process doesn't respond (an interrupt it ignored, a stall): kill it and relaunch on the same
    // session; messages it hadn't read yet go again, and the cut-off turn counts as ended.
    void forceRestart(const QString &why);
    void afterRelaunch();
    QStringList m_inFlight;            // texts written to stdin and not replayed yet (in order)
    QStringList m_resendAfterRestart;  // m_inFlight of a killed / crashed process: sent again after the relaunch
    bool m_turnEndAfterRestart = false; // a forced restart cut a turn off: report it ended after the relaunch
    int m_resultSeq = 0;                // results so far (+ forced restarts): an interrupt's grace timer checks it
    bool m_transientError = false;      // this turn failed on an API outage / overload / network error
    QString m_transientErrorText;

    AgentProcess *m_proc = nullptr;
    QByteArray m_buf;
    QString m_stderrTail;
    bool m_stopping = false;
    bool m_restarting = false;
    bool m_restartAfterTurn = false;
    bool m_relaunchAfterStop = false;  // the user resumed/sent while the process was still stopping
    QString m_resumeAt;                // next launch: --resume-session-at <entry> --fork-session (rewind)
    bool m_freshNext = false;          // next launch: start a brand-new session (rewind to the first message)
    QHash<QString, std::function<void(const QJsonObject &, const QString &)>> m_controlCallbacks;
    QHash<QString, QJsonObject> m_rewindPreviews; // itemId -> last dry-run result (counts for the summary)
    QStringList m_btwPrefix;  // launch args that shape the prompt prefix (MCP config, system prompt, plugins) as the session runs them
    QString m_requestedMode;  // mode we asked Claude Code for ("auto" can fall back to "default")
    void noteModeApplied(const QString &applied);
    // Claude Code moved the session (or one answer) off its model: a warning line, the agent's modelFallback*, a toast.
    void noteModelFallback(const AgentUtil::ModelFallback &f);
    bool m_fallbackTurnOnly = false; // the fallback is model_fallback's: this turn only
    bool m_bypassReady = false; // the running process was launched in bypass, so it can switch back to it live
    // Bypass was chosen but the running process can't switch to it: it relaunches with --resume.
    bool bypassPending() const;
    static bool needsUserAnswer(const QJsonObject &permRequest); // AskUserQuestion / plan approval
    // Lower priority (App.claudeLowPriority): the process runs with the request header Claude Code's own
    // /low-priority sets. When no low-priority capacity is free the turn fails like at the limit; we then
    // ask again (quietly) with backoff, for up to 20 minutes — Claude Code's own wait.
    bool m_launchedLowPriority = false;
    QString m_launchedAccount;          // the Claude account (ClaudeAccounts) the process runs on
    bool m_rateLimitedTurn = false;     // this turn hit a usage limit (assistant message error "rate_limit")
    int m_lowPriorityAttempts = 0;      // > 0 while carrying on at lower priority after the limit
    QTimer *m_lowPriorityRetry = nullptr;
    bool parentDecidesLimit() const;
    void continueAtLowPriority();
    void scheduleLowPriorityRetry();
    void stopLowPriorityRetry();
    void lowPriorityCommand();
    QList<QJsonObject> m_outbox;       // writes held while the process is stopping/restarting
    void flushOutbox();
    bool m_initialized = false;
    bool m_contextWindowReported = false; // m_contextWindow came from Claude Code, not a guess
    int m_unconsumed = 0;   // user messages written but not yet replayed
    bool m_replayedSinceResult = false; // a message was replayed since the last result (local slash commands never are)
    bool m_turnActive = false;
    int m_reqSeq = 0;
    double m_lastTotalCost = 0;

    // streaming state for the current assistant message
    QString m_curMsgId;
    QHash<int, QString> m_blockItems;          // content block index -> item id
    QHash<int, QString> m_blockTypes;          // content block index -> type
    QHash<QString, QStringList> m_msgTextItems; // message id -> streamed text/thinking item ids (in order)
    QHash<QString, QString> m_toolItems;        // tool_use_id -> item id
    QHash<QString, QJsonObject> m_permRequests; // request_id -> request body
    QStringList m_pendingEnvelopes;             // side-channel texts awaiting replay (suppress echo)
    QHash<QString, QString> m_userItemsByText;  // queued user text -> item id (to clear "queued")
};
