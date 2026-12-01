#pragma once

#include "TranscriptModel.h"

#include <QDateTime>
#include <functional>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QProcessEnvironment>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class OrchestrationHub;
class QTimer;

// A single coding-agent session (Claude Code, Command Code, Cursor Agent, Codex or OpenCode).
//
// QML contract (all strings unless noted):
//   engine          "claude" | "cmd" | "cursor" | "codex" | "opencode" | "ollama" (Claude Code on a local Ollama model)
//   role            "orchestrator" | "worker" | "standalone"
//   status          "starting" | "idle" | "busy" | "waiting" (permission/question pending) | "error" | "stopped"
//   statusText      human readable activity, e.g. "Thinking…", "Running Bash", "Waiting for permission"
//   permissionMode  claude: default | acceptEdits | plan | bypassPermissions
//                   cmd:    ask | accept-edits | plan | yolo
//                   cursor: allowlist | auto-review | plan | force
//                   codex:  untrusted | on-failure | on-request | plan | bypass
//                   opencode: allow | plan
class Agent : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Created by App.createAgent()")

    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(QString engine READ engine CONSTANT)
    Q_PROPERTY(QString engineLabel READ engineLabel CONSTANT)
    Q_PROPERTY(QString role READ role NOTIFY roleChanged)
    Q_PROPERTY(QString name READ name WRITE setName NOTIFY nameChanged)
    Q_PROPERTY(QString cwd READ cwd CONSTANT)
    Q_PROPERTY(QString model READ model NOTIFY modelChanged)
    // Claude Code moved it off the model you picked: Opus 5.5's safeguards refused a request and Opus 4.8 answers
    // instead, the model was overloaded, … modelFallbackFrom is the one you picked ("" = it runs on yours),
    // modelFallbackTo the one answering, modelFallbackReason why (one line).
    Q_PROPERTY(QString modelFallbackFrom READ modelFallbackFrom NOTIFY modelFallbackChanged)
    Q_PROPERTY(QString modelFallbackTo READ modelFallbackTo NOTIFY modelFallbackChanged)
    Q_PROPERTY(QString modelFallbackReason READ modelFallbackReason NOTIFY modelFallbackChanged)
    Q_PROPERTY(QString effort READ effort NOTIFY effortChanged)
    // Effort levels the current model supports (lowest first); empty = the model takes no effort setting.
    Q_PROPERTY(QStringList effortLevels READ effortLevels NOTIFY modelChanged)
    Q_PROPERTY(QString permissionMode READ permissionMode WRITE setPermissionMode NOTIFY permissionModeChanged)
    Q_PROPERTY(QString sessionId READ sessionId NOTIFY sessionIdChanged)
    Q_PROPERTY(QString parentId READ parentId CONSTANT)
    Q_PROPERTY(QString task READ task CONSTANT)
    // Queued agents (status "queued"): id of the agent whose turn it waits for; "" once started.
    Q_PROPERTY(QString startAfter READ startAfter NOTIFY statusChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY statusChanged)
    Q_PROPERTY(QString summary READ summary NOTIFY summaryChanged)
    // Short AI-generated title of what the agent is doing (empty until generated).
    Q_PROPERTY(QString title READ title NOTIFY titleChanged)
    // Slash commands the session supports: [{name, description, argumentHint}]
    Q_PROPERTY(QVariantList slashCommands READ slashCommands NOTIFY slashCommandsChanged)
    // Model context window in tokens (0 = unknown); pair with contextTokens for a meter.
    Q_PROPERTY(qint64 contextWindow READ contextWindow NOTIFY usageChanged)
    // Project (git root or directory) this agent works in — group by this in the UI.
    Q_PROPERTY(QString projectPath READ projectPath CONSTANT)
    // Workflow the agent follows (orchestrators pass it on to their workers); empty = none.
    Q_PROPERTY(QString workflowId READ workflowId CONSTANT)
    // When the agent works in its own git worktree: path + branch (empty otherwise).
    Q_PROPERTY(QString worktreePath READ worktreePath NOTIFY worktreeChanged)
    Q_PROPERTY(QString worktreeBranch READ worktreeBranch NOTIFY worktreeChanged)
    // "btw" side questions: [{id, question, answer, state: pending|done|error, timestamp}]
    Q_PROPERTY(QVariantList btwHistory READ btwHistory NOTIFY btwChanged)
    // Orchestrators: which harnesses/models their workers may use. {engine: [models]} —
    // an engine listed = allowed (empty model list = any model); engine absent = not allowed.
    // Empty map = no restriction. Takes effect immediately for later spawn_agent calls.
    Q_PROPERTY(QVariantMap workerPolicy READ workerPolicy WRITE setWorkerPolicy NOTIFY workerPolicyChanged)
    // Orchestrators: hold each worker spawn for the user's confirmation (App.spawnQueue).
    Q_PROPERTY(bool confirmSpawns READ confirmSpawns WRITE setConfirmSpawns NOTIFY confirmSpawnsChanged)
    // Orchestrators: most workers running at once. -1 = the global Settings default, 0 = no limit. Live-editable.
    Q_PROPERTY(int maxWorkers READ maxWorkers WRITE setMaxWorkers NOTIFY maxWorkersChanged)
    // Orchestrators: proposed workers waiting for the user.
    Q_PROPERTY(int pendingSpawns READ pendingSpawns NOTIFY pendingSpawnsChanged)
    Q_PROPERTY(QString expertId READ expertId CONSTANT)
    Q_PROPERTY(QString backlogId READ backlogId CONSTANT)
    Q_PROPERTY(bool busy READ isBusy NOTIFY statusChanged)
    Q_PROPERTY(bool alive READ isAlive NOTIFY statusChanged)
    Q_PROPERTY(int pendingPermissions READ pendingPermissions NOTIFY pendingPermissionsChanged)
    // Pending permission requests: [{requestId, itemId, toolName, toolKind, toolSummary, toolDetail, text}]
    Q_PROPERTY(QVariantList pendingPermissionList READ pendingPermissionList NOTIFY pendingPermissionsChanged)
    Q_PROPERTY(int unreadCount READ unreadCount NOTIFY unreadCountChanged)
    Q_PROPERTY(int queuedCount READ queuedCount NOTIFY queuedCountChanged)
    // The last turn stopped on a usage limit. A worker waits and tells its orchestrator;
    // other Claude sessions carry on (see App.claudeLowPriority).
    Q_PROPERTY(bool limitBlocked READ limitBlocked NOTIFY limitBlockedChanged)
    Q_PROPERTY(double costUsd READ costUsd NOTIFY usageChanged)
    Q_PROPERTY(qint64 inputTokens READ inputTokens NOTIFY usageChanged)
    Q_PROPERTY(qint64 outputTokens READ outputTokens NOTIFY usageChanged)
    Q_PROPERTY(qint64 contextTokens READ contextTokens NOTIFY usageChanged)
    // The context is large enough that the composer should ask before the next message whether to compact it
    // (conversations the user talks to; orchestrators and goals are compacted by the app on its own).
    Q_PROPERTY(bool compactAdvised READ compactAdvised NOTIFY usageChanged)
    Q_PROPERTY(int turnCount READ turnCount NOTIFY usageChanged)
    Q_PROPERTY(QDateTime startedAt READ startedAt CONSTANT)
    Q_PROPERTY(QDateTime lastActivity READ lastActivity NOTIFY lastActivityChanged)
    Q_PROPERTY(TranscriptModel *transcript READ transcript CONSTANT)
    // The basebox box it runs in ("" = the host; Boxes.h).
    Q_PROPERTY(QString box READ box NOTIFY boxChanged)
    // Claude Code: the Claude account (ClaudeAccounts) its process runs on ("" = not launched yet), and the one it was
    // told to stay on ("" = automatic: the one in use, a worker's pick, moving on when it is limited).
    Q_PROPERTY(QString claudeAccountId READ claudeAccountInUse NOTIFY claudeAccountChanged)
    Q_PROPERTY(QString claudeAccountPin READ claudeAccountPin NOTIFY claudeAccountChanged)

