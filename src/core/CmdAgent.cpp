#include "CmdAgent.h"
#include <QSet>
#include <QUuid>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include "AgentUtil.h"
#include "AppController.h"
#include "Capabilities.h"
#include "OrchestrationHub.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QProcessEnvironment>
#include <QTimer>

#include <csignal>
#include <utility>

using namespace AgentUtil;

CmdAgent::CmdAgent(const QString &id, const Options &opts, QObject *parent)
    : Agent(id, opts, parent)
{
    if (!m_opts.resumeSessionId.isEmpty() && !m_opts.forkSession)
        m_sessionId = m_opts.resumeSessionId;
    m_status = QStringLiteral("idle");
    m_statusText = QStringLiteral("Idle");
}

CmdAgent::~CmdAgent()
{
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        // Give the run a moment to wind down (and clean up its own child processes).
        m_proc->disconnect(this);
        ::kill(pid_t(m_proc->processId()), SIGINT);
        if (!m_proc->waitForFinished(1500)) {
            m_proc->terminate();
            if (!m_proc->waitForFinished(700))
                m_proc->kill();
        }
    }
}

bool CmdAgent::waitForExit(int msecs)
{
    if (!m_proc || m_proc->state() == QProcess::NotRunning)
        return true;
    m_proc->disconnect(this);
    return m_proc->waitForFinished(msecs);
}

void CmdAgent::releaseProcess()
{
    AgentProcess::reapAsync(m_proc);
    m_proc = nullptr;
}

void CmdAgent::terminateProcess(bool force)
{
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->disconnect(this);
        force ? m_proc->kill() : m_proc->terminate();
    }
}

bool CmdAgent::loadHistory()
{
    // Load an existing transcript (grab / resume / restore) so the history is visible.
    QString path = m_opts.transcriptPath;
    if (path.isEmpty() && !m_opts.resumeSessionId.isEmpty())
        path = findCmdTranscript(m_opts.resumeSessionId);
    if (path.isEmpty() || m_transcript->count() > 0)
        return false;
    // Transcripts can be large: parse them off the GUI thread.
    const QString cwd = m_opts.cwd;
    return loadHistoryInBackground([path, cwd] { return loadCmdTranscript(path, cwd); });
}

void CmdAgent::start()
{
    if (loadHistory()) {
        TranscriptItem sys;
        sys.kind = QStringLiteral("system");
        sys.text = m_opts.forkSession ? QStringLiteral("Forked from session %1").arg(m_opts.resumeSessionId)
                                      : QStringLiteral("Resumed session %1").arg(m_opts.resumeSessionId);
        m_transcript->append(sys);
    }
    if (!ensureBox()) // basebox: in its box or not at all (Boxes.h)
        return;
    if (!AppController::instance()->cmdAvailable()) {
        setError(QStringLiteral("Command Code (`cmd`) was not found on PATH"));
        return;
    }
    setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    if (!m_opts.task.isEmpty() && m_opts.role != QLatin1String("worker"))
        send(m_opts.task);
}

void CmdAgent::resume()
{
    if (startIfQueued())
        return;
    if (m_status == QLatin1String("stopped") || m_status == QLatin1String("error"))
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    releaseDeferred();
    flushPending();
}

QStringList CmdAgent::pendingUserMessages() const
{
    QStringList out;
    for (const QString &t : m_pending)
        if (!t.startsWith(QLatin1String("<side-channel")))
            out << t;
    return out;
}

QStringList CmdAgent::pendingDeliveries() const
{
    QStringList out = m_deferred;
    for (const QString &t : m_pending)
        if (t.startsWith(QLatin1String("<side-channel")))
            out << t;
    if (m_hub)
        out << m_hub->inflightTexts(m_id); // handed to the running loop, not read yet
    return out;
}

void CmdAgent::send(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return;
    startIfQueued(); // a message to a queued agent starts it: the task first, then this
    m_turnInterrupted = false;
    compactIfRequested(t);
    if (t == QLatin1String("/clear")) {
        // The CLI would hand it to the model as a prompt (and the next run resumes the same session).
        TranscriptItem it;
        it.kind = QStringLiteral("user");
        it.text = t;
        m_transcript->append(it);
        if (m_proc) {
            m_clearAfterRun = true;
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("Context will be cleared when the current run ends");
            m_transcript->append(s);
        } else {
            startNewSession();
        }
        touch();
        return;
    }
    TranscriptItem it;
    it.kind = QStringLiteral("user");
    it.text = t;
    if (m_proc)
        it.meta[QStringLiteral("queued")] = true;
    const QString itemId = m_transcript->append(it);
    if (m_proc)
        m_userItems.insert(t, itemId);
    submit(t, true);
    if (m_userStopped) {
        releaseDeferred();
        flushPending(); // submit() held it while stopped
    }
    touch();
}

void CmdAgent::deliver(const QString &text)
{
    submit(text, false);
}

void CmdAgent::submit(const QString &text, bool fromUser)
{
    Q_UNUSED(fromUser)
    m_turnInterrupted = false;
    if (!m_proc) {
        m_pending << text;
        flushPending();
        return;
    }
    // A run is active: push into the agent loop via the mod (not into a compaction's stand-in turn: after it).
    if (!m_compactRun && m_hub && m_hub->pushToMod(m_id, text))
        return;
    m_pending << text;
    setQueuedCount(int(m_pending.size()));
}

void CmdAgent::requeue(const QStringList &texts)
{
    if (texts.isEmpty())
        return;
    if (m_userStopped) {
        // Hold until the user resumes the agent.
        m_deferred << texts;
        setQueuedCount(int(m_deferred.size()));
        return;
    }
    m_pending << texts;
    setQueuedCount(int(m_pending.size()));
    if (!m_proc)
        flushPending();
    else
        pushPendingToMod();
}

void CmdAgent::compact()
{
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    if (m_proc) {
        if (m_hub && m_hub->requestModCompact(m_id)) {
            s.text = QStringLiteral("Compacting context after the current run…");
            m_transcript->append(s);
        }
        return;
    }
    // Idle: run a trivial turn and let the mod compact the session when it ends.
    s.text = QStringLiteral("Compacting context…");
    m_transcript->append(s);
    m_compactRun = true;
    startRun(QStringLiteral("(The user requested a context compaction. Reply with just: ok)"));
}

void CmdAgent::compactFinished(bool ok, const QString &error)
{
    TranscriptItem s;
    s.kind = ok ? QStringLiteral("system") : QStringLiteral("error");
    s.text = ok ? QStringLiteral("Context compacted") : QStringLiteral("Compaction failed: %1").arg(error);
    m_transcript->append(s);
    if (ok)
        noteCompacted();
}

