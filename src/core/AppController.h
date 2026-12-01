#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSettings>
#include <QJsonObject>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include "Agent.h"
#include "AgentListModel.h"
#include "Boxes.h"
#include "ClaudeAccounts.h"
#include "CommsModel.h"
#include "SessionScanner.h"
#include "Workspace.h"
#include "SpawnQueue.h"
#include "Backlogs.h"
#include "Goals.h"
#include "Approvals.h"
#include "UsageForecast.h"
#include "CmdUsage.h"
#include "CursorUsage.h"
#include "PowerManager.h"
#include "RemoteAccess.h"
#include "Handover.h"
#include "CodeIndex.h"
#include "UsageLedger.h"

class OrchestrationHub;
class QQmlEngine;
class QJSEngine;
class ClaudeProxy;

// QML singleton `App` — the front door to the integration layer.
class AppController : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(App)
    QML_SINGLETON

    Q_PROPERTY(AgentListModel *agents READ agents CONSTANT)
    Q_PROPERTY(CommsModel *comms READ comms CONSTANT)
    Q_PROPERTY(SessionScanner *scanner READ scanner CONSTANT)
    Q_PROPERTY(Workspace *workspace READ workspace CONSTANT)
    // Worker spawns waiting for the user's confirmation (see SpawnQueue).
    Q_PROPERTY(SpawnQueue *spawnQueue READ spawnQueue CONSTANT)
    Q_PROPERTY(Backlogs *backlogs READ backlogs CONSTANT)
    Q_PROPERTY(Goals *goals READ goals CONSTANT)
    Q_PROPERTY(Approvals *approvals READ approvals CONSTANT)
    // "Use it or lose it" forecast for the Claude 5h / weekly limits (see UsageForecast).
    Q_PROPERTY(UsageForecast *usageForecast READ usageForecast CONSTANT)
    // Command Code plan usage / credits (read from its /usage panel in a hidden terminal).
    Q_PROPERTY(CmdUsage *cmdUsage READ cmdUsage CONSTANT)
    Q_PROPERTY(CursorUsage *cursorUsage READ cursorUsage CONSTANT)
    // "Power off when finished"
    Q_PROPERTY(PowerManager *power READ power CONSTANT)
    // phones and tablets over the network (the server serves them while it is enabled)
    Q_PROPERTY(RemoteAccess *remoteAccess READ remoteAccess CONSTANT)
    // code index: the code tools agents get, file summaries by a cheap model, token savings (see CodeIndex)
    Q_PROPERTY(CodeIndex *codeIndex READ codeIndex CONSTANT)
    // basebox project boxes: where agents run when basebox is installed (see Boxes)
    Q_PROPERTY(Boxes *boxes READ boxes CONSTANT)
    // The Claude accounts agents use, and switching between them at a usage limit (see ClaudeAccounts)
    Q_PROPERTY(ClaudeAccounts *claudeAccounts READ claudeAccounts CONSTANT)
    // What today's spend is against the daily alert: {todayUsd, todayTokens, limitUsd (0 = no alert set), over (limit reached)}.
    Q_PROPERTY(QVariantMap dailySpend READ dailySpend NOTIFY dailySpendChanged)
    // Model tiers, best first: [{id: "god"|"great"|"medium"|"ok"|"bad", label, rank (0 = best)}]
    Q_PROPERTY(QVariantList tiers READ tiers CONSTANT)
    Q_PROPERTY(Agent *currentAgent READ currentAgent WRITE setCurrentAgent NOTIFY currentAgentChanged)

    Q_PROPERTY(bool claudeAvailable READ claudeAvailable NOTIFY enginesChanged)
    Q_PROPERTY(bool cmdAvailable READ cmdAvailable NOTIFY enginesChanged)
    Q_PROPERTY(QString claudeVersion READ claudeVersion NOTIFY enginesChanged)
    Q_PROPERTY(QString cmdVersion READ cmdVersion NOTIFY enginesChanged)
    Q_PROPERTY(bool cursorAvailable READ cursorAvailable NOTIFY enginesChanged)
    Q_PROPERTY(QString cursorVersion READ cursorVersion NOTIFY enginesChanged)
    Q_PROPERTY(bool codexAvailable READ codexAvailable NOTIFY enginesChanged)
    Q_PROPERTY(QString codexVersion READ codexVersion NOTIFY enginesChanged)
    Q_PROPERTY(bool opencodeAvailable READ opencodeAvailable NOTIFY enginesChanged)
    Q_PROPERTY(QString opencodeVersion READ opencodeVersion NOTIFY enginesChanged)
    Q_PROPERTY(bool ollamaAvailable READ ollamaAvailable NOTIFY enginesChanged)

    Q_PROPERTY(int busyCount READ busyCount NOTIFY countsChanged)
    Q_PROPERTY(int waitingCount READ waitingCount NOTIFY countsChanged)
    Q_PROPERTY(double totalCostUsd READ totalCostUsd NOTIFY countsChanged)
    Q_PROPERTY(QString defaultCwd READ defaultCwd WRITE setDefaultCwd NOTIFY defaultCwdChanged)
    Q_PROPERTY(QString hubSocket READ hubSocket CONSTANT)
    // Claude subscription rate-limit windows, from Claude Code's rate_limit_event:
    // {status, fiveHour (0..1), fiveHourResetsAt (QDateTime), sevenDay (0..1), sevenDayResetsAt, updatedAt,
    //  limitType ("five_hour" | "seven_day" | …), limitResetsAt, sessionLimited (the 5-hour limit is reached)}
    Q_PROPERTY(QVariantMap claudeUsage READ claudeUsage NOTIFY claudeUsageChanged)
    // Codex's /status: {plan, primary / secondary (0..100 used), primaryMins / secondaryMins (window length),
    //  primaryResetsAt / secondaryResetsAt (QDateTime), limited, updatedAt}; empty until a Codex agent reports it
    Q_PROPERTY(QVariantMap codexUsage READ codexUsage NOTIFY codexUsageChanged)
    // Claude Code's /low-priority, for every Claude agent: after the 5-hour limit, keep working at lower
    // priority (it uses the weekly limit; only some accounts have it) until that window resets.
    Q_PROPERTY(bool claudeLowPriority READ claudeLowPriority NOTIFY claudeLowPriorityChanged)
    Q_PROPERTY(QDateTime claudeLowPriorityUntil READ claudeLowPriorityUntil NOTIFY claudeLowPriorityChanged)
    // An Anthropic API key for Claude agents on this computer (saved in the config folder, never shown again). Whether
    // they use it or the logged-in Claude account is the setting "claude/auth" ("account" | "apikey"); the account stays signed in.
    Q_PROPERTY(bool hasClaudeApiKey READ hasClaudeApiKey NOTIFY claudeApiKeyChanged)
    // Agents restored from the last time the app ran (until resumed or dismissed):
    // {count, working, goals, backlogItems, names: [..], closedAt, dismissed}
    Q_PROPERTY(QVariantMap lastSession READ lastSession NOTIFY lastSessionChanged)
    // AI-generated agent titles on/off (setting "titles/enabled").
    Q_PROPERTY(bool aiTitles READ aiTitles WRITE setAiTitles NOTIFY aiTitlesChanged)
    // Moves on whenever setSetting changes a value: bindings that read setting() depend on it
    // (checked: (App.settingsRev, App.setting("x", true))), so they follow changes from other windows or the phone.
    Q_PROPERTY(int settingsRev READ settingsRev NOTIFY settingsChanged)

