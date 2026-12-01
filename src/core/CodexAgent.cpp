#include "CodexAgent.h"

#include "AgentUtil.h"
#include "AppController.h"
#include "Boxes.h"
#include "Capabilities.h"
#include "OrchestrationHub.h"

#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>

#include <utility>

using namespace AgentUtil;

namespace {

QString normMethod(QString method)
{
    return method.replace(QLatin1Char('.'), QLatin1Char('/'));
}

QJsonValue field(const QJsonObject &o, std::initializer_list<const char *> keys)
{
    for (const char *k : keys) {
        const QJsonValue v = o.value(QLatin1String(k));
        if (!v.isUndefined() && !v.isNull())
            return v;
    }
    return {};
}

QString fieldText(const QJsonObject &o, std::initializer_list<const char *> keys)
{
    const QJsonValue v = field(o, keys);
    if (v.isString())
        return v.toString();
    if (v.isArray()) {
        QStringList parts;
        for (const QJsonValue &x : v.toArray()) {
            if (x.isString())
                parts << x.toString();
            else
                parts << x.toObject().value(QStringLiteral("text")).toString();
        }
        return parts.join(QString());
    }
    if (v.isObject()) {
        const QJsonObject i = v.toObject();
        if (i.contains(QStringLiteral("text")))
            return i.value(QStringLiteral("text")).toString();
        if (i.contains(QStringLiteral("message")))
            return i.value(QStringLiteral("message")).toString();
    }
    return {};
}

int rpcNum(const QJsonValue &id)
{
    if (id.isDouble())
        return int(id.toDouble());
    if (id.isString())
        return id.toString().toInt();
    return -1;
}

QString threadIdOf(const QJsonObject &result)
{
    const QJsonObject thread = result.value(QStringLiteral("thread")).toObject();
    QString id = thread.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        id = fieldText(result, {"threadId", "thread_id", "id"});
    return id;
}

QString turnIdOf(const QJsonObject &result)
{
    const QJsonObject turn = result.value(QStringLiteral("turn")).toObject();
    QString id = turn.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        id = fieldText(result, {"turnId", "turn_id"});
    return id;
}

qint64 numField(const QJsonObject &o, std::initializer_list<const char *> keys)
{
    const QJsonValue v = field(o, keys);
    return v.isDouble() ? qint64(v.toDouble()) : 0;
}

QString errorText(const QJsonValue &error)
{
    if (error.isString())
        return error.toString();
    const QJsonObject o = error.toObject();
    QString m = o.value(QStringLiteral("message")).toString();
    if (m.isEmpty())
        m = o.value(QStringLiteral("error")).toString();
    return m;
}

} // namespace

CodexAgent::CodexAgent(const QString &id, const Options &opts, QObject *parent)
    : Agent(id, opts, parent)
{
    if (!m_opts.resumeSessionId.isEmpty())
        m_sessionId = m_opts.resumeSessionId;
    m_status = QStringLiteral("idle");
    m_statusText = QStringLiteral("Idle");
}

CodexAgent::~CodexAgent()
{
    if (!m_proc)
        return;
    m_proc->disconnect(this);
    m_proc->terminate();
    if (!m_proc->waitForFinished(1500))
        m_proc->kill();
}

bool CodexAgent::waitForExit(int msecs)
{
    if (!m_proc || m_proc->state() == QProcess::NotRunning)
        return true;
    m_proc->disconnect(this);
    return m_proc->waitForFinished(msecs);
}

void CodexAgent::terminateProcess(bool force)
{
    if (m_proc && m_proc->state() != QProcess::NotRunning) {
        m_proc->disconnect(this);
        force ? m_proc->kill() : m_proc->terminate();
    }
}

void CodexAgent::releaseProcess()
{
    AgentProcess::reapAsync(m_proc);
    m_proc = nullptr;
}

CodexAgent::Mode CodexAgent::modeOf() const
{
    const QString m = m_opts.permissionMode;
    const QString write = m_opts.box.isEmpty() ? QStringLiteral("workspace-write") : QStringLiteral("danger-full-access");
    if (m == QLatin1String("plan"))
        return {QStringLiteral("on-request"), QStringLiteral("read-only")};
    if (m == QLatin1String("on-failure"))
        return {QStringLiteral("on-failure"), write};
    if (m == QLatin1String("on-request"))
        return {QStringLiteral("on-request"), write};
    if (m == QLatin1String("bypass"))
        return {QStringLiteral("never"), QStringLiteral("danger-full-access")};
    return {QStringLiteral("untrusted"), write};
}

QJsonObject CodexAgent::sessionConfig() const
{
    auto *app = AppController::instance();
    QJsonObject cfg{{QStringLiteral("skip_git_repo_check"), true}};
    if (!m_opts.effort.isEmpty())
        cfg.insert(QStringLiteral("model_reasoning_effort"), m_opts.effort);
    QJsonObject features;
    const bool boxed = !m_opts.box.isEmpty();
    if (boxed) {
        cfg.insert(QStringLiteral("check_for_update_on_startup"), false);
        features.insert(QStringLiteral("daemon_auto_start"), false);
    }
    if (askBeforeCompacting())
        features.insert(QStringLiteral("auto_compact"), false);

    OrchestrationHub *hub = app->hub();
    const QVariantMap caps = hub ? hub->sessionCapabilities(this) : app->resolveCapabilities(m_opts);
    const QString project = app->workspace()->projectFor(m_opts.cwd);
    const QString root = project.isEmpty() ? m_opts.cwd : project;
    QJsonObject servers;
    if (hub && !hub->socketPath().isEmpty()) {
        const QJsonObject env{{QStringLiteral("ORCH_SOCKET"), hubSocketPath()},
                              {QStringLiteral("ORCH_AGENT_ID"), m_id},
                              {QStringLiteral("ORCH_TOKEN"), hub->tokenFor(m_id)}};
        servers.insert(QStringLiteral("orchestrator"),
                       QJsonObject{{QStringLiteral("command"), bridgeProgram()},
                                   {QStringLiteral("args"), QJsonArray{QStringLiteral("mcp")}},
                                   {QStringLiteral("env"), env}});
    }
    if (!boxed && Capabilities::restricts(caps, QStringLiteral("mcp"))) {
        const QStringList chosen = Capabilities::ids(caps, QStringLiteral("mcp"));
        const QJsonObject configs = Capabilities::mcpServerConfigs(chosen, m_opts.cwd, root);
        for (auto it = configs.begin(); it != configs.end(); ++it) {
            const QJsonObject c = it.value().toObject();
            QJsonObject out;
            for (const char *k : {"command", "args", "env", "url"})
                if (c.contains(QLatin1String(k)))
                    out.insert(QLatin1String(k), c.value(QLatin1String(k)));
            if (!out.isEmpty())
                servers.insert(it.key(), out);
        }
        for (const QVariant &s : app->capabilityCatalog(m_opts.cwd).value(QStringLiteral("mcp")).toList()) {
            const QString id = s.toMap().value(QStringLiteral("id")).toString();
            if (!id.isEmpty() && !chosen.contains(id) && !servers.contains(id))
                servers.insert(id, QJsonObject{{QStringLiteral("enabled"), false}});
        }
    }
    if (!servers.isEmpty())
        cfg.insert(QStringLiteral("mcp_servers"), servers);

    if (!boxed && Capabilities::restricts(caps, QStringLiteral("skills"))) {
        const QStringList chosen = Capabilities::ids(caps, QStringLiteral("skills"));
        if (chosen.isEmpty()) {
            features.insert(QStringLiteral("skills"), false);
        } else {
            QJsonArray disabled;
            for (const QVariant &s : app->capabilityCatalog(m_opts.cwd).value(QStringLiteral("skills")).toList()) {
                const QString id = s.toMap().value(QStringLiteral("id")).toString();
                if (!id.isEmpty() && id != QLatin1String(Capabilities::kBuiltinSkills) && !chosen.contains(id))
                    disabled.append(id);
            }
            if (!disabled.isEmpty())
                cfg.insert(QStringLiteral("skills"), QJsonObject{{QStringLiteral("disabled"), disabled}});
        }
    }
    if (!features.isEmpty())
        cfg.insert(QStringLiteral("features"), features);
    return cfg;
}