void CmdAgent::markConsumed(const QStringList &texts)
{
    for (const QString &t : texts) {
        const QString itemId = m_userItems.take(t.trimmed());
        if (!itemId.isEmpty())
            m_transcript->update(itemId, [](TranscriptItem &it) { it.meta.remove(QStringLiteral("queued")); });
    }
}

void CmdAgent::pushPendingToMod()
{
    if (!m_proc || m_pending.isEmpty() || !m_hub)
        return;
    QStringList rest;
    for (const QString &t : std::as_const(m_pending))
        if (!m_hub->pushToMod(m_id, t))
            rest << t;
    m_pending = rest;
    setQueuedCount(int(m_pending.size()));
}

void CmdAgent::setPermissionMode(const QString &mode)
{
    const bool changed = mode != m_opts.permissionMode;
    Agent::setPermissionMode(mode);
    if (m_hub)
        m_hub->modPermissionModeChanged(m_id, mode);
    if (!changed || !m_proc)
        return; // the next run resumes the session in the new mode
    if (mode == QLatin1String("yolo")) {
        // The mod stops asking right away; let through what is already waiting too.
        for (const QString &rid : m_permItems.keys())
            respondPermission(rid, QStringLiteral("allow"));
    }
    if (m_runMode == QLatin1String("plan") && mode != QLatin1String("plan")) {
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Command Code stays in plan mode until this run ends; the next run uses %1").arg(mode);
        m_transcript->append(s);
    }
}

void CmdAgent::flushPending()
{
    if (m_proc || m_pending.isEmpty() || m_userStopped)
        return;
    if (outageRetryPending())
        cancelOutageRetry(); // this run goes now instead (and is retried if the API is still down)
    const QString prompt = m_pending.join(QStringLiteral("\n\n"));
    m_pending.clear();
    setQueuedCount(0);
    for (auto it = m_userItems.begin(); it != m_userItems.end(); ++it)
        m_transcript->update(it.value(), [](TranscriptItem &t) { t.meta.remove(QStringLiteral("queued")); });
    m_userItems.clear();
    startRun(prompt);
}

// The permission flag of a run.
static QStringList modeArgs(const QString &mode, bool withMod)
{
    if (mode == QLatin1String("plan"))
        return {QStringLiteral("--plan")};
    if (mode == QLatin1String("yolo") || withMod)
        return {QStringLiteral("--yolo")}; // the mod gates mutating tools for ask / accept-edits
    if (mode == QLatin1String("accept-edits"))
        return {QStringLiteral("--accept-edits")};
    return {};
}

QStringList CmdAgent::btwPrefixArgs() const
{
    // What shapes the session's prompt prefix, as its runs get it: the mod (team tools and system prompt), the
    // permission flag, effort and expert skills. A side question with the same reads the session's prompt cache.
    auto *app = AppController::instance();
    OrchestrationHub *hub = app->hub();
    const bool withMod = hub && !hub->socketPath().isEmpty() && !hub->modPath().isEmpty();
    QStringList args;
    if (withMod)
        args << QStringLiteral("--mod") << hub->modPath();
    args << modeArgs(m_opts.permissionMode, withMod);
    if (!m_opts.effort.isEmpty())
        args << QStringLiteral("--effort") << m_opts.effort;
    const QString expertDir = hub ? hub->sessionExpertDir(this)
                              : app->workspace()->expertHasSkills(m_opts.expertId) ? app->workspace()->expertDir(m_opts.expertId) : QString();
    if (!expertDir.isEmpty())
        args << QStringLiteral("--skill") << expertDir + QStringLiteral("/skills");
    // Only the chosen installed skills (the expert's own, above, always load). MCP servers can't be chosen per process here.
    const QVariantMap caps = hub ? hub->sessionCapabilities(this) : app->resolveCapabilities(m_opts);
    if (Capabilities::restricts(caps, QStringLiteral("skills"))) {
        args << QStringLiteral("--no-skills");
        const QString project = app->workspace()->projectFor(m_opts.cwd);
        for (const QString &id : Capabilities::ids(caps, QStringLiteral("skills"))) {
            const QString path = Capabilities::skillPath(id, m_opts.cwd, project.isEmpty() ? m_opts.cwd : project);
            if (!path.isEmpty())
                args << QStringLiteral("--skill") << path;
        }
    }
    return args;
}

void CmdAgent::startRun(const QString &prompt)
{
    auto *app = AppController::instance();
    if (!ensureBox()) { // basebox: in its box or not at all (Boxes.h)
        if (m_hub)
            m_hub->agentFailed(this, m_lastError);
        return;
    }
    if (!app->cmdAvailable()) {
        setError(QStringLiteral("Command Code (`cmd`) was not found on PATH"));
        if (m_hub)
            m_hub->agentFailed(this, QStringLiteral("Command Code is not installed"));
        return;
    }
    OrchestrationHub *hub = app->hub();
    const QString resumeId = !m_sessionId.isEmpty() ? m_sessionId : m_opts.resumeSessionId;
    // A new conversation gets the current prompt, tools and expert skills; the mod asks for the prompt and tools on
    // every run, and later runs of the conversation get the same ones (OrchestrationHub::sessionSystemPrompt).
    if (resumeId.isEmpty() && hub)
        hub->resetSessionPrefix(this);

    QStringList args = {QStringLiteral("-p"), QStringLiteral("--output-format"), QStringLiteral("json"),
                        QStringLiteral("--skip-onboarding"), QStringLiteral("--no-auto-update"), QStringLiteral("--trust")};
    args << btwPrefixArgs(); // mod, permission flag, effort, skills
    m_runMode = m_opts.permissionMode;
    if (!m_opts.model.isEmpty())
        args << QStringLiteral("--model") << m_opts.model;

    if (!resumeId.isEmpty()) {
        args << QStringLiteral("--resume") << resumeId;
        if (m_opts.forkSession && m_sessionId.isEmpty())
            args << QStringLiteral("--fork-session");
    } else if (!m_opts.name.isEmpty()) {
        args << QStringLiteral("--name") << m_opts.name;
    }

    m_proc = new AgentProcess(this);
    m_proc->setProgram(app->cmdPath());
    m_proc->setArguments(args);
    m_proc->setWorkingDirectory(m_opts.cwd);
    QProcessEnvironment env = agentEnvironment();
    env.insert(QStringLiteral("ORCH_AGENT_ID"), m_id);
    if (hub) {
        env.insert(QStringLiteral("ORCH_SOCKET"), hub->socketPath());
        env.insert(QStringLiteral("ORCH_TOKEN"), hub->tokenFor(m_id));
    }
    env.insert(QStringLiteral("ORCH_SCREENSHOT_DIR"), app->workspace()->screenshotDir(m_opts.cwd));
    env.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
    env.insert(QStringLiteral("ORCH_PERMISSION_MODE"), m_opts.permissionMode);
    if (m_compactRun)
        env.insert(QStringLiteral("ORCH_COMPACT"), QStringLiteral("1"));
    m_proc->setProcessEnvironment(env);

    connectProcess();

    m_buf.clear();
    m_stderrTail.clear();
    m_gotResult = false;
    m_transientError.clear();
    m_interrupted = false;
    m_stopRequested = false;
    m_finalText.clear();
    m_textItem.clear();
    m_thinkingItem.clear();
    m_toolItems.clear();

    setStatus(QStringLiteral("busy"), QStringLiteral("Starting Command Code…"));
    AgentProcess *proc = m_proc;
    proc->start(); // may fail synchronously (errorOccurred clears m_proc)
    if (m_proc != proc)
        return;
    m_proc->write(prompt.toUtf8());
    m_proc->closeWriteChannel();
    m_firstRun = false;
}