public:
    // Not default-constructible on purpose: QML must obtain the singleton through create(),
    // never construct a second instance.
    explicit AppController(QObject *parent);
    ~AppController() override;

    static AppController *instance();
    static AppController *create(QQmlEngine *, QJSEngine *);

    AgentListModel *agents() const { return m_agents; }
    CommsModel *comms() const { return m_comms; }
    SessionScanner *scanner() const { return m_scanner; }
    Workspace *workspace() const { return m_workspace; }
    SpawnQueue *spawnQueue() const { return m_spawnQueue; }
    Backlogs *backlogs() const { return m_backlogs; }
    Goals *goals() const { return m_goals; }
    Approvals *approvals() const { return m_approvals; }
    UsageForecast *usageForecast() const { return m_usageForecast; }
    CmdUsage *cmdUsage() const { return m_cmdUsage; }
    CursorUsage *cursorUsage() const { return m_cursorUsage; }
    PowerManager *power() const { return m_power; }
    RemoteAccess *remoteAccess() const { return m_remoteAccess; }
    CodeIndex *codeIndex() const { return m_codeIndex; }
    UsageLedger *usageLedger() const { return m_ledger; }
    Boxes *boxes() const { return m_boxes; }
    ClaudeAccounts *claudeAccounts() const { return m_claudeAccounts; }
    // The host's entrypoint proxy (no basebox): Claude Code's -p requests as the interactive cli.
    ClaudeProxy *claudeProxy() const { return m_claudeProxy; }
    // Claude agents working now (a turn under way), by the account they run on (ClaudeAccounts::pickForWorker).
    QHash<QString, int> claudeAccountsWorking() const;
    void saveNow(); // roster (incl. who is working) + comms, right away
    QVariantList tiers() const;
    Agent *currentAgent() const { return m_current; }
    void setCurrentAgent(Agent *a);

    bool claudeAvailable() const { return !m_claudePath.isEmpty(); }
    bool cmdAvailable() const { return !m_cmdPath.isEmpty(); }
    QString claudeVersion() const { return m_claudeVersion; }
    QString cmdVersion() const { return m_cmdVersion; }
    QString claudePath() const { return m_claudePath; }
    QString cmdPath() const { return m_cmdPath; }
    bool cursorAvailable() const { return !m_cursorPath.isEmpty(); }
    QString cursorVersion() const { return m_cursorVersion.section(QLatin1Char('-'), 0, 0); } // 2026.10.01-e373342: drop the build hash
    QString cursorPath() const { return m_cursorPath; }
    bool codexAvailable() const { return !m_codexPath.isEmpty(); }
    QString codexVersion() const { return m_codexVersion; }
    QString codexPath() const { return m_codexPath; }
    bool opencodeAvailable() const { return !m_opencodePath.isEmpty(); }
    QString opencodeVersion() const { return m_opencodeVersion; }
    QString opencodePath() const { return m_opencodePath; }
    // Free OpenCode models (opencode/<model>-free, big-pickle, contributor-free): they cost nothing to run.
    Q_INVOKABLE bool isFreeModel(const QString &engine, const QString &model) const;
    // Ollama: Claude Code on a local Ollama model (EngineCatalog::ollamaEnvironment). Needs Claude Code, and Ollama
    // installed or a model pulled.
    bool ollamaAvailable() const { return claudeAvailable() && (m_ollamaInstalled || !m_ollamaModels.isEmpty()); }
    // Whether the CLI for engine ("claude" | "cmd" | "cursor" | "codex" | "opencode" | "ollama") is installed.
    Q_INVOKABLE bool engineAvailable(const QString &engine) const;
    QString bridgePath() const;
    QString hubSocket() const;
    OrchestrationHub *hub() const { return m_hub; }

    int busyCount() const;
    int waitingCount() const;
    double totalCostUsd() const;
    QString defaultCwd() const { return m_defaultCwd; }
    void setDefaultCwd(const QString &cwd);
    QVariantMap claudeUsage() const { return m_claudeUsage; }
    // `account`: the Claude account (ClaudeAccounts) the report is about, "" = the one in use.
    void updateClaudeUsage(const QJsonObject &rateLimitInfo, const QString &account = {});
    QVariantMap codexUsage() const { return m_codexUsage; }
    void updateCodexUsage(const QJsonObject &rateLimits);
    bool claudeSessionLimited() const;
    bool claudeLowPriority() const { return m_claudeLowPriorityUntil.isValid(); }
    QDateTime claudeLowPriorityUntil() const { return m_claudeLowPriorityUntil; }
    // On: Claude agents relaunch with the low-priority request header (once idle) and the ones the limit
    // stopped carry on. Off (also by itself when the 5-hour window resets): back to normal priority.
    // Turned on by itself when the 5-hour limit is reached (setting claude/autoLowPriority, default on).
    Q_INVOKABLE void setClaudeLowPriority(bool on);
    bool claudeAutoLowPriority() const;
    bool aiTitles() const;
    void setAiTitles(bool on);
    // Favourite models per engine (setting "favouriteModels/<engine>"), for menus and pickers.
    // Resume every agent restored from the last run, each in its own saved session (claude --resume /
    // cmd --resume: nothing is re-sent or summarised). Agents that were working when the app closed
    // get one short "continue" message; goals and backlog items carry on where they were.
    Q_INVOKABLE void resumeAll();
    // Live handover (Handover.h), old instance: answer blocking calls, save, and describe everything
    // that runs (agent processes' and hub connections' fds appended to *fds).
    QJsonObject buildHandover(QList<int> *fds);
    Q_INVOKABLE void dismissLastSession();
    QVariantMap lastSession() const;
    bool isShuttingDown() const { return m_shuttingDown; }
    bool persists() const { return m_persist; } // false in --demo: nothing is written to the user's data
    static QString restartContinueNote();
    Q_INVOKABLE QStringList favouriteModels(const QString &engine) const;
    Q_INVOKABLE void setFavouriteModels(const QString &engine, const QStringList &models);
    // Model tiers (settings "modelTiers/<engine>"). tier: god | great | medium | ok | bad | "" (unrated).
    Q_INVOKABLE QString modelTier(const QString &engine, const QString &model) const;
    Q_INVOKABLE void setModelTier(const QString &engine, const QString &model, const QString &tier);
    // Rated models of an engine (favourites + every model with a tier), best tier first: [{engine, model, tier, rank}]
    Q_INVOKABLE QVariantList tieredModels(const QString &engine) const;
    // Models an orchestrator may hand out (its workerPolicy, else favourites), best tier first:
    // [{engine, model, tier, rank, efforts, allowed}]. With `includeOutsideWhitelist` the menu also
    // carries every other known model (allowed=false), so the user can override the whitelist while
    // confirming a spawn; the orchestrator's own list (the system prompt) stays policy-only.
    Q_INVOKABLE QVariantList workerModelMenu(Agent *orchestrator, bool includeOutsideWhitelist = false) const;
    // Regenerate an agent's AI title now.
    Q_INVOKABLE void refreshTitle(const QString &agentId);

    // ---- QML API ------------------------------------------------------------
    // opts keys: engine ("claude"|"cmd"|"cursor"|"codex"|"opencode"|"ollama"), role ("orchestrator"|"worker"|"standalone"|"workflow-builder"),
    //            name, cwd, model, effort, permissionMode, prompt (initial task), parentId,
    //            workflowId (team workflow to follow), isolation ("worktree" = own git worktree + branch),
    //            workerPolicy (orchestrators: {engine: [allowed models]}; see Agent::workerPolicy),
    //            expertId (run as an expert preset: its preprompt, skills and isolation, on whichever engine/model is chosen),
    //            capabilities ({mcp: [ids], skills: [ids]}: which installed MCP servers / skills it is given, see Capabilities.h;
    //            a missing category follows the expert, then the project's defaults, then the app default),
    //            confirmSpawns (orchestrators: hold every worker spawn for user confirmation; default setting "orchestrator/confirmSpawns"),
    //            startAfter (agent id: queue it — it starts, fresh session with the prompt, when that agent's turn ends;
    //            behind whatever is already queued after that agent. Queued agents don't become current.)
    Q_INVOKABLE Agent *createAgent(const QVariantMap &opts);
    Q_INVOKABLE Agent *agentById(const QString &id) const;
    // Stops the agent (and, for orchestrators, optionally its workers) and removes it from the list.
    Q_INVOKABLE void removeAgent(const QString &id, bool withChildren = true);
    // Human → agent side-channel message (shows in the comms feed; pushed immediately).
    Q_INVOKABLE void sendDirect(const QString &toAgentId, const QString &text);
    // Answer an open question from an agent (kind == "question") on behalf of the user.
    Q_INVOKABLE void answerQuestion(const QString &msgId, const QString &text);

    // ---- spend (UsageLedger) --------------------------------------------------
    // Called by Agent::addUsage, the only writer: appends the entry (role, project, engine and model are the agent's)
    // and checks the daily alert.
    void recordUsage(Agent *a, double costUsd, qint64 in, qint64 out, qint64 cached, int turns);
    // Spend over a range ("today" | "7d" | "30d" | "all") of one project ("" = all): UsageLedger::summary's map.
    Q_INVOKABLE QVariantMap usageSummary(const QString &range, const QString &projectPath = {}) const;
    // Spend of these agents, removed ones included: {costUsd, inTokens, outTokens, cachedTokens, turns, entries, tokensOnly}
    Q_INVOKABLE QVariantMap spendForAgents(const QStringList &agentIds) const;
    // The same for a goal (its agent and its workers) and for a backlog (the agents of its items).
    Q_INVOKABLE QVariantMap goalSpend(const QString &goalId) const;
    Q_INVOKABLE QVariantMap backlogSpend(const QString &backlogId) const;
    QVariantMap dailySpend() const;
    // One toast + desktop notification per day once today's spend reaches setting "budget/dailyAlertUsd" (0 = off).
    void checkSpendAlert(const QDate &today);

    // Search every agent's conversation for `query` (case-insensitive), in one call: {groups: [{agentId, name, role, engine,
    // engineLabel, project, hits: [TranscriptModel::searchHits rows]}], count, capped}. projectPath limits it to that
    // project's agents ("" = all); at most `limit` hits in total, `capped` says there were more.
    Q_INVOKABLE QVariantMap searchChats(const QString &query, const QString &projectPath = {}, int limit = 200) const;

    Q_INVOKABLE QStringList recentDirectories() const;
    Q_INVOKABLE QStringList modelsFor(const QString &engine) const;
    Q_INVOKABLE QStringList permissionModesFor(const QString &engine) const;
    // Claude Code's "auto" mode needs a supporting model (not Haiku / pre-4.6).
    Q_INVOKABLE bool supportsAutoMode(const QString &engine, const QString &model) const;
    // Reasoning effort levels a model supports (lowest first; empty = no effort setting) and its default.
    Q_INVOKABLE QStringList effortLevels(const QString &engine, const QString &model) const;
    Q_INVOKABLE QString defaultEffort(const QString &engine, const QString &model) const;
    Q_INVOKABLE QString defaultPermissionMode(const QString &engine, const QString &role) const;
    // MCP servers and skills an agent working in `cwd` could be given (see Capabilities::catalog), and the app-wide
    // default selection ({mcp: [...], skills: [...]}; a missing category = none). Experts, project defaults and
    // the new-agent dialog hold selections of the same shape; this one applies where none of them chooses.
    Q_INVOKABLE QVariantMap capabilityCatalog(const QString &cwd) const;
    Q_INVOKABLE QVariantMap defaultCapabilities() const;
    Q_INVOKABLE void setDefaultCapabilities(const QVariantMap &caps);
    // What an agent actually gets: its own choice, else its expert's, its project's, the app default (Capabilities::resolve).
    QVariantMap resolveCapabilities(const Agent::Options &o) const;
    bool hasClaudeApiKey() const { return !savedClaudeApiKey().isEmpty(); }
    QByteArray savedClaudeApiKey() const;
    // The key host Claude agents start with, or empty when they use the account (or no key is known: the setting asks for
    // "apikey" and neither a saved key nor ANTHROPIC_API_KEY exists).
    QByteArray claudeApiKeyForAgents() const;
    // Returns an error message, or empty on success; an empty key removes the saved one.
    Q_INVOKABLE QString setClaudeApiKey(const QString &key);
    Q_INVOKABLE QVariant setting(const QString &key, const QVariant &def = {}) const;
    Q_INVOKABLE void setSetting(const QString &key, const QVariant &value);
    Q_INVOKABLE void removeSetting(const QString &key);
    int settingsRev() const { return m_settingsRev; }
    Q_INVOKABLE void copyToClipboard(const QString &text) const;
    Q_INVOKABLE QString homePath() const;
    // Stores a pasted / picked file's bytes in the app's attachments folder (old ones are cleaned up) and
    // returns its path on this computer, for Agent::sendWithAttachments. "" if it couldn't be saved.
    Q_INVOKABLE QString saveAttachment(const QString &name, const QByteArray &data);
    // Writes text to the path (or file:// URL) the user picked — an export, a save-as. Returns the
    // path, or "" if it couldn't be written.
    Q_INVOKABLE QString saveTextFile(const QString &pathOrUrl, const QString &text);
    // Every agent's conversation into the folder (path or file:// URL), e.g. as a dataset for AI training:
    // chats.jsonl, one chat per line ({id, name, title, engine, model, role, parentId, project, cwd, sessionId,
    // startedAt, messages: TranscriptModel::toTrainingJson}), and markdown/<id>-<name>.md to read them.
    // Returns how many chats were written, -1 if the folder couldn't be.
    Q_INVOKABLE int exportAllChats(const QString &folderPathOrUrl);
    Q_INVOKABLE QString shortenPath(const QString &path) const; // /home/me/x -> ~/x
    Q_INVOKABLE bool directoryExists(const QString &path) const;
    Q_INVOKABLE bool fileExists(const QString &path) const;
    // Clean environment ("KEY=VALUE" list) for terminals the app opens.
    Q_INVOKABLE QStringList terminalEnvironment() const;

    // The help agent ("Ask Orchestrator"): returns the running one or starts it. Knows every app feature and can
    // build workflows, experts, backlogs, products, project context, tiers… for the user. Made current.
    Q_INVOKABLE Agent *openHelper(const QString &engine = {}, const QString &model = {});
    // Read-only agent that scans a project and reports ranked improvement opportunities.
    Q_INVOKABLE Agent *startImprovementSearch(const QString &projectPath, const QString &engine, const QString &model);

    // Populate the app with sample agents/transcripts (for UI work & screenshots).
    Q_INVOKABLE void loadDemoData();

    // ---- integration API ----------------------------------------------------
    Agent *spawn(const Agent::Options &opts, bool start = true);
    // The basebox box an agent being created runs in (Options::box): its parent's, else its project's.
    void placeAgent(Agent::Options &o) const;
    // The user created (or chose) a box for a project: its agents that have none and aren't running go in it.
    Q_INVOKABLE int placeAgentsInBox(const QString &projectPath);
    QString nextAgentId(const QString &engine);
    void rememberDirectory(const QString &dir);

