#include "PiSession.h"
#include "AgentRuntime.h"
#include "ToolText.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>
#include <QUuid>

using namespace AgentUtil;

namespace {

QString L(const char *s) { return QString::fromLatin1(s); }

// pi is a node script, and an app started from the Finder / dock has a bare PATH (/usr/bin:/bin…) without node. Gives
// `path` a place to find it: node's folder is looked for in the usual install places, then asked of the login shell.
QString pathWithNode(const QString &path)
{
    auto hasNode = [](const QString &dir) { return QFileInfo(dir + QStringLiteral("/node")).isExecutable(); };
    const QStringList have = path.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    for (const QString &d : have)
        if (hasNode(d))
            return path;
    static QString found; // the same answer for every session of this run
    if (found.isEmpty()) {
        const QString home = QDir::homePath();
        QStringList candidates = {home + L("/.local/share/pi-node/current/bin"), L("/opt/homebrew/bin"), L("/usr/local/bin"),
                                  home + L("/.volta/bin"), home + L("/.local/bin"), home + L("/.asdf/shims"), home + L("/.local/share/mise/shims")};
        for (const QString &v : QDir(home + L("/.nvm/versions/node")).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::Reversed))
            candidates << home + L("/.nvm/versions/node/") + v + L("/bin");
        for (const QString &d : std::as_const(candidates))
            if (hasNode(d)) {
                found = d;
                break;
            }
        if (found.isEmpty()) { // version managers set up in the shell's profile
            QProcess sh;
            sh.start(qEnvironmentVariable("SHELL", L("/bin/zsh")), {L("-l"), L("-i"), L("-c"), L("command -v node")});
            if (sh.waitForFinished(5000)) {
                const QString node = QString::fromLocal8Bit(sh.readAllStandardOutput()).trimmed().section(QLatin1Char('\n'), -1);
                if (node.startsWith(QLatin1Char('/')))
                    found = QFileInfo(node).absolutePath();
            }
        }
        if (found.isEmpty())
            return path;
    }
    return path.isEmpty() ? found : path + QLatin1Char(':') + found;
}

QString resultText(const QJsonObject &result)
{
    return contentText(result.value(L("content")));
}

} // namespace

PiSession::PiSession(const EngineOptions &options, QObject *parent, const QJsonObject &provider, const QString &engine)
    : EngineSession(options, parent)
    , m_engine(engine)
    , m_provider(provider)
{
    m_ticker.setInterval(1000);
    connect(&m_ticker, &QTimer::timeout, this, &PiSession::tick);
}

PiSession::~PiSession()
{
    shutdown();
}

QByteArray PiSession::extensionSource(const QJsonObject &mcpServers, const QJsonObject &provider)
{
    QJsonObject servers;
    for (auto it = mcpServers.cbegin(); it != mcpServers.cend(); ++it) {
        QJsonObject cfg = it.value().toObject();
        if (cfg.value(L("type")).toString() == L("stdio"))
            cfg.remove(L("type"));
        if (!cfg.contains(L("exposure")))
            cfg.insert(L("exposure"), L("direct")); // declared to the model like a built-in tool
        cfg.insert(L("timeout"), 86400);        // a tool may wait for the user (a sign-in, a question)
        servers.insert(it.key(), cfg);
    }
    QByteArray src = "export default function (pi) {\n";
    if (!provider.isEmpty()) {
        // A local server speaking the OpenAI chat API; the key is a placeholder it ignores.
        QJsonArray models;
        for (const QJsonValue &v : provider.value(L("models")).toArray()) {
            const QJsonObject m = v.toObject();
            models.append(QJsonObject{{L("type"), L("chat")}, {L("id"), m.value(L("id"))}, {L("name"), m.value(L("id"))},
                                      {L("reasoning"), false}, {L("input"), QJsonArray{L("text")}},
                                      {L("cost"), QJsonObject{{L("input"), 0}, {L("output"), 0}, {L("cacheRead"), 0}, {L("cacheWrite"), 0}}},
                                      {L("contextWindow"), m.value(L("contextWindow")).toInt(32768)},
                                      {L("maxTokens"), qMin(m.value(L("contextWindow")).toInt(32768) / 2, 16384)}});
        }
        const QJsonObject config{{L("name"), provider.value(L("name"))}, {L("baseUrl"), provider.value(L("baseUrl"))},
                                 {L("apiKey"), provider.value(L("apiKey")).toString(L("local"))}, {L("api"), L("openai-completions")},
                                 {L("models"), models}};
        src += "  pi.registerProvider(" + QJsonDocument(QJsonArray{provider.value(L("name"))}).toJson(QJsonDocument::Compact).mid(1).chopped(1)
            + ", " + QJsonDocument(config).toJson(QJsonDocument::Compact) + ");\n";
    }
    src += "  const servers = " + QJsonDocument(servers).toJson(QJsonDocument::Compact)
        + ";\n  for (const [name, config] of Object.entries(servers)) pi.registerMcpServer(name, config);\n}\n";
    return src;
}