void CmdAgent::connectProcess()
{
    connect(m_proc, &AgentProcess::readyReadStandardOutput, this, &CmdAgent::onStdout);
    connect(m_proc, &AgentProcess::readyReadStandardError, this, [this] {
        noteOutput();
        m_stderrTail += QString::fromUtf8(m_proc->readAllStandardError());
        if (m_stderrTail.size() > 4000)
            m_stderrTail = m_stderrTail.right(4000);
    });
    connect(m_proc, &AgentProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart && m_proc) {
            const QString err = QStringLiteral("Failed to start cmd: %1").arg(m_proc->errorString());
            m_proc->deleteLater();
            m_proc = nullptr;
            setError(err);
            if (m_hub)
                m_hub->agentFailed(this, err);
        }
    });
    connect(m_proc, &AgentProcess::finished, this, [this](int code, QProcess::ExitStatus) { finishRun(code); });
}

void CmdAgent::finishRun(int exitCode)
{
    if (!m_proc)
        return;
    onStdout();
    m_proc->deleteLater();
    m_proc = nullptr;

    // Unanswered permission prompts die with the process.
    for (auto it = m_permItems.begin(); it != m_permItems.end(); ++it)
        m_transcript->update(it.value(), [](TranscriptItem &t) {
            if (t.permissionState == QLatin1String("pending"))
                t.permissionState = QStringLiteral("denied");
        });
    m_permItems.clear();
    setPendingPermissions(0);

    for (const auto &id : m_toolItems) {
        const TranscriptItem *t = m_transcript->find(id);
        if (t && t->toolStatus == QLatin1String("running"))
            m_transcript->update(id, [](TranscriptItem &x) { x.toolStatus = QStringLiteral("error"); });
    }
    if (!m_textItem.isEmpty())
        m_transcript->update(m_textItem, [](TranscriptItem &t) { t.streaming = false; });
    if (!m_thinkingItem.isEmpty())
        m_transcript->update(m_thinkingItem, [](TranscriptItem &t) { t.streaming = false; });

    if (m_hub)
        m_hub->agentRunEnded(this);
    syncEntryIds();

    const bool stopped = m_stopRequested;
    const bool userStopped = m_userStopped;
    if (!m_gotResult && !m_interrupted && !stopped && exitCode != 0) {
        QString err = m_stderrTail.trimmed().section(QLatin1Char('\n'), -3);
        if (err.isEmpty())
            err = QStringLiteral("cmd exited with code %1").arg(exitCode);
        if (!m_compactRun && handUsageLimitToParent(err))
            return;
        // A failed run carries on after a wait: on and on through an outage, a few times after a crash.
        if (!userStopped && !m_compactRun && retryAfterOutage(err, isTransientApiError(err) ? -1 : 3))
            return;
        TranscriptItem e;
        e.kind = QStringLiteral("error");
        e.text = err;
        m_transcript->append(e);
        setError(err);
        if (m_hub)
            m_hub->agentFailed(this, err);
        return;
    }
    if (m_interrupted && !m_gotResult) {
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Interrupted");
        m_transcript->append(s);
        if (m_hub && !stopped)
            m_hub->agentFailed(this, QStringLiteral("interrupted by the user"));
    }
    if (stopped) {
        setStatus(QStringLiteral("stopped"), QStringLiteral("Stopped"));
        if (m_hub)
            m_hub->agentStopped(this);
        return;
    }
    if (m_gotResult && !m_transientError.isEmpty() && !m_interrupted && !userStopped && !m_compactRun && retryAfterOutage(m_transientError))
        return; // the turn goes on after the wait: not finished yet
    if (m_gotResult && m_transientError.isEmpty())
        outageOver();
    setStatus(QStringLiteral("idle"), limitBlocked() ? QStringLiteral("Usage limit") : QStringLiteral("Idle"));
    if (std::exchange(m_clearAfterRun, false))
        startNewSession();
    // Reset before emitting: handlers may start the next run (e.g. compact()).
    const bool wasCompactRun = std::exchange(m_compactRun, false);
    if (m_gotResult && !wasCompactRun)
        emit turnFinished(m_finalText);
    flushPending();
}

void CmdAgent::continueAfterOutage()
{
    if (m_proc || m_userStopped)
        return;
    m_pending.prepend(QStringLiteral("Continue where you left off."));
    flushPending();
}

void CmdAgent::interrupt()
{
    if (!m_proc && outageRetryPending()) {
        cancelOutageRetry();
        noteInterrupt();
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Stopped retrying");
        m_transcript->append(s);
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
        emit turnFinished(m_finalText);
        flushPending();
        return;
    }
    if (!m_proc)
        return;
    if (!m_stopRequested)
        noteInterrupt();
    m_interrupted = true;
    // Unblock anything the run is waiting on, so it can actually wind down.
    for (const QString &rid : m_permItems.keys())
        respondPermission(rid, QStringLiteral("deny"), QStringLiteral("Interrupted"));
    ::kill(pid_t(m_proc->processId()), SIGINT);
    QPointer<AgentProcess> p = m_proc;
    QTimer::singleShot(3000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->terminate(); });
    QTimer::singleShot(7000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->kill(); });
    setStatus(QStringLiteral("busy"), QStringLiteral("Interrupting…"));
}