QJsonObject CodexAgent::threadParams(bool resume) const
{
    const Mode mode = modeOf();
    QJsonObject p{{QStringLiteral("cwd"), runCwd()}, // Codex runs its commands there, so it must be the box's path
                  {QStringLiteral("approvalPolicy"), mode.approval},
                  {QStringLiteral("sandbox"), mode.sandbox},
                  {QStringLiteral("serviceName"), QStringLiteral("orchestrator")},
                  {QStringLiteral("config"), sessionConfig()}};
    if (!m_opts.model.isEmpty())
        p.insert(QStringLiteral("model"), m_opts.model);
    if (!m_opts.effort.isEmpty())
        p.insert(QStringLiteral("effort"), m_opts.effort);
    auto *app = AppController::instance();
    OrchestrationHub *hub = app ? app->hub() : nullptr;
    QString prompt = hub ? hub->sessionSystemPrompt(this) : QString();
    const QString expertDir = hub ? hub->sessionExpertDir(this) : QString();
    if (!expertDir.isEmpty())
        prompt += QStringLiteral("\n\nExpert skills are the SKILL.md files under %1. Read them and follow them when they apply.").arg(expertDir);
    if (!prompt.isEmpty())
        p.insert(QStringLiteral("developerInstructions"), prompt);
    if (resume)
        p.insert(QStringLiteral("threadId"), m_sessionId);
    return p;
}

bool CodexAgent::loadHistory()
{
    QString path = m_opts.transcriptPath;
    if (path.isEmpty() && !m_opts.resumeSessionId.isEmpty())
        path = findCodexTranscript(m_opts.resumeSessionId, claudeHome());
    if (path.isEmpty() || m_transcript->count() > 0)
        return false;
    const auto items = loadCodexTranscript(path, m_opts.cwd);
    if (items.isEmpty())
        return false;
    for (const auto &it : items)
        m_transcript->append(it);
    setSummary(lastAssistantText());
    return true;
}

void CodexAgent::start()
{
    if (loadHistory()) {
        TranscriptItem sys;
        sys.kind = QStringLiteral("system");
        sys.text = QStringLiteral("Resumed session %1").arg(m_sessionId);
        m_transcript->append(sys);
    }
    auto *app = AppController::instance();
    if (!ensureBox()) { // basebox: in its box or not at all (Boxes.h)
        if (m_hub)
            m_hub->agentFailed(this, m_lastError);
        return;
    }
    if (m_opts.box.isEmpty() && !app->codexAvailable()) {
        setError(QStringLiteral("Codex (`codex`) was not found on PATH"));
        return;
    }
    setSlashCommands({QVariantMap{{QStringLiteral("name"), QStringLiteral("compact")},
                                  {QStringLiteral("description"), QStringLiteral("Replace the conversation with a summary")}},
                      QVariantMap{{QStringLiteral("name"), QStringLiteral("clear")},
                                  {QStringLiteral("description"), QStringLiteral("Start a new session")}}});
    setContextWindow(400000);
    setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    if (!m_opts.task.isEmpty() && m_opts.role != QLatin1String("worker"))
        send(m_opts.task);
    else
        launch();
}

void CodexAgent::resume()
{
    if (startIfQueued())
        return;
    if (m_status == QLatin1String("stopped") || m_status == QLatin1String("error"))
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    releaseDeferred();
    if (!m_proc)
        launch();
    else
        flushPending();
}

QStringList CodexAgent::pendingUserMessages() const
{
    QStringList out;
    for (const QString &t : m_pending)
        if (!t.startsWith(QLatin1String("<side-channel")))
            out << t;
    return out;
}

QStringList CodexAgent::pendingDeliveries() const
{
    QStringList out = m_deferred;
    for (const QString &t : m_pending)
        if (t.startsWith(QLatin1String("<side-channel")))
            out << t;
    return out;
}

void CodexAgent::send(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return;
    startIfQueued();
    m_turnInterrupted = false;
    compactIfRequested(t);
    if (t == QLatin1String("/clear")) {
        TranscriptItem it;
        it.kind = QStringLiteral("user");
        it.text = t;
        m_transcript->append(it);
        if (!m_turnId.isEmpty()) {
            m_clearAfter = true;
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("Context will be cleared when this turn ends");
            m_transcript->append(s);
        } else {
            m_threadReady = false;
            startNewSession();
        }
        touch();
        return;
    }
    if (t == QLatin1String("/compact")) {
        compact();
        touch();
        return;
    }
    const bool now = m_threadReady && m_turnId.isEmpty() && m_approvals.isEmpty() && !m_userStopped;
    TranscriptItem it;
    it.kind = QStringLiteral("user");
    it.text = t;
    if (!now)
        it.meta.insert(QStringLiteral("queued"), true);
    const QString itemId = m_transcript->append(it);
    m_userItems.insert(t, itemId);
    if (m_userStopped) {
        m_pending << t;
        releaseDeferred();
        flushPending();
    } else {
        enqueue(t);
    }
    touch();
}

void CodexAgent::deliver(const QString &text)
{
    m_turnInterrupted = false;
    if (m_userStopped) {
        m_deferred << text;
        return;
    }
    enqueue(text);
}

void CodexAgent::enqueue(const QString &text)
{
    m_pending << text;
    setQueuedCount(int(m_pending.size()));
    if (!m_threadReady) {
        if (!m_proc)
            launch();
        return;
    }
    if (!m_turnId.isEmpty()) {
        maybeSteer();
        return;
    }
    flushPending();
}

void CodexAgent::flushPending()
{
    if (m_userStopped || !m_approvals.isEmpty() || m_compactInFlight)
        return;
    if (!m_threadReady) {
        if (!m_proc)
            launch();
        return;
    }
    if (!m_turnId.isEmpty()) {
        maybeSteer();
        return;
    }
    if (m_pending.isEmpty())
        return;
    if (outageRetryPending())
        cancelOutageRetry();
    const QString prompt = m_pending.join(QStringLiteral("\n\n"));
    m_pending.clear();
    setQueuedCount(0);
    for (auto it = m_userItems.begin(); it != m_userItems.end(); ++it)
        m_transcript->update(it.value(), [](TranscriptItem &t) { t.meta.remove(QStringLiteral("queued")); });
    m_userItems.clear();
    startTurn(prompt);
}

void CodexAgent::maybeSteer()
{
    if (!m_steerOk || m_turnId.isEmpty() || m_pending.isEmpty() || !m_steerBatch.isEmpty())
        return;
    m_steerBatch = m_pending;
    const QJsonArray input{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                       {QStringLiteral("text"), m_steerBatch.join(QStringLiteral("\n\n"))}}};
    rpc(QStringLiteral("turn/steer"), {{QStringLiteral("threadId"), m_sessionId},
                                       {QStringLiteral("turnId"), m_turnId},
                                       {QStringLiteral("input"), input}});
}

