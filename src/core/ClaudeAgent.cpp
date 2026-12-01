#include "ClaudeAgent.h"
#include "BoxFs.h"
#include "Boxes.h"
#include "ClaudeAccounts.h"
#include "AgentUtil.h"
#include "Capabilities.h"
#include "ModelCaps.h"
#include "AppController.h"
#include "OrchestrationHub.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QPointer>
#include <QProcessEnvironment>
#include <QTimer>
#include <QUuid>

#include <type_traits>
#include <utility>

using namespace AgentUtil;

ClaudeAgent::ClaudeAgent(const QString &id, const Options &opts, QObject *parent)
    : Agent(id, opts, parent)
{
    if (!m_opts.resumeSessionId.isEmpty() && !m_opts.forkSession)
        m_sessionId = m_opts.resumeSessionId;
    m_launchedAccount = m_opts.claudeAccount;
}

ClaudeAgent::~ClaudeAgent()
{
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        // Graceful first: closing stdin lets Claude Code save and stop its background shells.
        m_proc->disconnect(this);
        m_proc->closeWriteChannel();
        if (!m_proc->waitForFinished(1500)) {
            m_proc->terminate();
            if (!m_proc->waitForFinished(700))
                m_proc->kill();
        }
    }
}

bool ClaudeAgent::waitForExit(int msecs)
{
    if (!m_proc || m_proc->state() == QProcess::NotRunning)
        return true;
    m_proc->disconnect(this);
    return m_proc->waitForFinished(msecs);
}

void ClaudeAgent::releaseProcess()
{
    AgentProcess::reapAsync(m_proc);
    m_proc = nullptr;
}

void ClaudeAgent::terminateProcess(bool force)
{
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->disconnect(this);
        force ? m_proc->kill() : m_proc->terminate();
    }
}

bool ClaudeAgent::loadHistory()
{
    // Load an existing transcript (grab / resume / restore) so the history is visible.
    QString path = m_opts.transcriptPath;
    if (path.isEmpty() && !m_opts.resumeSessionId.isEmpty())
        path = findClaudeTranscript(m_opts.resumeSessionId, claudeHome());
    if (path.isEmpty() || m_transcript->count() > 0)
        return false;
    // Transcripts can be large: parse them off the GUI thread.
    const QString cwd = m_opts.cwd;
    return loadHistoryInBackground([path, cwd] { return loadClaudeTranscript(path, cwd); });
}

void ClaudeAgent::start()
{
    if (loadHistory()) {
        TranscriptItem sys;
        sys.kind = QStringLiteral("system");
        sys.text = m_opts.forkSession ? QStringLiteral("Forked from session %1").arg(m_opts.resumeSessionId)
                                      : QStringLiteral("Resumed session %1").arg(m_opts.resumeSessionId);
        m_transcript->append(sys);
    }
    launch();
    if (!m_opts.task.isEmpty() && m_opts.role != QLatin1String("worker"))
        send(m_opts.task);
}

void ClaudeAgent::launch()
{
    if (m_proc && m_proc->state() != QProcess::NotRunning)
        return;
    auto *app = AppController::instance();
    if (!ensureBox())
        return;
    const bool boxed = !m_opts.box.isEmpty(); // sealed in its basebox box (Boxes.h): the box's own Claude Code
    if (!boxed && !app->claudeAvailable()) {
        setError(QStringLiteral("Claude Code (`claude`) was not found on PATH"));
        return;
    }

    QStringList args = {
        QStringLiteral("-p"),
        QStringLiteral("--input-format"), QStringLiteral("stream-json"),
        QStringLiteral("--output-format"), QStringLiteral("stream-json"),
        QStringLiteral("--verbose"),
        QStringLiteral("--include-partial-messages"),
        QStringLiteral("--replay-user-messages"),
        QStringLiteral("--permission-prompt-tool"), QStringLiteral("stdio"),
    };
    if (!m_opts.permissionMode.isEmpty())
        args << QStringLiteral("--permission-mode") << m_opts.permissionMode;
    m_requestedMode = m_opts.permissionMode;
    // Claude Code only switches to bypass live in a process launched in bypass.
    m_bypassReady = m_opts.permissionMode == QLatin1String("bypassPermissions");
    if (!m_opts.model.isEmpty())
        args << QStringLiteral("--model") << m_opts.model;
    if (!m_opts.effort.isEmpty())
        args << QStringLiteral("--effort") << m_opts.effort;
    if (!m_opts.name.isEmpty())
        args << QStringLiteral("--name") << m_opts.name;

    OrchestrationHub *hub = app->hub();
    const QString resumeId = !m_sessionId.isEmpty() ? m_sessionId : m_opts.resumeSessionId;
    if (m_freshNext) {
        // Rewound to before the first message: a brand-new session.
        m_freshNext = false;
        m_resumeAt.clear();
        if (hub)
            hub->resetSessionPrefix(this); // a new conversation gets the current prompt and tools
        m_sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        args << QStringLiteral("--session-id") << m_sessionId;
        emit sessionIdChanged();
    } else if (!m_resumeAt.isEmpty() && !resumeId.isEmpty()) {
        // Rewind: continue a fork of the session that ends at the given entry (the original is kept).
        args << QStringLiteral("--resume") << resumeId << QStringLiteral("--resume-session-at") << m_resumeAt << QStringLiteral("--fork-session");
        m_resumeAt.clear();
    } else if (!m_sessionId.isEmpty() && findClaudeTranscript(m_sessionId, claudeHome()).isEmpty()) {
        // Our own session that never got a message: nothing to resume yet, keep the same id.
        args << QStringLiteral("--session-id") << m_sessionId;
    } else if (!resumeId.isEmpty()) {
        args << QStringLiteral("--resume") << resumeId;
        if (m_opts.forkSession && m_sessionId.isEmpty())
            args << QStringLiteral("--fork-session");
    } else {
        if (hub)
            hub->resetSessionPrefix(this);
        // Pin the session id up front so we always know where the transcript lives.
        m_sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        args << QStringLiteral("--session-id") << m_sessionId;
        emit sessionIdChanged();
    }

    // Helpers are spawned through the orchestrator (visible, steerable); Claude Code's own subagents are off ("Task" is the older name of "Agent").
    args << QStringLiteral("--disallowedTools") << QStringLiteral("Agent") << QStringLiteral("Task");
    m_btwPrefix.clear();
    if (!m_opts.allowedTools.isEmpty())
        args << QStringLiteral("--allowedTools") << m_opts.allowedTools;
    const QString expertDir = hub ? hub->sessionExpertDir(this)
                              : app->workspace()->expertHasSkills(m_opts.expertId) ? app->workspace()->expertDir(m_opts.expertId) : QString();
    const QString pluginDir = launchDirectory(expertDir, QStringLiteral("plugin")); // a box sees a copy in its service directory
    if (!pluginDir.isEmpty()) {
        const QStringList plugin{QStringLiteral("--plugin-dir"), pluginDir}; // expert skills, this session only (as they were when it started)
        args << plugin;
        m_btwPrefix << plugin;
    }
    // Which of the user's MCP servers and skills this conversation gets (the choice it started with; none unless something chose; a category missing = all of it).
    const QVariantMap caps = hub ? hub->sessionCapabilities(this) : app->resolveCapabilities(m_opts);
    const QString project = app->workspace()->projectFor(m_opts.cwd);
    const QString projectRoot = project.isEmpty() ? m_opts.cwd : project;
    const bool teamTools = hub && !hub->socketPath().isEmpty();
    const bool onlySomeMcp = Capabilities::restricts(caps, QStringLiteral("mcp"));
    // Every agent gets the hub's MCP server; the tool set depends on its role (may be empty).
    if (teamTools || onlySomeMcp) {
        QJsonObject servers;
        // The user's own MCP servers are the host's (their settings may hold secrets): never handed to a box.
        if (onlySomeMcp && !boxed)
            servers = Capabilities::mcpServerConfigs(Capabilities::ids(caps, QStringLiteral("mcp")), m_opts.cwd, projectRoot);
        if (teamTools) {
            QJsonObject env{{QStringLiteral("ORCH_SOCKET"), hubSocketPath()},
                            {QStringLiteral("ORCH_AGENT_ID"), m_id},
                            {QStringLiteral("ORCH_TOKEN"), hub->tokenFor(m_id)}};
            servers.insert(QStringLiteral("orchestrator"),
                           QJsonObject{{QStringLiteral("type"), QStringLiteral("stdio")},
                                       {QStringLiteral("command"), bridgeProgram()},
                                       {QStringLiteral("args"), QJsonArray{QStringLiteral("mcp")}},
                                       {QStringLiteral("env"), env}});
        }
        QJsonObject cfg{{QStringLiteral("mcpServers"), servers}};
        // The config holds the agent's hub token: pass it as a private file, not on the command line
        // (any process of the user can read another's argv).
        const QByteArray json = QJsonDocument(cfg).toJson(QJsonDocument::Compact);
        const QString cfgFile = writeLaunchFile(QStringLiteral("mcp"), m_id + QStringLiteral(".json"), json);
        QStringList mcp{QStringLiteral("--mcp-config"), cfgFile.isEmpty() ? QString::fromUtf8(json) : cfgFile};
        if (onlySomeMcp || boxed) // a box: its own servers apply through its settings, not the host's chosen ones
            mcp << QStringLiteral("--strict-mcp-config"); // nothing but the chosen servers (not the user's other ones, nor claude.ai's)
        args << mcp;
        if (teamTools)
            args << QStringLiteral("--allowedTools") << QStringLiteral("mcp__orchestrator");
        m_btwPrefix << mcp;
    }
    if (!boxed && Capabilities::restricts(caps, QStringLiteral("skills"))) { // a box has its own skills, not the host's
        // Claude Code can't be told "only these skills", so switch off every skill we know of that isn't chosen
        // (and Claude Code's own ones, unless chosen).
        const QStringList chosen = Capabilities::ids(caps, QStringLiteral("skills"));
        QJsonObject overrides;
        for (const QVariant &s : app->capabilityCatalog(m_opts.cwd).value(QStringLiteral("skills")).toList()) {
            const QString id = s.toMap().value(QStringLiteral("id")).toString();
            if (id != QLatin1String(Capabilities::kBuiltinSkills) && !chosen.contains(id))
                overrides.insert(id, QStringLiteral("off"));
        }
        QJsonObject settings{{QStringLiteral("skillOverrides"), overrides}};
        if (!chosen.contains(QLatin1String(Capabilities::kBuiltinSkills)))
            settings.insert(QStringLiteral("disableBundledSkills"), true);
        const QStringList skills{QStringLiteral("--settings"), QString::fromUtf8(QJsonDocument(settings).toJson(QJsonDocument::Compact))};
        args << skills;
        m_btwPrefix << skills;
    }
    if (hub) {
        // Project context, workflow and expert prompts can get long; one argument may not exceed 128 KB.
        // The one this conversation started with: a changed prompt would void its whole prompt cache.
        const QString prompt = hub->sessionSystemPrompt(this);
        const QString promptFile = prompt.isEmpty() ? QString() : writeLaunchFile(QStringLiteral("prompt"), m_id + QStringLiteral(".md"), prompt.toUtf8());
        QStringList sys;
        if (!promptFile.isEmpty())
            sys << QStringLiteral("--append-system-prompt-file") << promptFile;
        else if (!prompt.isEmpty())
            sys << QStringLiteral("--append-system-prompt") << prompt;
        args << sys;
        m_btwPrefix << sys;
    }

    m_proc = new AgentProcess(this);
    QMap<QString, QString> env, secret;
    env.insert(QStringLiteral("MCP_TOOL_TIMEOUT"), QStringLiteral("86400000"));
    // Lets us restore files to an earlier message (rewind_files control request).
    env.insert(QStringLiteral("CLAUDE_CODE_ENABLE_SDK_FILE_CHECKPOINTING"), QStringLiteral("true"));
    env.insert(QStringLiteral("ORCH_AGENT_ID"), m_id);
    if (hub) {
        env.insert(QStringLiteral("ORCH_SOCKET"), hubSocketPath());
        secret.insert(QStringLiteral("ORCH_TOKEN"), hub->tokenFor(m_id));
    }
    env.insert(QStringLiteral("ORCH_SCREENSHOT_DIR"), boxed ? QDir::homePath() + QStringLiteral("/.cache/orchestrator/screenshots")
                                                            : app->workspace()->screenshotDir(m_opts.cwd));
    // Conversations the user talks to are not compacted behind their back: the composer asks first (Agent::compactAdvised).
    // Orchestrators and goals keep Claude Code's own automatic compaction as a backstop to the app's.
    if (askBeforeCompacting())
        env.insert(QStringLiteral("DISABLE_AUTO_COMPACT"), QStringLiteral("1"));
    // Lower priority after the 5-hour limit: the header Claude Code's /low-priority adds to its requests
    // (the command itself isn't available to -p sessions). The server decides who it applies to.
    m_launchedLowPriority = app->claudeLowPriority() && m_opts.engine == QLatin1String("claude"); // not Ollama's
    if (const QString account = accountForLaunch(); account != std::exchange(m_launchedAccount, account)) // cliLaunch gives it this account (a box: its gateway)
        emit claudeAccountChanged();
    if (m_launchedLowPriority)
        env.insert(QStringLiteral("ANTHROPIC_CUSTOM_HEADERS"),
                   AgentUtil::withCustomHeader(boxed ? QString() : agentEnvironment().value(QStringLiteral("ANTHROPIC_CUSTOM_HEADERS")),
                                               QStringLiteral("anthropic-usage-limit: slow")));
    applyLaunch(m_proc, cliLaunch(app->claudePath(), QStringLiteral("claude-code"), QStringLiteral("claude"), args, env, secret));

    connectProcess();

    m_stderrTail.clear();
    m_buf.clear();
    m_stopping = false;
    setStatus(QStringLiteral("starting"), QStringLiteral("Starting Claude Code…"));
    m_proc->start();
    // Ask for the session's capabilities (slash commands, …).
    writeJson({{QStringLiteral("type"), QStringLiteral("control_request")},
               {QStringLiteral("request_id"), QStringLiteral("orch-init")},
               {QStringLiteral("request"), QJsonObject{{QStringLiteral("subtype"), QStringLiteral("initialize")}}}});
    if (!m_contextWindowReported)
        setContextWindow(ModelCaps::claudeContextWindowGuess(m_opts.model));
}