void CmdAgent::stop()
{
    m_userStopped = true;
    m_deferred << m_pending; // keep undelivered messages for resume()
    m_pending.clear();
    setQueuedCount(0);
    if (!m_proc) {
        setStatus(QStringLiteral("stopped"), QStringLiteral("Stopped"));
        if (m_hub)
            m_hub->agentStopped(this);
        return;
    }
    m_stopRequested = true;
    interrupt();
    setStatus(QStringLiteral("busy"), QStringLiteral("Stopping…"));
}

void CmdAgent::setModel(const QString &model)
{
    setModelValue(model); // applies from the next run
}

QVariantMap CmdAgent::interactiveCommand() const
{
    QVariantMap m = Agent::interactiveCommand();
    m[QStringLiteral("program")] = AppController::instance()->cmdPath();
    return m;
}

void CmdAgent::modPermissionRequest(const QString &requestId, const QString &toolName, const QJsonObject &input)
{
    if (m_opts.permissionMode == QLatin1String("yolo")) {
        // Yolo means no prompts: a request that was already on its way when the mode changed is let through.
        if (m_hub)
            m_hub->answerModPermission(m_id, requestId, true, {});
        return;
    }
    TranscriptItem p;
    fillTool(p, toolName, input, m_opts.cwd);
    p.kind = QStringLiteral("permission");
    p.requestId = requestId;
    p.permissionState = QStringLiteral("pending");
    p.toolStatus.clear();
    m_permItems.insert(requestId, m_transcript->append(p));
    setPendingPermissions(int(m_permItems.size()));
    setStatus(QStringLiteral("waiting"), QStringLiteral("Waiting for permission · %1").arg(toolName));
    bumpUnread();
    emit permissionRequested(requestId);
}

void CmdAgent::respondPermission(const QString &requestId, const QString &decision, const QString &message)
{
    const QString itemId = m_permItems.take(requestId);
    if (itemId.isEmpty()) {
        Agent::respondPermission(requestId, decision, message); // app-level approval cards
        return;
    }
    const bool allow = decision != QLatin1String("deny");
    m_transcript->update(itemId, [&](TranscriptItem &t) {
        t.permissionState = allow ? QStringLiteral("allowed") : QStringLiteral("denied");
    });
    if (decision == QLatin1String("allowAlways") && m_opts.permissionMode == QLatin1String("ask")) {
        // Closest equivalent: stop asking about edits for this session.
        const TranscriptItem *it = m_transcript->find(itemId);
        if (it && (it->toolKind == QLatin1String("edit") || it->toolKind == QLatin1String("write")))
            setPermissionMode(QStringLiteral("accept-edits"));
        else
            setPermissionMode(QStringLiteral("yolo"));
    }
    if (m_hub)
        m_hub->answerModPermission(m_id, requestId, allow, message);
    setPendingPermissions(int(m_permItems.size()));
    if (m_permItems.isEmpty() && m_proc)
        setStatus(QStringLiteral("busy"), QStringLiteral("Working…"));
}

// ---------------------------------------------------------------------------
// NDJSON event stream
// ---------------------------------------------------------------------------

void CmdAgent::onStdout()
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
        if (line.isEmpty() || line.at(0) != '{')
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line.toByteArray());
        if (!doc.isObject())
            continue;
        const QJsonObject o = doc.object();
        const QString type = o.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("event"))
            handleEvent(o.value(QStringLiteral("event")).toObject());
        else if (type == QLatin1String("result"))
            handleResult(o);
    }
}

void CmdAgent::syncAssistant(const QJsonArray &content, bool final)
{
    if (m_compactRun)
        return;
    QString text, thinking;
    for (const auto &v : content) {
        const QJsonObject b = v.toObject();
        const QString t = b.value(QStringLiteral("type")).toString();
        if (t == QLatin1String("text"))
            text += b.value(QStringLiteral("text")).toString();
        else if (t == QLatin1String("thinking"))
            thinking += b.value(QStringLiteral("thinking")).toString();
        else if (t == QLatin1String("tool_use") && final) {
            const QString callId = b.value(QStringLiteral("id")).toString();
            if (!m_toolItems.contains(callId)) {
                TranscriptItem it;
                fillTool(it, b.value(QStringLiteral("name")).toString(), b.value(QStringLiteral("input")).toObject(), m_opts.cwd);
                it.meta[QStringLiteral("toolUseId")] = callId;
                m_toolItems.insert(callId, m_transcript->append(it));
            }
        }
    }
    if (!thinking.trimmed().isEmpty()) {
        if (m_thinkingItem.isEmpty()) {
            TranscriptItem it;
            it.kind = QStringLiteral("thinking");
            it.streaming = true;
            m_thinkingItem = m_transcript->append(it);
        }
        m_transcript->update(m_thinkingItem, [&](TranscriptItem &t) {
            t.text = thinking;
            t.streaming = !final;
        });
    }
    if (!text.trimmed().isEmpty()) {
        if (m_textItem.isEmpty()) {
            TranscriptItem it;
            it.kind = QStringLiteral("assistant");
            it.streaming = true;
            m_textItem = m_transcript->append(it);
        }
        m_transcript->update(m_textItem, [&](TranscriptItem &t) {
            t.text = text;
            t.streaming = !final;
        });
        if (final)
            setSummary(text);
    }
}