void CodexAgent::launch()
{
    if (m_proc)
        return;
    auto *app = AppController::instance();
    if (!ensureBox()) { // basebox: in its box or not at all (Boxes.h)
        if (m_hub)
            m_hub->agentFailed(this, m_lastError);
        return;
    }
    const bool boxed = !m_opts.box.isEmpty();
    if (!boxed && !app->codexAvailable()) {
        setError(QStringLiteral("Codex (`codex`) was not found on PATH"));
        if (m_hub)
            m_hub->agentFailed(this, QStringLiteral("Codex is not installed"));
        return;
    }
    QMap<QString, QString> env, secret;
    env.insert(QStringLiteral("ORCH_AGENT_ID"), m_id);
    env.insert(QStringLiteral("ORCH_SCREENSHOT_DIR"), boxed ? QDir::homePath() + QStringLiteral("/.cache/orchestrator/screenshots")
                                                            : app->workspace()->screenshotDir(m_opts.cwd));
    env.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
    if (m_hub) {
        env.insert(QStringLiteral("ORCH_SOCKET"), hubSocketPath());
        secret.insert(QStringLiteral("ORCH_TOKEN"), m_hub->tokenFor(m_id));
    }
    // The host's `codex login`, shared by every box; else the saved API key.
    if (boxed && !app->boxes()->syncLogin(m_opts.box, QStringLiteral("codex"))) {
        const QByteArray key = app->boxes()->openaiKey();
        if (!key.isEmpty()) {
            secret.insert(QStringLiteral("OPENAI_API_KEY"), QString::fromLatin1(key));
            secret.insert(QStringLiteral("CODEX_API_KEY"), QString::fromLatin1(key));
        }
    }
    m_proc = new AgentProcess(this);
    applyLaunch(m_proc, cliLaunch(app->codexPath(), QStringLiteral("codex"), QStringLiteral("codex"), {QStringLiteral("app-server")}, env, secret));
    connectProcess();
    m_buf.clear();
    m_stderrTail.clear();
    m_initialized = false;
    m_threadReady = false;
    m_steerOk = true;
    m_turnId.clear();
    m_wait.clear();
    m_compactInFlight = false;
    m_steerBatch.clear();
    setStatus(QStringLiteral("busy"), QStringLiteral("Starting Codex…"));
    AgentProcess *proc = m_proc;
    proc->start();
    if (m_proc != proc)
        return;
    rpc(QStringLiteral("initialize"),
        {{QStringLiteral("clientInfo"), QJsonObject{{QStringLiteral("name"), QStringLiteral("orchestrator")},
                                                    {QStringLiteral("title"), QStringLiteral("Orchestrator")},
                                                    {QStringLiteral("version"), QStringLiteral("0.1.0")}}},
         {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("experimentalApi"), true}}}});
}

void CodexAgent::connectProcess()
{
    connect(m_proc, &AgentProcess::readyReadStandardOutput, this, &CodexAgent::onStdout);
    connect(m_proc, &AgentProcess::readyReadStandardError, this, [this] {
        noteOutput();
        m_stderrTail += QString::fromUtf8(m_proc->readAllStandardError());
        if (m_stderrTail.size() > 4000)
            m_stderrTail = m_stderrTail.right(4000);
    });
    connect(m_proc, &AgentProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart && m_proc) {
            const QString err = QStringLiteral("Failed to start Codex: %1").arg(m_proc->errorString());
            m_proc->deleteLater();
            m_proc = nullptr;
            setError(err);
            if (m_hub)
                m_hub->agentFailed(this, err);
        }
    });
    connect(m_proc, &AgentProcess::finished, this, [this](int code, QProcess::ExitStatus) { finishProcess(code); });
}

void CodexAgent::rpc(const QString &method, const QJsonObject &params)
{
    if (!m_proc)
        return;
    const int id = ++m_rpcSeq;
    m_wait.insert(id, method);
    writeMessage({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                  {QStringLiteral("id"), id},
                  {QStringLiteral("method"), method},
                  {QStringLiteral("params"), params}});
}

void CodexAgent::writeMessage(const QJsonObject &obj)
{
    if (!m_proc)
        return;
    m_proc->write(QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n');
}

void CodexAgent::replyRpc(const QJsonValue &id, const QJsonObject &result)
{
    writeMessage({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("id"), id}, {QStringLiteral("result"), result}});
}

void CodexAgent::startThread()
{
    if (!m_sessionId.isEmpty() && m_opts.forkSession)
        rpc(QStringLiteral("thread/fork"), {{QStringLiteral("threadId"), m_sessionId}});
    else if (!m_sessionId.isEmpty())
        rpc(QStringLiteral("thread/resume"), threadParams(true));
    else
        rpc(QStringLiteral("thread/start"), threadParams(false));
}

void CodexAgent::startTurn(const QString &text)
{
    m_finalText.clear();
    m_sawTextDelta = false;
    m_items.clear();
    const Mode mode = modeOf();
    QJsonObject params{{QStringLiteral("threadId"), m_sessionId},
                       {QStringLiteral("input"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), text}}}},
                       {QStringLiteral("approvalPolicy"), mode.approval},
                       {QStringLiteral("sandbox"), mode.sandbox}};
    if (!m_opts.model.isEmpty())
        params.insert(QStringLiteral("model"), m_opts.model);
    if (!m_opts.effort.isEmpty())
        params.insert(QStringLiteral("effort"), m_opts.effort);
    setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
    rpc(QStringLiteral("turn/start"), params);
}

void CodexAgent::onStdout()
{
    if (!m_proc)
        return;
    noteOutput();
    m_buf += m_proc->readAllStandardOutput();
    int nl = -1;
    while ((nl = m_buf.indexOf('\n')) >= 0) {
        const QByteArray line = m_buf.left(nl).trimmed();
        m_buf = m_buf.mid(nl + 1);
        if (line.isEmpty())
            continue;
        const QJsonObject o = QJsonDocument::fromJson(line).object();
        if (!o.isEmpty())
            onLine(o);
    }
}

void CodexAgent::onLine(const QJsonObject &msg)
{
    const QString method = msg.value(QStringLiteral("method")).toString();
    const bool hasId = msg.contains(QStringLiteral("id")) && !msg.value(QStringLiteral("id")).isNull();
    if (!method.isEmpty() && hasId) {
        onServerRequest(method, msg.value(QStringLiteral("id")), msg.value(QStringLiteral("params")).toObject());
        return;
    }
    if (hasId && (msg.contains(QStringLiteral("result")) || msg.contains(QStringLiteral("error")))) {
        onResult(msg.value(QStringLiteral("id")), msg.value(QStringLiteral("result")), msg.contains(QStringLiteral("error")) ? msg.value(QStringLiteral("error")) : QJsonValue());
        return;
    }
    if (!method.isEmpty())
        onNotification(method, msg.value(QStringLiteral("params")).toObject());
}

void CodexAgent::onThreadReady(const QJsonObject &result)
{
    const QString id = threadIdOf(result);
    if (!id.isEmpty())
        setSessionId(id);
    if (m_threadReady)
        return;
    m_threadReady = true;
    m_seenIn = 0;
    m_seenOut = 0;
    m_opts.forkSession = false;
    setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    rpc(QStringLiteral("account/rateLimits/read"), {}); // Codex's /status
    if (std::exchange(m_compactAfter, false)) {
        compact(); // what's pending waits for it
        return;
    }
    flushPending();
}