QStringList ClaudeAgent::btwPrefixArgs() const
{
    QStringList args = m_btwPrefix;
    if (!m_opts.effort.isEmpty())
        args << QStringLiteral("--effort") << m_opts.effort;
    return args;
}

QString ClaudeAgent::accountForLaunch() const
{
    AppController *app = AppController::instance();
    const ClaudeAccounts *accounts = app->claudeAccounts();
    if (m_opts.engine == QLatin1String("ollama"))
        return {}; // runs on Ollama, not a Claude account
    if (accounts->contains(m_opts.claudeAccountPin))
        return m_opts.claudeAccountPin; // the user's choice, limited or not
    if (accounts->contains(m_launchedAccount) && !accounts->isLimited(m_launchedAccount))
        return m_launchedAccount;
    if (role() == QLatin1String("worker") || role() == QLatin1String("goal-worker"))
        return accounts->pickForWorker(app->claudeAccountsWorking());
    return accounts->active();
}

void ClaudeAgent::setClaudeAccountPin(const QString &idIn)
{
    const QString id = AppController::instance()->claudeAccounts()->contains(idIn) ? idIn : QString();
    if (id == m_opts.claudeAccountPin)
        return;
    m_opts.claudeAccountPin = id;
    emit claudeAccountChanged();
    if (!m_proc || accountForLaunch() == m_launchedAccount)
        return;
    restartProcess(); // now, or once the turn is over
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("Moving to Claude account %1 — its first turn there reads the conversation again (no prompt cache on that account)")
                 .arg(AppController::instance()->claudeAccounts()->nameOf(accountForLaunch()));
    m_transcript->append(s);
}

void ClaudeAgent::connectProcess()
{
    connect(m_proc, &AgentProcess::readyReadStandardOutput, this, &ClaudeAgent::onStdout);
    connect(m_proc, &AgentProcess::readyReadStandardError, this, [this] {
        noteOutput();
        m_stderrTail += QString::fromUtf8(m_proc->readAllStandardError());
        if (m_stderrTail.size() > 4000)
            m_stderrTail = m_stderrTail.right(4000);
    });
    connect(m_proc, &AgentProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || !m_proc)
            return;
        const QString err = QStringLiteral("Failed to start claude: %1").arg(m_proc->errorString());
        m_proc->deleteLater();
        m_proc = nullptr; // no finished() follows a failed start
        m_initialized = false;
        m_turnActive = false;
        m_unconsumed = 0;
        m_outbox.clear();
        setError(err);
        if (m_hub)
            m_hub->agentFailed(this, err);
    });
    connect(m_proc, &AgentProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        onStdout();
        AgentProcess *p = m_proc;
        m_proc = nullptr;
        p->deleteLater();
        const bool midTurn = m_turnActive || m_unconsumed > 0;
        m_initialized = false;
        m_turnActive = false;
        m_unconsumed = 0;
        if (m_restarting && !m_stopping) {
            // Planned relaunch (e.g. new effort, or a forced restart): continue the same session right away.
            m_restarting = false;
            launch();
            flushOutbox();
            afterRelaunch();
            return;
        }
        if (!m_stopping && !m_relaunchAfterStop && code != 0 && midTurn && !m_userStopped) {
            // It died mid-turn (crash, killed, lost network at the wrong moment): carry on in a new process
            // instead of ending in an error — a few times; a process that keeps crashing needs you.
            m_resendAfterRestart = std::exchange(m_inFlight, {});
            const QString why = m_stderrTail.trimmed().section(QLatin1Char('\n'), -1);
            if (retryAfterOutage(QStringLiteral("Claude Code exited unexpectedly (%1)").arg(why.isEmpty() ? QStringLiteral("code %1").arg(code) : why), 5)) {
                m_restarting = false;
                denyAllPending(QStringLiteral("Session ended"));
                return;
            }
            m_resendAfterRestart.clear();
        }
        m_inFlight.clear();
        m_restarting = false;
        if (m_stopping && m_relaunchAfterStop) {
            // The user resumed (or sent a message) while we were still stopping.
            m_relaunchAfterStop = false;
            launch();
            flushOutbox();
            return;
        }
        m_outbox.clear();
        denyAllPending(QStringLiteral("Session ended"));
        if (m_stopping || code == 0) {
            setStatus(QStringLiteral("stopped"), QStringLiteral("Stopped"));
        } else {
            QString err = m_stderrTail.trimmed().section(QLatin1Char('\n'), -3);
            if (err.isEmpty())
                err = QStringLiteral("claude exited with code %1").arg(code);
            TranscriptItem e;
            e.kind = QStringLiteral("error");
            e.text = err;
            m_transcript->append(e);
            setError(err);
        }
        const bool crashed = !m_stopping && code != 0;
        m_stopping = false;
        if (m_hub) {
            if (crashed)
                m_hub->agentFailed(this, m_lastError.left(300));
            else
                m_hub->agentStopped(this);
        }
        emit exited(code);
    });
}

void ClaudeAgent::continueAfterOutage()
{
    if (m_stopping || m_userStopped)
        return;
    if (!m_proc) {
        launch(); // crashed: the same session in a new process
        if (!m_proc)
            return;
        afterRelaunch();
    }
    writeUser(QStringLiteral("Continue where you left off."));
}

void ClaudeAgent::afterRelaunch()
{
    const QStringList resend = std::exchange(m_resendAfterRestart, {});
    for (const QString &t : resend)
        writeUser(t);
    if (!std::exchange(m_turnEndAfterRestart, false) || !resend.isEmpty())
        return; // those messages' turn ends as usual
    for (const auto &it : m_transcript->items())
        if (it.streaming)
            m_transcript->update(it.id, [](TranscriptItem &t) { t.streaming = false; });
    for (auto it = m_toolItems.begin(); it != m_toolItems.end(); ++it)
        if (const TranscriptItem *t = m_transcript->find(it.value()); t && t->toolStatus == QLatin1String("running"))
            m_transcript->update(it.value(), [](TranscriptItem &x) { x.toolStatus = QStringLiteral("error"); });
    m_toolItems.clear();
    m_msgTextItems.clear();
    emit turnFinished(lastAssistantText());
}

void ClaudeAgent::forceRestart(const QString &why)
{
    if (!m_proc || m_stopping || m_restarting)
        return;
    ++m_resultSeq;
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = why + QStringLiteral(" — restarting it (same session)");
    m_transcript->append(s);
    m_resendAfterRestart = std::exchange(m_inFlight, {});
    m_turnEndAfterRestart = m_turnActive;
    denyAllPending(QStringLiteral("Interrupted"));
    m_restarting = true;
    setStatus(QStringLiteral("starting"), QStringLiteral("Restarting Claude Code…"));
    m_proc->closeWriteChannel();
    QPointer<AgentProcess> p = m_proc;
    p->terminate();
    QTimer::singleShot(3000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->kill(); });
}

bool ClaudeAgent::turnInFlight() const
{
    return m_proc && !m_stopping && !m_restarting && (m_turnActive || m_unconsumed > 0) && m_permRequests.isEmpty()
           && !(m_lowPriorityRetry && m_lowPriorityRetry->isActive()) && !outageRetryPending();
}

bool ClaudeAgent::hasLiveWork() const
{
    const bool working = m_turnActive || m_unconsumed > 0 || !m_initialized || m_stopping || m_restarting || !m_permRequests.isEmpty();
    return (m_proc && m_proc->state() != QProcess::NotRunning && working) || outageRetryPending() || m_relaunchAfterStop
           || (m_lowPriorityRetry && m_lowPriorityRetry->isActive());
}

void ClaudeAgent::resume()
{
    if (startIfQueued())
        return;
    if (m_stopping)
        m_relaunchAfterStop = true; // relaunch once the old process has exited
    else if (!m_proc || m_proc->state() == QProcess::NotRunning)
        launch();
    releaseDeferred();
}