QStringList PiSession::arguments(const EngineOptions &o, const QString &sessionId, const QString &extensionFile, const QString &promptFile,
                                 const QString &providerName)
{
    QStringList args = {L("--mode"), L("rpc")};
    if (!sessionId.isEmpty())
        args << L("--session-id") << sessionId; // continues that session of the folder, or starts it
    if (!providerName.isEmpty() && !o.model.isEmpty())
        args << L("--provider") << providerName << L("--model") << o.model;
    else if (!o.model.isEmpty())
        args << L("--model") << o.model;
    if (!o.effort.isEmpty())
        args << L("--thinking") << o.effort;
    if (!o.name.isEmpty())
        args << L("--name") << o.name;
    // Pi asks nothing before it acts; "plan" is the one mode it can honour, by leaving it only tools that cannot change anything.
    if (o.permissionMode == L("plan"))
        args << L("--tools") << L("read,grep,find,ls");
    // replaceSystemPrompt: the app's own prompt instead of pi's coding-agent one (rules, docs hint, tool list: ~500 tokens that a
    // slow local model reads again at the start of every conversation).
    const QString promptFlag = o.replaceSystemPrompt ? L("--system-prompt") : L("--append-system-prompt");
    if (!promptFile.isEmpty())
        args << promptFlag << promptFile;
    else if (!o.systemPrompt.isEmpty())
        args << promptFlag << o.systemPrompt;
    if (!extensionFile.isEmpty())
        args << L("-e") << extensionFile;
    args << o.extraArgs;
    return args;
}

void PiSession::launch()
{
    if (m_proc)
        return;
    if (m_sessionId.isEmpty()) {
        m_sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        emit sessionIdChanged();
    }
    constexpr int kInlineLimit = 100 * 1024;
    if (m_opts.systemPrompt.toUtf8().size() > kInlineLimit)
        m_promptFile = writeRuntimeFile(L("prompt"), m_sessionId + L(".md"), m_opts.systemPrompt.toUtf8());
    if (!m_opts.mcpServers.isEmpty() || !m_provider.isEmpty())
        m_extFile = writeRuntimeFile(L("pi-ext"), m_sessionId + L(".mjs"), extensionSource(m_opts.mcpServers, m_provider));

    m_proc = new AgentProcess(this);
    m_proc->setProgram(m_opts.program.isEmpty() ? L("pi") : m_opts.program);
    m_proc->setArguments(arguments(m_opts, m_sessionId, m_extFile, m_promptFile, m_provider.value(L("name")).toString()));
    if (!m_opts.cwd.isEmpty())
        m_proc->setWorkingDirectory(m_opts.cwd);
    QProcessEnvironment env = agentEnvironment();
    env.insert(L("PI_TELEMETRY"), L("0"));
    env.insert(L("PATH"), pathWithNode(env.value(L("PATH"))));
    for (auto it = m_opts.env.cbegin(); it != m_opts.env.cend(); ++it)
        env.insert(it.key(), it.value());
    m_proc->setProcessEnvironment(env);

    connect(m_proc, &AgentProcess::readyReadStandardOutput, this, &PiSession::onStdout);
    connect(m_proc, &AgentProcess::readyReadStandardError, this, [this] {
        m_stderrTail += QString::fromUtf8(m_proc->readAllStandardError());
        if (m_stderrTail.size() > 4000)
            m_stderrTail = m_stderrTail.right(4000);
    });
    connect(m_proc, &AgentProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart || !m_proc)
            return;
        const QString err = QStringLiteral("Failed to start pi: %1").arg(m_proc->errorString());
        m_proc->deleteLater();
        m_proc = nullptr;
        m_turnActive = false;
        m_rows.append({{L("kind"), L("error")}, {L("text"), err}});
        setStatus(L("error"), err);
        emit turnFinished({}, L("error"), err);
    });
    connect(m_proc, &AgentProcess::finished, this, [this](int code, QProcess::ExitStatus) { onFinished(code); });

    m_stderrTail.clear();
    m_buf.clear();
    m_stopping = false;
    setStatus(L("starting"), L("Starting Pi…"));
    m_proc->start();
}