void CodexAgent::onResult(const QJsonValue &id, const QJsonValue &resultVal, const QJsonValue &error)
{
    const int n = rpcNum(id);
    const QString method = m_wait.take(n);
    const bool failed = error.isObject() || (error.isString() && !error.toString().isEmpty());
    const QString err = errorText(error);
    const QJsonObject result = resultVal.toObject();
    if (method == QLatin1String("initialize")) {
        if (failed) {
            setError(err.isEmpty() ? QStringLiteral("Codex rejected the app-server handshake") : err);
            return;
        }
        m_initialized = true;
        writeMessage({{QStringLiteral("jsonrpc"), QStringLiteral("2.0")}, {QStringLiteral("method"), QStringLiteral("initialized")}});
        startThread();
        return;
    }
    if (method == QLatin1String("thread/fork")) {
        if (failed) {
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("Couldn't fork the session%1. Resuming it instead.").arg(err.isEmpty() ? QString() : QStringLiteral(": %1").arg(err));
            m_transcript->append(s);
            m_opts.forkSession = false;
            rpc(QStringLiteral("thread/resume"), threadParams(true));
            return;
        }
        onThreadReady(result);
        return;
    }
    if (method == QLatin1String("thread/resume")) {
        if (failed) {
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("Couldn't resume session %1%2. Starting a new one.")
                         .arg(m_sessionId, err.isEmpty() ? QString() : QStringLiteral(": %1").arg(err));
            m_transcript->append(s);
            m_sessionId.clear();
            emit sessionIdChanged();
            rpc(QStringLiteral("thread/start"), threadParams(false));
            return;
        }
        onThreadReady(result);
        return;
    }
    if (method == QLatin1String("thread/start")) {
        if (failed) {
            const QString msg = err.isEmpty() ? QStringLiteral("Codex could not start a session") : err;
            setError(msg);
            if (m_hub)
                m_hub->agentFailed(this, msg);
            return;
        }
        onThreadReady(result);
        return;
    }
    if (method == QLatin1String("turn/start")) {
        if (failed) {
            finishTurn(false, false, err.isEmpty() ? QStringLiteral("The turn failed to start") : err);
            return;
        }
        const QString turn = turnIdOf(result);
        if (!turn.isEmpty())
            m_turnId = turn;
        if (m_status != QLatin1String("waiting"))
            setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
        return;
    }
    if (method == QLatin1String("turn/steer")) {
        if (failed) {
            m_steerOk = false;
            m_steerBatch.clear();
            return;
        }
        for (const QString &t : std::as_const(m_steerBatch)) {
            m_pending.removeAll(t);
            const QString itemId = m_userItems.take(t);
            if (!itemId.isEmpty())
                m_transcript->update(itemId, [](TranscriptItem &it) { it.meta.remove(QStringLiteral("queued")); });
        }
        m_steerBatch.clear();
        setQueuedCount(int(m_pending.size()));
        return;
    }
    if (method == QLatin1String("account/rateLimits/read")) {
        if (!failed)
            AppController::instance()->updateCodexUsage(result.value(QStringLiteral("rateLimits")).toObject().isEmpty()
                                                            ? result.value(QStringLiteral("rate_limits")).toObject()
                                                            : result.value(QStringLiteral("rateLimits")).toObject());
        return;
    }
    if (method == QLatin1String("thread/compact/start")) {
        m_compactInFlight = false;
        if (failed) {
            TranscriptItem e;
            e.kind = QStringLiteral("error");
            e.text = err.isEmpty() ? QStringLiteral("Compaction failed") : QStringLiteral("Compaction failed: %1").arg(err);
            m_transcript->append(e);
            flushPending();
            return;
        }
        noteCompactDone();
        return;
    }
    if (method == QLatin1String("thread/rollback")) {
        const QString itemId = std::exchange(m_rewindItem, {});
        const QString text = std::exchange(m_rewindText, {});
        if (failed || itemId.isEmpty()) {
            emit rewindFailed(itemId, err.isEmpty() ? QStringLiteral("Couldn't rewind the conversation") : err);
            return;
        }
        m_transcript->truncateFrom(itemId);
        emit rewound(itemId, text, QStringLiteral("Conversation rewound"));
    }
}

void CodexAgent::onNotification(const QString &methodIn, const QJsonObject &params)
{
    const QString method = normMethod(methodIn);
    if (method == QLatin1String("thread/started")) {
        onThreadReady(params);
        return;
    }
    if (method == QLatin1String("turn/started")) {
        const QString turn = turnIdOf(params);
        if (!turn.isEmpty())
            m_turnId = turn;
        if (m_approvals.isEmpty())
            setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
        return;
    }
    if (method == QLatin1String("turn/completed")) {
        const QJsonObject turn = params.value(QStringLiteral("turn")).toObject();
        QString status = turn.value(QStringLiteral("status")).toString();
        if (status.isEmpty())
            status = params.value(QStringLiteral("status")).toString();
        QString err = errorText(turn.value(QStringLiteral("error")));
        if (err.isEmpty())
            err = errorText(params.value(QStringLiteral("error")));
        const bool interrupted = m_interrupted || status == QLatin1String("interrupted") || status == QLatin1String("cancelled");
        const bool ok = !interrupted && (status.isEmpty() || status == QLatin1String("completed") || status == QLatin1String("success"));
        finishTurn(ok, interrupted, err);
        return;
    }
    if (method == QLatin1String("account/rateLimits/updated")) {
        AppController::instance()->updateCodexUsage(params.value(QStringLiteral("rateLimits")).toObject().isEmpty()
                                                        ? params.value(QStringLiteral("rate_limits")).toObject()
                                                        : params.value(QStringLiteral("rateLimits")).toObject());
        return;
    }
    if (method == QLatin1String("thread/tokenUsage/updated") || method == QLatin1String("thread/tokenUsage/update")) {
        applyUsage(params.value(QStringLiteral("tokenUsage")).toObject().isEmpty() ? params.value(QStringLiteral("token_usage")).toObject()
                                                                                    : params.value(QStringLiteral("tokenUsage")).toObject());
        return;
    }
    if (method == QLatin1String("item/started")) {
        handleItem(params.value(QStringLiteral("item")).toObject(), false);
        return;
    }
    if (method == QLatin1String("item/completed")) {
        handleItem(params.value(QStringLiteral("item")).toObject(), true);
        return;
    }
    if (method == QLatin1String("item/agentMessage/delta")) {
        const QString delta = fieldText(params, {"delta", "text"});
        if (!delta.isEmpty()) {
            m_transcript->appendText(ensureAssistant(), delta);
            m_finalText += delta;
            m_sawTextDelta = true;
        }
        return;
    }
    if (method == QLatin1String("item/reasoning/summaryTextDelta") || method == QLatin1String("item/reasoning/textDelta")) {
        const QString delta = fieldText(params, {"delta", "text"});
        if (!delta.isEmpty())
            m_transcript->appendText(ensureThinking(), delta);
        return;
    }
    if (method == QLatin1String("item/commandExecution/outputDelta")) {
        const QString sid = fieldText(params, {"itemId", "item_id"});
        const QString delta = fieldText(params, {"delta", "output"});
        const QString tid = m_items.value(sid);
        if (!tid.isEmpty() && !delta.isEmpty())
            m_transcript->update(tid, [&](TranscriptItem &t) { t.toolOutput += delta; });
        return;
    }
    if (method == QLatin1String("thread/compacted")) {
        noteCompactDone();
        return;
    }
    if (method == QLatin1String("error")) {
        const QString err = fieldText(params, {"message", "error"});
        if (!m_turnId.isEmpty())
            return;
        if (!err.isEmpty()) {
            TranscriptItem e;
            e.kind = QStringLiteral("error");
            e.text = err;
            m_transcript->append(e);
        }
    }
}

QString CodexAgent::ensureAssistant()
{
    if (m_textItem.isEmpty()) {
        TranscriptItem it;
        it.kind = QStringLiteral("assistant");
        it.streaming = true;
        m_textItem = m_transcript->append(it);
    }
    return m_textItem;
}

QString CodexAgent::ensureThinking()
{
    if (m_thinkingItem.isEmpty()) {
        TranscriptItem it;
        it.kind = QStringLiteral("thinking");
        it.streaming = true;
        m_thinkingItem = m_transcript->append(it);
        setStatus(QStringLiteral("busy"), QStringLiteral("Thinking…"));
    }
    return m_thinkingItem;
}