void ClaudeAgent::flushOutbox()
{
    if (!m_proc)
        return;
    const QList<QJsonObject> held = std::exchange(m_outbox, {});
    for (const QJsonObject &obj : held)
        m_proc->write(QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n');
}

void ClaudeAgent::writeJson(const QJsonObject &obj)
{
    if (!m_proc)
        launch();
    if (!m_proc)
        return;
    if (m_stopping || m_restarting) {
        // stdin is already closed: hold it for the relaunched process.
        m_outbox << obj;
        return;
    }
    m_proc->write(QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n');
}

void ClaudeAgent::writeUser(const QString &text)
{
    // Its account is limited and another one is in use (a worker its orchestrator tells to carry on anyway), or it was told
    // to move to another account: relaunched on that one first (the message waits in the outbox).
    if (m_proc && !m_turnActive && m_unconsumed == 0) {
        if ((AppController::instance()->claudeAccounts()->isLimited(m_launchedAccount) || !m_opts.claudeAccountPin.isEmpty())
            && accountForLaunch() != m_launchedAccount)
            restartProcess();
    }
    QJsonObject msg{{QStringLiteral("role"), QStringLiteral("user")}, {QStringLiteral("content"), text}};
    writeJson({{QStringLiteral("type"), QStringLiteral("user")},
               {QStringLiteral("message"), msg},
               {QStringLiteral("parent_tool_use_id"), QJsonValue::Null},
               {QStringLiteral("session_id"), m_sessionId}});
    m_inFlight << text.trimmed();
    ++m_unconsumed;
    m_turnActive = true;
    updateBusyState();
}

void ClaudeAgent::controlRequest(const QString &subtype, const QJsonObject &extra)
{
    if (!m_proc)
        return;
    QJsonObject req = extra;
    req.insert(QStringLiteral("subtype"), subtype);
    writeJson({{QStringLiteral("type"), QStringLiteral("control_request")},
               {QStringLiteral("request_id"), QStringLiteral("orch-%1").arg(++m_reqSeq)},
               {QStringLiteral("request"), req}});
}

void ClaudeAgent::send(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return;
    startIfQueued(); // a message to a queued agent starts it: the task first, then this
    m_turnInterrupted = false;
    compactIfRequested(t);
    if (t == QLatin1String("/low-priority")) {
        lowPriorityCommand();
        return;
    }
    if (m_lowPriorityRetry && m_lowPriorityRetry->isActive()) {
        stopLowPriorityRetry(); // your message goes instead of the next retry
        updateBusyState();
    }
    m_lowPriorityAttempts = 0;
    if (outageRetryPending()) {
        cancelOutageRetry(); // your message goes now instead (and is retried if the API is still down)
        updateBusyState();
    }
    TranscriptItem it;
    it.kind = QStringLiteral("user");
    it.text = t;
    if (isBusy())
        it.meta[QStringLiteral("queued")] = true;
    const QString itemId = m_transcript->append(it);
    m_userItemsByText.insert(t, itemId);
    if (m_stopping)
        m_relaunchAfterStop = true;
    writeUser(t);
    if (m_userStopped)
        releaseDeferred();
    touch();
}

QStringList ClaudeAgent::pendingUserMessages() const
{
    // Written to stdin but not replayed (= not read by the model) yet.
    return m_userItemsByText.keys();
}

QStringList ClaudeAgent::pendingDeliveries() const
{
    return m_deferred + m_pendingEnvelopes;
}

void ClaudeAgent::deliver(const QString &text)
{
    m_turnInterrupted = false;
    m_pendingEnvelopes << text.trimmed();
    writeUser(text);
}

void ClaudeAgent::interrupt()
{
    if (m_lowPriorityRetry && m_lowPriorityRetry->isActive()) {
        stopLowPriorityRetry();
        m_lowPriorityAttempts = 0;
        setLimitBlocked(false); // yours from here: it doesn't carry on by itself when the limit resets either
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Stopped waiting for lower-priority capacity");
        m_transcript->append(s);
        updateBusyState();
        return;
    }
    if (outageRetryPending()) {
        cancelOutageRetry();
        noteInterrupt();
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Stopped retrying");
        m_transcript->append(s);
        if (!m_proc)
            setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
        updateBusyState();
        emit turnFinished(lastAssistantText());
        return;
    }
    if (!m_proc || m_stopping || m_restarting || !(m_turnActive || m_unconsumed > 0 || !m_initialized))
        return;
    noteInterrupt();
    controlRequest(QStringLiteral("interrupt"));
    denyAllPending(QStringLiteral("Interrupted"));
    setStatus(QStringLiteral("busy"), QStringLiteral("Interrupting…"));
    // Claude Code normally ends the turn at once. If it doesn't (hung on a tool, the API or its own startup),
    // the interrupt must still work: restart the process.
    static const int grace = qEnvironmentVariableIntValue("ORCH_INTERRUPT_GRACE_MS") > 0 ? qEnvironmentVariableIntValue("ORCH_INTERRUPT_GRACE_MS") : 15000; // tests
    QTimer::singleShot(grace, this, [this, seq = m_resultSeq] {
        if (m_resultSeq == seq && m_proc && (m_turnActive || m_unconsumed > 0 || !m_initialized))
            forceRestart(QStringLiteral("Claude Code didn't respond to the interrupt"));
    });
}

void ClaudeAgent::stop()
{
    stopLowPriorityRetry();
    m_userStopped = true;
    m_restarting = false;
    m_restartAfterTurn = false;
    m_relaunchAfterStop = false;
    if (!m_proc) {
        setStatus(QStringLiteral("stopped"), QStringLiteral("Stopped"));
        return;
    }
    m_stopping = true;
    m_proc->closeWriteChannel();
    QPointer<AgentProcess> p = m_proc;
    QTimer::singleShot(1500, this, [p] { if (p && p->state() != QProcess::NotRunning) p->terminate(); });
    QTimer::singleShot(5000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->kill(); });
    setStatus(QStringLiteral("busy"), QStringLiteral("Stopping…"));
}

void ClaudeAgent::setModel(const QString &model)
{
    const QString effortBefore = m_opts.effort;
    Agent::setModel(model); // also re-clamps effort
    if (m_proc && m_initialized)
        controlRequest(QStringLiteral("set_model"), {{QStringLiteral("model"), model.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(model)}});
    if (m_opts.effort != effortBefore)
        restartProcess();
}

void ClaudeAgent::setEffort(const QString &effort)
{
    const QString before = m_opts.effort;
    Agent::setEffort(effort);
    if (m_opts.effort == before)
        return;
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = m_opts.effort.isEmpty() ? QStringLiteral("Effort: model default") : QStringLiteral("Effort: %1").arg(m_opts.effort);
    if (m_proc)
        s.text += m_turnActive ? QStringLiteral(" — applies after the current turn") : QStringLiteral(" — applying (restarting the session process)");
    m_transcript->append(s);
    restartProcess();
}

void ClaudeAgent::lowPriorityChanged(bool on, const QString &why)
{
    if (!on && m_lowPriorityRetry && m_lowPriorityRetry->isActive()) {
        stopLowPriorityRetry();
        updateBusyState();
    }
    if (!on)
        m_lowPriorityAttempts = 0;
    const bool relaunch = m_proc && m_launchedLowPriority != on;
    const bool carryOn = on && limitBlocked() && !m_turnActive && m_unconsumed == 0 && !parentDecidesLimit();
    if (!relaunch && !carryOn)
        return; // not running: its next launch picks the setting up
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = why;
    m_transcript->append(s);
    if (relaunch)
        restartProcess(); // now when idle, else after the turn (same session)
    if (carryOn)
        continueAtLowPriority();
}

void ClaudeAgent::continueAtLowPriority()
{
    // The turn the limit stopped carries on (the message waits in the outbox while the process relaunches).
    m_lowPriorityAttempts = 1;
    setLimitBlocked(false);
    writeUser(QStringLiteral("Continue where you left off."));
}

void ClaudeAgent::scheduleLowPriorityRetry()
{
    // Every 10 minutes until it gets through; lower priority ends when the 5-hour window resets, and then the
    // turn carries on at normal priority (continueAfterLimitReset).
    static const int delay = qEnvironmentVariableIntValue("ORCH_LOWPRI_RETRY_MS") > 0 ? qEnvironmentVariableIntValue("ORCH_LOWPRI_RETRY_MS") : 10 * 60000; // tests
    if (!m_lowPriorityRetry) {
        m_lowPriorityRetry = new QTimer(this);
        m_lowPriorityRetry->setSingleShot(true);
        connect(m_lowPriorityRetry, &QTimer::timeout, this, [this] {
            if (!limitBlocked() || m_turnActive || m_unconsumed > 0 || !AppController::instance()->claudeLowPriority()) {
                updateBusyState();
                return;
            }
            ++m_lowPriorityAttempts;
            setLimitBlocked(false);
            writeUser(QStringLiteral("Continue where you left off."));
        });
    }
    if (m_lowPriorityAttempts <= 1) {
        const QDateTime until = AppController::instance()->claudeLowPriorityUntil();
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Lower priority · no spare capacity yet — trying again every 10 minutes%1 (Esc stops waiting)")
                     .arg(until.isValid() ? QStringLiteral(", and carrying on when your limit resets at %1").arg(QLocale().toString(until.time(), QLocale::ShortFormat))
                                          : QString());
        m_transcript->append(s);
    }
    m_lowPriorityRetry->start(delay);
    setStatus(QStringLiteral("busy"), QStringLiteral("Lower priority · next try at %1")
                                          .arg(QLocale().toString(QTime::currentTime().addMSecs(delay), QLocale::ShortFormat)));
}

bool ClaudeAgent::parentDecidesLimit() const
{
    return role() == QLatin1String("worker") && !parentId().isEmpty();
}

bool ClaudeAgent::continueAfterLimitReset(const QString &note)
{
    if (parentDecidesLimit())
        return false;
    if (!m_opts.claudeAccountPin.isEmpty() && AppController::instance()->claudeAccounts()->isLimited(accountForLaunch()))
        return false; // kept on an account that is still limited

    if (!limitBlocked() || m_turnActive || m_unconsumed > 0 || m_userStopped)
        return false;
    stopLowPriorityRetry();
    m_lowPriorityAttempts = 0;
    setLimitBlocked(false);
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = note.isEmpty() ? QStringLiteral("Your 5-hour limit has reset — carrying on") : note;
    m_transcript->append(s);
    if (m_proc && accountForLaunch() != m_launchedAccount)
        restartProcess(); // on another account: its own is limited
    writeUser(QStringLiteral("Continue where you left off.")); // waits in the outbox if the process is relaunching
    return true;
}

void ClaudeAgent::stopLowPriorityRetry()
{
    if (m_lowPriorityRetry)
        m_lowPriorityRetry->stop();
}

void ClaudeAgent::lowPriorityCommand()
{
    TranscriptItem it;
    it.kind = QStringLiteral("user");
    it.text = QStringLiteral("/low-priority");
    m_transcript->append(it);
    touch();
    auto *app = AppController::instance();
    const int before = m_transcript->count();
    if (app->claudeLowPriority()) {
        app->setClaudeLowPriority(false); // run again to stop
    } else if (!app->claudeSessionLimited() && !limitBlocked()) {
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Lower priority is for after you reach your 5-hour limit — you haven't reached it");
        m_transcript->append(s);
        return;
    } else {
        app->setClaudeLowPriority(true);
    }
    if (m_transcript->count() == before) { // this agent wasn't running: say what happened anyway
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = app->claudeLowPriority()
                     ? QStringLiteral("Lower priority until %1 — uses your weekly limit").arg(QLocale().toString(app->claudeLowPriorityUntil().time(), QLocale::ShortFormat))
                     : QStringLiteral("Lower priority is off");
        m_transcript->append(s);
    }
}

void ClaudeAgent::restartProcess()
{
    if (!m_proc)
        return; // the next launch picks the new options up
    if (m_restarting) {
        m_restartAfterTurn = false; // already on its way
        return;
    }
    if (m_turnActive || m_unconsumed > 0 || !m_permRequests.isEmpty()) {
        m_restartAfterTurn = true;
        return;
    }
    m_restartAfterTurn = false;
    m_restarting = true;
    setStatus(QStringLiteral("starting"), QStringLiteral("Restarting to apply new settings…"));
    m_proc->closeWriteChannel();
    QPointer<AgentProcess> p = m_proc;
    QTimer::singleShot(1500, this, [p] { if (p && p->state() != QProcess::NotRunning) p->terminate(); });
    QTimer::singleShot(5000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->kill(); });
}