public:
    struct Options {
        QString engine;         // claude | cmd | cursor | codex | opencode | ollama
        QString role = QStringLiteral("standalone");
        QString name;
        QString cwd;
        QString model;
        QString effort;
        QString permissionMode;
        QString parentId;
        QString task;           // initial prompt
        QString resumeSessionId;
        QString claudeAccount;          // the Claude account a resumed session ran on (kept while it isn't limited: its cache)
        QString claudeAccountPin;       // the Claude account it stays on, limited or not ("" = automatic)
        bool forkSession = false;
        QString transcriptPath; // existing transcript to load into the view (grab/resume)
        QString workflowId;
        QString worktreePath;
        QString worktreeBranch;
        QVariantMap workerPolicy;
        bool confirmSpawns = true;
        int maxWorkers = -1;
        QString expertId;   // expert preset (preprompt + skills) this agent runs as
        QString backlogId;  // backlog this agent works for (item agents, planners)
        QStringList allowedTools; // extra pre-approved tools (Claude Code --allowedTools)
        QVariantMap capabilities; // this agent's own MCP / skill choice (Capabilities); what it leaves open comes from its expert, project, app default
        QString startAfter; // queued: start (fresh session, with task) when this agent's turn ends
        QString box;        // the basebox box it runs in ("" = on the host, only without basebox): fixed at creation (Boxes.h)
        // Client API (ClientApi.h). A session a client program created: its owner (the client's stable id), the client's
        // name, its tools ([{name, description, inputSchema}], served by the hub, answered by the client) and the text
        // appended to the system prompt. Fixed at creation, so they stay in the conversation's cached prefix.
        QString clientId;
        QString clientName;
        QVariantList clientTools;
        QString clientPrompt;
        QString watcherId;  // a client that started it with `spawn` and hears when its turns end
    };

    explicit Agent(const QString &id, const Options &opts, QObject *parent = nullptr);
    ~Agent() override;

    QString id() const { return m_id; }
    QString engine() const { return m_opts.engine; }
    QString engineLabel() const;
    QString role() const { return m_opts.role; }
    QString name() const { return m_opts.name; }
    QString cwd() const { return m_opts.cwd; }
    QString box() const { return m_opts.box; }
    // The user gave its project a box after it was created without one: it runs there from its next start. Only from
    // no box to a box, only while it isn't running (nothing an agent does moves it).
    bool placeInBox(const QString &box);
    QString model() const { return m_opts.model; }
    QString modelFallbackFrom() const { return m_fallbackFrom; }
    QString modelFallbackTo() const { return m_fallbackTo; }
    QString modelFallbackReason() const { return m_fallbackReason; }
    // Also how the roster brings it back (AppController), so a restored agent still says it was moved.
    void setModelFallback(const QString &from, const QString &to, const QString &reason);
    void clearModelFallback() { setModelFallback({}, {}, {}); }
    QString effort() const { return m_opts.effort; }
    QStringList effortLevels() const;
    QString permissionMode() const { return m_opts.permissionMode; }
    // bypassPermissions / yolo / force / bypass: the user chose never to be asked, so nothing should wait for them.
    bool fullAutonomy() const
    {
        return m_opts.permissionMode == QLatin1String("bypassPermissions") || m_opts.permissionMode == QLatin1String("yolo")
            || m_opts.permissionMode == QLatin1String("force") || m_opts.permissionMode == QLatin1String("bypass")
            || m_opts.permissionMode == QLatin1String("allow");
    }
    QString sessionId() const { return m_sessionId; }
    QString parentId() const { return m_opts.parentId; }
    QString task() const { return m_opts.task; }
    QString startAfter() const { return m_opts.startAfter; }
    QString status() const { return m_status; }
    QString statusText() const { return m_statusText; }
    QString lastError() const { return m_lastError; }
    QString summary() const { return m_summary; }
    QString title() const { return m_title; }
    QVariantList slashCommands() const { return m_slashCommands; }
    qint64 contextWindow() const { return m_contextWindow; }
    QString projectPath() const;
    QString workflowId() const { return m_opts.workflowId; }
    QString worktreePath() const { return m_opts.worktreePath; }
    QString worktreeBranch() const { return m_opts.worktreeBranch; }
    QVariantList btwHistory() const { return m_btw; }
    QVariantMap workerPolicy() const { return m_opts.workerPolicy; }
    bool confirmSpawns() const { return m_opts.confirmSpawns; }
    int maxWorkers() const { return m_opts.maxWorkers; }
    QString expertId() const { return m_opts.expertId; }
    QString backlogId() const { return m_opts.backlogId; }
    void setConfirmSpawns(bool on);
    void setMaxWorkers(int n);
    int pendingSpawns() const { return m_pendingSpawns; }
    void setPendingSpawns(int n);
    void setWorkerPolicy(const QVariantMap &policy);
    void clearWorktree();
    bool isBusy() const { return m_status == QLatin1String("busy") || m_status == QLatin1String("waiting") || m_status == QLatin1String("starting"); }
    bool isAlive() const { return m_status != QLatin1String("stopped") && m_status != QLatin1String("error"); }
    int pendingPermissions() const { return m_pendingPermissions; }
    QVariantList pendingPermissionList() const;
    int unreadCount() const { return m_unread; }
    int queuedCount() const { return m_queued; }
    bool limitBlocked() const { return m_limitBlocked; }
    double costUsd() const { return m_costUsd; }
    qint64 inputTokens() const { return m_inputTokens; }
    qint64 outputTokens() const { return m_outputTokens; }
    qint64 contextTokens() const { return m_contextTokens; }
    // What an input token costs this agent on average, cache reads and writes included ($ per million; 0 = unknown,
    // e.g. engines that don't report prices). Used to price the code index's token savings.
    double inputRateUsdPerMtok() const { return m_pricedInputTokens > 0 ? m_pricedInputUsd * 1e6 / double(m_pricedInputTokens) : 0; }
    int turnCount() const { return m_turnCount; }
    QDateTime startedAt() const { return m_startedAt; }
    QDateTime lastActivity() const { return m_lastActivity; }
    // Claude's prompt cache of the session lives about an hour after its model last answered (kept with a margin here).
    // Cold: resuming the session reads all of it again at full price (and on another account it is cold anyway). An
    // orchestrator's worker is then replaced by a new agent rather than resumed (OrchestrationHub). Claude only.
    static constexpr int kPromptCacheSecs = 55 * 60;
    QDateTime modelAnsweredAt() const { return m_modelAnsweredAt.isValid() ? m_modelAnsweredAt : m_lastActivity; }
    bool promptCacheCold() const;
    void noteModelAnswered(const QDateTime &at = QDateTime::currentDateTime()) { m_modelAnsweredAt = at; }
    // A worker of an orchestrator (role "worker", with a parent).
    QString claudeAccountInUse() const { return claudeAccount(); }
    QString claudeAccountPin() const { return m_opts.claudeAccountPin; }
    bool isOrchestratorWorker() const { return m_opts.role == QLatin1String("worker") && !m_opts.parentId.isEmpty(); }
    TranscriptModel *transcript() const { return m_transcript; }
    const Options &options() const { return m_opts; }

    void setName(const QString &name); // a manual rename: the AI title stops following
    // Standalone agents still carrying their generated name (cwd, orchestrator-2, …) take the AI title as their name.
    bool autoNamed() const { return m_autoNamed; }
    void setAutoNamed(bool on) { m_autoNamed = on; }
    void applyTitleAsName();
    virtual void setPermissionMode(const QString &mode);
    void setRole(const QString &role);

    // ---- QML actions ------------------------------------------------------
    // Send a user prompt. If the agent is busy it is injected mid-turn.
    Q_INVOKABLE virtual void send(const QString &text);
    // send() with files (pasted images, dropped files…): their paths follow the text, where the agent opens them.
    Q_INVOKABLE void sendWithAttachments(const QString &text, const QStringList &paths);
    // Files of the working directory matching `query` (relative paths, best first), for @-mentions in the composer.
    Q_INVOKABLE QStringList mentionFiles(const QString &query, int limit = 12) const;
    // Interrupt the current turn (agent stays alive).
    Q_INVOKABLE virtual void interrupt();
    // Stop the underlying process. The session can be resumed later with resume().
    Q_INVOKABLE virtual void stop();
    // Re-attach to the session (after stop/crash).
    Q_INVOKABLE virtual void resume();
    // Answer a permission request shown in the transcript.
    //   decision: "allow" | "allowAlways" | "deny"
    Q_INVOKABLE virtual void respondPermission(const QString &requestId, const QString &decision, const QString &message = {});
    // Answer an AskUserQuestion permission card (toolName "AskUserQuestion"; toolDetail.questions =
    // [{question, header, options:[{label, description}], multiSelect}]). answers: {question text: chosen label(s), comma-joined}.
    Q_INVOKABLE virtual void answerToolQuestion(const QString &requestId, const QVariantMap &answers);
    Q_INVOKABLE virtual void setModel(const QString &model);
    // Change reasoning effort ("" = model default). Unsupported levels are clamped to the model's range.
    // Claude Code applies it by restarting the session process (same session) once the agent is idle.
    Q_INVOKABLE virtual void setEffort(const QString &effort);
    // Claude Code: stay on this Claude account from now on ("" = automatic). A session moved to another account reads its
    // conversation again there (no prompt cache): relaunched on it now when idle, else before its next message.
    Q_INVOKABLE virtual void setClaudeAccountPin(const QString &id) { Q_UNUSED(id) }
    Q_INVOKABLE void markRead();
    // Compact the conversation context (Claude Code / Command Code /compact).
    Q_INVOKABLE virtual void compact();
    // The user answered "no" to the compaction prompt: ask again only once the context has grown noticeably.
    Q_INVOKABLE void declineCompact();
    // True for the conversations whose own CLI must not compact them behind the user's back.
    bool askBeforeCompacting() const;
    bool compactAdvised() const;
    // compact_agent: compact this idle worker right before its next instructions arrive (a message, the user's or the
    // orchestrator's), so a worker that gets none keeps its context as it is.
    void requestCompactBeforeNext() { m_compactBeforeNext = true; }
    bool compactBeforeNext() const { return m_compactBeforeNext; }
    // The context was compacted: the meter restarts from the summary (the next turn reports the real size).
    void noteCompacted();
    // Ask a side question about this session without adding it to the conversation:
    // answered by a throwaway fork of the session (no tools, nothing persisted).
    Q_INVOKABLE void btw(const QString &question);
    // Rewind to just before a user message (itemId of a "user" transcript item): the conversation
    // continues on a fork from that point (the original session is kept) and/or the files the agent
    // changed since then are restored. previewRewind -> rewindPreview(itemId, {canRewind, reason,
    // files: [path], filesChanged, insertions, deletions}); rewind -> rewound(itemId, text, summary)
    // (put `text` back into the composer to edit and resend) or rewindFailed(itemId, error).
    // Messages not yet in the session when the app quits (re-sent by "Resume all"):
    // your own messages the model hadn't read yet, and side-channel deliveries.
    virtual QStringList pendingUserMessages() const { return {}; }
    virtual QStringList pendingDeliveries() const { return m_deferred; }
    Q_INVOKABLE virtual void previewRewind(const QString &itemId);
    Q_INVOKABLE virtual void rewind(const QString &itemId, bool conversation, bool files);
    Q_INVOKABLE void clearBtw();
    // {program, args, cwd, env ("KEY=VALUE" list)} to open this session interactively in a terminal.
    // Stop the agent first: the same session must not run in two places.
    Q_INVOKABLE virtual QVariantMap interactiveCommand() const;
    // A queued agent starts now instead of waiting for startAfter's turn to end.
    Q_INVOKABLE void startQueued() { startIfQueued(); }

    // ---- integration API --------------------------------------------------
    virtual void start() {}
    // App shutdown, after stop() asked every agent to end: wait (at most msecs) for the CLI process to
    // exit, without reacting to it any more; then terminate / kill what is left. Done for all agents
    // together, so quitting takes as long as the slowest agent instead of the sum of all.
    virtual bool waitForExit(int msecs) { Q_UNUSED(msecs); return true; }
    virtual void terminateProcess(bool force) { Q_UNUSED(force); }
    // The agent is about to be deleted after stop(): hand its CLI process to a reaper that finishes it off
    // in the background (the destructors would otherwise wait for it, freezing the app for up to 2 s).
    virtual void releaseProcess() {}
    // Load the saved transcript for resumeSessionId / transcriptPath into the view.
    virtual bool loadHistory() { return false; }
    // Parse a saved conversation on a worker thread (`parse` must not touch this agent), then insert it
    // before anything added meanwhile. False if a load is already under way.
    bool loadHistoryInBackground(std::function<QList<TranscriptItem>()> parse);
    // Bring back an agent from a previous app run: history visible, process not started.
    void restore();
    // Not started yet, waiting for agent afterId (AppController starts it). Side-channel messages are held.
    void enterQueue(const QString &afterId, const QString &statusText);
    // Live handover to another instance of the app (Handover.h): all runtime state, the transcript
    // included; the process's pipes are appended to *fds and referenced by index.
    virtual QJsonObject handoverState(QList<int> *fds);
    // Before any agent's handoverState(): handle the output already read from the process (its
    // effects may reach other agents, which must be captured after that).
    virtual void handleReadOutput() {}
    // The receiving side, instead of restore(): carries on exactly where the other instance was.
    virtual void adoptState(const QJsonObject &state, const QList<int> &fds);
    // Deliver a side-dialogue message from another agent / the user.
    // Implementations push it immediately (mid-turn injection or a new turn).
    virtual void deliver(const QString &text);
    // Hub entry point: delivers now, or holds the message while the user has the
    // agent stopped (returns false when held; flushed by resume()).
    bool pushMessage(const QString &text);
    bool userStopped() const { return m_userStopped; }
    // You interrupted the last turn and haven't sent it anything since (its end isn't a finished piece of work).
    bool turnInterrupted() const { return m_turnInterrupted; }
    void setHub(OrchestrationHub *hub) { m_hub = hub; }

    // Used by the demo/testing scaffolding and subclasses.
    void setStatus(const QString &status, const QString &statusText = {});
    void setError(const QString &error);
    void setSessionId(const QString &sid);
    void setSummary(const QString &s);
    void setTitle(const QString &t);
    void setSlashCommands(const QVariantList &cmds);
    void setContextWindow(qint64 n);
    void setModelValue(const QString &m);
    void setEffortValue(const QString &e);
    // The one place usage is counted: also appends it to the app's UsageLedger (when it carries cost or tokens).
    // cached = the part of `in` that came from the prompt cache, for engines that say.
    void addUsage(double costUsd, qint64 in, qint64 out, qint64 context, int turns = 0, qint64 cached = 0);
    // The input share of a turn's cost and the input tokens (fresh + cache) it was for.
    void addInputPricing(double inputUsd, qint64 inputTokens);
    void setPendingPermissions(int n);
    void setQueuedCount(int n);
    void setLimitBlocked(bool on);
    void touch();
    void bumpUnread();
    void setViewed(bool viewed);
    QString lastAssistantText() const;