void CodexAgent::handleItem(const QJsonObject &item, bool done)
{
    if (item.isEmpty())
        return;
    const QString type = item.value(QStringLiteral("type")).toString();
    const QString sid = item.value(QStringLiteral("id")).toString();
    if (type == QLatin1String("userMessage") || type == QLatin1String("user_message"))
        return;
    if (type == QLatin1String("agentMessage") || type == QLatin1String("agent_message")) {
        const QString text = fieldText(item, {"text", "message"});
        if (!m_sawTextDelta && !text.isEmpty()) {
            m_transcript->appendText(ensureAssistant(), text);
            m_finalText += text;
        }
        if (done && !m_textItem.isEmpty()) {
            m_transcript->update(m_textItem, [](TranscriptItem &t) { t.streaming = false; });
            m_textItem.clear();
            m_sawTextDelta = false;
        }
        return;
    }
    if (type == QLatin1String("reasoning")) {
        const QString text = fieldText(item, {"summary", "text", "content"});
        if (!text.isEmpty() && m_thinkingItem.isEmpty())
            m_transcript->appendText(ensureThinking(), text);
        if (done && !m_thinkingItem.isEmpty()) {
            m_transcript->update(m_thinkingItem, [](TranscriptItem &t) { t.streaming = false; });
            m_thinkingItem.clear();
        }
        return;
    }
    if (type == QLatin1String("error")) {
        TranscriptItem e;
        e.kind = QStringLiteral("error");
        e.text = fieldText(item, {"message", "text"});
        if (!e.text.isEmpty())
            m_transcript->append(e);
        return;
    }

    QString name;
    QString kind;
    QJsonObject input;
    QString output;
    QString status = QStringLiteral("done");
    const QString rawStatus = item.value(QStringLiteral("status")).toString();
    if (rawStatus == QLatin1String("failed") || rawStatus == QLatin1String("error"))
        status = QStringLiteral("error");
    else if (rawStatus == QLatin1String("declined") || rawStatus == QLatin1String("denied"))
        status = QStringLiteral("denied");
    if (type == QLatin1String("commandExecution") || type == QLatin1String("command_execution")) {
        name = QStringLiteral("Shell");
        kind = QStringLiteral("bash");
        const QString command = fieldText(item, {"command", "commandLine", "command_line"});
        input.insert(QStringLiteral("command"), command);
        output = fieldText(item, {"aggregatedOutput", "aggregated_output", "stdout", "output"});
        const int code = int(numField(item, {"exitCode", "exit_code"}));
        if (done && code != 0 && status == QLatin1String("done")) {
            status = QStringLiteral("error");
            if (!output.isEmpty())
                output += QLatin1Char('\n');
            output += QStringLiteral("(exit code %1)").arg(code);
        }
        setStatus(QStringLiteral("busy"), command.isEmpty() ? QStringLiteral("Running a command") : truncate(command, 80));
    } else if (type == QLatin1String("fileChange") || type == QLatin1String("file_change")) {
        name = QStringLiteral("Edit");
        kind = QStringLiteral("edit");
        QStringList paths;
        for (const QJsonValue &c : item.value(QStringLiteral("changes")).toArray()) {
            const QJsonObject o = c.toObject();
            const QString path = o.value(QStringLiteral("path")).toString();
            if (!path.isEmpty())
                paths << path;
            const QString diff = o.value(QStringLiteral("diff")).toString();
            if (!diff.isEmpty())
                output += diff + QLatin1Char('\n');
            if (o.value(QStringLiteral("kind")).toString() == QLatin1String("add"))
                name = QStringLiteral("Write");
        }
        if (!paths.isEmpty())
            input.insert(QStringLiteral("file_path"), paths.first());
        setStatus(QStringLiteral("busy"), paths.isEmpty() ? QStringLiteral("Editing") : QStringLiteral("Editing %1").arg(QFileInfo(paths.first()).fileName()));
    } else if (type == QLatin1String("mcpToolCall") || type == QLatin1String("mcp_tool_call")) {
        const QString server = fieldText(item, {"server", "serverName"});
        const QString tool = fieldText(item, {"tool", "toolName", "name"});
        // Claude's naming, so the UI treats it alike (code_search → a lookup, orchestrator tools → team calls)
        name = server.isEmpty() ? tool : QStringLiteral("mcp__%1__%2").arg(server, tool);
        kind = toolKind(name);
        const QJsonValue args = field(item, {"arguments", "args", "input"});
        input = args.isObject() ? args.toObject() : QJsonObject{{QStringLiteral("input"), args}};
        const QJsonObject res = field(item, {"result"}).toObject();
        output = res.contains(QStringLiteral("content")) ? AgentUtil::contentText(res.value(QStringLiteral("content"))) : QString();
        if (output.isEmpty() && res.contains(QStringLiteral("structuredContent")))
            output = prettyJson(res.value(QStringLiteral("structuredContent")).toObject());
        if (output.isEmpty())
            output = fieldText(item, {"result", "output"});
        if (output.isEmpty() && !res.isEmpty())
            output = prettyJson(res);
        if (output.isEmpty() && field(item, {"error"}).isObject())
            output = errorText(field(item, {"error"}));
        setStatus(QStringLiteral("busy"), name);
    } else if (type == QLatin1String("webSearch") || type == QLatin1String("web_search")) {
        name = QStringLiteral("WebSearch");
        kind = QStringLiteral("web");
        input.insert(QStringLiteral("query"), fieldText(item, {"query"}));
        setStatus(QStringLiteral("busy"), QStringLiteral("Searching"));
    } else if (type == QLatin1String("todoList") || type == QLatin1String("todo_list")) {
        name = QStringLiteral("TodoWrite");
        kind = QStringLiteral("todo");
        input.insert(QStringLiteral("items"), item.value(QStringLiteral("items")));
    } else if (type == QLatin1String("imageView") || type == QLatin1String("image_view")) {
        // as a Read of the image, so the transcript shows it as a thumbnail
        name = QStringLiteral("Read");
        kind = QStringLiteral("read");
        const QString path = fieldText(item, {"path"});
        input.insert(QStringLiteral("file_path"), path);
        setStatus(QStringLiteral("busy"), QStringLiteral("Viewing %1").arg(QFileInfo(path).fileName()));
    } else if (type == QLatin1String("plan")) {
        name = QStringLiteral("Plan");
        kind = QStringLiteral("other");
        output = fieldText(item, {"text", "plan"});
    } else {
        name = type.isEmpty() ? QStringLiteral("Tool") : type;
        kind = QStringLiteral("other");
        output = fieldText(item, {"text", "output", "message"});
    }

    const QString existing = m_items.value(sid);
    if (existing.isEmpty()) {
        TranscriptItem it;
        fillTool(it, name, input, m_opts.cwd);
        if (!kind.isEmpty())
            it.toolKind = kind;
        it.toolStatus = done ? status : QStringLiteral("running");
        if (!output.isEmpty())
            it.toolOutput = truncate(output, 20000);
        const QString tid = m_transcript->append(it);
        if (!sid.isEmpty())
            m_items.insert(sid, tid);
    } else {
        m_transcript->update(existing, [&](TranscriptItem &t) {
            if (done)
                t.toolStatus = status;
            if (!output.isEmpty())
                t.toolOutput = truncate(output, 20000);
            if (t.toolSummary.isEmpty() && !input.isEmpty())
                t.toolSummary = toolSummary(name, input, m_opts.cwd);
        });
    }
}

void CodexAgent::applyUsage(const QJsonObject &usage)
{
    if (usage.isEmpty())
        return;
    const QJsonObject total = usage.value(QStringLiteral("total")).toObject();
    const QJsonObject last = usage.value(QStringLiteral("last")).toObject();
    qint64 in = numField(total, {"inputTokens", "input_tokens"});
    qint64 out = numField(total, {"outputTokens", "output_tokens"});
    if (in < m_seenIn)
        m_seenIn = 0;
    if (out < m_seenOut)
        m_seenOut = 0;
    const qint64 dIn = qMax<qint64>(0, in - m_seenIn);
    const qint64 dOut = qMax<qint64>(0, out - m_seenOut);
    m_seenIn = in;
    m_seenOut = out;
    qint64 context = numField(last, {"inputTokens", "input_tokens"}) + numField(last, {"cachedInputTokens", "cached_input_tokens"});
    if (context <= 0)
        context = numField(total, {"totalTokens", "total_tokens"});
    addUsage(0, dIn, dOut, context, 0);
    const qint64 window = numField(usage, {"modelContextWindow", "model_context_window"});
    if (window > 0)
        setContextWindow(window);
}