void ClaudeAgent::setPermissionMode(const QString &mode)
{
    const bool changed = mode != m_opts.permissionMode;
    Agent::setPermissionMode(mode);
    m_requestedMode = mode;
    if (m_proc && bypassPending()) {
        // Claude Code refuses a live switch to bypass ("not launched with --dangerously-skip-permissions"):
        // relaunch on the same session instead — --resume keeps the conversation and its prompt cache.
        if (!changed)
            return; // already relaunching
        const auto pending = m_permRequests;
        for (auto it = pending.begin(); it != pending.end(); ++it)
            if (!needsUserAnswer(it.value()))
                respondPermission(it.key(), QStringLiteral("allow"));
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = m_turnActive || m_unconsumed > 0
                     ? QStringLiteral("Bypass permissions — applies after the current turn (restarting on the same session); "
                                      "until then, permission prompts are approved automatically")
                     : QStringLiteral("Bypass permissions — applying (restarting the session process)");
        m_transcript->append(s);
        restartProcess();
        return;
    }
    if (mode == QLatin1String("bypassPermissions")) {
        const auto waiting = m_permRequests;
        for (auto it = waiting.begin(); it != waiting.end(); ++it)
            if (!needsUserAnswer(it.value()))
                respondPermission(it.key(), QStringLiteral("allow"));
    }
    if (m_proc && m_initialized)
        controlRequest(QStringLiteral("set_permission_mode"), {{QStringLiteral("mode"), mode}}, [this, mode](const QJsonObject &r, const QString &error) {
            if (!error.isEmpty()) {
                TranscriptItem s;
                s.kind = QStringLiteral("system");
                s.text = QStringLiteral("Couldn't switch to %1: %2").arg(mode, error);
                m_transcript->append(s);
                return;
            }
            noteModeApplied(r.value(QStringLiteral("mode")).toString());
        });
}

bool ClaudeAgent::bypassPending() const
{
    return m_opts.permissionMode == QLatin1String("bypassPermissions") && !m_bypassReady;
}

bool ClaudeAgent::needsUserAnswer(const QJsonObject &req)
{
    // Questions and plan approvals are for the user even in bypass mode.
    const QString tool = req.value(QStringLiteral("tool_name")).toString();
    return tool == QLatin1String("AskUserQuestion") || tool == QLatin1String("ExitPlanMode");
}

void ClaudeAgent::noteModeApplied(const QString &applied)
{
    // While bypass waits for the relaunch, the old process still reports its launch mode.
    if (applied.isEmpty() || bypassPending())
        return;
    if (m_requestedMode == QLatin1String("auto") && applied != QLatin1String("auto")) {
        // Claude Code quietly falls back when auto mode isn't available (model, plan, settings, fast mode).
        m_requestedMode = applied;
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = ModelCaps::claudeSupportsAutoMode(m_opts.model)
                     ? QStringLiteral("Auto mode isn't available right now (your plan, settings or fast mode) — Claude Code will ask for permission instead.")
                     : QStringLiteral("Auto mode isn't available for %1 — Claude Code will ask for permission instead. Sonnet, Opus and Fable support it.")
                           .arg(m_opts.model.isEmpty() ? QStringLiteral("this model") : m_opts.model);
        m_transcript->append(s);
        emit AppController::instance()->notify(QStringLiteral("%1: auto mode unavailable").arg(m_opts.name), s.text, m_id, QStringLiteral("attention"));
    }
    if (applied != m_opts.permissionMode) {
        m_opts.permissionMode = applied;
        emit permissionModeChanged();
    }
}

QVariantMap ClaudeAgent::interactiveCommand() const
{
    QVariantMap m = Agent::interactiveCommand();
    m[QStringLiteral("program")] = AppController::instance()->claudePath();
    if (!m_opts.box.isEmpty()) {
        // The terminal runs it where the agent runs: sealed in its box.
        Boxes *boxes = AppController::instance()->boxes();
        if (!boxes->prepare(m_opts.box, nullptr))
            return {};
        const Launch l = cliLaunch({}, QStringLiteral("claude-code"), QStringLiteral("claude"), m.value(QStringLiteral("args")).toStringList(), {});
        m[QStringLiteral("program")] = l.program;
        m[QStringLiteral("args")] = l.arguments;
        m[QStringLiteral("cwd")] = l.workingDirectory;
        m[QStringLiteral("env")] = l.environment.toStringList();
    }
    return m;
}

void ClaudeAgent::respondPermission(const QString &requestId, const QString &decision, const QString &message)
{
    if (!m_permRequests.contains(requestId)) {
        Agent::respondPermission(requestId, decision, message);
        return;
    }
    const QJsonObject req = m_permRequests.take(requestId);
    QJsonObject resp;
    if (decision == QLatin1String("deny")) {
        resp = {{QStringLiteral("behavior"), QStringLiteral("deny")},
                {QStringLiteral("message"), message.isEmpty() ? QStringLiteral("The user denied this tool call.") : message}};
    } else {
        resp = {{QStringLiteral("behavior"), QStringLiteral("allow")},
                {QStringLiteral("updatedInput"), req.value(QStringLiteral("input"))}};
        if (decision == QLatin1String("allowAlways") && req.contains(QStringLiteral("permission_suggestions")))
            resp.insert(QStringLiteral("updatedPermissions"), req.value(QStringLiteral("permission_suggestions")));
    }
    writeJson({{QStringLiteral("type"), QStringLiteral("control_response")},
               {QStringLiteral("response"), QJsonObject{{QStringLiteral("subtype"), QStringLiteral("success")},
                                                        {QStringLiteral("request_id"), requestId},
                                                        {QStringLiteral("response"), resp}}}});
    Agent::respondPermission(requestId, decision, message); // updates item + counter
    updateBusyState();
}

void ClaudeAgent::answerToolQuestion(const QString &requestId, const QVariantMap &answers)
{
    if (!m_permRequests.contains(requestId))
        return;
    const QJsonObject req = m_permRequests.take(requestId);
    QJsonObject input = req.value(QStringLiteral("input")).toObject();
    input.insert(QStringLiteral("answers"), QJsonObject::fromVariantMap(answers));
    writeJson({{QStringLiteral("type"), QStringLiteral("control_response")},
               {QStringLiteral("response"), QJsonObject{{QStringLiteral("subtype"), QStringLiteral("success")},
                                                        {QStringLiteral("request_id"), requestId},
                                                        {QStringLiteral("response"), QJsonObject{{QStringLiteral("behavior"), QStringLiteral("allow")},
                                                                                                 {QStringLiteral("updatedInput"), input}}}}}});
    // Record the answer on the card.
    for (const auto &it : m_transcript->items())
        if (it.kind == QLatin1String("permission") && it.requestId == requestId)
            m_transcript->update(it.id, [&](TranscriptItem &t) { t.meta[QStringLiteral("answers")] = answers; });
    Agent::respondPermission(requestId, QStringLiteral("allow"));
    updateBusyState();
}

void ClaudeAgent::denyAllPending(const QString &why)
{
    const QStringList ids = m_permRequests.keys();
    for (const QString &id : ids) {
        m_permRequests.remove(id);
        Agent::respondPermission(id, QStringLiteral("deny"), why);
    }
}

void ClaudeAgent::updateBusyState()
{
    if (!m_proc)
        return;
    if (!m_permRequests.isEmpty()) {
        const QJsonObject req = m_permRequests.begin().value();
        setStatus(QStringLiteral("waiting"),
                  QStringLiteral("Waiting for permission · %1").arg(req.value(QStringLiteral("tool_name")).toString()));
    } else if (m_turnActive || m_unconsumed > 0) {
        if (m_status != QLatin1String("busy"))
            setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
    } else if (m_initialized) {
        setStatus(QStringLiteral("idle"), limitBlocked() && parentDecidesLimit() ? QStringLiteral("Usage limit") : QStringLiteral("Idle"));
    }
}

// ---------------------------------------------------------------------------
// stdout parsing
// ---------------------------------------------------------------------------

void ClaudeAgent::onStdout()
{
    if (!m_proc)
        return;
    m_buf += m_proc->readAllStandardOutput();
    noteOutput();
    // Take the complete lines out at once and walk them with an offset (removing each line from the
    // front is quadratic on big chunks). Stop if a handler started a new process.
    const qsizetype end = m_buf.lastIndexOf('\n');
    if (end < 0)
        return;
    const QByteArray lines = m_buf.left(end + 1);
    m_buf.remove(0, end + 1);
    const AgentProcess *proc = m_proc;
    for (qsizetype start = 0, nl; (nl = lines.indexOf('\n', start)) >= 0 && (!m_proc || m_proc == proc); start = nl + 1) {
        const QByteArrayView line = QByteArrayView(lines).sliced(start, nl - start).trimmed();
        if (line.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line.toByteArray());
        if (!doc.isObject())
            continue;
        handle(doc.object());
    }
}

