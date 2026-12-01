#include <QDir>
#include "CursorAgent.h"
#include "AgentUtil.h"
#include "AppController.h"
#include "Boxes.h"
#include "CodeIndex.h"
#include "CursorMcp.h"
#include "OrchestrationHub.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QProcessEnvironment>
#include <QTimer>

#include <csignal>
#include <utility>

using namespace AgentUtil;

namespace {

// A stream-json tool_call ({"readToolCall": {args, result}, …}) as a tool name + Claude-style input,
// so the transcript shows it like the other engines' tools.
struct CursorTool {
    QString name;
    QJsonObject input;
    QJsonObject call; // the inner {args, result} object
};

CursorTool cursorTool(const QJsonObject &toolCall)
{
    CursorTool t;
    QString key;
    for (auto it = toolCall.begin(); it != toolCall.end(); ++it)
        if (it.key().endsWith(QLatin1String("ToolCall")) && it.value().isObject()) {
            key = it.key();
            t.call = it.value().toObject();
            break;
        }
    QJsonObject args = t.call.value(QStringLiteral("args")).toObject();
    args.remove(QStringLiteral("toolCallId"));
    const QString base = key.left(key.size() - int(qstrlen("ToolCall")));
    if (base == QLatin1String("shell")) {
        t.name = QStringLiteral("Shell");
        t.input = {{QStringLiteral("command"), args.value(QStringLiteral("command"))}};
        const QString desc = t.call.value(QStringLiteral("description")).toString();
        if (!desc.isEmpty())
            t.input.insert(QStringLiteral("description"), desc);
    } else if (base == QLatin1String("read") || base == QLatin1String("edit") || base == QLatin1String("delete")) {
        t.name = base == QLatin1String("read") ? QStringLiteral("Read") : base == QLatin1String("edit") ? QStringLiteral("Edit") : QStringLiteral("Delete");
        t.input = args;
        t.input.remove(QStringLiteral("streamContent"));
        t.input.insert(QStringLiteral("file_path"), args.value(QStringLiteral("path")));
    } else if (base == QLatin1String("glob")) {
        t.name = QStringLiteral("Glob");
        t.input = {{QStringLiteral("pattern"), args.value(QStringLiteral("globPattern"))}};
        if (args.contains(QStringLiteral("targetDirectory")))
            t.input.insert(QStringLiteral("path"), args.value(QStringLiteral("targetDirectory")));
    } else if (base == QLatin1String("mcp")) {
        const QString server = args.value(QStringLiteral("serverIdentifier")).toString();
        t.name = QStringLiteral("mcp__%1__%2").arg(server.isEmpty() ? args.value(QStringLiteral("providerIdentifier")).toString() : server,
                                                    args.value(QStringLiteral("toolName")).toString());
        t.input = args.value(QStringLiteral("args")).toObject();
    } else if (base == QLatin1String("updateTodos") || base == QLatin1String("todo")) {
        t.name = QStringLiteral("TodoWrite");
        t.input = args;
    } else {
        t.name = base.isEmpty() ? QStringLiteral("Tool") : base.left(1).toUpper() + base.mid(1);
        t.input = args;
    }
    return t;
}

QString mcpContentText(const QJsonValue &content)
{
    if (!content.isArray())
        return {};
    QStringList parts;
    for (const QJsonValue &v : content.toArray()) {
        const QJsonObject b = v.toObject();
        const QJsonValue text = b.value(QStringLiteral("text"));
        if (text.isString())
            parts << text.toString();
        else if (text.isObject())
            parts << text.toObject().value(QStringLiteral("text")).toString();
        else if (b.contains(QStringLiteral("image")))
            parts << QStringLiteral("[image]");
        else if (b.value(QStringLiteral("content")).isObject()) {
            const QJsonObject c = b.value(QStringLiteral("content")).toObject();
            const QString kase = c.value(QStringLiteral("case")).toString();
            const QJsonObject value = c.value(QStringLiteral("value")).toObject();
            if (kase == QLatin1String("text"))
                parts << value.value(QStringLiteral("text")).toString();
            else if (kase == QLatin1String("image"))
                parts << QStringLiteral("[image]");
        }
    }
    return parts.join(QLatin1Char('\n'));
}

QString cursorToolOutput(const QJsonObject &result, QString *status)
{
    if (result.contains(QStringLiteral("rejected"))) {
        *status = QStringLiteral("denied");
        const QString reason = result.value(QStringLiteral("rejected")).toObject().value(QStringLiteral("reason")).toString();
        return reason.isEmpty() ? QStringLiteral("Rejected (not allowed in this permission mode)") : reason;
    }
    for (const char *k : {"error", "failure", "timeout", "permissionDenied", "spawnError"}) {
        const QJsonValue v = result.value(QLatin1String(k));
        if (v.isUndefined())
            continue;
        *status = QStringLiteral("error");
        if (v.isString())
            return v.toString();
        const QJsonObject o = v.toObject();
        for (const char *m : {"error", "message", "stderr", "interleavedOutput"})
            if (!o.value(QLatin1String(m)).toString().isEmpty())
                return o.value(QLatin1String(m)).toString();
        return prettyJson(o);
    }
    *status = QStringLiteral("done");
    const QJsonObject s = result.value(QStringLiteral("success")).toObject();
    if (s.isEmpty())
        return {};
    if (s.contains(QStringLiteral("interleavedOutput")) || s.contains(QStringLiteral("stdout"))) {
        QString out = s.value(QStringLiteral("interleavedOutput")).toString();
        if (out.isEmpty())
            out = s.value(QStringLiteral("stdout")).toString() + s.value(QStringLiteral("stderr")).toString();
        const int code = s.value(QStringLiteral("exitCode")).toInt();
        if (code != 0) {
            *status = QStringLiteral("error");
            out += QStringLiteral("\n(exit code %1)").arg(code);
        }
        return out;
    }
    if (s.value(QStringLiteral("content")).isString())
        return s.value(QStringLiteral("content")).toString();
    if (s.contains(QStringLiteral("diffString")))
        return s.value(QStringLiteral("diffString")).toString();
    if (s.contains(QStringLiteral("files"))) {
        QStringList files;
        for (const QJsonValue &v : s.value(QStringLiteral("files")).toArray())
            files << v.toString();
        return files.join(QLatin1Char('\n'));
    }
    if (s.contains(QStringLiteral("content")) || s.contains(QStringLiteral("isError")) || s.contains(QStringLiteral("is_error"))) {
        QString text = contentText(s.value(QStringLiteral("content")));
        if (text.trimmed().isEmpty())
            text = mcpContentText(s.value(QStringLiteral("content")));
        if (s.value(QStringLiteral("isError")).toBool() || s.value(QStringLiteral("is_error")).toBool())
            *status = QStringLiteral("error");
        if (!text.trimmed().isEmpty())
            return text;
    }
    return prettyJson(s);
}

} // namespace