void CodexAgent::finishTurn(bool ok, bool interrupted, const QString &error)
{
    m_turnId.clear();
    m_steerBatch.clear();
    closeOpen(ok ? QStringLiteral("done") : QStringLiteral("error"));
    if (m_stopRequested)
        return;
    if (interrupted) {
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Interrupted");
        m_transcript->append(s);
        m_interrupted = false;
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
        if (m_hub && !m_userStopped)
            m_hub->agentFailed(this, QStringLiteral("interrupted by the user"));
        emit turnFinished(m_finalText);
        flushPending();
        return;
    }
    if (!ok) {
        const QString err = error.isEmpty() ? truncate(m_stderrTail.trimmed().section(QLatin1Char('\n'), 0, 0), 400) : error;
        if (handUsageLimitToParent(err.isEmpty() ? QStringLiteral("usage limit") : err))
            return;
        if (!m_userStopped && retryAfterOutage(err.isEmpty() ? QStringLiteral("the turn failed") : err, isTransientApiError(err) ? -1 : 3))
            return;
        TranscriptItem e;
        e.kind = QStringLiteral("error");
        e.text = err.isEmpty() ? QStringLiteral("The turn failed") : err;
        m_transcript->append(e);
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
        if (m_hub)
            m_hub->agentFailed(this, e.text);
        emit turnFinished(m_finalText.isEmpty() ? e.text : m_finalText);
        return;
    }
    setLimitBlocked(false);
    outageOver();
    addUsage(0, 0, 0, 0, 1);
    if (!m_finalText.isEmpty())
        setSummary(m_finalText);
    bumpUnread();
    setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    if (std::exchange(m_clearAfter, false)) {
        m_threadReady = false;
        startNewSession();
    }
    emit turnFinished(m_finalText);
    if (std::exchange(m_compactAfter, false)) {
        compact();
        return;
    }
    flushPending();
}