void ClaudeAgent::handle(const QJsonObject &msg)
{
    const QString type = msg.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("stream_event")) {
        if (!msg.value(QStringLiteral("parent_tool_use_id")).isString())
            handleStreamEvent(msg.value(QStringLiteral("event")).toObject());
        return;
    }
    if (type == QLatin1String("assistant")) {
        handleAssistant(msg);
        return;
    }
    if (type == QLatin1String("user")) {
        handleUser(msg);
        return;
    }
    if (type == QLatin1String("result")) {
        handleResult(msg);
        return;
    }
    if (type == QLatin1String("control_request")) {
        handleControlRequest(msg);
        return;
    }
    if (type == QLatin1String("control_response")) {
        const QJsonObject r = msg.value(QStringLiteral("response")).toObject();
        if (auto cb = m_controlCallbacks.take(r.value(QStringLiteral("request_id")).toString())) {
            if (r.value(QStringLiteral("subtype")).toString() == QLatin1String("error"))
                cb({}, r.value(QStringLiteral("error")).toString(QStringLiteral("request failed")));
            else
                cb(r.value(QStringLiteral("response")).toObject(), {});
            return;
        }
        if (r.value(QStringLiteral("request_id")).toString() == QLatin1String("orch-init")) {
            QVariantList cmds;
            for (const auto &v : r.value(QStringLiteral("response")).toObject().value(QStringLiteral("commands")).toArray()) {
                const QJsonObject c = v.toObject();
                cmds << QVariantMap{{QStringLiteral("name"), c.value(QStringLiteral("name")).toString()},
                                    {QStringLiteral("description"), c.value(QStringLiteral("description")).toString()},
                                    {QStringLiteral("argumentHint"), c.value(QStringLiteral("argumentHint")).toString()}};
            }
            // Ours: Claude Code doesn't offer /low-priority to -p sessions.
            cmds << QVariantMap{{QStringLiteral("name"), QStringLiteral("low-priority")},
                                {QStringLiteral("description"), QStringLiteral("Continue now at lower priority after reaching your 5-hour limit (some plans); run again to stop")},
                                {QStringLiteral("argumentHint"), QString()}};
            setSlashCommands(cmds);
            const QJsonObject resp = r.value(QStringLiteral("response")).toObject();
            ModelCaps::learnClaudeModels(resp.value(QStringLiteral("models")).toArray().toVariantList());
            noteModeApplied(resp.value(QStringLiteral("current_permission_mode")).toString());
            // A relaunched idle session (new settings, effort, …) prints its `system init` only with the next message, so
            // this answer is the only sign it's up: without it the agent would say "Starting Claude Code…" until then.
            if (m_proc && !m_initialized && m_status == QLatin1String("starting") && !m_restarting && !m_stopping && !m_turnActive
                && m_unconsumed == 0 && m_outbox.isEmpty() && m_transcript->count() > 0) {
                m_initialized = true;
                updateBusyState();
            }
        }
        return;
    }
    if (type == QLatin1String("conversation_reset")) {
        // /clear: Claude Code carries on in a new session (its init follows with the new id).
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Context cleared — continuing in a new session");
        m_transcript->append(s);
        return;
    }
    if (type == QLatin1String("rate_limit_event")) {
        AppController::instance()->updateClaudeUsage(msg.value(QStringLiteral("rate_limit_info")).toObject(), m_launchedAccount);
        return;
    }
    if (type == QLatin1String("system")) {
        const QString sub = msg.value(QStringLiteral("subtype")).toString();
        if (sub == QLatin1String("init")) {
            setSessionId(msg.value(QStringLiteral("session_id")).toString());
            const QString model = msg.value(QStringLiteral("model")).toString();
            if (!model.isEmpty())
                setModelValue(model);
            // Moved off its model earlier: still so unless it now runs on another one (back on yours, or one you picked).
            if (!model.isEmpty() && !modelFallbackFrom().isEmpty() && !m_fallbackTurnOnly
                && claudeModelName(model) != claudeModelName(modelFallbackTo()))
                clearModelFallback();
            if (!m_contextWindowReported)
                setContextWindow(ModelCaps::claudeContextWindowGuess(model));
            noteModeApplied(msg.value(QStringLiteral("permissionMode")).toString());
            if (!m_initialized) {
                m_initialized = true;
                if (m_transcript->count() == 0 || m_transcript->items().last().kind != QLatin1String("system")) {
                    TranscriptItem s;
                    s.kind = QStringLiteral("system");
                    s.text = QStringLiteral("Claude Code session · %1 · %2").arg(model, AppController::instance()->shortenPath(m_opts.cwd));
                    m_transcript->append(s);
                }
            }
            updateBusyState();
        } else if (sub == QLatin1String("status")) {
            const QString st = msg.value(QStringLiteral("status")).toString();
            if (st == QLatin1String("compacting"))
                setStatus(QStringLiteral("busy"), QStringLiteral("Compacting context…"));
            else if (st == QLatin1String("requesting") && m_permRequests.isEmpty())
                setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
        } else if (sub == QLatin1String("permission_denied")) {
            // Auto mode's classifier (or a rule) refused a tool call: say so next to the tool.
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("%1 blocked %2: %3").arg(m_opts.permissionMode == QLatin1String("auto") ? QStringLiteral("Auto mode") : QStringLiteral("Permissions"),
                                                            msg.value(QStringLiteral("tool_name")).toString(),
                                                            truncate(msg.value(QStringLiteral("message")).toString().simplified(), 240));
            m_transcript->append(s);
        } else if (sub == QLatin1String("compact_boundary")) {
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("Context compacted");
            m_transcript->append(s);
            noteCompacted();
        } else if (isModelFallback(sub)) {
            noteModelFallback(parseModelFallback(sub, msg));
        } else if (sub == QLatin1String("api_retry") || sub == QLatin1String("api_error")) {
            // Say why: the HTTP status and Claude Code's error (overloaded, auth, rate limit, network, …).
            const QJsonValue statusVal = msg.value(QStringLiteral("error_status"));
            const QString httpStatus = statusVal.isDouble() ? QString::number(statusVal.toInt()) : statusVal.toString();
            const QJsonValue errVal = msg.value(QStringLiteral("error"));
            QString why = errVal.isObject() ? errVal.toObject().value(QStringLiteral("message")).toString() : errVal.toString();
            if (!httpStatus.isEmpty())
                why = why.isEmpty() ? QStringLiteral("HTTP %1").arg(httpStatus) : QStringLiteral("HTTP %1: %2").arg(httpStatus, why);
            const int attempt = msg.value(QStringLiteral("attempt")).toInt();
            const int maxRetries = msg.value(QStringLiteral("max_retries")).toInt();
            QString text = QStringLiteral("Retrying API request");
            if (attempt > 0)
                text += maxRetries > 0 ? QStringLiteral(" (%1/%2)").arg(attempt).arg(maxRetries) : QStringLiteral(" (%1)").arg(attempt);
            if (!why.isEmpty())
                text += QStringLiteral(" · ") + truncate(why.simplified(), 160);
            setStatus(QStringLiteral("busy"), text + QStringLiteral("…"));
        }
        return;
    }
}

void ClaudeAgent::noteModelFallback(const ModelFallback &f)
{
    if (!f.valid())
        return;
    m_transcript->append(modelFallbackItem(f));
    if (f.local)
        return; // one subagent / side-question answer: the session keeps its model
    const QString from = f.from.isEmpty() ? m_opts.model : f.from;
    // You picked the model before it moved: keep that one as "from" when it moves again (e.g. 5.5 -> 4.8 -> 4.6).
    const QString picked = modelFallbackFrom().isEmpty() || m_fallbackTurnOnly ? from : modelFallbackFrom();
    m_fallbackTurnOnly = f.turnOnly;
    if (!f.turnOnly)
        setModelValue(f.to); // Claude Code keeps the session on it (and says so in the next init)
    setModelFallback(picked, f.to, f.reason);
    const QString to = claudeModelName(f.to);
    emit AppController::instance()->notify(
        f.turnOnly ? QStringLiteral("%1 is on %2 for this turn").arg(name(), to) : QStringLiteral("%1 was switched to %2").arg(name(), to),
        f.reason + (f.turnOnly ? QStringLiteral(". The next turn tries %1 again.").arg(claudeModelName(picked))
                               : QStringLiteral(". It stays on %1 until you pick a model.").arg(to)),
        id(), QStringLiteral("warning"));
}

void ClaudeAgent::handleStreamEvent(const QJsonObject &ev)
{
    const QString t = ev.value(QStringLiteral("type")).toString();
    if (t == QLatin1String("message_start")) {
        m_curMsgId = ev.value(QStringLiteral("message")).toObject().value(QStringLiteral("id")).toString();
        m_blockItems.clear();
        m_blockTypes.clear();
        const QJsonObject usage = ev.value(QStringLiteral("message")).toObject().value(QStringLiteral("usage")).toObject();
        const qint64 ctx = usage.value(QStringLiteral("input_tokens")).toInteger()
                           + usage.value(QStringLiteral("cache_read_input_tokens")).toInteger()
                           + usage.value(QStringLiteral("cache_creation_input_tokens")).toInteger();
        if (ctx > 0)
            addUsage(0, 0, 0, ctx);
        return;
    }
    const int index = ev.value(QStringLiteral("index")).toInt();
    if (t == QLatin1String("content_block_start")) {
        const QJsonObject block = ev.value(QStringLiteral("content_block")).toObject();
        const QString btype = block.value(QStringLiteral("type")).toString();
        m_blockTypes.insert(index, btype);
        if (btype == QLatin1String("text")) {
            TranscriptItem it;
            it.kind = QStringLiteral("assistant");
            it.streaming = true;
            const QString id = m_transcript->append(it);
            m_blockItems.insert(index, id);
            m_msgTextItems[m_curMsgId] << id;
            setStatus(m_permRequests.isEmpty() ? QStringLiteral("busy") : QStringLiteral("waiting"), QStringLiteral("Writing…"));
        } else if (btype == QLatin1String("thinking")) {
            setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
        } else if (btype == QLatin1String("tool_use")) {
            const QString toolId = block.value(QStringLiteral("id")).toString();
            TranscriptItem it;
            fillTool(it, block.value(QStringLiteral("name")).toString(), {}, m_opts.cwd);
            it.toolSummary.clear();
            it.streaming = true;
            it.meta[QStringLiteral("toolUseId")] = toolId;
            const QString id = m_transcript->append(it);
            m_toolItems.insert(toolId, id);
            m_blockItems.insert(index, id);
            setStatus(QStringLiteral("busy"), QStringLiteral("Preparing %1…").arg(it.toolName));
        }
        return;
    }
    if (t == QLatin1String("content_block_delta")) {
        const QJsonObject d = ev.value(QStringLiteral("delta")).toObject();
        const QString dt = d.value(QStringLiteral("type")).toString();
        if (dt == QLatin1String("text_delta")) {
            m_transcript->appendText(m_blockItems.value(index), d.value(QStringLiteral("text")).toString());
        } else if (dt == QLatin1String("thinking_delta")) {
            const QString text = d.value(QStringLiteral("thinking")).toString();
            if (text.isEmpty())
                return;
            if (!m_blockItems.contains(index)) {
                TranscriptItem it;
                it.kind = QStringLiteral("thinking");
                it.streaming = true;
                const QString id = m_transcript->append(it);
                m_blockItems.insert(index, id);
                m_msgTextItems[m_curMsgId] << id;
            }
            m_transcript->appendText(m_blockItems.value(index), text);
        }
        return;
    }
    if (t == QLatin1String("content_block_stop")) {
        const QString id = m_blockItems.value(index);
        if (!id.isEmpty() && m_blockTypes.value(index) != QLatin1String("tool_use"))
            m_transcript->update(id, [](TranscriptItem &it) { it.streaming = false; });
        return;
    }
}