CursorAgent::CursorAgent(const QString &id, const Options &opts, QObject *parent)
    : Agent(id, opts, parent)
{
    if (!m_opts.resumeSessionId.isEmpty())
        m_sessionId = m_opts.resumeSessionId;
    m_status = QStringLiteral("idle");
    m_statusText = QStringLiteral("Idle");
}

CursorAgent::~CursorAgent()
{
    if (m_proc) {
        m_proc->disconnect(this);
        ::kill(pid_t(m_proc->processId()), SIGINT);
        if (!m_proc->waitForFinished(1500)) {
            m_proc->terminate();
            if (!m_proc->waitForFinished(700))
                m_proc->kill();
        }
    }
}

void CursorAgent::releaseProcess()
{
    AgentProcess::reapAsync(m_proc);
    m_proc = nullptr;
}

bool CursorAgent::loadHistory()
{
    QString path = m_opts.transcriptPath;
    if (path.isEmpty() && !m_opts.resumeSessionId.isEmpty())
        path = findCursorTranscript(m_opts.resumeSessionId);
    if (path.isEmpty() || m_transcript->count() > 0)
        return false;
    for (const auto &it : loadCursorTranscript(path, m_opts.cwd))
        m_transcript->append(it);
    setSummary(lastAssistantText());
    return true;
}

void CursorAgent::start()
{
    if (loadHistory()) {
        TranscriptItem sys;
        sys.kind = QStringLiteral("system");
        sys.text = QStringLiteral("Resumed session %1").arg(m_opts.resumeSessionId);
        m_transcript->append(sys);
    }
    if (!ensureBox()) // basebox: in its box or not at all (Boxes.h)
        return;
    if (m_opts.box.isEmpty() && !AppController::instance()->cursorAvailable()) { // a box has its own
        setError(QStringLiteral("Cursor Agent (`agent`) was not found on PATH"));
        return;
    }
    setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    if (!m_opts.task.isEmpty() && m_opts.role != QLatin1String("worker"))
        send(m_opts.task);
}