void CodexAgent::finishProcess(int exitCode)
{
    if (!m_proc)
        return;
    onStdout();
    m_proc->deleteLater();
    m_proc = nullptr;
    if (!m_opts.box.isEmpty()) // a token Codex refreshed in the box goes back to the host and the other boxes
        AppController::instance()->boxes()->syncLogin(m_opts.box, QStringLiteral("codex"));
    m_initialized = false;
    m_threadReady = false;
    const bool hadTurn = !m_turnId.isEmpty();
    m_turnId.clear();
    m_wait.clear();
    m_compactInFlight = false;
    m_steerBatch.clear();
    closeOpen(QStringLiteral("error"));
    const bool stopped = std::exchange(m_stopRequested, false);
    if (stopped) {
        setStatus(QStringLiteral("stopped"), QStringLiteral("Stopped"));
        if (m_hub)
            m_hub->agentStopped(this);
        return;
    }
    if (m_interrupted) {
        m_interrupted = false;
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Interrupted");
        m_transcript->append(s);
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
        if (m_hub)
            m_hub->agentFailed(this, QStringLiteral("interrupted by the user"));
        if (hadTurn)
            emit turnFinished(m_finalText);
        return;
    }
    if (exitCode != 0 || hadTurn) {
        QString err = truncate(m_stderrTail.trimmed().section(QLatin1Char('\n'), 0, 0), 400);
        if (err.isEmpty())
            err = exitCode == 0 ? QStringLiteral("Codex exited during a turn") : QStringLiteral("Codex exited with code %1").arg(exitCode);
        if (handUsageLimitToParent(err))
            return;
        if (!m_userStopped && retryAfterOutage(err, isTransientApiError(m_stderrTail + err) ? -1 : 3))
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
    setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
    flushPending();
}

void CodexAgent::closeOpen(const QString &toolStatus)
{
    if (!m_textItem.isEmpty()) {
        m_transcript->update(m_textItem, [](TranscriptItem &t) { t.streaming = false; });
        m_textItem.clear();
    }
    if (!m_thinkingItem.isEmpty()) {
        m_transcript->update(m_thinkingItem, [](TranscriptItem &t) { t.streaming = false; });
        m_thinkingItem.clear();
    }
    for (const QString &id : std::as_const(m_items)) {
        const TranscriptItem *t = m_transcript->find(id);
        if (t && t->kind == QLatin1String("tool") && t->toolStatus == QLatin1String("running"))
            m_transcript->update(id, [&](TranscriptItem &x) { x.toolStatus = toolStatus; });
    }
}

void CodexAgent::refreshStatus()
{
    if (m_stopRequested || m_userStopped)
        return;
    if (!m_approvals.isEmpty())
        setStatus(QStringLiteral("waiting"), m_approvals.size() > 1 ? QStringLiteral("Waiting for %1 approvals").arg(m_approvals.size())
                                                                     : QStringLiteral("Waiting for permission"));
    else if (!m_turnId.isEmpty())
        setStatus(QStringLiteral("busy"), m_items.isEmpty() ? QStringLiteral("Thinking…") : QStringLiteral("Working…"));
    else if (m_proc)
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
}

void CodexAgent::noteCompactDone()
{
    if (m_compactNoted)
        return;
    m_compactNoted = true;
    noteCompacted();
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("Context compacted");
    m_transcript->append(s);
    flushPending();
}

void CodexAgent::onServerRequest(const QString &methodIn, const QJsonValue &id, const QJsonObject &params)
{
    const QString method = normMethod(methodIn);
    const bool question = method.contains(QLatin1String("UserInput"), Qt::CaseInsensitive) || method.contains(QLatin1String("elicitation"), Qt::CaseInsensitive);
    const bool plan = method.contains(QLatin1String("plan"), Qt::CaseInsensitive) && !method.contains(QLatin1String("file"), Qt::CaseInsensitive);
    const bool legacy = !method.contains(QLatin1Char('/'));
    if (!question && fullAutonomy()) {
        replyRpc(id, {{QStringLiteral("decision"), legacy ? QStringLiteral("approved") : QStringLiteral("accept")}});
        return;
    }
    const QString requestId = QStringLiteral("cx%1").arg(id.isDouble() ? QString::number(qlonglong(id.toDouble())) : id.toString());
    m_approvals.insert(requestId, QJsonObject{{QStringLiteral("rpcId"), id}, {QStringLiteral("method"), method}, {QStringLiteral("question"), question}});

    TranscriptItem it;
    it.kind = QStringLiteral("permission");
    it.requestId = requestId;
    it.permissionState = QStringLiteral("pending");
    if (question) {
        it.toolName = QStringLiteral("AskUserQuestion");
        QVariantList questions;
        const QJsonArray raw = params.value(QStringLiteral("questions")).toArray();
        for (const QJsonValue &v : raw) {
            const QJsonObject q = v.toObject();
            const QString text = fieldText(q, {"question", "prompt", "text"});
            const QString qid = q.value(QStringLiteral("id")).toString();
            m_questionKey.insert(requestId + QLatin1Char('\n') + text, qid.isEmpty() ? text : qid);
            QVariantList options;
            for (const QJsonValue &ov : q.value(QStringLiteral("options")).toArray()) {
                const QJsonObject o = ov.toObject();
                options << QVariantMap{{QStringLiteral("label"), o.value(QStringLiteral("label")).toString()},
                                       {QStringLiteral("description"), o.value(QStringLiteral("description")).toString()}};
            }
            questions << QVariantMap{{QStringLiteral("question"), text},
                                     {QStringLiteral("header"), q.value(QStringLiteral("header")).toString()},
                                     {QStringLiteral("options"), options},
                                     {QStringLiteral("multiSelect"), q.value(QStringLiteral("multiSelect")).toBool() || q.value(QStringLiteral("multi_select")).toBool()}};
        }
        it.toolDetail.insert(QStringLiteral("questions"), questions);
        it.toolSummary = questions.isEmpty() ? QStringLiteral("Question") : questions.first().toMap().value(QStringLiteral("question")).toString();
    } else if (plan) {
        it.toolName = QStringLiteral("ExitPlanMode");
        it.toolSummary = QStringLiteral("Approve the plan");
        it.text = fieldText(params, {"reason", "plan", "text"});
    } else if (method.contains(QLatin1String("file"), Qt::CaseInsensitive) || method.contains(QLatin1String("patch"), Qt::CaseInsensitive)) {
        it.toolName = QStringLiteral("Edit");
        it.toolKind = QStringLiteral("edit");
        QStringList paths;
        QString diff;
        QJsonArray changes = params.value(QStringLiteral("changes")).toArray();
        for (const QJsonValue &c : changes) {
            const QJsonObject o = c.toObject();
            if (!o.value(QStringLiteral("path")).toString().isEmpty())
                paths << o.value(QStringLiteral("path")).toString();
            diff += o.value(QStringLiteral("diff")).toString();
        }
        it.toolSummary = paths.isEmpty() ? QStringLiteral("File change") : paths.join(QStringLiteral(", "));
        it.toolOutput = diff;
        it.toolDetail = QVariantMap{{QStringLiteral("file_path"), paths.value(0)}, {QStringLiteral("diff"), diff}};
        it.text = fieldText(params, {"reason"});
    } else {
        it.toolName = QStringLiteral("Shell");
        it.toolKind = QStringLiteral("bash");
        const QString command = fieldText(params, {"command", "commandLine", "command_line"});
        it.toolSummary = command.isEmpty() ? QStringLiteral("Command") : command;
        it.toolDetail = QVariantMap{{QStringLiteral("command"), command}, {QStringLiteral("cwd"), params.value(QStringLiteral("cwd")).toString()}};
        it.text = fieldText(params, {"reason"});
    }
    m_transcript->append(it);
    setPendingPermissions(int(m_approvals.size()));
    setStatus(QStringLiteral("waiting"), question ? QStringLiteral("Waiting for an answer") : QStringLiteral("Waiting for permission"));
    emit permissionRequested(requestId);
}

void CodexAgent::respondPermission(const QString &requestId, const QString &decision, const QString &message)
{
    if (!m_approvals.contains(requestId)) {
        Agent::respondPermission(requestId, decision, message);
        return;
    }
    const QJsonObject rec = m_approvals.take(requestId);
    const QString method = rec.value(QStringLiteral("method")).toString();
    const bool legacy = !method.contains(QLatin1Char('/'));
    const bool question = rec.value(QStringLiteral("question")).toBool();
    QJsonObject result;
    if (question && decision != QLatin1String("deny") && rec.contains(QStringLiteral("answers"))) {
        result = rec.value(QStringLiteral("answers")).toObject();
    } else if (decision == QLatin1String("deny")) {
        result.insert(QStringLiteral("decision"), legacy ? QStringLiteral("denied") : QStringLiteral("decline"));
        if (!message.isEmpty())
            result.insert(QStringLiteral("message"), message);
    } else if (decision == QLatin1String("allowAlways")) {
        result.insert(QStringLiteral("decision"), legacy ? QStringLiteral("approved_for_session") : QStringLiteral("acceptForSession"));
    } else {
        result.insert(QStringLiteral("decision"), legacy ? QStringLiteral("approved") : QStringLiteral("accept"));
    }
    replyRpc(rec.value(QStringLiteral("rpcId")), result);
    Agent::respondPermission(requestId, decision, message);
    refreshStatus();
}

void CodexAgent::answerToolQuestion(const QString &requestId, const QVariantMap &answers)
{
    if (!m_approvals.contains(requestId))
        return;
    QJsonObject ans;
    for (auto it = answers.cbegin(); it != answers.cend(); ++it) {
        const QString key = m_questionKey.value(requestId + QLatin1Char('\n') + it.key(), it.key());
        QJsonArray arr;
        for (const QString &p : it.value().toString().split(QStringLiteral(", ")))
            if (!p.trimmed().isEmpty())
                arr.append(p.trimmed());
        ans.insert(key, QJsonObject{{QStringLiteral("answers"), arr}});
    }
    QJsonObject rec = m_approvals.value(requestId);
    rec.insert(QStringLiteral("answers"), QJsonObject{{QStringLiteral("answers"), ans}});
    m_approvals.insert(requestId, rec);
    for (const auto &it : m_transcript->items())
        if (it.kind == QLatin1String("permission") && it.requestId == requestId)
            m_transcript->update(it.id, [&](TranscriptItem &t) { t.meta.insert(QStringLiteral("answers"), answers); });
    respondPermission(requestId, QStringLiteral("allow"));
}

void CodexAgent::setModel(const QString &model)
{
    const QString prev = m_opts.model;
    Agent::setModel(model);
    if (prev == m_opts.model || m_turnId.isEmpty())
        return;
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("Model changes to %1 on the next turn").arg(m_opts.model.isEmpty() ? QStringLiteral("the default") : m_opts.model);
    m_transcript->append(s);
}

void CodexAgent::setEffort(const QString &effort)
{
    const QString prev = m_opts.effort;
    Agent::setEffort(effort);
    if (prev == m_opts.effort || m_turnId.isEmpty())
        return;
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = m_opts.effort.isEmpty() ? QStringLiteral("Effort resets to the model default on the next turn")
                                     : QStringLiteral("Effort changes to %1 on the next turn").arg(m_opts.effort);
    m_transcript->append(s);
}

void CodexAgent::setPermissionMode(const QString &mode)
{
    Agent::setPermissionMode(mode);
    if (!fullAutonomy())
        return;
    const QStringList ids = m_approvals.keys();
    for (const QString &id : ids) {
        if (!m_approvals.value(id).value(QStringLiteral("question")).toBool())
            respondPermission(id, QStringLiteral("allow"));
    }
}

void CodexAgent::compact()
{
    if (m_sessionId.isEmpty() && m_pending.isEmpty() && m_transcript->count() == 0) {
        TranscriptItem e;
        e.kind = QStringLiteral("error");
        e.text = QStringLiteral("Nothing to compact yet");
        m_transcript->append(e);
        return;
    }
    if (!m_turnId.isEmpty() || !m_threadReady) {
        m_compactAfter = true;
        if (!m_proc)
            launch();
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Compacting context after this turn…");
        m_transcript->append(s);
        return;
    }
    m_compactNoted = false;
    m_compactInFlight = true;
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("Compacting context…");
    m_transcript->append(s);
    rpc(QStringLiteral("thread/compact/start"), {{QStringLiteral("threadId"), m_sessionId}});
}

void CodexAgent::interrupt()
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
    if (!m_turnId.isEmpty())
        rpc(QStringLiteral("turn/interrupt"), {{QStringLiteral("threadId"), m_sessionId}, {QStringLiteral("turnId"), m_turnId}});
    const QStringList ids = m_approvals.keys();
    for (const QString &id : ids)
        respondPermission(id, QStringLiteral("deny"), QStringLiteral("Interrupted"));
    setStatus(QStringLiteral("busy"), m_stopRequested ? QStringLiteral("Stopping…") : QStringLiteral("Interrupting…"));
    QPointer<AgentProcess> proc = m_proc;
    if (m_stopRequested) {
        QTimer::singleShot(1500, this, [proc] {
            if (proc && proc->state() != QProcess::NotRunning)
                proc->terminate();
        });
        QTimer::singleShot(5000, this, [proc] {
            if (proc && proc->state() != QProcess::NotRunning)
                proc->kill();
        });
    } else {
        QPointer<CodexAgent> self(this);
        QTimer::singleShot(15000, this, [self, proc] {
            if (!self || !self->m_interrupted || !proc || proc->state() == QProcess::NotRunning)
                return;
            proc->terminate();
        });
    }
}

void CodexAgent::stop()
{
    m_userStopped = true;
    m_deferred << m_pending;
    m_pending.clear();
    m_steerBatch.clear();
    setQueuedCount(0);
    if (!m_proc) {
        setStatus(QStringLiteral("stopped"), QStringLiteral("Stopped"));
        if (m_hub)
            m_hub->agentStopped(this);
        return;
    }
    m_stopRequested = true;
    interrupt();
}

void CodexAgent::continueAfterOutage()
{
    if (m_userStopped)
        return;
    m_pending.prepend(QStringLiteral("Continue where you left off."));
    if (!m_proc)
        launch();
    else if (m_threadReady)
        flushPending();
}

