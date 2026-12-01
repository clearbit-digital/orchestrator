#include "OpenCodeAgent.h"

#include "AgentUtil.h"
#include "AppController.h"
#include "Boxes.h"
#include "CodeIndex.h"
#include "OrchestrationHub.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

#include <csignal>
#include <utility>

using namespace AgentUtil;

namespace {

QString stateText(const QJsonObject &state)
{
    QString out = state.value(QStringLiteral("output")).toString();
    if (!out.isEmpty())
        return out;
    QStringList parts;
    for (const QJsonValue &v : state.value(QStringLiteral("content")).toArray()) {
        const QJsonObject b = v.toObject();
        if (b.value(QStringLiteral("type")).toString() == QLatin1String("text"))
            parts << b.value(QStringLiteral("text")).toString();
    }
    return parts.join(QLatin1Char('\n'));
}

// OpenCode's tools use camelCase and `path`; the transcript's tool views read Claude-style fields.
QJsonObject normalizeToolInput(const QString &nameIn, QJsonObject in)
{
    const QString name = nameIn.toLower();
    if (in.contains(QStringLiteral("path")) && !in.contains(QStringLiteral("file_path")))
        in.insert(QStringLiteral("file_path"), in.value(QStringLiteral("path")));
    if (name == QLatin1String("edit")) {
        if (in.contains(QStringLiteral("oldString")) && !in.contains(QStringLiteral("old_string")))
            in.insert(QStringLiteral("old_string"), in.value(QStringLiteral("oldString")));
        if (in.contains(QStringLiteral("newString")) && !in.contains(QStringLiteral("new_string")))
            in.insert(QStringLiteral("new_string"), in.value(QStringLiteral("newString")));
    }
    return in;
}

QString stateStatus(const QJsonObject &state)
{
    const QJsonObject md = state.value(QStringLiteral("metadata")).toObject();
    const QJsonValue exit = md.value(QStringLiteral("metadata")).toObject().value(QStringLiteral("exit"));
    if (exit.isDouble() && exit.toInt() != 0)
        return QStringLiteral("error");
    const QString s = state.value(QStringLiteral("status")).toString();
    if (s == QLatin1String("completed"))
        return QStringLiteral("done");
    if (s == QLatin1String("error") || s == QLatin1String("failed"))
        return QStringLiteral("error");
    if (s == QLatin1String("running") || s == QLatin1String("pending"))
        return QStringLiteral("running");
    return QStringLiteral("done");
}

QList<TranscriptItem> parseExport(const QByteArray &data, const QString &cwd)
{
    QList<TranscriptItem> items;
    const QJsonObject root = QJsonDocument::fromJson(data).object();
    for (const QJsonValue &mv : root.value(QStringLiteral("messages")).toArray()) {
        const QJsonObject m = mv.toObject();
        const QDateTime ts = QDateTime::fromMSecsSinceEpoch(m.value(QStringLiteral("time")).toObject().value(QStringLiteral("created")).toInteger());
        const QString type = m.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("user")) {
            const QString text = m.value(QStringLiteral("text")).toString();
            if (text.trimmed().isEmpty())
                continue;
            TranscriptItem it;
            it.kind = QStringLiteral("user");
            it.text = text;
            it.timestamp = ts;
            items << it;
            continue;
        }
        if (type != QLatin1String("assistant"))
            continue;
        for (const QJsonValue &cv : m.value(QStringLiteral("content")).toArray()) {
            const QJsonObject c = cv.toObject();
            const QString ct = c.value(QStringLiteral("type")).toString();
            if (ct == QLatin1String("text")) {
                const QString text = c.value(QStringLiteral("text")).toString();
                if (text.trimmed().isEmpty())
                    continue;
                TranscriptItem it;
                it.kind = QStringLiteral("assistant");
                it.text = text;
                it.timestamp = ts;
                items << it;
            } else if (ct == QLatin1String("reasoning")) {
                const QString text = c.value(QStringLiteral("text")).toString();
                if (text.trimmed().isEmpty())
                    continue;
                TranscriptItem it;
                it.kind = QStringLiteral("thinking");
                it.text = text;
                it.timestamp = ts;
                items << it;
            } else if (ct == QLatin1String("tool")) {
                const QString name = c.value(QStringLiteral("name")).toString();
                const QJsonObject state = c.value(QStringLiteral("state")).toObject();
                TranscriptItem it;
                fillTool(it, name, normalizeToolInput(name, state.value(QStringLiteral("input")).toObject()), cwd);
                it.toolOutput = truncate(stateText(state), 40000);
                it.toolStatus = stateStatus(state);
                it.timestamp = ts;
                it.meta[QStringLiteral("toolUseId")] = c.value(QStringLiteral("id")).toString();
                items << it;
            }
        }
    }
    return items;
}