void CursorAgent::resume()
{
    if (startIfQueued())
        return;
    if (m_status == QLatin1String("stopped") || m_status == QLatin1String("error"))
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    releaseDeferred();
    flushPending();
}

QStringList CursorAgent::pendingUserMessages() const
{
    QStringList out;
    for (const QString &t : m_pending)
        if (!t.startsWith(QLatin1String("<side-channel")))
            out << t;
    return out;
}

QStringList CursorAgent::pendingDeliveries() const
{
    QStringList out = m_deferred;
    for (const QString &t : m_pending)
        if (t.startsWith(QLatin1String("<side-channel")))
            out << t;
    return out;
}

void CursorAgent::send(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return;
    startIfQueued(); // a message to a queued agent starts it: the task first, then this
    m_turnInterrupted = false;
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
    if (m_userStopped) {
        // A message from the user resumes the agent: it goes first, with whatever was held.
        m_pending << t;
        releaseDeferred();
        flushPending();
    } else {
        submit(t);
    }
    touch();
}

void CursorAgent::deliver(const QString &text)
{
    m_turnInterrupted = false;
    submit(text);
}

void CursorAgent::submit(const QString &text)
{
    // No way into a running Cursor turn: it waits for the next run.
    m_pending << text;
    if (m_proc)
        setQueuedCount(int(m_pending.size()));
    else
        flushPending();
}

void CursorAgent::flushPending()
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