QVariantMap CodexAgent::interactiveCommand() const
{
    QVariantMap m;
    const QString path = AppController::instance()->codexPath();
    m.insert(QStringLiteral("program"), path.isEmpty() ? QStringLiteral("codex") : path);
    QStringList args;
    if (!m_sessionId.isEmpty())
        args << QStringLiteral("resume") << m_sessionId;
    m.insert(QStringLiteral("args"), args);
    m.insert(QStringLiteral("cwd"), m_opts.cwd);
    m.insert(QStringLiteral("env"), agentEnvironment().toStringList());
    return m;
}

int CodexAgent::userTurnsFrom(const QString &itemId) const
{
    bool seen = false;
    int n = 0;
    for (const TranscriptItem &it : m_transcript->items()) {
        if (!seen) {
            if (it.id == itemId)
                seen = true;
            else
                continue;
        }
        if (it.kind == QLatin1String("user") && it.text != QLatin1String("/compact") && it.text != QLatin1String("/clear"))
            ++n;
    }
    return n;
}

void CodexAgent::previewRewind(const QString &itemId)
{
    const TranscriptItem *it = m_transcript->find(itemId);
    if (!it || it->kind != QLatin1String("user")) {
        emit rewindPreview(itemId, {{QStringLiteral("canRewind"), false}, {QStringLiteral("reason"), QStringLiteral("Only your own messages can be rewound to.")}});
        return;
    }
    if (m_proc && !m_turnId.isEmpty()) {
        emit rewindPreview(itemId, {{QStringLiteral("canRewind"), false}, {QStringLiteral("reason"), QStringLiteral("Interrupt the agent first.")}});
        return;
    }
    if (m_sessionId.isEmpty() || userTurnsFrom(itemId) <= 0) {
        emit rewindPreview(itemId, {{QStringLiteral("canRewind"), false}, {QStringLiteral("reason"), QStringLiteral("That message isn't in the Codex session yet.")}});
        return;
    }
    emit rewindPreview(itemId, {{QStringLiteral("canRewind"), true},
                                {QStringLiteral("conversation"), true},
                                {QStringLiteral("filesAvailable"), false},
                                {QStringLiteral("filesReason"), QStringLiteral("Codex doesn't restore files from a rewind.")}});
}

void CodexAgent::rewind(const QString &itemId, bool conversation, bool files)
{
    const TranscriptItem *it = m_transcript->find(itemId);
    if (!it || it->kind != QLatin1String("user")) {
        emit rewindFailed(itemId, QStringLiteral("Only your own messages can be rewound to."));
        return;
    }
    if (files) {
        emit rewindFailed(itemId, QStringLiteral("Codex doesn't restore files from a rewind."));
        return;
    }
    if (!conversation)
        return;
    if (!m_turnId.isEmpty() || !m_pending.isEmpty()) {
        emit rewindFailed(itemId, QStringLiteral("Interrupt the agent first."));
        return;
    }
    const int turns = userTurnsFrom(itemId);
    if (m_sessionId.isEmpty() || turns <= 0 || !m_threadReady) {
        emit rewindFailed(itemId, QStringLiteral("That message isn't in the Codex session yet."));
        return;
    }
    m_rewindItem = itemId;
    m_rewindText = it->text;
    rpc(QStringLiteral("thread/rollback"), {{QStringLiteral("threadId"), m_sessionId}, {QStringLiteral("numTurns"), turns}});
}

QJsonObject CodexAgent::handoverState(QList<int> *fds)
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
        for (auto it = h.cbegin(); it != h.cend(); ++it)
            o.insert(it.key(), it.value());
        return o;
    };
    QJsonObject wait;
    for (auto it = m_wait.cbegin(); it != m_wait.cend(); ++it)
        wait.insert(QString::number(it.key()), it.value());
    QJsonObject approvals;
    for (auto it = m_approvals.cbegin(); it != m_approvals.cend(); ++it)
        approvals.insert(it.key(), it.value());
    s.insert(QStringLiteral("codex"), QJsonObject{{QStringLiteral("buf"), QString::fromLatin1(m_buf.toBase64())},
                                                  {QStringLiteral("stderrTail"), m_stderrTail},
                                                  {QStringLiteral("stopRequested"), m_stopRequested},
                                                  {QStringLiteral("interrupted"), m_interrupted},
                                                  {QStringLiteral("initialized"), m_initialized},
                                                  {QStringLiteral("threadReady"), m_threadReady},
                                                  {QStringLiteral("steerOk"), m_steerOk},
                                                  {QStringLiteral("clearAfter"), m_clearAfter},
                                                  {QStringLiteral("compactAfter"), m_compactAfter},
                                                  {QStringLiteral("compactInFlight"), m_compactInFlight},
                                                  {QStringLiteral("rpcSeq"), m_rpcSeq},
                                                  {QStringLiteral("seenIn"), double(m_seenIn)},
                                                  {QStringLiteral("seenOut"), double(m_seenOut)},
                                                  {QStringLiteral("turnId"), m_turnId},
                                                  {QStringLiteral("finalText"), m_finalText},
                                                  {QStringLiteral("textItem"), m_textItem},
                                                  {QStringLiteral("thinkingItem"), m_thinkingItem},
                                                  {QStringLiteral("pending"), QJsonArray::fromStringList(m_pending)},
                                                  {QStringLiteral("steerBatch"), QJsonArray::fromStringList(m_steerBatch)},
                                                  {QStringLiteral("wait"), wait},
                                                  {QStringLiteral("approvals"), approvals},
                                                  {QStringLiteral("questionKey"), strMap(m_questionKey)},
                                                  {QStringLiteral("items"), strMap(m_items)},
                                                  {QStringLiteral("userItems"), strMap(m_userItems)}});
    return s;
}

void CodexAgent::adoptState(const QJsonObject &state, const QList<int> &fds)
{
    Agent::adoptState(state, fds);
    const QJsonObject c = state.value(QStringLiteral("codex")).toObject();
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
    m_initialized = c.value(QStringLiteral("initialized")).toBool();
    m_threadReady = c.value(QStringLiteral("threadReady")).toBool();
    m_steerOk = c.value(QStringLiteral("steerOk")).toBool(true);
    m_clearAfter = c.value(QStringLiteral("clearAfter")).toBool();
    m_compactAfter = c.value(QStringLiteral("compactAfter")).toBool();
    m_compactInFlight = c.value(QStringLiteral("compactInFlight")).toBool();
    m_rpcSeq = c.value(QStringLiteral("rpcSeq")).toInt();
    m_seenIn = qint64(c.value(QStringLiteral("seenIn")).toDouble());
    m_seenOut = qint64(c.value(QStringLiteral("seenOut")).toDouble());
    m_turnId = c.value(QStringLiteral("turnId")).toString();
    m_finalText = c.value(QStringLiteral("finalText")).toString();
    m_textItem = c.value(QStringLiteral("textItem")).toString();
    m_thinkingItem = c.value(QStringLiteral("thinkingItem")).toString();
    m_pending = c.value(QStringLiteral("pending")).toVariant().toStringList();
    m_steerBatch = c.value(QStringLiteral("steerBatch")).toVariant().toStringList();
    m_questionKey = strMap(c.value(QStringLiteral("questionKey")));
    m_items = strMap(c.value(QStringLiteral("items")));
    m_userItems = strMap(c.value(QStringLiteral("userItems")));
    m_wait.clear();
    const QJsonObject wait = c.value(QStringLiteral("wait")).toObject();
    for (auto it = wait.begin(); it != wait.end(); ++it)
        m_wait.insert(it.key().toInt(), it.value().toString());
    m_approvals.clear();
    const QJsonObject approvals = c.value(QStringLiteral("approvals")).toObject();
    for (auto it = approvals.begin(); it != approvals.end(); ++it)
        m_approvals.insert(it.key(), it.value().toObject());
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
        QTimer::singleShot(0, this, &CodexAgent::onStdout);
    } else if (isBusy()) {
        setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
        QTimer::singleShot(0, this, &CodexAgent::flushPending);
    }
}