void PiSession::tick()
{
    if (!m_waiting || !m_turnActive || m_interrupted || !m_turnClock.isValid()) {
        m_ticker.stop();
        return;
    }
    setStatus(L("busy"), QStringLiteral("%1 %2s").arg(m_phase).arg(m_turnClock.elapsed() / 1000));
}

void PiSession::firstOutput()
{
    m_waiting = false;
    m_ticker.stop();
}

void PiSession::onFinished(int code)
{
    onStdout();
    AgentProcess *p = m_proc;
    m_proc = nullptr;
    if (p)
        p->deleteLater();
    const bool midTurn = m_turnActive;
    m_turnActive = false;
    m_ticker.stop();
    m_queued = 0;
    if (m_stopping || code == 0) {
        setStatus(L("stopped"), L("Stopped"));
        if (midTurn)
            emit turnFinished(lastAssistantText(), L("stopped"), {});
    } else {
        QString err = m_stderrTail.trimmed().section(QLatin1Char('\n'), -3);
        if (err.isEmpty())
            err = QStringLiteral("pi exited with code %1").arg(code);
        m_rows.append({{L("kind"), L("error")}, {L("text"), err}});
        setStatus(L("error"), err);
        emit turnFinished(lastAssistantText(), L("error"), err);
    }
    m_stopping = false;
    emit exited(code);
}