QByteArray exportSession(const QString &opencode, const QString &sessionId)
{
    QProcess p;
    p.setProcessEnvironment(AgentUtil::agentEnvironment());
    p.start(opencode, {QStringLiteral("session"), QStringLiteral("export"), sessionId});
    if (!p.waitForStarted(5000) || !p.waitForFinished(30000))
        return {};
    return p.readAllStandardOutput();
}

} // namespace

OpenCodeAgent::OpenCodeAgent(const QString &id, const Options &opts, QObject *parent)
    : Agent(id, opts, parent)
{
    if (!m_opts.resumeSessionId.isEmpty())
        m_sessionId = m_opts.resumeSessionId;
    m_status = QStringLiteral("idle");
    m_statusText = QStringLiteral("Idle");
}

OpenCodeAgent::~OpenCodeAgent()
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

void OpenCodeAgent::releaseProcess()
{
    AgentProcess::reapAsync(m_proc);
    m_proc = nullptr;
}

bool OpenCodeAgent::loadHistory()
{
    if (m_opts.resumeSessionId.isEmpty() || m_transcript->count() > 0)
        return false;
    auto *app = AppController::instance();
    if (app->opencodePath().isEmpty())
        return false;
    const QString opencode = app->opencodePath();
    const QString sid = m_opts.resumeSessionId;
    const QString cwd = m_opts.cwd;
    return loadHistoryInBackground([opencode, sid, cwd] {
        return parseExport(exportSession(opencode, sid), cwd);
    });
}

void OpenCodeAgent::start()
{
    if (loadHistory()) {
        TranscriptItem sys;
        sys.kind = QStringLiteral("system");
        sys.text = QStringLiteral("Resumed session %1").arg(m_opts.resumeSessionId);
        m_transcript->append(sys);
    }
    if (!ensureBox())
        return;
    if (!AppController::instance()->opencodeAvailable()) {
        setError(QStringLiteral("OpenCode (`opencode`) was not found on PATH"));
        return;
    }
    setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    if (!m_opts.task.isEmpty() && m_opts.role != QLatin1String("worker"))
        send(m_opts.task);
}

void OpenCodeAgent::resume()
{
    if (startIfQueued())
        return;
    if (m_status == QLatin1String("stopped") || m_status == QLatin1String("error"))
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    releaseDeferred();
    flushPending();
}

QStringList OpenCodeAgent::pendingUserMessages() const
{
    QStringList out;
    for (const QString &t : m_pending)
        if (!t.startsWith(QLatin1String("<side-channel")))
            out << t;
    return out;
}

QStringList OpenCodeAgent::pendingDeliveries() const
{
    QStringList out = m_deferred;
    for (const QString &t : m_pending)
        if (t.startsWith(QLatin1String("<side-channel")))
            out << t;
    return out;
}

void OpenCodeAgent::send(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return;
    startIfQueued();
    m_turnInterrupted = false;
    if (t == QLatin1String("/clear")) {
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
        m_pending << t;
        releaseDeferred();
        flushPending();
    } else {
        submit(t);
    }
    touch();
}

void OpenCodeAgent::deliver(const QString &text)
{
    m_turnInterrupted = false;
    submit(text);
}

void OpenCodeAgent::submit(const QString &text)
{
    m_pending << text;
    if (m_proc)
        setQueuedCount(int(m_pending.size()));
    else
        flushPending();
}