void CmdAgent::handleEvent(const QJsonObject &ev)
{
    const QString t = ev.value(QStringLiteral("type")).toString();
    if (t == QLatin1String("run_start")) {
        const QString sid = ev.value(QStringLiteral("sessionId")).toString();
        if (!sid.isEmpty())
            setSessionId(sid);
        if (m_transcript->count() == 0 || m_status == QLatin1String("busy")) {
            // first run: add a session header once
            bool hasHeader = false;
            for (const auto &it : m_transcript->items())
                if (it.kind == QLatin1String("system")) {
                    hasHeader = true;
                    break;
                }
            if (!hasHeader) {
                TranscriptItem s;
                s.kind = QStringLiteral("system");
                s.text = QStringLiteral("Command Code session · %1").arg(AppController::instance()->shortenPath(m_opts.cwd));
                m_transcript->insertFront(s);
            }
        }
        setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
    } else if (t == QLatin1String("message_start")) {
        m_textItem.clear();
        m_thinkingItem.clear();
    } else if (t == QLatin1String("model_request_start")) {
        const QString model = ev.value(QStringLiteral("model")).toString();
        if (!model.isEmpty() && m_opts.model.isEmpty())
            setModelValue(model);
        if (m_permItems.isEmpty())
            setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
    } else if (t == QLatin1String("message_update")) {
        syncAssistant(ev.value(QStringLiteral("content")).toArray(), false);
        if (m_permItems.isEmpty() && !m_textItem.isEmpty())
            setStatus(QStringLiteral("busy"), QStringLiteral("Writing…"));
    } else if (t == QLatin1String("thinking_end")) {
        // carries the full thinking text in some versions
        const QString text = ev.value(QStringLiteral("thinking")).toString();
        if (!text.trimmed().isEmpty()) {
            if (m_thinkingItem.isEmpty()) {
                TranscriptItem it;
                it.kind = QStringLiteral("thinking");
                m_thinkingItem = m_transcript->append(it);
            }
            m_transcript->update(m_thinkingItem, [&](TranscriptItem &x) {
                x.text = text;
                x.streaming = false;
            });
        }
    } else if (t == QLatin1String("message_end")) {
        syncAssistant(ev.value(QStringLiteral("content")).toArray(), true);
        touch();
        bumpUnread();
    } else if (t == QLatin1String("tool_queued")) {
        const QString callId = ev.value(QStringLiteral("toolCallId")).toString();
        const QString name = ev.value(QStringLiteral("toolName")).toString();
        const QJsonObject input = ev.value(QStringLiteral("input")).toObject();
        if (!m_toolItems.contains(callId)) {
            TranscriptItem it;
            fillTool(it, name, input, m_opts.cwd);
            it.meta[QStringLiteral("toolUseId")] = callId;
            m_toolItems.insert(callId, m_transcript->append(it));
        } else {
            m_transcript->update(m_toolItems.value(callId), [&](TranscriptItem &it) { fillTool(it, name, input, m_opts.cwd); });
        }
    } else if (t == QLatin1String("tool_running")) {
        const QString name = ev.value(QStringLiteral("toolName")).toString();
        const TranscriptItem *it = m_transcript->find(m_toolItems.value(ev.value(QStringLiteral("toolCallId")).toString()));
        if (m_permItems.isEmpty())
            setStatus(QStringLiteral("busy"), QStringLiteral("%1 %2").arg(name, it ? it->toolSummary.left(60) : QString()));
    } else if (t == QLatin1String("tool_update")) {
        const QString id = m_toolItems.value(ev.value(QStringLiteral("toolCallId")).toString());
        const QString partial = contentText(ev.value(QStringLiteral("partial")));
        if (!id.isEmpty() && !partial.isEmpty())
            m_transcript->update(id, [&](TranscriptItem &it) { it.toolOutput = truncate(partial, 40000); });
    } else if (t == QLatin1String("tool_completed") || t == QLatin1String("tool_errored")
               || t == QLatin1String("tool_hook_blocked") || t == QLatin1String("tool_denied")) {
        const QString id = m_toolItems.value(ev.value(QStringLiteral("toolCallId")).toString());
        if (id.isEmpty())
            return;
        QString out;
        if (t == QLatin1String("tool_completed"))
            out = contentText(ev.value(QStringLiteral("result")));
        else if (t == QLatin1String("tool_errored"))
            out = ev.value(QStringLiteral("error")).isString() ? ev.value(QStringLiteral("error")).toString() : contentText(ev.value(QStringLiteral("error")));
        else
            out = ev.value(QStringLiteral("hookOutput")).toString();
        const QString status = t == QLatin1String("tool_completed") ? QStringLiteral("done")
                               : t == QLatin1String("tool_errored")  ? QStringLiteral("error")
                                                                     : QStringLiteral("denied");
        m_transcript->update(id, [&](TranscriptItem &it) {
            it.toolOutput = truncate(out, 40000);
            it.toolStatus = status;
        });
        if (m_permItems.isEmpty())
            setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
    } else if (t == QLatin1String("turn_end")) {
        const QJsonObject u = ev.value(QStringLiteral("usage")).toObject();
        const qint64 in = u.value(QStringLiteral("inputTokens")).toInteger();
        addUsage(0, in, u.value(QStringLiteral("outputTokens")).toInteger(), in);
    } else if (t == QLatin1String("compaction_start")) {
        setStatus(QStringLiteral("busy"), QStringLiteral("Compacting context…"));
    } else if (t == QLatin1String("compaction_done")) {
        // reported via the mod's "compacted" message (covers manual compaction too)
    } else if (t == QLatin1String("api_retry")) {
        setStatus(QStringLiteral("busy"), QStringLiteral("Retrying API request…"));
    } else if (t == QLatin1String("mod_error")) {
        TranscriptItem e;
        e.kind = QStringLiteral("error");
        e.text = QStringLiteral("Mod error (%1): %2").arg(ev.value(QStringLiteral("hook")).toString(), ev.value(QStringLiteral("error")).toString());
        m_transcript->append(e);
    } else if (t == QLatin1String("notice")) {
        const QString text = ev.value(QStringLiteral("message")).toString();
        const QString level = ev.value(QStringLiteral("level")).toString();
        if (level == QLatin1String("warning") || level == QLatin1String("error")) {
            TranscriptItem s;
            s.kind = level == QLatin1String("error") ? QStringLiteral("error") : QStringLiteral("system");
            s.text = text;
            m_transcript->append(s);
        }
    } else if (t == QLatin1String("session_titled")) {
        const QString title = ev.value(QStringLiteral("title")).toString();
        if (!title.isEmpty())
            setSummary(title);
    }
}