void ClaudeAgent::handleAssistant(const QJsonObject &msg)
{
    if (msg.value(QStringLiteral("error")).toString().isEmpty())
        noteModelAnswered(); // its prompt cache is warm from here (an error message is Claude Code's, not the model's)
    if (msg.value(QStringLiteral("parent_tool_use_id")).isString()) {
        // Activity of a sub-agent (Task tool): show as status only.
        const QJsonArray content = msg.value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toArray();
        for (const auto &v : content) {
            const QJsonObject b = v.toObject();
            if (b.value(QStringLiteral("type")).toString() == QLatin1String("tool_use"))
                setStatus(QStringLiteral("busy"), QStringLiteral("Subagent · %1 %2").arg(b.value(QStringLiteral("name")).toString(),
                                                                                        toolSummary(b.value(QStringLiteral("name")).toString(), b.value(QStringLiteral("input")).toObject(), m_opts.cwd).left(60)));
        }
        return;
    }
    if (msg.value(QStringLiteral("error")).toString() == QLatin1String("rate_limit")) {
        m_rateLimitedTurn = true;
        if (m_lowPriorityAttempts > 0)
            return; // still no lower-priority capacity: we ask again quietly, not another "limit reached"
    }
    if (const QString err = msg.value(QStringLiteral("error")).toString(); !err.isEmpty() && err != QLatin1String("rate_limit")) {
        // Claude Code already retried this request; what's left of an outage / overload / network failure we wait out.
        QString text;
        for (const auto &v : msg.value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toArray())
            text += v.toObject().value(QStringLiteral("text")).toString();
        if (err == QLatin1String("overloaded") || err == QLatin1String("server_error")
            || (err == QLatin1String("unknown") && isTransientApiError(text))) {
            m_transientError = true;
            m_transientErrorText = text.trimmed().isEmpty() ? err : text.trimmed();
            if (outageAttempts() > 0)
                return; // still down: no repeat of the same error in the transcript
        }
    }
    const QJsonObject m = msg.value(QStringLiteral("message")).toObject();
    const QString msgId = m.value(QStringLiteral("id")).toString();
    QStringList &streamed = m_msgTextItems[msgId];
    for (const auto &v : m.value(QStringLiteral("content")).toArray()) {
        const QJsonObject b = v.toObject();
        const QString type = b.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("text") || type == QLatin1String("thinking")) {
            const QString kind = type == QLatin1String("text") ? QStringLiteral("assistant") : QStringLiteral("thinking");
            const QString text = b.value(type == QLatin1String("text") ? QStringLiteral("text") : QStringLiteral("thinking")).toString();
            if (text.trimmed().isEmpty())
                continue;
            QString matched;
            for (int i = 0; i < streamed.size(); ++i) {
                const TranscriptItem *it = m_transcript->find(streamed[i]);
                if (it && it->kind == kind) {
                    matched = streamed.takeAt(i);
                    break;
                }
            }
            if (!matched.isEmpty()) {
                m_transcript->update(matched, [&](TranscriptItem &it) {
                    it.text = text;
                    it.streaming = false;
                });
            } else {
                TranscriptItem it;
                it.kind = kind;
                it.text = text;
                m_transcript->append(it);
            }
            if (kind == QLatin1String("assistant"))
                setSummary(text);
        } else if (type == QLatin1String("tool_use")) {
            const QString toolId = b.value(QStringLiteral("id")).toString();
            const QString name = b.value(QStringLiteral("name")).toString();
            const QJsonObject input = b.value(QStringLiteral("input")).toObject();
            const QString existing = m_toolItems.value(toolId);
            if (!existing.isEmpty()) {
                m_transcript->update(existing, [&](TranscriptItem &it) {
                    fillTool(it, name, input, m_opts.cwd);
                    it.streaming = false;
                });
            } else {
                TranscriptItem it;
                fillTool(it, name, input, m_opts.cwd);
                it.meta[QStringLiteral("toolUseId")] = toolId;
                m_toolItems.insert(toolId, m_transcript->append(it));
            }
            const QString summary = toolSummary(name, input, m_opts.cwd);
            if (m_permRequests.isEmpty())
                setStatus(QStringLiteral("busy"), QStringLiteral("%1 %2").arg(name.startsWith(QLatin1String("mcp__orchestrator__")) ? name.mid(19) : name, summary.left(60)));
        }
    }
    if (streamed.isEmpty())
        m_msgTextItems.remove(msgId);
    touch();
    bumpUnread();
}

void ClaudeAgent::handleUser(const QJsonObject &msg)
{
    if (msg.value(QStringLiteral("parent_tool_use_id")).isString())
        return;
    const QJsonObject m = msg.value(QStringLiteral("message")).toObject();
    const QJsonValue content = m.value(QStringLiteral("content"));

    if (msg.value(QStringLiteral("isReplay")).toBool()) {
        // One of our messages was consumed by the model.
        m_unconsumed = qMax(0, m_unconsumed - 1);
        m_replayedSinceResult = true;
        m_turnActive = true;
        const QString text = contentText(content).trimmed();
        if (!m_inFlight.removeOne(text) && !m_inFlight.isEmpty())
            m_inFlight.removeFirst(); // (echoed slightly differently)
        const int envIdx = m_pendingEnvelopes.indexOf(text);
        if (envIdx >= 0)
            m_pendingEnvelopes.removeAt(envIdx);
        const QString itemId = m_userItemsByText.take(text);
        const QString uuid = msg.value(QStringLiteral("uuid")).toString();
        if (!itemId.isEmpty())
            m_transcript->update(itemId, [&](TranscriptItem &it) {
                it.meta.remove(QStringLiteral("queued"));
                if (!uuid.isEmpty())
                    it.meta[QStringLiteral("entryId")] = uuid; // rewind target
            });
        updateBusyState();
        return;
    }

    if (!content.isArray())
        return;
    const QJsonObject toolResult = msg.value(QStringLiteral("tool_use_result")).toObject();
    for (const auto &v : content.toArray()) {
        const QJsonObject b = v.toObject();
        if (b.value(QStringLiteral("type")).toString() != QLatin1String("tool_result"))
            continue;
        const QString itemId = m_toolItems.value(b.value(QStringLiteral("tool_use_id")).toString());
        if (itemId.isEmpty())
            continue;
        QString out = contentText(b.value(QStringLiteral("content")));
        if (out.isEmpty() && toolResult.contains(QStringLiteral("stdout")))
            out = toolResult.value(QStringLiteral("stdout")).toString() + toolResult.value(QStringLiteral("stderr")).toString();
        const bool isError = b.value(QStringLiteral("is_error")).toBool();
        const QString image = AgentUtil::saveToolImage(b.value(QStringLiteral("content")));
        m_transcript->update(itemId, [&](TranscriptItem &it) {
            it.toolOutput = truncate(out, 40000);
            if (!image.isEmpty())
                it.meta[QStringLiteral("image")] = image; // what the agent saw, wherever the file was
            it.toolStatus = isError ? (out.contains(QLatin1String("denied")) || out.contains(QLatin1String("doesn't want to proceed"))
                                           ? QStringLiteral("denied") : QStringLiteral("error"))
                                    : QStringLiteral("done");
            it.streaming = false;
        });
    }
    if (m_permRequests.isEmpty())
        setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
}

void ClaudeAgent::handleResult(const QJsonObject &msg)
{
    if (std::exchange(m_fallbackTurnOnly, false))
        clearModelFallback(); // model_fallback: the next turn tries the model you picked again
    const QString finalText = msg.value(QStringLiteral("result")).toString();
    const bool isError = msg.value(QStringLiteral("is_error")).toBool();
    const QString subtype = msg.value(QStringLiteral("subtype")).toString();
    // A slash command Claude Code handles itself (/clear, /context, /cost, …): no model turn, and the
    // message is never replayed — count it as consumed here, or the agent stays "Thinking…".
    const bool replayed = std::exchange(m_replayedSinceResult, false);
    const bool localCommand = msg.contains(QStringLiteral("local_command")) || (msg.value(QStringLiteral("num_turns")).toInt() == 0 && !replayed);
    ++m_resultSeq;
    if (localCommand) {
        m_unconsumed = qMax(0, m_unconsumed - 1);
        for (qsizetype i = 0; i < m_inFlight.size(); ++i)
            if (m_inFlight.at(i).startsWith(QLatin1Char('/'))) {
                m_inFlight.removeAt(i);
                break;
            }
        for (auto it = m_userItemsByText.begin(); it != m_userItemsByText.end(); ++it)
            if (it.key().startsWith(QLatin1Char('/'))) {
                m_transcript->update(it.value(), [](TranscriptItem &t) { t.meta.remove(QStringLiteral("queued")); });
                m_userItemsByText.erase(it);
                break;
            }
    }

    const double total = msg.value(QStringLiteral("total_cost_usd")).toDouble();
    double delta = total >= m_lastTotalCost ? total - m_lastTotalCost : total;
    m_lastTotalCost = total;
    if (m_opts.engine == QLatin1String("ollama"))
        delta = 0; // a local model: Claude Code's price would be a Claude model's
    const QJsonObject usage = msg.value(QStringLiteral("usage")).toObject();
    const qint64 in = usage.value(QStringLiteral("input_tokens")).toInteger()
                      + usage.value(QStringLiteral("cache_read_input_tokens")).toInteger()
                      + usage.value(QStringLiteral("cache_creation_input_tokens")).toInteger();
    const qint64 out = usage.value(QStringLiteral("output_tokens")).toInteger();
    addUsage(delta, in, out, 0, localCommand ? 0 : 1);
    {
        // The input side of the bill (for "worth ≈ $" on code index savings): list prices put output at 5× input,
        // cache writes at 1.25× (5 min) or 2× (1 h) and cache reads at 0.1×.
        const qint64 write = usage.value(QStringLiteral("cache_creation_input_tokens")).toInteger();
        const qint64 write1h = usage.value(QStringLiteral("cache_creation")).toObject().value(QStringLiteral("ephemeral_1h_input_tokens")).toInteger();
        const double weightedIn = usage.value(QStringLiteral("input_tokens")).toInteger() + 1.25 * double(write - write1h) + 2.0 * double(write1h)
                                  + 0.1 * double(usage.value(QStringLiteral("cache_read_input_tokens")).toInteger());
        if (delta > 0 && weightedIn > 0)
            addInputPricing(delta * weightedIn / (weightedIn + 5.0 * double(out)), in);
    }
    const QJsonObject modelUsage = msg.value(QStringLiteral("modelUsage")).toObject();
    for (auto it = modelUsage.begin(); it != modelUsage.end(); ++it) {
        const qint64 cw = it.value().toObject().value(QStringLiteral("contextWindow")).toInteger();
        if (cw > 0 && (m_opts.model.isEmpty() || it.key().contains(m_opts.model) || m_opts.model.contains(it.key()) || modelUsage.size() == 1)) {
            m_contextWindowReported = true;
            setContextWindow(cw);
        }
    }

    // finalize any dangling streaming items
    for (const auto &it : m_transcript->items())
        if (it.streaming)
            m_transcript->update(it.id, [](TranscriptItem &t) { t.streaming = false; });
    for (auto it = m_toolItems.begin(); it != m_toolItems.end(); ++it) {
        const TranscriptItem *t = m_transcript->find(it.value());
        if (t && t->toolStatus == QLatin1String("running"))
            m_transcript->update(it.value(), [](TranscriptItem &x) { x.toolStatus = QStringLiteral("error"); });
    }
    m_toolItems.clear();
    m_msgTextItems.clear();

    // An API outage / overload / network failure: we try again by ourselves (Agent::retryAfterOutage).
    QString errorsText;
    for (const auto &e : msg.value(QStringLiteral("errors")).toArray())
        errorsText += e.toString() + QLatin1Char('\n');
    const bool transient = !localCommand && (std::exchange(m_transientError, false)
                                             || (isError && isTransientApiError(finalText + QLatin1Char('\n') + errorsText)));
    const QString transientText = std::exchange(m_transientErrorText, {});
    // A lower-priority retry that found no capacity either, or the API still down: nothing to show (we try again).
    const bool quietRetry = (m_rateLimitedTurn && m_lowPriorityAttempts > 0) || (transient && outageAttempts() > 0);
    if (!localCommand && !quietRetry) {
        TranscriptItem r;
        r.kind = QStringLiteral("result");
        r.meta[QStringLiteral("durationMs")] = msg.value(QStringLiteral("duration_ms")).toInteger();
        r.meta[QStringLiteral("costUsd")] = delta;
        r.meta[QStringLiteral("inputTokens")] = in;
        r.meta[QStringLiteral("outputTokens")] = out;
        r.meta[QStringLiteral("turns")] = msg.value(QStringLiteral("num_turns")).toInt();
        r.meta[QStringLiteral("subtype")] = subtype;
        m_transcript->append(r);
    }

    if (isError && subtype != QLatin1String("success") && !quietRetry) {
        QString errText = finalText;
        if (errText.isEmpty()) {
            QStringList errs;
            for (const auto &e : msg.value(QStringLiteral("errors")).toArray())
                errs << e.toString();
            errText = errs.isEmpty() ? subtype : errs.join(QLatin1Char('\n'));
        }
        if (subtype != QLatin1String("error_during_execution")) {
            TranscriptItem e;
            e.kind = QStringLiteral("error");
            e.text = errText;
            m_transcript->append(e);
        }
    }

    m_turnActive = false;
    denyAllPending(QStringLiteral("Turn ended"));
    const bool settled = m_unconsumed == 0;
    bool limited = settled && std::exchange(m_rateLimitedTurn, false);
    // Another Claude account isn't limited and is in use now (ClaudeAccounts): the turn carries on with it. Not a worker's:
    // its session has no prompt cache on the other account (all of it would be read again at full price), so its
    // orchestrator is told and starts a new agent there instead (OrchestrationHub::usageLimitReport).
    ClaudeAccounts *accounts = AppController::instance()->claudeAccounts();
    const QString limitedAccount = m_launchedAccount;
    // (Kept on its account by the user: it waits for that one, as with a single account.)
    const bool otherAccount = limited && !localCommand && accounts->hasExtra() && accounts->limitHit(limitedAccount)
                              && accounts->active() != limitedAccount && !parentDecidesLimit() && m_opts.claudeAccountPin.isEmpty();
    if (otherAccount)
        limited = false;
    if (settled)
        setLimitBlocked(limited);
    updateBusyState();
    if (!quietRetry)
        bumpUnread();
    const QString summaryText = finalText.isEmpty() ? lastAssistantText() : finalText;
    if (!summaryText.isEmpty() && !quietRetry)
        setSummary(summaryText);
    if (settled) {
        if (limited && !parentDecidesLimit() && AppController::instance()->claudeLowPriority()) {
            if (m_launchedLowPriority) {
                scheduleLowPriorityRetry(); // no spare capacity: try again in a while
            } else {
                // Lower priority came on during this turn (often this very limit turned it on): relaunch with it and
                // carry on, after whoever listens to turnFinished saw the limit.
                QTimer::singleShot(0, this, [this] {
                    if (!limitBlocked() || m_turnActive || m_unconsumed > 0 || !AppController::instance()->claudeLowPriority())
                        return;
                    if (m_proc && !m_launchedLowPriority)
                        restartProcess();
                    continueAtLowPriority();
                });
            }
        } else if (!limited) {
            m_lowPriorityAttempts = 0;
        }
        if (otherAccount) {
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("%1 reached its usage limit — carrying on with %2")
                         .arg(accounts->nameOf(limitedAccount), accounts->activeName());
            m_transcript->append(s);
            m_lowPriorityAttempts = 0;
            stopLowPriorityRetry();
            QTimer::singleShot(0, this, [this] {
                if (m_turnActive || m_unconsumed > 0 || m_userStopped)
                    return;
                if (m_proc && accountForLaunch() != m_launchedAccount)
                    restartProcess();
                writeUser(QStringLiteral("Continue where you left off."));
            });
            return; // the turn goes on: not finished yet
        }
        if (transient && !limited && m_proc
            && retryAfterOutage(!transientText.isEmpty() ? transientText : !finalText.isEmpty() ? finalText : errorsText.trimmed())) {
            if (m_restartAfterTurn)
                QTimer::singleShot(0, this, &ClaudeAgent::restartProcess);
            return; // the turn goes on after the wait: not finished yet
        }
        if (!isError && !localCommand)
            outageOver();
        if (!localCommand && (!quietRetry || transient)) // not a report: a worker's /clear mustn't forward its old reply to the orchestrator
            emit turnFinished(summaryText);
        if (m_restartAfterTurn)
            QTimer::singleShot(0, this, &ClaudeAgent::restartProcess);
    }
}