void OpenCodeAgent::flushPending()
{
    if (m_proc || m_pending.isEmpty() || m_userStopped)
        return;
    if (outageRetryPending())
        cancelOutageRetry();
    const QString prompt = m_pending.join(QStringLiteral("\n\n"));
    m_pending.clear();
    setQueuedCount(0);
    for (auto it = m_userItems.begin(); it != m_userItems.end(); ++it)
        m_transcript->update(it.value(), [](TranscriptItem &t) { t.meta.remove(QStringLiteral("queued")); });
    m_userItems.clear();
    startRun(prompt);
}

void OpenCodeAgent::startRun(const QString &promptIn)
{
    auto *app = AppController::instance();
    if (!ensureBox()) {
        if (m_hub)
            m_hub->agentFailed(this, m_lastError);
        return;
    }
    if (!app->opencodeAvailable()) {
        setError(QStringLiteral("OpenCode (`opencode`) was not found on PATH"));
        if (m_hub)
            m_hub->agentFailed(this, QStringLiteral("OpenCode is not installed"));
        return;
    }
    OrchestrationHub *hub = app->hub();

    QStringList args = {QStringLiteral("run"), QStringLiteral("--standalone"), QStringLiteral("--format"), QStringLiteral("json"),
                        QStringLiteral("--thinking")};
    if (m_opts.permissionMode == QLatin1String("plan"))
        args << QStringLiteral("--agent") << QStringLiteral("plan");
    else
        args << QStringLiteral("--auto");
    if (!m_opts.model.isEmpty())
        args << QStringLiteral("--model") << m_opts.model;

    QString prompt = promptIn;
    if (!m_sessionId.isEmpty()) {
        args << QStringLiteral("--session") << m_sessionId;
    } else if (hub) {
        const QString sys = hub->systemPromptFor(this);
        if (!sys.isEmpty())
            prompt = QStringLiteral("<instructions>\n%1\n</instructions>\n\n%2").arg(sys, promptIn);
    }

    QProcessEnvironment env = AgentUtil::agentEnvironment();
    env.insert(QStringLiteral("ORCH_AGENT_ID"), m_id);
    env.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
    env.insert(QStringLiteral("ORCH_SCREENSHOT_DIR"), app->workspace()->screenshotDir(m_opts.cwd));
    if (hub) {
        env.insert(QStringLiteral("ORCH_SOCKET"), hub->socketPath());
        env.insert(QStringLiteral("ORCH_TOKEN"), hub->tokenFor(m_id));
    }

    // The hub's tools reach OpenCode as an MCP server in a config for this run only. An orchestrator cannot start
    // without them; any other agent just goes without when the bridge is missing.
    const bool orchestrator = m_opts.role == QLatin1String("orchestrator");
    const bool wantBridge = orchestrator || (hub && (app->codeIndex()->enabledFor(this) || !m_opts.clientTools.isEmpty()));
    if (wantBridge) {
        const QString bridge = app->bridgePath();
        QString err;
        if (!hub || hub->socketPath().isEmpty())
            err = QStringLiteral("The team hub isn't running, so this agent has no hub tools");
        else if (!QFileInfo::exists(bridge))
            err = QStringLiteral("orch-bridge was not found next to the app, so this agent has no hub tools");
        if (!err.isEmpty()) {
            if (orchestrator) {
                setError(err);
                if (hub)
                    hub->agentFailed(this, err);
                return;
            }
            qWarning().noquote() << "OpenCode agent" << m_id << "- hub tools unavailable:" << err;
        } else {
            QJsonObject mcpEnv{{QStringLiteral("ORCH_SOCKET"), hub->socketPath()},
                               {QStringLiteral("ORCH_TOKEN"), hub->tokenFor(m_id)},
                               {QStringLiteral("ORCH_AGENT_ID"), m_id}};
            QJsonObject server{{QStringLiteral("type"), QStringLiteral("local")},
                               {QStringLiteral("command"), QJsonArray{bridge, QStringLiteral("mcp")}},
                               {QStringLiteral("environment"), mcpEnv},
                               {QStringLiteral("codemode"), false},
                               {QStringLiteral("enabled"), true}};
            QJsonObject cfg{{QStringLiteral("mcp"), QJsonObject{{QStringLiteral("servers"),
                                                                  QJsonObject{{QStringLiteral("orchestrator"), server}}}}}};
            env.insert(QStringLiteral("OPENCODE_CONFIG_CONTENT"),
                       QString::fromUtf8(QJsonDocument(cfg).toJson(QJsonDocument::Compact)));
        }
    }

    m_proc = new AgentProcess(this);
    m_proc->setProgram(app->opencodePath());
    m_proc->setArguments(args);
    m_proc->setWorkingDirectory(m_opts.cwd);
    m_proc->setProcessEnvironment(env);

    connectProcess();

    m_buf.clear();
    m_stderrTail.clear();
    m_gotResult = false;
    m_gotError = false;
    m_errorText.clear();
    m_transientError.clear();
    m_interrupted = false;
    m_stopRequested = false;
    m_finalText.clear();
    m_runCost = 0;
    m_runIn = 0;
    m_runOut = 0;
    m_runCached = 0;
    m_textItem.clear();
    m_thinkingItem.clear();
    m_toolItems.clear();

    setStatus(QStringLiteral("busy"), QStringLiteral("Starting OpenCode…"));
    AgentProcess *proc = m_proc;
    proc->start();
    if (m_proc != proc)
        return;
    m_proc->write(prompt.toUtf8());
    m_proc->closeWriteChannel();
}