void CursorAgent::startRun(const QString &promptIn)
{
    auto *app = AppController::instance();
    if (!ensureBox()) { // basebox: in its box or not at all (Boxes.h)
        if (m_hub)
            m_hub->agentFailed(this, m_lastError);
        return;
    }
    const bool boxed = !m_opts.box.isEmpty(); // sealed in its basebox box: the box's own Cursor Agent (Boxes.h)
    if (!boxed && !app->cursorAvailable()) {
        setError(QStringLiteral("Cursor Agent (`agent`) was not found on PATH"));
        if (m_hub)
            m_hub->agentFailed(this, QStringLiteral("Cursor Agent is not installed"));
        return;
    }
    OrchestrationHub *hub = app->hub();
    // The hub's tools reach Cursor through the project's .cursor/mcp.json: an orchestrator's team tools, and every
    // agent's code index tools and client tools (ClientApi). Without the bridge an orchestrator can't start; any other
    // agent just goes without.
    const bool orchestrator = m_opts.role == QLatin1String("orchestrator");
    bool bridged = false;
    if (orchestrator || (hub && (app->codeIndex()->enabledFor(this) || !m_opts.clientTools.isEmpty()))) {
        QString err;
        if (!hub || hub->socketPath().isEmpty()) {
            err = QStringLiteral("The team hub isn't running, so this agent has no hub tools");
        } else if (boxed) {
            const Boxes::Box *b = app->boxes()->box(m_opts.box);
            if (CursorMcp::installInBox(b ? b->home : QString(), bridgeProgram(), &err))
                bridged = true;
        } else {
            const QString bridge = app->bridgePath();
            if (!QFileInfo::exists(bridge))
                err = QStringLiteral("orch-bridge was not found next to the app, so this agent has no hub tools");
            else if (CursorMcp::installOrchestrator(m_opts.cwd, bridge, hub->socketPath(), m_id, hub->tokenFor(m_id),
                                                    CursorMcp::cursorConfigDir(), CursorMcp::cursorDataDir(), &err))
                bridged = true;
        }
        if (!err.isEmpty() && orchestrator) {
            setError(err);
            if (hub)
                hub->agentFailed(this, err);
            return;
        }
        if (!err.isEmpty())
            qWarning().noquote() << "Cursor agent" << m_id << "- code index tools unavailable:" << err;
    }

    QStringList args = {QStringLiteral("-p"), QStringLiteral("--output-format"), QStringLiteral("stream-json"),
                        QStringLiteral("--stream-partial-output"), QStringLiteral("--trust")};
    const QString mode = m_opts.permissionMode;
    if (mode == QLatin1String("plan"))
        args << QStringLiteral("--mode") << QStringLiteral("plan");
    else if (mode == QLatin1String("force"))
        args << QStringLiteral("--force");
    else if (mode == QLatin1String("auto-review"))
        args << QStringLiteral("--auto-review");
    if (!m_opts.model.isEmpty())
        args << QStringLiteral("--model") << m_opts.model;

    // Cursor has no flag to add to the system prompt: a new chat gets the app's instructions up front.
    QString prompt = promptIn;
    if (!m_sessionId.isEmpty()) {
        args << QStringLiteral("--resume") << m_sessionId;
    } else if (hub) {
        const QString sys = hub->systemPromptFor(this);
        if (!sys.isEmpty())
            prompt = QStringLiteral("<instructions>\n%1\n</instructions>\n\n%2").arg(sys, promptIn);
    }

    QMap<QString, QString> secret;
    // The host's `cursor-agent login`, shared by every box (and what this box refreshed taken back); else the API key.
    if (boxed && !app->boxes()->syncLogin(m_opts.box, QStringLiteral("cursor"))) {
        const QByteArray key = app->boxes()->cursorKey();
        if (!key.isEmpty()) {
            secret.insert(QStringLiteral("CURSOR_API_KEY"), QString::fromLatin1(key));
        } else {
            if (app->boxes()->signingIn().isEmpty())
                app->boxes()->signIn(QStringLiteral("cursor"));
            const QString err = QStringLiteral("Not signed in to Cursor. Finish signing in in your browser (once, for every project), then send again.");
            setError(err);
            if (hub)
                hub->agentFailed(this, err);
            return;
        }
    }
    QMap<QString, QString> extra{{QStringLiteral("ORCH_AGENT_ID"), m_id}, {QStringLiteral("NO_COLOR"), QStringLiteral("1")}};
    if (bridged && hub && !hub->socketPath().isEmpty()) {
        extra.insert(QStringLiteral("ORCH_SOCKET"), hubSocketPath());
        extra.insert(QStringLiteral("ORCH_TOKEN"), hub->tokenFor(m_id));
    }
    extra.insert(QStringLiteral("ORCH_SCREENSHOT_DIR"), boxed ? QDir::homePath() + QStringLiteral("/.cache/orchestrator/screenshots")
                                                              : app->workspace()->screenshotDir(m_opts.cwd));
    m_proc = new AgentProcess(this);
    applyLaunch(m_proc, cliLaunch(app->cursorPath(), QStringLiteral("cursor-agent"), QStringLiteral("agent"), args, extra, secret)); // in its box if it has one

    connectProcess();

    m_buf.clear();
    m_stderrTail.clear();
    m_gotResult = false;
    m_transientError.clear();
    m_interrupted = false;
    m_stopRequested = false;
    m_sawDelta = false;
    m_finalText.clear();
    m_textItem.clear();
    m_thinkingItem.clear();
    m_toolItems.clear();

    setStatus(QStringLiteral("busy"), QStringLiteral("Starting Cursor Agent…"));
    AgentProcess *proc = m_proc;
    proc->start(); // may fail synchronously (errorOccurred clears m_proc)
    if (m_proc != proc)
        return;
    m_proc->write(prompt.toUtf8());
    m_proc->closeWriteChannel();
}

void CursorAgent::connectProcess()
{
    connect(m_proc, &AgentProcess::readyReadStandardOutput, this, &CursorAgent::onStdout);
    connect(m_proc, &AgentProcess::readyReadStandardError, this, [this] {
        noteOutput();
        m_stderrTail += QString::fromUtf8(m_proc->readAllStandardError());
        if (m_stderrTail.size() > 4000)
            m_stderrTail = m_stderrTail.right(4000);
    });
    connect(m_proc, &AgentProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart && m_proc) {
            const QString err = QStringLiteral("Failed to start agent: %1").arg(m_proc->errorString());
            m_proc->deleteLater();
            m_proc = nullptr;
            setError(err);
            if (m_hub)
                m_hub->agentFailed(this, err);
        }
    });
    connect(m_proc, &AgentProcess::finished, this, [this](int code, QProcess::ExitStatus) { finishRun(code); });
}