void PiSession::writeJson(const QJsonObject &obj)
{
    if (m_proc)
        m_proc->write(QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n');
}

void PiSession::send(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return;
    if (m_stopping) { // still winding down: start again once it has
        QPointer<PiSession> self(this);
        connect(this, &EngineSession::exited, this, [self, t] { if (self) self->send(t); }, Qt::SingleShotConnection);
        return;
    }
    launch();
    if (!m_proc)
        return;
    m_interrupted = false;
    QJsonObject user{{L("kind"), L("user")}, {L("text"), t}};
    QJsonObject cmd{{L("type"), L("prompt")}, {L("message"), t}};
    if (m_turnActive) {
        user.insert(L("meta"), QJsonObject{{L("queued"), true}});
        cmd.insert(L("streamingBehavior"), L("followUp")); // after this run, like a follow-up typed in the CLI
        ++m_queued;
    }
    m_rows.append(user);
    writeJson(cmd);
    if (!m_turnActive) {
        m_turnActive = true;
        m_turnClock.restart();
        m_inTokens = m_outTokens = 0;
        m_waiting = true;
        m_phase = L("Reading prompt…");
        setStatus(L("busy"), m_phase);
        m_ticker.start();
    }
}

void PiSession::interrupt()
{
    if (!m_proc || m_stopping || !m_turnActive)
        return;
    m_interrupted = true;
    // Pi continues queued follow-ups after an abort; the user pressed stop, so drop them too.
    writeJson({{L("type"), L("clear_queue")}});
    writeJson({{L("type"), L("abort")}});
    setStatus(L("busy"), L("Interrupting…"));
    // Pi normally settles at once; if it doesn't (a hung tool), end the process.
    QPointer<PiSession> self(this);
    QTimer::singleShot(15000, this, [self] {
        if (self && self->m_proc && self->m_turnActive && self->m_interrupted)
            self->stop();
    });
}

void PiSession::stop()
{
    if (!m_proc) {
        setStatus(L("stopped"), L("Stopped"));
        return;
    }
    m_stopping = true;
    m_proc->closeWriteChannel();
    QPointer<AgentProcess> p = m_proc;
    QTimer::singleShot(1500, this, [p] { if (p && p->state() != QProcess::NotRunning) p->terminate(); });
    QTimer::singleShot(5000, this, [p] { if (p && p->state() != QProcess::NotRunning) p->kill(); });
    setStatus(L("busy"), L("Stopping…"));
}

void PiSession::shutdown()
{
    if (!m_proc)
        return;
    m_proc->disconnect(this);
    m_proc->closeWriteChannel();
    m_proc->terminate();
    if (!m_proc->waitForFinished(1500)) {
        m_proc->kill();
        m_proc->waitForFinished(1000);
    }
    delete m_proc;
    m_proc = nullptr;
}

void PiSession::onStdout()
{
    if (!m_proc)
        return;
    m_buf += m_proc->readAllStandardOutput();
    const qsizetype end = m_buf.lastIndexOf('\n');
    if (end < 0)
        return;
    const QByteArray lines = m_buf.left(end + 1);
    m_buf.remove(0, end + 1);
    const AgentProcess *proc = m_proc;
    for (qsizetype start = 0, nl; (nl = lines.indexOf('\n', start)) >= 0 && (!m_proc || m_proc == proc); start = nl + 1) {
        const QByteArray line = lines.mid(start, nl - start).trimmed(); // LF-framed; a CR before it goes with the trim
        if (line.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject())
            handle(doc.object());
    }
}

QString PiSession::toolRowFor(const QString &callId, const QString &name, const QJsonObject &args)
{
    QJsonObject row{{L("kind"), L("tool")},
                    {L("toolName"), name},
                    {L("toolKind"), toolKind(name)},
                    {L("toolSummary"), toolSummary(name, args, m_opts.cwd)},
                    {L("toolInput"), prettyJson(args)},
                    {L("toolDetail"), args},
                    {L("toolStatus"), L("running")},
                    {L("meta"), QJsonObject{{L("toolUseId"), callId}}}};
    const QString existing = m_toolItems.value(callId);
    if (!existing.isEmpty()) {
        m_rows.update(existing, [&](QJsonObject &r) {
            const QString status = r.value(L("toolStatus")).toString(), output = r.value(L("toolOutput")).toString();
            r = row;
            r.insert(L("id"), existing);
            r.insert(L("toolStatus"), status.isEmpty() ? L("running") : status);
            if (!output.isEmpty())
                r.insert(L("toolOutput"), output);
        });
        return existing;
    }
    const QString id = m_rows.append(row);
    m_toolItems.insert(callId, id);
    return id;
}

void PiSession::handle(const QJsonObject &msg)
{
    const QString type = msg.value(L("type")).toString();
    if (type == QLatin1String("agent_start")) {
        m_turnActive = true;
        m_turnError.clear();
        if (!m_turnClock.isValid())
            m_turnClock.start();
        if (!m_waiting && m_outTokens == 0) { // a turn that started on pi's side (a queued follow-up)
            m_waiting = true;
            m_phase = L("Reading prompt…");
            m_ticker.start();
        }
        setStatus(L("busy"), m_phase.isEmpty() ? L("Thinking…") : m_phase);
    } else if (type == QLatin1String("message_start")) {
        if (msg.value(L("message")).toObject().value(L("role")).toString() == QLatin1String("assistant"))
            m_blockItems.clear();
    } else if (type == QLatin1String("message_update")) {
        handleUpdate(msg);
    } else if (type == QLatin1String("message_end")) {
        handleMessageEnd(msg.value(L("message")).toObject());
    } else if (type == QLatin1String("tool_execution_start")) {
        const QString name = msg.value(L("toolName")).toString();
        const QJsonObject args = msg.value(L("args")).toObject();
        toolRowFor(msg.value(L("toolCallId")).toString(), name, args);
        setStatus(L("busy"), QStringLiteral("%1 %2").arg(name, toolSummary(name, args, m_opts.cwd).left(60)));
    } else if (type == QLatin1String("tool_execution_update")) {
        const QString id = m_toolItems.value(msg.value(L("toolCallId")).toString());
        const QString out = resultText(msg.value(L("partialResult")).toObject());
        if (!id.isEmpty() && !out.isEmpty())
            m_rows.update(id, [&](QJsonObject &r) { r.insert(L("toolOutput"), truncate(out, 40000)); });
    } else if (type == QLatin1String("tool_execution_end")) {
        handleToolEnd(msg);
    } else if (type == QLatin1String("agent_settled")) {
        finishTurn(msg.value(L("aborted")).toBool());
    } else if (type == QLatin1String("auto_retry_start")) {
        setStatus(L("busy"), QStringLiteral("Retrying (%1/%2)…").arg(msg.value(L("attempt")).toInt()).arg(msg.value(L("maxAttempts")).toInt()));
    } else if (type == QLatin1String("compaction_start")) {
        setStatus(L("busy"), L("Compacting context…"));
    } else if (type == QLatin1String("compaction_end")) {
        if (msg.contains(L("result")))
            m_rows.append({{L("kind"), L("system")}, {L("text"), L("Context compacted")}});
        setStatus(L("busy"), L("Thinking…"));
    } else if (type == QLatin1String("extension_ui_request")) {
        const QString method = msg.value(L("method")).toString();
        // Nobody is at a terminal: a dialog an extension opens is answered "cancelled" so it doesn't hang the run.
        if (method == QLatin1String("select") || method == QLatin1String("confirm") || method == QLatin1String("input")
            || method == QLatin1String("editor"))
            writeJson({{L("type"), L("extension_ui_response")}, {L("id"), msg.value(L("id"))}, {L("cancelled"), true}});
    } else if (type == QLatin1String("response")) {
        if (!msg.value(L("success")).toBool() && msg.value(L("command")).toString() == QLatin1String("prompt")) {
            const QString err = msg.value(L("error")).toString();
            m_rows.append({{L("kind"), L("error")}, {L("text"), err}});
            if (m_queued > 0) {
                --m_queued;
            } else {
                m_turnError = err;
                finishTurn(false);
            }
        }
    }
}

void PiSession::handleUpdate(const QJsonObject &msg)
{
    const QJsonObject ev = msg.value(L("assistantMessageEvent")).toObject();
    const QString t = ev.value(L("type")).toString();
    const int index = ev.value(L("contentIndex")).toInt();
    if (m_waiting && (t == QLatin1String("text_start") || t == QLatin1String("thinking_start") || t == QLatin1String("toolcall_start")))
        firstOutput();
    if (t == QLatin1String("text_start") || t == QLatin1String("thinking_start")) {
        const bool text = t == QLatin1String("text_start");
        m_blockItems.insert(index, m_rows.append({{L("kind"), text ? L("assistant") : L("thinking")}, {L("text"), QString()}, {L("streaming"), true}}));
        setStatus(L("busy"), text ? L("Writing…") : L("Thinking…"));
    } else if (t == QLatin1String("text_delta") || t == QLatin1String("thinking_delta")) {
        if (m_blockItems.contains(index))
            m_rows.appendText(m_blockItems.value(index), ev.value(L("delta")).toString());
    } else if (t == QLatin1String("text_end") || t == QLatin1String("thinking_end")) {
        const bool text = t == QLatin1String("text_end");
        const QString content = ev.value(L("content")).toString();
        if (!m_blockItems.contains(index)) {
            if (!content.trimmed().isEmpty())
                m_rows.append({{L("kind"), text ? L("assistant") : L("thinking")}, {L("text"), content}});
        } else {
            m_rows.update(m_blockItems.take(index), [&](QJsonObject &r) {
                r.insert(L("text"), content);
                r.insert(L("streaming"), false);
            });
        }
        if (text && !content.trimmed().isEmpty())
            setLastAssistant(content);
    } else if (t == QLatin1String("toolcall_start")) {
        const QString name = ev.value(L("toolName")).toString();
        toolRowFor(ev.value(L("id")).toString(), name, {});
        setStatus(L("busy"), QStringLiteral("Preparing %1…").arg(name));
    } else if (t == QLatin1String("toolcall_end")) {
        const QJsonObject call = ev.value(L("toolCall")).toObject();
        toolRowFor(call.value(L("id")).toString(), call.value(L("name")).toString(), call.value(L("arguments")).toObject());
    }
}

void PiSession::handleMessageEnd(const QJsonObject &message)
{
    if (message.value(L("role")).toString() != QLatin1String("assistant"))
        return;
    const QJsonObject u = message.value(L("usage")).toObject();
    const double cost = u.value(L("cost")).toObject().value(L("total")).toDouble();
    qint64 context = u.value(L("totalTokens")).toInteger();
    if (context <= 0)
        context = u.value(L("input")).toInteger() + u.value(L("cacheRead")).toInteger() + u.value(L("cacheWrite")).toInteger()
            + u.value(L("output")).toInteger();
    addUsage(cost, context);
    m_inTokens = u.value(L("input")).toInteger() + u.value(L("cacheRead")).toInteger(); // the last call: what the prompt weighed
    m_outTokens += u.value(L("output")).toInteger();
    setModelValue(message.value(L("model")).toString());
    const QString reason = message.value(L("stopReason")).toString();
    if (reason == QLatin1String("error")) {
        m_turnError = message.value(L("errorMessage")).toString();
        if (m_turnError.isEmpty())
            m_turnError = L("The model request failed");
    }
}

void PiSession::handleToolEnd(const QJsonObject &msg)
{
    const QString id = m_toolItems.value(msg.value(L("toolCallId")).toString());
    if (id.isEmpty())
        return;
    const QString out = resultText(msg.value(L("result")).toObject());
    const bool isError = msg.value(L("isError")).toBool();
    m_rows.update(id, [&](QJsonObject &r) {
        r.insert(L("toolOutput"), truncate(out, 40000));
        r.insert(L("toolStatus"), isError ? L("error") : L("done"));
        r.insert(L("streaming"), false);
    });
    setStatus(L("busy"), L("Thinking…"));
}

void PiSession::finishTurn(bool aborted)
{
    // Anything still streaming or running is over.
    for (int i = 0; i < m_rows.count(); ++i) {
        const QJsonObject &r = m_rows.at(i);
        const bool streaming = r.value(L("streaming")).toBool();
        const bool running = r.value(L("toolStatus")).toString() == QLatin1String("running");
        if (streaming || running)
            m_rows.update(r.value(L("id")).toString(), [&](QJsonObject &x) {
                x.insert(L("streaming"), false);
                if (running)
                    x.insert(L("toolStatus"), L("error"));
            });
    }
    m_toolItems.clear();
    m_blockItems.clear();

    m_ticker.stop();
    m_waiting = false;
    const bool wasInterrupted = m_interrupted || aborted;
    const QString err = wasInterrupted ? QString() : m_turnError;
    if (!err.isEmpty()) {
        m_rows.append({{L("kind"), L("error")}, {L("text"), err}});
        // Say what to do about the two failures a person can fix.
        if (err.contains(L("No API key")) || err.contains(L("No models available")) || err.contains(L("/login")))
            m_rows.append({{L("kind"), L("error")},
                           {L("text"), L("Pi has no model to use yet. Run `pi` in a terminal and sign in with /login, or choose Ollama or "
                                         "MLX-Serve (local models) as the engine.")}});
        else if (!m_provider.isEmpty() && (err.contains(L("onnection")) || err.contains(L("ECONNREFUSED")) || err.contains(L("fetch failed"))))
            m_rows.append({{L("kind"), L("error")},
                           {L("text"), QStringLiteral("%1 isn't answering at %2. Start it, then send the message again.")
                                           .arg(m_provider.value(L("name")).toString() == L("mlx") ? L("MLX-Serve") : L("Ollama"),
                                                m_provider.value(L("baseUrl")).toString())}});
    }
    m_rows.append({{L("kind"), L("result")},
                   {L("meta"), QJsonObject{{L("durationMs"), m_turnClock.isValid() ? m_turnClock.elapsed() : 0},
                                           {L("subtype"), wasInterrupted ? L("interrupted") : err.isEmpty() ? L("success") : L("error")}}}});
    m_turnActive = false;
    m_queued = 0;
    // The header reads how the turn went: with a slow local model this is where "why so slow" gets answered.
    QString summary = L("Idle");
    if (m_turnClock.isValid() && m_outTokens > 0 && !wasInterrupted && err.isEmpty()) {
        const double secs = m_turnClock.elapsed() / 1000.0;
        summary = QStringLiteral("Done in %1s · %2 in, %3 out").arg(secs, 0, 'f', secs < 10 ? 1 : 0).arg(m_inTokens).arg(m_outTokens);
    } else if (wasInterrupted) {
        summary = L("Stopped");
    }
    setStatus(L("idle"), summary);
    QString reason = L("done");
    if (wasInterrupted)
        reason = L("stopped");
    else if (!err.isEmpty())
        reason = isUsageLimitError(err) ? L("usageLimit") : L("error");
    m_interrupted = false;
    m_turnError.clear();
    emit turnFinished(lastAssistantText(), reason, err);
}