void ClaudeAgent::handleControlRequest(const QJsonObject &msg)
{
    const QString requestId = msg.value(QStringLiteral("request_id")).toString();
    const QJsonObject req = msg.value(QStringLiteral("request")).toObject();
    const QString sub = req.value(QStringLiteral("subtype")).toString();
    if (sub == QLatin1String("can_use_tool")) {
        if (m_opts.permissionMode == QLatin1String("bypassPermissions") && !needsUserAnswer(req)) {
            // Bypass means no prompts. Claude Code still asks about some things in bypass (protected paths such as
            // .git and .claude, safety checks), and a process launched before the switch asks about everything:
            // answer them all here instead of putting a card in front of the user.
            writeJson({{QStringLiteral("type"), QStringLiteral("control_response")},
                       {QStringLiteral("response"), QJsonObject{{QStringLiteral("subtype"), QStringLiteral("success")},
                                                                {QStringLiteral("request_id"), requestId},
                                                                {QStringLiteral("response"), QJsonObject{{QStringLiteral("behavior"), QStringLiteral("allow")},
                                                                                                         {QStringLiteral("updatedInput"), req.value(QStringLiteral("input"))}}}}}});
            return;
        }
        m_permRequests.insert(requestId, req);
        const QString toolName = req.value(QStringLiteral("tool_name")).toString();
        const QJsonObject input = req.value(QStringLiteral("input")).toObject();
        TranscriptItem p;
        fillTool(p, toolName, input, m_opts.cwd);
        p.kind = QStringLiteral("permission");
        p.requestId = requestId;
        p.permissionState = QStringLiteral("pending");
        p.toolStatus.clear();
        p.text = req.value(QStringLiteral("description")).toString();
        p.meta[QStringLiteral("hasSuggestions")] = req.contains(QStringLiteral("permission_suggestions"));
        p.meta[QStringLiteral("blockedPath")] = req.value(QStringLiteral("blocked_path")).toString();
        p.meta[QStringLiteral("decisionReason")] = req.value(QStringLiteral("decision_reason")).toString();
        m_transcript->append(p);
        setPendingPermissions(int(m_permRequests.size()));
        updateBusyState();
        bumpUnread();
        emit permissionRequested(requestId);
        return;
    }
    // Anything else we don't implement: answer with an error so the CLI doesn't hang.
    writeJson({{QStringLiteral("type"), QStringLiteral("control_response")},
               {QStringLiteral("response"), QJsonObject{{QStringLiteral("subtype"), QStringLiteral("error")},
                                                        {QStringLiteral("request_id"), requestId},
                                                        {QStringLiteral("error"), QStringLiteral("Unsupported control request: %1").arg(sub)}}}});
}

// ---------------------------------------------------------------------------
// Rewind
// ---------------------------------------------------------------------------

void ClaudeAgent::controlRequest(const QString &subtype, const QJsonObject &extra, std::function<void(const QJsonObject &, const QString &)> done)
{
    if (!m_proc)
        launch();
    if (!m_proc) {
        done({}, QStringLiteral("Claude Code is not running."));
        return;
    }
    const QString id = QStringLiteral("orch-%1").arg(++m_reqSeq);
    m_controlCallbacks.insert(id, std::move(done));
    QJsonObject req = extra;
    req.insert(QStringLiteral("subtype"), subtype);
    writeJson({{QStringLiteral("type"), QStringLiteral("control_request")}, {QStringLiteral("request_id"), id}, {QStringLiteral("request"), req}});
}

QString ClaudeAgent::parentEntryOf(const QString &entryId) const
{
    QFile f;
    if (!BoxFs::openRead(findClaudeTranscript(m_sessionId, claudeHome()), &f))
        return {};
    while (!f.atEnd()) {
        const QByteArray line = f.readLine();
        if (!line.contains(entryId.toUtf8()))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        if (o.value(QStringLiteral("uuid")).toString() == entryId)
            return o.value(QStringLiteral("parentUuid")).toString();
    }
    return {};
}

void ClaudeAgent::previewRewind(const QString &itemId)
{
    const TranscriptItem *it = m_transcript->find(itemId);
    const QString entryId = it ? it->meta.value(QStringLiteral("entryId")).toString() : QString();
    if (!it || it->kind != QLatin1String("user") || entryId.isEmpty()) {
        emit rewindPreview(itemId, {{QStringLiteral("canRewind"), false}, {QStringLiteral("reason"), QStringLiteral("Only your own messages can be rewound to.")}});
        return;
    }
    if (m_turnActive || m_unconsumed > 0) {
        emit rewindPreview(itemId, {{QStringLiteral("canRewind"), false}, {QStringLiteral("reason"), QStringLiteral("Interrupt the agent first.")}});
        return;
    }
    controlRequest(QStringLiteral("rewind_files"), {{QStringLiteral("user_message_id"), entryId}, {QStringLiteral("dry_run"), true}},
                   [this, itemId](const QJsonObject &r, const QString &error) {
                       if (error.isEmpty())
                           m_rewindPreviews.insert(itemId, r);
                       QVariantMap info{{QStringLiteral("canRewind"), true}, {QStringLiteral("conversation"), true}};
                       info[QStringLiteral("filesAvailable")] = error.isEmpty() && r.value(QStringLiteral("canRewind")).toBool(true);
                       info[QStringLiteral("files")] = r.value(QStringLiteral("filesChanged")).toVariant();
                       info[QStringLiteral("insertions")] = r.value(QStringLiteral("insertions")).toInt();
                       info[QStringLiteral("deletions")] = r.value(QStringLiteral("deletions")).toInt();
                       if (!error.isEmpty() || !r.value(QStringLiteral("error")).toString().isEmpty())
                           info[QStringLiteral("filesReason")] = error.isEmpty() ? r.value(QStringLiteral("error")).toString() : error;
                       emit rewindPreview(itemId, info);
                   });
}

void ClaudeAgent::rewind(const QString &itemId, bool conversation, bool files)
{
    const TranscriptItem *it = m_transcript->find(itemId);
    const QString entryId = it ? it->meta.value(QStringLiteral("entryId")).toString() : QString();
    if (!it || it->kind != QLatin1String("user") || entryId.isEmpty()) {
        emit rewindFailed(itemId, QStringLiteral("Only your own messages can be rewound to."));
        return;
    }
    if (m_turnActive || m_unconsumed > 0 || !m_permRequests.isEmpty()) {
        emit rewindFailed(itemId, QStringLiteral("Interrupt the agent first."));
        return;
    }
    const QString text = it->text;
    if (!files) {
        if (conversation)
            rewindConversation(itemId, text, {});
        return;
    }
    controlRequest(QStringLiteral("rewind_files"), {{QStringLiteral("user_message_id"), entryId}},
                   [this, itemId, text, conversation](const QJsonObject &r, const QString &error) {
                       const QString err = error.isEmpty() ? r.value(QStringLiteral("error")).toString() : error;
                       if (!err.isEmpty() || r.value(QStringLiteral("canRewind")).toBool(true) == false) {
                           emit rewindFailed(itemId, QStringLiteral("Couldn't restore files: %1").arg(err.isEmpty() ? QStringLiteral("not possible for this message") : err));
                           return;
                       }
                       // The real restore may not report counts; the dry run did.
                       const QJsonObject counts = r.contains(QStringLiteral("filesChanged")) ? r : m_rewindPreviews.take(itemId);
                       const int n = int(counts.value(QStringLiteral("filesChanged")).toArray().size());
                       const QString summary = n == 0 ? QStringLiteral("Files restored")
                                                      : QStringLiteral("Restored %1 file%2 (+%3 −%4)").arg(n).arg(n == 1 ? QString() : QStringLiteral("s"))
                                                            .arg(counts.value(QStringLiteral("insertions")).toInt()).arg(counts.value(QStringLiteral("deletions")).toInt());
                       if (conversation) {
                           rewindConversation(itemId, text, summary);
                       } else {
                           TranscriptItem s;
                           s.kind = QStringLiteral("system");
                           s.text = QStringLiteral("Rewind: %1 to before “%2”").arg(summary, truncate(text.simplified(), 80));
                           m_transcript->append(s);
                           emit rewound(itemId, text, summary);
                       }
                   });
}