void CursorAgent::finishRun(int exitCode)
{
    if (!m_proc)
        return;
    onStdout();
    m_proc->deleteLater();
    m_proc = nullptr;
    if (!m_opts.box.isEmpty()) // a token Cursor refreshed in the box goes back to the host and the other boxes
        AppController::instance()->boxes()->syncLogin(m_opts.box, QStringLiteral("cursor"));

    for (const auto &id : m_toolItems) {
        const TranscriptItem *t = m_transcript->find(id);
        if (t && t->toolStatus == QLatin1String("running"))
            m_transcript->update(id, [](TranscriptItem &x) { x.toolStatus = QStringLiteral("error"); });
    }
    endText();
    if (!m_thinkingItem.isEmpty())
        m_transcript->update(m_thinkingItem, [](TranscriptItem &t) { t.streaming = false; });

    const bool stopped = m_stopRequested;
    if (!m_gotResult && !m_interrupted && !stopped && exitCode != 0) {
        // e.g. "Cannot use this model: x. Available models: …" — keep it to a readable line.
        QString err = truncate(m_stderrTail.trimmed().section(QLatin1Char('\n'), 0, 0), 400);
        if (err.isEmpty())
            err = QStringLiteral("agent exited with code %1").arg(exitCode);
        if (handUsageLimitToParent(err))
            return;
        // A failed run carries on after a wait: on and on through an outage, a few times otherwise.
        if (!m_userStopped && retryAfterOutage(err, isTransientApiError(m_stderrTail) ? -1 : 3))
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
    if (m_gotResult && !m_transientError.isEmpty() && !m_interrupted && !m_userStopped && retryAfterOutage(m_transientError))
        return; // the turn goes on after the wait: not finished yet
    if (m_gotResult && m_transientError.isEmpty())
        outageOver();
    setStatus(QStringLiteral("idle"), limitBlocked() ? QStringLiteral("Usage limit") : QStringLiteral("Idle"));
    if (std::exchange(m_clearAfterRun, false))
        startNewSession();
    if (m_gotResult)
        emit turnFinished(m_finalText);
    flushPending();
}

void CursorAgent::continueAfterOutage()
{
    if (m_proc || m_userStopped)
        return;
    m_pending.prepend(QStringLiteral("Continue where you left off."));
    flushPending();
}

void CursorAgent::interrupt()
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
    ::kill(pid_t(m_proc->processId()), SIGINT);
    QPointer<AgentProcess> p = m_proc;
    QTimer::singleShot(3000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->terminate(); });
    QTimer::singleShot(7000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->kill(); });
    setStatus(QStringLiteral("busy"), QStringLiteral("Interrupting…"));
}

void CursorAgent::stop()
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

void CursorAgent::setModel(const QString &model)
{
    setModelValue(model); // applies from the next run
}

QVariantMap CursorAgent::interactiveCommand() const
{
    QVariantMap m = Agent::interactiveCommand();
    m[QStringLiteral("program")] = AppController::instance()->cursorPath();
    return m;
}

// ---------------------------------------------------------------------------
// stream-json events
// ---------------------------------------------------------------------------

void CursorAgent::onStdout()
{
    if (!m_proc)
        return;
    m_buf += m_proc->readAllStandardOutput();
    noteOutput();
    qsizetype nl;
    while ((nl = m_buf.indexOf('\n')) >= 0) {
        const QByteArray line = m_buf.left(nl).trimmed();
        m_buf.remove(0, nl + 1);
        if (line.isEmpty() || line.at(0) != '{')
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject())
            handleLine(doc.object());
    }
}

void CursorAgent::endText()
{
    if (!m_textItem.isEmpty())
        m_transcript->update(m_textItem, [](TranscriptItem &t) { t.streaming = false; });
    m_textItem.clear();
}