signals:
    void boxChanged();
    void claudeAccountChanged();
    void roleChanged();
    void nameChanged();
    void modelChanged();
    void modelFallbackChanged();
    void effortChanged();
    void permissionModeChanged();
    void sessionIdChanged();
    void statusChanged();
    void summaryChanged();
    void titleChanged();
    void slashCommandsChanged();
    void btwChanged();
    void rewindPreview(const QString &itemId, const QVariantMap &info);
    void rewound(const QString &itemId, const QString &text, const QString &summary);
    void rewindFailed(const QString &itemId, const QString &error);
    void workerPolicyChanged();
    void worktreeChanged();
    void confirmSpawnsChanged();
    void maxWorkersChanged();
    void pendingSpawnsChanged();
    void pendingPermissionsChanged();
    void unreadCountChanged();
    void queuedCountChanged();
    void limitBlockedChanged();
    void usageChanged();
    void lastActivityChanged();

    // Integration-level signals.
    void turnFinished(const QString &finalText);          // a turn completed normally
    void userInterrupted();                               // you interrupted the turn (not stop(), not the stall watchdog)
    void permissionRequested(const QString &requestId);   // UI should surface a notification
    void exited(int code);

protected:
    // ---- basebox boxes (Boxes.h) ----
    // The agent's box is ready for it. False, after setError(), when it can't run: with basebox installed agents run
    // only in boxes, so a project without one (or a box that can't be prepared) stops it here.
    bool ensureBox();
    // Where Claude Code keeps this agent's sessions: its box's home on the host, or ours.
    QString claudeHome() const;
    // The agent's working directory as its CLI sees it: in its box, where the box shows the project folder.
    QString runCwd() const;
    struct Launch {
        QString program;
        QStringList arguments;
        QString workingDirectory;
        QProcessEnvironment environment;
    };
    // How to run one of the agent's CLI commands: on the host (`hostProgram` with our environment plus `env` and
    // `secretEnv`), or sealed in its box (`boxApp`'s software runs `boxProgram`; only `env` and `secretEnv` are set; the
    // network is its gateway). Every process an agent starts goes through here.
    Launch cliLaunch(const QString &hostProgram, const QString &boxApp, const QString &boxProgram, const QStringList &args,
                     const QMap<QString, QString> &env, const QMap<QString, QString> &secretEnv = {}) const;
    // Claude Code's environment on the host: its Claude account, or for ollama Ollama's API with its model in place of every Claude one.
    void applyClaudeCodeEnvironment(QProcessEnvironment &env) const;
    template<typename P>
    static void applyLaunch(P *p, const Launch &l)
    {
        p->setProgram(l.program);
        p->setArguments(l.arguments);
        p->setWorkingDirectory(l.workingDirectory);
        p->setProcessEnvironment(l.environment);
    }
    // A private file for the agent's CLI (MCP config with its hub token, a long prompt): in our runtime directory, or
    // for a boxed agent in its box's service directory. Returns the path as the CLI sees it ("" on failure).
    QString writeLaunchFile(const QString &prefix, const QString &name, const QByteArray &data) const;
    // A directory for the CLI (an expert's skills): itself, or a copy in the box's service directory ("" on failure).
    QString launchDirectory(const QString &dir, const QString &name) const;
    // The hub socket the agent's tools connect to (its box's own one for a boxed agent).
    QString hubSocketPath() const;
    // The bridge binary as the agent's CLI sees it.
    QString bridgeProgram() const;

    QString m_id;
    Options m_opts;
    OrchestrationHub *m_hub = nullptr;
    TranscriptModel *m_transcript = nullptr;

    QString m_sessionId;
    QString m_status = QStringLiteral("stopped");
    QString m_statusText;
    QString m_lastError;
    QString m_summary;
    QString m_title;
    bool m_autoNamed = false;
    QVariantList m_slashCommands;
    QVariantList m_btw;
    int m_btwSeq = 0;
    // Claude Code: the launch options that shape the cached prompt prefix (tools, system prompt, effort),
    // so a btw fork can repeat them and read the session's prompt cache instead of re-processing it.
    virtual QStringList btwPrefixArgs() const { return {}; }
    // The Claude account (ClaudeAccounts) its Claude Code runs on, "" = the one in use (cliLaunch: claude-code).
    virtual QString claudeAccount() const { return {}; }
    int m_pendingSpawns = 0;
    qint64 m_contextWindow = 0;
    int m_pendingPermissions = 0;
    int m_unread = 0;
    int m_queued = 0;
    bool m_limitBlocked = false;
    QString m_fallbackFrom, m_fallbackTo, m_fallbackReason;
    bool m_viewed = false;
    double m_costUsd = 0;
    qint64 m_inputTokens = 0;
    qint64 m_outputTokens = 0;
    qint64 m_contextTokens = 0;
    double m_pricedInputUsd = 0;
    qint64 m_pricedInputTokens = 0;
    qint64 m_compactDeclinedAt = 0;
    bool m_compactBeforeNext = false; // see requestCompactBeforeNext()
    int m_turnCount = 0;
    int m_unledgeredTurns = 0;    // turns counted by calls without tokens: they go to the ledger with the next entry
    QDateTime m_startedAt;
    QDateTime m_lastActivity;
    QDateTime m_modelAnsweredAt;

    bool m_userStopped = false;   // stopped by the user: hold side-channel messages
    bool m_turnInterrupted = false; // see turnInterrupted(); engines clear it in send() / deliver()
    bool m_historyLoading = false; // loadHistoryInBackground() running
    QStringList m_deferred;       // held while m_userStopped
    void releaseDeferred();       // call from resume()/send()
    // Engines call it in send() before handling `text`: runs the compaction requestCompactBeforeNext() asked for.
    void compactIfRequested(const QString &text);
    // Still queued (startAfter set): start() now (sends the task) and return true. Engines call it
    // first thing in send() (your message follows the task) and resume().
    bool startIfQueued();
    // /clear for engines whose CLI would just send it to the model (one process per run): forget the
    // session so the next run starts a new one, and say so in the transcript.
    void startNewSession();

    // ---- unattended robustness ----------------------------------------------
    // Stall watchdog: engines call noteOutput() for any output of the CLI and say whether a model turn
    // is running with nothing waiting on the user or on a timer (turnInFlight). A turn silent for too
    // long is interrupted. hasLiveWork(): a process or a timer that will move the agent on; "busy" with
    // neither is reset to idle.
    void noteOutput();
    virtual bool turnInFlight() const { return false; }
    virtual bool hasLiveWork() const { return true; }
    // From interrupt(), when an interrupt really goes out: emits userInterrupted() unless the watchdog sent it.
    void noteInterrupt();
    // The turn failed for a reason that passes by itself (API outage, overload, network, crash): carry on
    // after a backoff (30 s, doubling, then every 15 min, for up to 24 h, or maxAttempts) instead of ending
    // the turn. False when giving up — then end the turn as usual. continueAfterOutage() carries on.
    bool retryAfterOutage(const QString &error, int maxAttempts = -1);
    bool handUsageLimitToParent(const QString &detail);
    bool outageRetryPending() const;
    int outageAttempts() const { return m_outageAttempts; }
    // The wait was given up (your interrupt / message): stop the timer. A turn that succeeded: forget the outage.
    void cancelOutageRetry();
    void outageOver();
    virtual void continueAfterOutage() {}

private:
    void checkStall();
    void ensureOutageTimer();
    QTimer *m_watchdog = nullptr;
    qint64 m_lastOutputMs = 0;
    int m_idleBusyChecks = 0;     // watchdog ticks in a row "busy" with no live work
    bool m_watchdogInterrupt = false;
    QTimer *m_outageTimer = nullptr;
    int m_outageAttempts = 0;
    qint64 m_outageSince = 0;     // ms since epoch
};