void OpenCodeAgent::connectProcess()
{
    connect(m_proc, &AgentProcess::readyReadStandardOutput, this, &OpenCodeAgent::onStdout);
    connect(m_proc, &AgentProcess::readyReadStandardError, this, [this] {
        noteOutput();
        m_stderrTail += QString::fromUtf8(m_proc->readAllStandardError());
        if (m_stderrTail.size() > 4000)
            m_stderrTail = m_stderrTail.right(4000);
    });
    connect(m_proc, &AgentProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart && m_proc) {
            const QString err = QStringLiteral("Failed to start OpenCode: %1").arg(m_proc->errorString());
            m_proc->deleteLater();
            m_proc = nullptr;
            setError(err);
            if (m_hub)
                m_hub->agentFailed(this, err);
        }
    });
    connect(m_proc, &AgentProcess::finished, this, [this](int code, QProcess::ExitStatus) { finishRun(code); });
}

void OpenCodeAgent::finishRun(int exitCode)
{
    if (!m_proc)
        return;
    onStdout();
    m_proc->deleteLater();
    m_proc = nullptr;

    for (const auto &id : m_toolItems) {
        const TranscriptItem *t = m_transcript->find(id);
        if (t && t->toolStatus == QLatin1String("running"))
            m_transcript->update(id, [](TranscriptItem &x) { x.toolStatus = QStringLiteral("error"); });
    }
    endText();
    if (!m_thinkingItem.isEmpty())
        m_transcript->update(m_thinkingItem, [](TranscriptItem &t) { t.streaming = false; });

    if (m_runCost > 0 || m_runIn + m_runOut + m_runCached > 0) {
        TranscriptItem r;
        r.kind = QStringLiteral("result");
        r.meta[QStringLiteral("costUsd")] = m_runCost;
        r.meta[QStringLiteral("inputTokens")] = m_runIn + m_runCached;
        r.meta[QStringLiteral("outputTokens")] = m_runOut;
        m_transcript->append(r);
        addUsage(m_runCost, m_runIn + m_runCached, m_runOut, m_runIn + m_runCached, 1, m_runCached);
    }

    const bool stopped = m_stopRequested;
    if (m_gotError) {
        const QString err = m_errorText.isEmpty() ? QStringLiteral("OpenCode failed") : m_errorText;
        if (handUsageLimitToParent(err))
            return;
        TranscriptItem e;
        e.kind = QStringLiteral("error");
        e.text = err;
        m_transcript->append(e);
        setError(err);
        setLimitBlocked(role() == QLatin1String("worker") && !parentId().isEmpty() && isUsageLimitError(err));
        if (m_hub)
            m_hub->agentFailed(this, err);
        return;
    }
    if (!m_gotResult && !m_interrupted && !stopped && exitCode != 0) {
        QString err = truncate(m_stderrTail.trimmed().section(QLatin1Char('\n'), 0, 0), 400);
        if (err.isEmpty())
            err = QStringLiteral("opencode exited with code %1").arg(exitCode);
        if (handUsageLimitToParent(err))
            return;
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
        return;
    if (m_gotResult && m_transientError.isEmpty())
        outageOver();
    const bool wasLimited = limitBlocked();
    setLimitBlocked(false);
    setStatus(QStringLiteral("idle"), wasLimited ? QStringLiteral("Usage limit") : QStringLiteral("Idle"));
    if (std::exchange(m_clearAfterRun, false))
        startNewSession();
    if (!m_finalText.isEmpty())
        setSummary(m_finalText);
    bumpUnread();
    if (m_gotResult || exitCode == 0)
        emit turnFinished(m_finalText);
    flushPending();
}

void OpenCodeAgent::continueAfterOutage()
{
    if (m_proc || m_userStopped)
        return;
    m_pending.prepend(QStringLiteral("Continue where you left off."));
    flushPending();
}

void OpenCodeAgent::interrupt()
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

void OpenCodeAgent::stop()
{
    m_userStopped = true;
    m_deferred << m_pending;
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

void OpenCodeAgent::setModel(const QString &model)
{
    setModelValue(model);
}

QVariantMap OpenCodeAgent::interactiveCommand() const
{
    QVariantMap m = Agent::interactiveCommand();
    m[QStringLiteral("program")] = AppController::instance()->opencodePath();
    QStringList args;
    if (!m_sessionId.isEmpty())
        args << QStringLiteral("--session") << m_sessionId;
    m[QStringLiteral("args")] = args;
    return m;
}

// ---------------------------------------------------------------------------
// NDJSON events
// ---------------------------------------------------------------------------

void OpenCodeAgent::onStdout()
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

void OpenCodeAgent::endText()
{
    if (!m_textItem.isEmpty())
        m_transcript->update(m_textItem, [](TranscriptItem &t) { t.streaming = false; });
    m_textItem.clear();
}

void OpenCodeAgent::handleLine(const QJsonObject &o)
{
    const QString type = o.value(QStringLiteral("type")).toString();
    const QString sid = o.value(QStringLiteral("sessionID")).toString();
    if (!sid.isEmpty())
        setSessionId(sid);

    if (type == QLatin1String("step_start")) {
        bool hasHeader = false;
        for (const auto &it : m_transcript->items())
            if (it.kind == QLatin1String("system")) {
                hasHeader = true;
                break;
            }
        if (!hasHeader) {
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("OpenCode session · %1").arg(AppController::instance()->shortenPath(m_opts.cwd));
            m_transcript->insertFront(s);
        }
        setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
        return;
    }
    const QJsonObject part = o.value(QStringLiteral("part")).toObject();
    if (type == QLatin1String("text")) {
        const QString text = part.value(QStringLiteral("text")).toString();
        if (text.trimmed().isEmpty())
            return;
        endText();
        TranscriptItem it;
        it.kind = QStringLiteral("assistant");
        it.text = text;
        it.timestamp = QDateTime::currentDateTime();
        m_textItem = m_transcript->append(it);
        m_finalText = text;
        setStatus(QStringLiteral("busy"), QStringLiteral("Writing…"));
        touch();
    } else if (type == QLatin1String("reasoning")) {
        const QString text = part.value(QStringLiteral("text")).toString();
        if (text.trimmed().isEmpty())
            return;
        TranscriptItem it;
        it.kind = QStringLiteral("thinking");
        it.text = text;
        it.timestamp = QDateTime::currentDateTime();
        m_transcript->append(it);
        setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
        touch();
    } else if (type == QLatin1String("tool_use")) {
        handleToolUse(part);
    } else if (type == QLatin1String("step_finish")) {
        handleStepFinish(part);
    } else if (type == QLatin1String("error")) {
        const QJsonObject err = o.value(QStringLiteral("error")).toObject();
        m_gotError = true;
        m_errorText = err.value(QStringLiteral("message")).toString();
        if (m_errorText.isEmpty())
            m_errorText = err.value(QStringLiteral("type")).toString();
        if (m_errorText.isEmpty())
            m_errorText = QStringLiteral("OpenCode reported an error");
        setStatus(QStringLiteral("busy"), QStringLiteral("Error"));
    }
}

void OpenCodeAgent::handleToolUse(const QJsonObject &part)
{
    endText();
    if (!m_thinkingItem.isEmpty()) {
        m_transcript->update(m_thinkingItem, [](TranscriptItem &t) { t.streaming = false; });
        m_thinkingItem.clear();
    }
    const QString key = part.value(QStringLiteral("partID")).toString().isEmpty()
                            ? part.value(QStringLiteral("id")).toString()
                            : part.value(QStringLiteral("partID")).toString();
    const QString name = part.value(QStringLiteral("tool")).toString();
    const QJsonObject state = part.value(QStringLiteral("state")).toObject();
    const QJsonObject input = normalizeToolInput(name, state.value(QStringLiteral("input")).toObject());

    QString itemId = m_toolItems.value(key);
    if (itemId.isEmpty()) {
        TranscriptItem it;
        fillTool(it, name, input, m_opts.cwd);
        it.timestamp = QDateTime::currentDateTime();
        it.meta[QStringLiteral("toolUseId")] = part.value(QStringLiteral("id")).toString();
        itemId = m_transcript->append(it);
        m_toolItems.insert(key, itemId);
    }
    const QString out = truncate(stateText(state), 40000);
    const QString status = stateStatus(state);
    m_transcript->update(itemId, [&](TranscriptItem &it) {
        it.toolOutput = out;
        it.toolStatus = status;
    });
    const TranscriptItem *t = m_transcript->find(itemId);
    if (t)
        setStatus(QStringLiteral("busy"), QStringLiteral("%1 %2").arg(t->toolName, t->toolSummary.left(60)));
    touch();
}

void OpenCodeAgent::handleStepFinish(const QJsonObject &part)
{
    const QJsonObject tokens = part.value(QStringLiteral("tokens")).toObject();
    const QJsonObject cache = tokens.value(QStringLiteral("cache")).toObject();
    m_runIn += tokens.value(QStringLiteral("input")).toInteger();
    m_runOut += tokens.value(QStringLiteral("output")).toInteger();
    m_runCached += cache.value(QStringLiteral("read")).toInteger() + cache.value(QStringLiteral("write")).toInteger();
    m_runCost += part.value(QStringLiteral("cost")).toDouble();
    if (part.value(QStringLiteral("reason")).toString() == QLatin1String("stop"))
        m_gotResult = true;
    setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
}

// ---------------------------------------------------------------------------
// Live handover
// ---------------------------------------------------------------------------

QJsonObject OpenCodeAgent::handoverState(QList<int> *fds)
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
    s.insert(QStringLiteral("opencode"), QJsonObject{{QStringLiteral("buf"), QString::fromLatin1(m_buf.toBase64())},
                                                     {QStringLiteral("stderrTail"), m_stderrTail},
                                                     {QStringLiteral("stopRequested"), m_stopRequested},
                                                     {QStringLiteral("interrupted"), m_interrupted},
                                                     {QStringLiteral("gotResult"), m_gotResult},
                                                     {QStringLiteral("gotError"), m_gotError},
                                                     {QStringLiteral("errorText"), m_errorText},
                                                     {QStringLiteral("finalText"), m_finalText},
                                                     {QStringLiteral("pending"), QJsonArray::fromStringList(m_pending)},
                                                     {QStringLiteral("userItems"), strMap(m_userItems)},
                                                     {QStringLiteral("textItem"), m_textItem},
                                                     {QStringLiteral("thinkingItem"), m_thinkingItem},
                                                     {QStringLiteral("toolItems"), strMap(m_toolItems)}});
    return s;
}

void OpenCodeAgent::adoptState(const QJsonObject &state, const QList<int> &fds)
{
    Agent::adoptState(state, fds);
    const QJsonObject c = state.value(QStringLiteral("opencode")).toObject();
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
    m_gotError = c.value(QStringLiteral("gotError")).toBool();
    m_errorText = c.value(QStringLiteral("errorText")).toString();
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
        QTimer::singleShot(0, this, &OpenCodeAgent::onStdout);
    } else if (isBusy()) {
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
        QTimer::singleShot(0, this, &OpenCodeAgent::flushPending);
    }
}