void CursorAgent::handleLine(const QJsonObject &o)
{
    const QString type = o.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("system")) {
        const QString sid = o.value(QStringLiteral("session_id")).toString();
        if (!sid.isEmpty())
            setSessionId(sid);
        bool hasHeader = false;
        for (const auto &it : m_transcript->items())
            if (it.kind == QLatin1String("system")) {
                hasHeader = true;
                break;
            }
        if (!hasHeader) {
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("Cursor Agent session · %1").arg(AppController::instance()->shortenPath(m_opts.cwd));
            m_transcript->insertFront(s);
        }
        setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
    } else if (type == QLatin1String("thinking")) {
        const QString sub = o.value(QStringLiteral("subtype")).toString();
        if (sub == QLatin1String("delta")) {
            const QString delta = o.value(QStringLiteral("text")).toString();
            if (m_thinkingItem.isEmpty()) {
                if (delta.trimmed().isEmpty())
                    return;
                TranscriptItem it;
                it.kind = QStringLiteral("thinking");
                it.streaming = true;
                m_thinkingItem = m_transcript->append(it);
            }
            m_transcript->appendText(m_thinkingItem, delta);
            setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
        } else if (sub == QLatin1String("completed") && !m_thinkingItem.isEmpty()) {
            m_transcript->update(m_thinkingItem, [](TranscriptItem &t) { t.streaming = false; });
            m_thinkingItem.clear();
        }
    } else if (type == QLatin1String("assistant")) {
        QString text;
        for (const QJsonValue &v : o.value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toArray())
            if (v.toObject().value(QStringLiteral("type")).toString() == QLatin1String("text"))
                text += v.toObject().value(QStringLiteral("text")).toString();
        // Partial output: deltas carry a timestamp; the message without one repeats the turn's whole text.
        const bool delta = o.contains(QStringLiteral("timestamp_ms"));
        if (!delta && m_sawDelta) {
            endText();
            return;
        }
        if (text.isEmpty())
            return;
        if (m_textItem.isEmpty()) {
            if (text.trimmed().isEmpty())
                return;
            TranscriptItem it;
            it.kind = QStringLiteral("assistant");
            it.streaming = delta;
            m_textItem = m_transcript->append(it);
        }
        m_transcript->appendText(m_textItem, text);
        if (delta) {
            m_sawDelta = true;
            setStatus(QStringLiteral("busy"), QStringLiteral("Writing…"));
        } else {
            endText();
        }
        touch();
    } else if (type == QLatin1String("tool_call")) {
        handleToolCall(o);
    } else if (type == QLatin1String("result")) {
        handleResult(o);
    }
}

void CursorAgent::handleToolCall(const QJsonObject &ev)
{
    const QString callId = ev.value(QStringLiteral("call_id")).toString();
    const QJsonObject toolCall = ev.value(QStringLiteral("tool_call")).toObject();
    const CursorTool tool = cursorTool(toolCall);
    const QString sub = ev.value(QStringLiteral("subtype")).toString();
    if (sub == QLatin1String("started")) {
        endText(); // text after the tool goes into a new item
        if (!m_thinkingItem.isEmpty()) {
            m_transcript->update(m_thinkingItem, [](TranscriptItem &t) { t.streaming = false; });
            m_thinkingItem.clear();
        }
        TranscriptItem it;
        fillTool(it, tool.name, tool.input, m_opts.cwd);
        it.meta[QStringLiteral("toolUseId")] = callId;
        const QString itemId = m_transcript->append(it);
        m_toolItems.insert(callId, itemId);
        setStatus(QStringLiteral("busy"), QStringLiteral("%1 %2").arg(it.toolName, it.toolSummary.left(60)));
        return;
    }
    if (sub != QLatin1String("completed"))
        return;
    QString itemId = m_toolItems.value(callId);
    if (itemId.isEmpty()) {
        TranscriptItem it;
        fillTool(it, tool.name, tool.input, m_opts.cwd);
        it.meta[QStringLiteral("toolUseId")] = callId;
        itemId = m_transcript->append(it);
        m_toolItems.insert(callId, itemId);
    }
    const QJsonObject result = tool.call.value(QStringLiteral("result")).toObject();
    QString status;
    const QString out = cursorToolOutput(result, &status);
    const QJsonObject success = result.value(QStringLiteral("success")).toObject();
    m_transcript->update(itemId, [&](TranscriptItem &it) {
        it.toolOutput = truncate(out, 40000);
        it.toolStatus = status;
        // Edits report the whole file before/after: show them as an edit (or a new file) in the diff views.
        if (tool.name == QLatin1String("Edit") && status == QLatin1String("done") && success.contains(QStringLiteral("afterFullFileContent"))) {
            QJsonObject input = tool.input;
            if (success.contains(QStringLiteral("beforeFullFileContent"))) {
                input.insert(QStringLiteral("old_string"), success.value(QStringLiteral("beforeFullFileContent")));
                input.insert(QStringLiteral("new_string"), success.value(QStringLiteral("afterFullFileContent")));
                fillTool(it, QStringLiteral("Edit"), input, m_opts.cwd);
            } else {
                input.insert(QStringLiteral("content"), success.value(QStringLiteral("afterFullFileContent")));
                fillTool(it, QStringLiteral("Write"), input, m_opts.cwd);
            }
        }
    });
    setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
}