void CmdAgent::handleResult(const QJsonObject &res)
{
    m_gotResult = true;
    const QString sid = res.value(QStringLiteral("sessionId")).toString();
    if (!sid.isEmpty())
        setSessionId(sid);
    m_finalText = res.value(QStringLiteral("finalText")).toString();
    const QString subtype = res.value(QStringLiteral("subtype")).toString();
    const QJsonObject u = res.value(QStringLiteral("usage")).toObject();

    if (m_compactRun)
        return;
    if (subtype == QLatin1String("error")) {
        const QString err = res.value(QStringLiteral("error")).toString();
        if (isTransientApiError(err.isEmpty() ? m_stderrTail : err)) {
            m_transientError = err.isEmpty() ? m_stderrTail.trimmed().section(QLatin1Char('\n'), -1) : err;
            if (outageAttempts() > 0)
                return; // still down: no repeat of the same error in the transcript
        }
    }
    TranscriptItem r;
    r.kind = QStringLiteral("result");
    r.meta[QStringLiteral("durationMs")] = res.value(QStringLiteral("durationMs")).toInteger();
    r.meta[QStringLiteral("inputTokens")] = u.value(QStringLiteral("inputTokens")).toInteger();
    r.meta[QStringLiteral("outputTokens")] = u.value(QStringLiteral("outputTokens")).toInteger();
    r.meta[QStringLiteral("subtype")] = subtype;
    m_transcript->append(r);
    addUsage(0, 0, 0, 0, 1);

    if (subtype == QLatin1String("error")) {
        TranscriptItem e;
        e.kind = QStringLiteral("error");
        e.text = res.value(QStringLiteral("error")).toString();
        if (e.text.isEmpty())
            e.text = m_stderrTail.trimmed().section(QLatin1Char('\n'), -3);
        m_transcript->append(e);
        setLimitBlocked(role() == QLatin1String("worker") && !parentId().isEmpty() && isUsageLimitError(e.text));
    } else {
        setLimitBlocked(false);
        if (subtype == QLatin1String("max_turns")) {
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("Stopped after reaching the turn limit");
            m_transcript->append(s);
        }
    }
    if (!m_finalText.isEmpty())
        setSummary(m_finalText);
}

// ---------------------------------------------------------------------------
// Rewind
//
// Command Code keeps the conversation as a tree of entries (id/parentId) in
// ~/.commandcode/projects/<project>/<session>.jsonl, and backs up every file its
// edit tools touch per turn (<session>.checkpoints.jsonl + ~/.commandcode/file-history/
// <session>/<hash>). Its own /rewind restores those backups and branches the tree;
// headless runs can't do that, so the app does the same from the files:
//  - files: put back the earliest backup of every file changed since the message
//  - conversation: write a new session branched just before the message (like
//    Command Code's fork) and continue there; the original session is untouched.
// ---------------------------------------------------------------------------

namespace {
struct CmdEntry {
    QJsonObject raw;
    QString id, parentId, type, role, source, text;
    qint64 createdAt = 0;
};

QString cmdMessageText(const QJsonObject &msg)
{
    const QJsonValue c = msg.value(QStringLiteral("content"));
    if (c.isString())
        return c.toString();
    QStringList parts;
    for (const QJsonValue &b : c.toArray())
        if (b.toObject().value(QStringLiteral("type")).toString() == QLatin1String("text"))
            parts << b.toObject().value(QStringLiteral("text")).toString();
    return parts.join(QLatin1Char('\n'));
}

QList<CmdEntry> readCmdSession(const QString &path, QJsonObject *header = nullptr)
{
    QList<CmdEntry> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    bool first = true;
    while (!f.atEnd()) {
        const QJsonObject o = QJsonDocument::fromJson(f.readLine()).object();
        if (o.isEmpty())
            continue;
        if (first && o.value(QStringLiteral("type")).toString() == QLatin1String("session")) {
            if (header)
                *header = o;
            first = false;
            continue;
        }
        first = false;
        CmdEntry e;
        e.raw = o;
        e.id = o.value(QStringLiteral("id")).toString();
        e.parentId = o.value(QStringLiteral("parentId")).toString();
        e.type = o.value(QStringLiteral("type")).toString();
        const QJsonObject msg = o.value(QStringLiteral("message")).toObject();
        e.role = msg.value(QStringLiteral("role")).toString();
        const QJsonObject meta = msg.value(QStringLiteral("meta")).toObject();
        e.source = meta.value(QStringLiteral("source")).toString();
        e.createdAt = qint64(meta.value(QStringLiteral("createdAt")).toDouble());
        if (e.createdAt == 0)
            e.createdAt = QDateTime::fromString(o.value(QStringLiteral("timestamp")).toString(), Qt::ISODate).toMSecsSinceEpoch();
        e.text = e.type == QLatin1String("message") ? cmdMessageText(msg) : QString();
        out << e;
    }
    return out;
}

QString checkpointsPath(const QString &sessionPath)
{
    QString p = sessionPath;
    p.chop(int(qstrlen(".jsonl")));
    return p + QStringLiteral(".checkpoints.jsonl");
}

QString fileHistoryDir(const QString &sessionId)
{
    return QDir::homePath() + QStringLiteral("/.commandcode/file-history/") + sessionId;
}

const CmdEntry *findEntry(const QList<CmdEntry> &entries, const QString &id)
{
    for (const CmdEntry &e : entries)
        if (e.id == id)
            return &e;
    return nullptr;
}
} // namespace

void CmdAgent::syncEntryIds()
{
    if (m_sessionId.isEmpty())
        return;
    const QList<CmdEntry> entries = readCmdSession(findCmdTranscript(m_sessionId));
    if (entries.isEmpty())
        return;
    // User messages in session order; match transcript user items (in order) by text.
    QList<const CmdEntry *> users;
    QSet<QString> known;
    for (const CmdEntry &e : entries)
        if (e.type == QLatin1String("message") && e.role == QLatin1String("user") && e.source == QLatin1String("user"))
            users << &e;
    for (const TranscriptItem &it : m_transcript->items())
        if (it.kind == QLatin1String("user"))
            known.insert(it.meta.value(QStringLiteral("entryId")).toString());
    int next = 0;
    for (const TranscriptItem &it : m_transcript->items()) {
        if (it.kind != QLatin1String("user"))
            continue;
        const QString have = it.meta.value(QStringLiteral("entryId")).toString();
        if (!have.isEmpty()) {
            for (int i = next; i < users.size(); ++i)
                if (users.at(i)->id == have) {
                    next = i + 1;
                    break;
                }
            continue;
        }
        const QString needle = it.text.trimmed();
        for (int i = next; i < users.size(); ++i) {
            if (known.contains(users.at(i)->id) || !users.at(i)->text.contains(needle))
                continue;
            const QString entryId = users.at(i)->id;
            m_transcript->update(it.id, [&](TranscriptItem &x) { x.meta[QStringLiteral("entryId")] = entryId; });
            known.insert(entryId);
            next = i + 1;
            break;
        }
    }
}