signals:
    void currentAgentChanged();
    void enginesChanged();
    void countsChanged();
    void defaultCwdChanged();
    void claudeUsageChanged();
    void codexUsageChanged();
    void claudeLowPriorityChanged();
    void claudeApiKeyChanged();
    void lastSessionChanged();
    // A system notification was clicked: bring the window to the front and show this agent.
    void focusAgentRequested(const QString &agentId);
    void favouriteModelsChanged();
    void modelTiersChanged();
    void aiTitlesChanged();
    void settingsChanged();
    void dailySpendChanged();
    // Toast/notification for the UI. level: info | success | warning | error | attention
    void notify(const QString &title, const QString &body, const QString &agentId, const QString &level);

public:
    // Persist the agent roster so it survives app restarts (sessions resume on demand).
    void scheduleSave();
    void saveComms();
    void saveState();
    void restoreState();
    QVariantMap rosterEntry(const Agent *a) const;
    static Agent::Options optionsFromEntry(const QVariantMap &entry);
    // The entry's record that Claude Code had moved the agent off its model (Agent::modelFallbackFrom).
    static void restoreModelFallback(Agent *a, const QVariantMap &entry);
    void restoreComms();
    // New instance: carry on with the agents, processes and connections of the one it replaced.
    void adoptHandover(const Handover::Incoming &in);