void CursorAgent::handleResult(const QJsonObject &res)
{
    m_gotResult = true;
    const QString sid = res.value(QStringLiteral("session_id")).toString();
    if (!sid.isEmpty())
        setSessionId(sid);
    m_finalText = res.value(QStringLiteral("result")).toString();
    if (res.value(QStringLiteral("is_error")).toBool() && isTransientApiError(m_finalText.isEmpty() ? m_stderrTail : m_finalText)) {
        m_transientError = m_finalText.isEmpty() ? m_stderrTail.trimmed().section(QLatin1Char('\n'), 0, 0) : m_finalText;
        m_finalText.clear();
        if (outageAttempts() > 0)
            return; // still down: no repeat of the same error in the transcript
    }
    const QJsonObject u = res.value(QStringLiteral("usage")).toObject();
    const qint64 in = u.value(QStringLiteral("inputTokens")).toInteger();
    const qint64 out = u.value(QStringLiteral("outputTokens")).toInteger();
    const qint64 cached = u.value(QStringLiteral("cacheReadTokens")).toInteger() + u.value(QStringLiteral("cacheWriteTokens")).toInteger();

    TranscriptItem r;
    r.kind = QStringLiteral("result");
    r.meta[QStringLiteral("durationMs")] = res.value(QStringLiteral("duration_ms")).toInteger();
    r.meta[QStringLiteral("inputTokens")] = in + cached;
    r.meta[QStringLiteral("outputTokens")] = out;
    r.meta[QStringLiteral("subtype")] = res.value(QStringLiteral("subtype")).toString();
    m_transcript->append(r);
    addUsage(0, in + cached, out, in + cached, 1, cached);

    if (res.value(QStringLiteral("is_error")).toBool()) {
        TranscriptItem e;
        e.kind = QStringLiteral("error");
        e.text = m_finalText.isEmpty() ? truncate(m_stderrTail.trimmed().section(QLatin1Char('\n'), 0, 0), 400) : m_finalText;
        m_transcript->append(e);
        setLimitBlocked(role() == QLatin1String("worker") && !parentId().isEmpty() && isUsageLimitError(e.text));
    } else {
        setLimitBlocked(false);
    }
    if (!m_finalText.isEmpty())
        setSummary(m_finalText);
    bumpUnread();
}

// ---------------------------------------------------------------------------
// Live handover
// ---------------------------------------------------------------------------

QJsonObject CursorAgent::handoverState(QList<int> *fds)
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
    s.insert(QStringLiteral("cursor"), QJsonObject{{QStringLiteral("buf"), QString::fromLatin1(m_buf.toBase64())},
                                                   {QStringLiteral("stderrTail"), m_stderrTail},
                                                   {QStringLiteral("stopRequested"), m_stopRequested},
                                                   {QStringLiteral("interrupted"), m_interrupted},
                                                   {QStringLiteral("gotResult"), m_gotResult},
                                                   {QStringLiteral("sawDelta"), m_sawDelta},
                                                   {QStringLiteral("finalText"), m_finalText},
                                                   {QStringLiteral("pending"), QJsonArray::fromStringList(m_pending)},
                                                   {QStringLiteral("userItems"), strMap(m_userItems)},
                                                   {QStringLiteral("textItem"), m_textItem},
                                                   {QStringLiteral("thinkingItem"), m_thinkingItem},
                                                   {QStringLiteral("toolItems"), strMap(m_toolItems)}});
    return s;
}

void CursorAgent::adoptState(const QJsonObject &state, const QList<int> &fds)
{
    Agent::adoptState(state, fds);
    const QJsonObject c = state.value(QStringLiteral("cursor")).toObject();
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
    m_sawDelta = c.value(QStringLiteral("sawDelta")).toBool();
    m_finalText = c.value(QStringLiteral("finalText")).toString();
    m_pending = c.value(QStringLiteral("pending")).toVariant().toStringList();
    m_userItems = strMap(c.value(QStringLiteral("userItems")));
    m_textItem = c.value(QStringLiteral("textItem")).toString();
    m_thinkingItem = c.value(QStringLiteral("thinkingItem")).toString();
    m_toolItems = strMap(c.value(QStringLiteral("toolItems")));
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
        QTimer::singleShot(0, this, &CursorAgent::onStdout);
    } else if (isBusy()) {
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle")); // the run ended during the handover
        QTimer::singleShot(0, this, &CursorAgent::flushPending);
    }
}