void ClaudeAgent::rewindConversation(const QString &itemId, const QString &text, const QString &summaryPrefix)
{
    const TranscriptItem *it = m_transcript->find(itemId);
    if (!it)
        return;
    const QString parent = parentEntryOf(it->meta.value(QStringLiteral("entryId")).toString());
    // Rewinding to the very first message means starting over; otherwise fork the session at the entry before it.
    bool first = true;
    for (const TranscriptItem &x : m_transcript->items()) {
        if (x.id == itemId)
            break;
        if (x.kind == QLatin1String("user") || x.kind == QLatin1String("assistant"))
            first = false;
    }
    if (parent.isEmpty() && !first) {
        emit rewindFailed(itemId, QStringLiteral("Couldn't find that message in the saved session."));
        return;
    }
    if (parent.isEmpty())
        m_freshNext = true;
    else
        m_resumeAt = parent;
    m_transcript->truncateFrom(itemId);
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    const QString summary = summaryPrefix.isEmpty() ? QStringLiteral("Conversation rewound") : summaryPrefix + QStringLiteral(" · conversation rewound");
    s.text = QStringLiteral("%1 to before “%2” (continuing on a fork; the original session is kept)").arg(summary, truncate(text.simplified(), 80));
    m_transcript->append(s);
    setSummary(lastAssistantText());
    if (m_proc)
        restartProcess(); // relaunch now with --resume-session-at / a fresh session
    emit rewound(itemId, text, summary);
}

// ---------------------------------------------------------------------------
// Live handover (Handover.h)
// ---------------------------------------------------------------------------

namespace {

template <typename K, typename V>
QJsonObject mapToJson(const QHash<K, V> &h)
{
    QJsonObject o;
    for (auto it = h.begin(); it != h.end(); ++it) {
        QString key;
        if constexpr (std::is_same_v<K, int>)
            key = QString::number(it.key());
        else
            key = it.key();
        if constexpr (std::is_same_v<V, QStringList>)
            o.insert(key, QJsonArray::fromStringList(it.value()));
        else
            o.insert(key, it.value());
    }
    return o;
}

} // namespace

QJsonObject ClaudeAgent::handoverState(QList<int> *fds)
{
    QJsonObject s = Agent::handoverState(fds);
    if (m_proc && m_proc->state() == QProcess::Running) {
        int in = -1, out = -1, err = -1;
        QByteArray outData, errData;
        if (m_proc->handoverFds(&in, &out, &err, &outData, &errData)) {
            m_buf += outData;
            m_stderrTail += QString::fromUtf8(errData);
            auto index = [fds](int fd) {
                if (fd < 0)
                    return -1;
                *fds << fd;
                return int(fds->size()) - 1;
            };
            s.insert(QStringLiteral("proc"), QJsonObject{{QStringLiteral("pid"), double(m_proc->processId())},
                                                         {QStringLiteral("in"), index(in)},
                                                         {QStringLiteral("out"), index(out)},
                                                         {QStringLiteral("err"), index(err)}});
        }
    }
    QJsonArray outbox;
    for (const QJsonObject &o : std::as_const(m_outbox))
        outbox << o;
    QJsonObject permRequests;
    for (auto it = m_permRequests.begin(); it != m_permRequests.end(); ++it)
        permRequests.insert(it.key(), it.value());
    s.insert(QStringLiteral("claude"),
             QJsonObject{{QStringLiteral("buf"), QString::fromLatin1(m_buf.toBase64())},
                         {QStringLiteral("stderrTail"), m_stderrTail},
                         {QStringLiteral("stopping"), m_stopping},
                         {QStringLiteral("restarting"), m_restarting},
                         {QStringLiteral("restartAfterTurn"), m_restartAfterTurn},
                         {QStringLiteral("launchedLowPriority"), m_launchedLowPriority},
                         {QStringLiteral("launchedAccount"), m_launchedAccount},
                         {QStringLiteral("relaunchAfterStop"), m_relaunchAfterStop},
                         {QStringLiteral("resumeAt"), m_resumeAt},
                         {QStringLiteral("freshNext"), m_freshNext},
                         {QStringLiteral("requestedMode"), m_requestedMode},
                         {QStringLiteral("bypassReady"), m_bypassReady},
                         {QStringLiteral("outbox"), outbox},
                         {QStringLiteral("initialized"), m_initialized},
                         {QStringLiteral("contextWindowReported"), m_contextWindowReported},
                         {QStringLiteral("unconsumed"), m_unconsumed},
                         {QStringLiteral("turnActive"), m_turnActive},
                         {QStringLiteral("reqSeq"), m_reqSeq},
                         {QStringLiteral("lastTotalCost"), m_lastTotalCost},
                         {QStringLiteral("curMsgId"), m_curMsgId},
                         {QStringLiteral("blockItems"), mapToJson(m_blockItems)},
                         {QStringLiteral("blockTypes"), mapToJson(m_blockTypes)},
                         {QStringLiteral("msgTextItems"), mapToJson(m_msgTextItems)},
                         {QStringLiteral("toolItems"), mapToJson(m_toolItems)},
                         {QStringLiteral("permRequests"), permRequests},
                         {QStringLiteral("pendingEnvelopes"), QJsonArray::fromStringList(m_pendingEnvelopes)},
                         {QStringLiteral("userItemsByText"), mapToJson(m_userItemsByText)},
                         {QStringLiteral("inFlight"), QJsonArray::fromStringList(m_inFlight)},
                         {QStringLiteral("resendAfterRestart"), QJsonArray::fromStringList(m_resendAfterRestart)},
                         {QStringLiteral("turnEndAfterRestart"), m_turnEndAfterRestart},
                         {QStringLiteral("transientError"), m_transientError},
                         {QStringLiteral("transientErrorText"), m_transientErrorText},
                         {QStringLiteral("fallbackTurnOnly"), m_fallbackTurnOnly}});
    return s;
}

void ClaudeAgent::adoptState(const QJsonObject &state, const QList<int> &fds)
{
    Agent::adoptState(state, fds);
    const QJsonObject c = state.value(QStringLiteral("claude")).toObject();
    m_buf = QByteArray::fromBase64(c.value(QStringLiteral("buf")).toString().toLatin1());
    m_stderrTail = c.value(QStringLiteral("stderrTail")).toString();
    m_stopping = c.value(QStringLiteral("stopping")).toBool();
    m_restarting = c.value(QStringLiteral("restarting")).toBool();
    m_restartAfterTurn = c.value(QStringLiteral("restartAfterTurn")).toBool();
    m_launchedLowPriority = c.value(QStringLiteral("launchedLowPriority")).toBool(); // the adopted process keeps its environment
    m_launchedAccount = c.value(QStringLiteral("launchedAccount")).toString(QString::fromLatin1(ClaudeAccounts::kDefault));
    emit claudeAccountChanged();
    m_relaunchAfterStop = c.value(QStringLiteral("relaunchAfterStop")).toBool();
    m_resumeAt = c.value(QStringLiteral("resumeAt")).toString();
    m_freshNext = c.value(QStringLiteral("freshNext")).toBool();
    m_requestedMode = c.value(QStringLiteral("requestedMode")).toString();
    m_bypassReady = c.value(QStringLiteral("bypassReady")).toBool();
    for (const auto &v : c.value(QStringLiteral("outbox")).toArray())
        m_outbox << v.toObject();
    m_initialized = c.value(QStringLiteral("initialized")).toBool();
    m_contextWindowReported = c.value(QStringLiteral("contextWindowReported")).toBool();
    m_unconsumed = c.value(QStringLiteral("unconsumed")).toInt();
    m_turnActive = c.value(QStringLiteral("turnActive")).toBool();
    m_inFlight = c.value(QStringLiteral("inFlight")).toVariant().toStringList();
    m_resendAfterRestart = c.value(QStringLiteral("resendAfterRestart")).toVariant().toStringList();
    m_turnEndAfterRestart = c.value(QStringLiteral("turnEndAfterRestart")).toBool();
    m_transientError = c.value(QStringLiteral("transientError")).toBool();
    m_fallbackTurnOnly = c.value(QStringLiteral("fallbackTurnOnly")).toBool();
    m_transientErrorText = c.value(QStringLiteral("transientErrorText")).toString();
    m_reqSeq = c.value(QStringLiteral("reqSeq")).toInt();
    m_lastTotalCost = c.value(QStringLiteral("lastTotalCost")).toDouble();
    m_curMsgId = c.value(QStringLiteral("curMsgId")).toString();
    const QJsonObject blockItems = c.value(QStringLiteral("blockItems")).toObject();
    for (auto it = blockItems.begin(); it != blockItems.end(); ++it)
        m_blockItems.insert(it.key().toInt(), it.value().toString());
    const QJsonObject blockTypes = c.value(QStringLiteral("blockTypes")).toObject();
    for (auto it = blockTypes.begin(); it != blockTypes.end(); ++it)
        m_blockTypes.insert(it.key().toInt(), it.value().toString());
    const QJsonObject msgTextItems = c.value(QStringLiteral("msgTextItems")).toObject();
    for (auto it = msgTextItems.begin(); it != msgTextItems.end(); ++it)
        m_msgTextItems.insert(it.key(), it.value().toVariant().toStringList());
    const QJsonObject toolItems = c.value(QStringLiteral("toolItems")).toObject();
    for (auto it = toolItems.begin(); it != toolItems.end(); ++it)
        m_toolItems.insert(it.key(), it.value().toString());
    const QJsonObject permRequests = c.value(QStringLiteral("permRequests")).toObject();
    for (auto it = permRequests.begin(); it != permRequests.end(); ++it)
        m_permRequests.insert(it.key(), it.value().toObject());
    m_pendingEnvelopes = c.value(QStringLiteral("pendingEnvelopes")).toVariant().toStringList();
    const QJsonObject userItems = c.value(QStringLiteral("userItemsByText")).toObject();
    for (auto it = userItems.begin(); it != userItems.end(); ++it)
        m_userItemsByText.insert(it.key(), it.value().toString());

    const QJsonObject proc = state.value(QStringLiteral("proc")).toObject();
    auto fd = [&](const char *key) {
        const int i = proc.value(QLatin1String(key)).toInt(-1);
        return i >= 0 && i < fds.size() ? fds.at(i) : -1;
    };
    if (!proc.isEmpty() && fd("out") >= 0) {
        m_proc = new AgentProcess(this);
        connectProcess();
        m_proc->adopt(qint64(proc.value(QStringLiteral("pid")).toDouble()), fd("in"), fd("out"), fd("err"));
        QTimer::singleShot(0, this, &ClaudeAgent::onStdout); // complete lines the other instance hadn't handled
        if (m_stopping || m_restarting) {
            // Its stdin is already closed; the other instance's terminate / kill timers didn't come along.
            QPointer<AgentProcess> p = m_proc;
            QTimer::singleShot(1500, this, [p] { if (p && p->state() != QProcess::NotRunning) p->terminate(); });
            QTimer::singleShot(5000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->kill(); });
        }
    } else if (!outageRetryPending() && (m_status == QLatin1String("busy") || m_status == QLatin1String("waiting") || m_status == QLatin1String("starting"))) {
        setStatus(QStringLiteral("stopped"), QStringLiteral("Stopped"));
    }
}