private:
    void detectEngines();
    void wireAgent(Agent *a);
    Agent *makeAgent(const QString &id, const Agent::Options &o);
    void startOrQueue(Agent *a);
    void armQueue(Agent *a, const QString &afterId);
    void carryOverLastSession(Agent *a, const QVariantMap &e, bool mayNudge);
    // A last-run session worth offering in "welcome back": it had work in flight, or a message
    // waiting. A backlog agent that finished its item is out of the sidebar (Store.projects hidden) —
    // don't prompt to resume it either; its backlog starts it again when there is work.
    bool resumableOnRestart(const Agent *a, const QVariantMap &entry) const;
    // Drop the composer drafts ("drafts/<id>") and sent-message history ("history/<id>") of agents that
    // are gone: removed, or not in the roster this instance restored.
    void pruneComposerState();
    // Close pending questions that involve an agent this roster doesn't hold (removed in an earlier run).
    void closeOrphanedQuestions();

    AgentListModel *m_agents;
    CommsModel *m_comms;
    SessionScanner *m_scanner;
    Workspace *m_workspace = nullptr;
    class DesktopNotifier *m_notifier = nullptr;
    SpawnQueue *m_spawnQueue = nullptr;
    Backlogs *m_backlogs = nullptr;
    Goals *m_goals = nullptr;
    Approvals *m_approvals = nullptr;
    UsageForecast *m_usageForecast = nullptr;
    CmdUsage *m_cmdUsage = nullptr;
    CursorUsage *m_cursorUsage = nullptr;
    PowerManager *m_power = nullptr;
    RemoteAccess *m_remoteAccess = nullptr;
    CodeIndex *m_codeIndex = nullptr;
    Boxes *m_boxes = nullptr;
    ClaudeAccounts *m_claudeAccounts = nullptr;
    ClaudeProxy *m_claudeProxy = nullptr;
    UsageLedger *m_ledger = nullptr;
    OrchestrationHub *m_hub;
    QPointer<Agent> m_current;
    QSettings m_settings;

    QString m_claudePath, m_cmdPath, m_claudeVersion, m_cmdVersion;
    QString m_cursorPath, m_cursorVersion;
    QString m_codexPath, m_codexVersion;
    QString m_opencodePath, m_opencodeVersion;
    QStringList m_cmdModels;    // from `cmd --list-models`
    QStringList m_cursorModels; // from `agent models` (the account's models)
    bool m_ollamaInstalled = false;
    QStringList m_ollamaModels; // pulled into the local Ollama when the app started
    QStringList m_codexModels;  // from `codex debug models` when it prints any
    QStringList m_opencodeModels; // from `opencode models`
    QString m_defaultCwd;
    QHash<QString, int> m_nameCounters;
    int m_idSeq = 0;
    int m_settingsRev = 0;
    void requestTitle(Agent *a);
    void pumpTitles();
    QVariantMap m_claudeUsage;
    QVariantMap m_codexUsage;
    QDateTime m_claudeLowPriorityUntil;
    QDateTime m_sessionLimitNotified;  // resetsAt of the 5-hour limit we last told the user about
    // When the 5-hour window resets (a minute late, as Claude Code does): lower priority ends and the Claude
    // agents the limit stopped carry on (claudeLimitReset).
    QDateTime m_claudeLimitResetAt;
    class QTimer *m_limitResetTimer = nullptr;
    void armClaudeLimitReset(const QDateTime &resetsAt);
    void claudeLimitReset();
    void claudeAccountSwitched(const QString &from, const QString &to, const QString &why);
    void applyClaudeLowPriority(const QDateTime &until, const QString &why);
    QStringList m_titleQueue;          // agent ids
    QHash<QString, qint64> m_titleAt;  // agent id -> last request ms
    int m_titleRunning = 0;
    bool m_persist = true;
    bool m_restoring = false;
    bool m_shuttingDown = false;
    QVariantList m_lastSession;        // [{id, working, pendingUser, pendingDeliveries}] from the last run
    QDateTime m_lastClosedAt;
    bool m_lastSessionDismissed = false;
    void onAboutToQuit();
    class QTimer *m_saveTimer = nullptr;
    class QTimer *m_commsSaveTimer = nullptr;
};