CmdAgent::FileRestore CmdAgent::planFileRestore(const QString &entryId) const
{
    FileRestore plan;
    const QString sessionPath = findCmdTranscript(m_sessionId);
    const QList<CmdEntry> entries = readCmdSession(sessionPath);
    const CmdEntry *target = findEntry(entries, entryId);
    if (!target) {
        plan.error = QStringLiteral("That message isn't in the saved session.");
        return plan;
    }
    // Checkpoints are written at the start of each turn; every one from this message on holds
    // the pre-change backup of the files that turn modified (hash null = the file was created).
    QFile f(checkpointsPath(sessionPath));
    if (!f.open(QIODevice::ReadOnly))
        return plan; // no checkpoints: no file changes were recorded
    QHash<QString, QString> earliest;
    QStringList order;
    QList<QJsonObject> cps;
    while (!f.atEnd()) {
        const QJsonObject o = QJsonDocument::fromJson(f.readLine()).object();
        if (!o.isEmpty())
            cps << o;
    }
    const QString backupDir = fileHistoryDir(m_sessionId);
    for (const QJsonObject &cp : std::as_const(cps)) {
        const qint64 at = QDateTime::fromString(cp.value(QStringLiteral("createdAt")).toString(), Qt::ISODate).toMSecsSinceEpoch();
        if (at < target->createdAt - 1500)
            continue;
        for (const QJsonValue &v : cp.value(QStringLiteral("files")).toArray()) {
            const QJsonObject fo = v.toObject();
            const QString path = fo.value(QStringLiteral("path")).toString();
            if (path.isEmpty() || earliest.contains(path))
                continue;
            if (fo.contains(QStringLiteral("skipped"))) {
                plan.error = QStringLiteral("Command Code skipped backing up %1.").arg(path);
                return plan;
            }
            const QString hash = fo.value(QStringLiteral("hash")).toString();
            const QString backup = hash.isEmpty() ? QString() : backupDir + QLatin1Char('/') + hash;
            if (!backup.isEmpty() && !QFileInfo::exists(backup)) {
                plan.error = QStringLiteral("The backup of %1 is missing.").arg(path);
                return plan;
            }
            earliest.insert(path, backup);
            order << path;
        }
    }
    for (const QString &p : std::as_const(order))
        plan.files << qMakePair(p, earliest.value(p));
    return plan;
}

void CmdAgent::previewRewind(const QString &itemId)
{
    if (!m_proc)
        syncEntryIds();
    const TranscriptItem *it = m_transcript->find(itemId);
    const QString entryId = it ? it->meta.value(QStringLiteral("entryId")).toString() : QString();
    if (!it || it->kind != QLatin1String("user") || entryId.isEmpty()) {
        emit rewindPreview(itemId, {{QStringLiteral("canRewind"), false}, {QStringLiteral("reason"), QStringLiteral("Only your own messages can be rewound to.")}});
        return;
    }
    if (m_proc) {
        emit rewindPreview(itemId, {{QStringLiteral("canRewind"), false}, {QStringLiteral("reason"), QStringLiteral("Interrupt the agent first.")}});
        return;
    }
    const FileRestore plan = planFileRestore(entryId);
    QVariantList files;
    for (const auto &f : plan.files)
        files << f.first;
    QVariantMap info{{QStringLiteral("canRewind"), true}, {QStringLiteral("conversation"), true},
                     {QStringLiteral("filesAvailable"), plan.error.isEmpty()}, {QStringLiteral("files"), files}};
    if (!plan.error.isEmpty())
        info[QStringLiteral("filesReason")] = plan.error;
    emit rewindPreview(itemId, info);
}

void CmdAgent::rewind(const QString &itemId, bool conversation, bool files)
{
    if (!m_proc)
        syncEntryIds();
    const TranscriptItem *it = m_transcript->find(itemId);
    const QString entryId = it ? it->meta.value(QStringLiteral("entryId")).toString() : QString();
    if (!it || it->kind != QLatin1String("user") || entryId.isEmpty()) {
        emit rewindFailed(itemId, QStringLiteral("Only your own messages can be rewound to."));
        return;
    }
    if (m_proc || !m_pending.isEmpty()) {
        emit rewindFailed(itemId, QStringLiteral("Interrupt the agent first."));
        return;
    }
    const QString text = it->text;
    QStringList summaryParts;

    if (files) {
        const FileRestore plan = planFileRestore(entryId);
        if (!plan.error.isEmpty()) {
            emit rewindFailed(itemId, QStringLiteral("Couldn't restore files: %1").arg(plan.error));
            return;
        }
        int restored = 0, removed = 0;
        QStringList failed;
        for (const auto &f : plan.files) {
            if (f.second.isEmpty()) {
                if (QFileInfo::exists(f.first) && !QFile::remove(f.first))
                    failed << f.first;
                else
                    ++removed;
                continue;
            }
            QDir().mkpath(QFileInfo(f.first).path());
            QFile::remove(f.first);
            if (QFile::copy(f.second, f.first))
                ++restored;
            else
                failed << f.first;
        }
        if (!failed.isEmpty()) {
            emit rewindFailed(itemId, QStringLiteral("Couldn't restore %1").arg(failed.join(QStringLiteral(", "))));
            return;
        }
        summaryParts << (restored + removed == 0 ? QStringLiteral("No file changes to undo")
                                                 : QStringLiteral("Restored %1 file%2").arg(restored + removed).arg(restored + removed == 1 ? QString() : QStringLiteral("s"))
                                                       + (removed > 0 ? QStringLiteral(" (%1 removed)").arg(removed) : QString()));
    }

    if (conversation) {
        const QString sessionPath = findCmdTranscript(m_sessionId);
        QJsonObject header;
        const QList<CmdEntry> entries = readCmdSession(sessionPath, &header);
        const CmdEntry *target = findEntry(entries, entryId);
        if (!target) {
            emit rewindFailed(itemId, QStringLiteral("That message isn't in the saved session."));
            return;
        }
        // The branch: every entry from the root to the one just before this message.
        QList<QJsonObject> path;
        bool hasMessages = false;
        for (QString id = target->parentId; !id.isEmpty();) {
            const CmdEntry *e = findEntry(entries, id);
            if (!e)
                break;
            if (e->type != QLatin1String("label"))
                path.prepend(e->raw);
            hasMessages = hasMessages || e->type == QLatin1String("message");
            id = e->parentId;
        }
        const QString oldId = m_sessionId;
        if (!hasMessages) {
            // Rewound to the first message: the next run starts a new session.
            m_sessionId.clear();
            m_opts.resumeSessionId.clear();
            m_opts.forkSession = false;
        } else {
            const QString newId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            const QString dir = QFileInfo(sessionPath).path();
            header[QStringLiteral("id")] = newId;
            header[QStringLiteral("timestamp")] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
            header[QStringLiteral("parentSession")] = sessionPath;
            QFile out(dir + QLatin1Char('/') + newId + QStringLiteral(".jsonl"));
            if (!out.open(QIODevice::WriteOnly)) {
                emit rewindFailed(itemId, QStringLiteral("Couldn't write the branched session."));
                return;
            }
            out.write(QJsonDocument(header).toJson(QJsonDocument::Compact) + '\n');
            for (const QJsonObject &o : std::as_const(path))
                out.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
            out.close();
            // Keep earlier checkpoints and their backups so older messages stay rewindable.
            QFile cin(checkpointsPath(sessionPath));
            if (cin.open(QIODevice::ReadOnly)) {
                QFile cout(dir + QLatin1Char('/') + newId + QStringLiteral(".checkpoints.jsonl"));
                if (cout.open(QIODevice::WriteOnly))
                    while (!cin.atEnd()) {
                        const QByteArray line = cin.readLine();
                        const QJsonObject cp = QJsonDocument::fromJson(line).object();
                        if (QDateTime::fromString(cp.value(QStringLiteral("createdAt")).toString(), Qt::ISODate).toMSecsSinceEpoch() < target->createdAt - 1500)
                            cout.write(line.endsWith('\n') ? line : line + '\n');
                    }
            }
            QDir hist(fileHistoryDir(oldId));
            if (hist.exists()) {
                QDir().mkpath(fileHistoryDir(newId));
                for (const QString &f : hist.entryList(QDir::Files))
                    QFile::copy(hist.filePath(f), fileHistoryDir(newId) + QLatin1Char('/') + f);
            }
            QFile meta(dir + QLatin1Char('/') + oldId + QStringLiteral(".meta.json"));
            if (meta.exists())
                meta.copy(dir + QLatin1Char('/') + newId + QStringLiteral(".meta.json"));
            m_sessionId = newId;
            m_opts.forkSession = false;
        }
        emit sessionIdChanged();
        m_transcript->truncateFrom(itemId);
        summaryParts << QStringLiteral("conversation rewound");
    }

    QString summary = summaryParts.join(QStringLiteral(" · "));
    if (!summary.isEmpty())
        summary[0] = summary[0].toUpper();
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("%1 to before “%2”%3").arg(summary, truncate(text.simplified(), 80),
                                                       conversation ? QStringLiteral(" (continuing on a branch; the original session is kept)") : QString());
    m_transcript->append(s);
    if (conversation)
        setSummary(lastAssistantText());
    emit rewound(itemId, text, summary);
}

// ---------------------------------------------------------------------------
// Live handover (Handover.h)
// ---------------------------------------------------------------------------

QJsonObject CmdAgent::handoverState(QList<int> *fds)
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
    auto strMap = [](const QHash<QString, QString> &h) {
        QJsonObject o;
        for (auto it = h.begin(); it != h.end(); ++it)
            o.insert(it.key(), it.value());
        return o;
    };
    s.insert(QStringLiteral("cmd"), QJsonObject{{QStringLiteral("buf"), QString::fromLatin1(m_buf.toBase64())},
                                                {QStringLiteral("stderrTail"), m_stderrTail},
                                                {QStringLiteral("stopRequested"), m_stopRequested},
                                                {QStringLiteral("interrupted"), m_interrupted},
                                                {QStringLiteral("gotResult"), m_gotResult},
                                                {QStringLiteral("firstRun"), m_firstRun},
                                                {QStringLiteral("compactRun"), m_compactRun},
                                                {QStringLiteral("finalText"), m_finalText},
                                                {QStringLiteral("pending"), QJsonArray::fromStringList(m_pending)},
                                                {QStringLiteral("userItems"), strMap(m_userItems)},
                                                {QStringLiteral("textItem"), m_textItem},
                                                {QStringLiteral("thinkingItem"), m_thinkingItem},
                                                {QStringLiteral("toolItems"), strMap(m_toolItems)},
                                                {QStringLiteral("permItems"), strMap(m_permItems)},
                                                {QStringLiteral("runMode"), m_runMode}});
    return s;
}

void CmdAgent::adoptState(const QJsonObject &state, const QList<int> &fds)
{
    Agent::adoptState(state, fds);
    const QJsonObject c = state.value(QStringLiteral("cmd")).toObject();
    auto strMap = [](const QJsonValue &v) {
        QHash<QString, QString> h;
        const QJsonObject o = v.toObject();
        for (auto it = o.begin(); it != o.end(); ++it)
            h.insert(it.key(), it.value().toString());
        return h;
    };
    m_buf = QByteArray::fromBase64(c.value(QStringLiteral("buf")).toString().toLatin1());
    m_stderrTail = c.value(QStringLiteral("stderrTail")).toString();
    m_stopRequested = c.value(QStringLiteral("stopRequested")).toBool();
    m_interrupted = c.value(QStringLiteral("interrupted")).toBool();
    m_gotResult = c.value(QStringLiteral("gotResult")).toBool();
    m_firstRun = c.value(QStringLiteral("firstRun")).toBool();
    m_compactRun = c.value(QStringLiteral("compactRun")).toBool();
    m_finalText = c.value(QStringLiteral("finalText")).toString();
    m_pending = c.value(QStringLiteral("pending")).toVariant().toStringList();
    m_userItems = strMap(c.value(QStringLiteral("userItems")));
    m_textItem = c.value(QStringLiteral("textItem")).toString();
    m_thinkingItem = c.value(QStringLiteral("thinkingItem")).toString();
    m_toolItems = strMap(c.value(QStringLiteral("toolItems")));
    m_permItems = strMap(c.value(QStringLiteral("permItems")));
    m_runMode = c.value(QStringLiteral("runMode")).toString();
    setQueuedCount(int(m_pending.size() + m_deferred.size()));

    const QJsonObject proc = state.value(QStringLiteral("proc")).toObject();
    auto fd = [&](const char *key) {
        const int i = proc.value(QLatin1String(key)).toInt(-1);
        return i >= 0 && i < fds.size() ? fds.at(i) : -1;
    };
    if (!proc.isEmpty() && fd("out") >= 0) {
        m_proc = new AgentProcess(this);
        connectProcess();
        m_proc->adopt(qint64(proc.value(QStringLiteral("pid")).toDouble()), fd("in"), fd("out"), fd("err"));
        QTimer::singleShot(0, this, &CmdAgent::onStdout);
        if (m_interrupted) {
            // Interrupted (SIGINT already sent); the other instance's terminate / kill timers didn't come along.
            QPointer<AgentProcess> p = m_proc;
            QTimer::singleShot(3000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->terminate(); });
            QTimer::singleShot(7000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->kill(); });
        }
    } else if (isBusy()) {
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle")); // the run ended during the handover
        QTimer::singleShot(0, this, &CmdAgent::flushPending);
    }
}
