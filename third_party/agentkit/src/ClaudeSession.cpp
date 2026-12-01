#include "ClaudeSession.h"
#include "AgentRuntime.h"
#include "ToolText.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTimer>
#include <QUuid>

using namespace AgentUtil;

namespace {

QString L(const char *s) { return QString::fromLatin1(s); }

// --mcp-config's servers: the external ones, and the SDK-hosted ones by name.
QJsonObject mcpServers(const EngineOptions &o)
{
    QJsonObject servers = o.mcpServers;
    for (auto it = o.sdkMcpServers.cbegin(); it != o.sdkMcpServers.cend(); ++it)
        servers.insert(it.key(), QJsonObject{{L("type"), L("sdk")}, {L("name"), it.key()}});
    return servers;
}

bool needsUserAnswer(const QJsonObject &req)
{
    // Questions and plan approvals are for the user even in bypass mode.
    const QString tool = req.value(QStringLiteral("tool_name")).toString();
    return tool == QLatin1String("AskUserQuestion") || tool == QLatin1String("ExitPlanMode");
}

} // namespace

ClaudeSession::ClaudeSession(const EngineOptions &options, QObject *parent, const QString &engine)
    : EngineSession(options, parent)
    , m_engine(engine)
{
}

ClaudeSession::~ClaudeSession()
{
    shutdown();
}

QStringList ClaudeSession::arguments(const EngineOptions &o, const QString &sessionId, bool resume, const QString &mcpConfigFile,
                                     const QString &promptFile)
{
    QStringList args = {L("-p"), L("--input-format"), L("stream-json"), L("--output-format"), L("stream-json"), L("--verbose"),
                        L("--include-partial-messages"), L("--replay-user-messages"), L("--permission-prompt-tool"), L("stdio")};
    if (!o.permissionMode.isEmpty())
        args << L("--permission-mode") << o.permissionMode;
    if (!o.model.isEmpty())
        args << L("--model") << o.model;
    if (!o.effort.isEmpty())
        args << L("--effort") << o.effort;
    if (!o.name.isEmpty())
        args << L("--name") << o.name;
    if (!sessionId.isEmpty())
        args << (resume ? L("--resume") : L("--session-id")) << sessionId;
    if (!o.allowedTools.isEmpty())
        args << L("--allowedTools") << o.allowedTools;
    // Heo's memory is the only one: Claude Code's auto memory is off (launch() sets its switch), and its file tools may not
    // write the memory folder by hand either.
    const QJsonArray memoryFiles{L("Write(~/.claude/projects/**/memory/**)"), L("Edit(~/.claude/projects/**/memory/**)")};
    args << L("--settings")
         << QString::fromUtf8(QJsonDocument(QJsonObject{{L("permissions"), QJsonObject{{L("deny"), memoryFiles}}}}).toJson(QJsonDocument::Compact));
    // Inline when small: a file written here may not exist where claude runs (a sandbox with its own /run).
    const QJsonObject servers = mcpServers(o);
    const QString mcpConfig = !mcpConfigFile.isEmpty() ? mcpConfigFile
        : servers.isEmpty() ? QString()
        : QString::fromUtf8(QJsonDocument(QJsonObject{{L("mcpServers"), servers}}).toJson(QJsonDocument::Compact));
    if (!mcpConfig.isEmpty()) {
        args << L("--mcp-config") << mcpConfig;
        if (o.strictMcp)
            args << L("--strict-mcp-config");
    }
    if (!promptFile.isEmpty())
        args << L("--append-system-prompt-file") << promptFile;
    else if (!o.systemPrompt.isEmpty())
        args << L("--append-system-prompt") << o.systemPrompt;
    args << o.extraArgs;
    return args;
}

void ClaudeSession::launch()
{
    if (m_proc)
        return;
    if (m_sessionId.isEmpty()) {
        m_sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
        emit sessionIdChanged();
    }
    // One argument may not exceed 128 KB; only longer prompts go through a file.
    constexpr int kInlineLimit = 100 * 1024;
    if (const QByteArray mcp = QJsonDocument(QJsonObject{{L("mcpServers"), mcpServers(m_opts)}}).toJson(QJsonDocument::Compact);
        mcp.size() > kInlineLimit)
        m_mcpFile = writeRuntimeFile(L("mcp"), m_sessionId + L(".json"), mcp);
    if (m_opts.systemPrompt.toUtf8().size() > kInlineLimit)
        m_promptFile = writeRuntimeFile(L("prompt"), m_sessionId + L(".md"), m_opts.systemPrompt.toUtf8());

    m_proc = new AgentProcess(this);
    m_proc->setProgram(m_opts.program.isEmpty() ? L("claude") : m_opts.program);
    m_proc->setArguments(arguments(m_opts, m_sessionId, m_started || !m_opts.resumeSessionId.isEmpty(), m_mcpFile, m_promptFile));
    if (!m_opts.cwd.isEmpty())
        m_proc->setWorkingDirectory(m_opts.cwd);
    QProcessEnvironment env = agentEnvironment();
    env.insert(L("MCP_TOOL_TIMEOUT"), L("86400000"));
    env.insert(L("CLAUDE_CODE_DISABLE_AUTO_MEMORY"), L("1"));
    for (auto it = m_opts.env.cbegin(); it != m_opts.env.cend(); ++it)
        env.insert(it.key(), it.value());
    m_proc->setProcessEnvironment(env);

    connect(m_proc, &AgentProcess::readyReadStandardOutput, this, &ClaudeSession::onStdout);
    connect(m_proc, &AgentProcess::readyReadStandardError, this, [this] {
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
        m_turnActive = false;
        m_rows.append({{L("kind"), L("error")}, {L("text"), err}});
        setStatus(L("error"), err);
        emit turnFinished({}, L("error"), err);
    });
    connect(m_proc, &AgentProcess::finished, this, [this](int code, QProcess::ExitStatus) { onFinished(code); });

    m_stderrTail.clear();
    m_buf.clear();
    m_stopping = false;
    m_initialized = false;
    setStatus(L("starting"), L("Starting Claude Code…"));
    m_proc->start();
    if (!m_opts.sdkMcpServers.isEmpty()) // registers them; their messages then come as mcp_message control requests
        writeJson({{L("type"), L("control_request")},
                   {L("request_id"), L("agentkit-initialize")},
                   {L("request"), QJsonObject{{L("subtype"), L("initialize")},
                                              {L("sdkMcpServers"), QJsonArray::fromStringList(m_opts.sdkMcpServers.keys())}}}});
}

void ClaudeSession::onFinished(int code)
{
    onStdout();
    AgentProcess *p = m_proc;
    m_proc = nullptr;
    if (p)
        p->deleteLater();
    const bool midTurn = m_turnActive;
    m_initialized = false;
    m_turnActive = false;
    denyAllPending(L("Session ended"));
    if (m_stopping || code == 0) {
        setStatus(L("stopped"), L("Stopped"));
        if (midTurn)
            emit turnFinished(lastAssistantText(), L("stopped"), {});
    } else {
        QString err = m_stderrTail.trimmed().section(QLatin1Char('\n'), -3);
        if (err.isEmpty())
            err = QStringLiteral("claude exited with code %1").arg(code);
        m_rows.append({{L("kind"), L("error")}, {L("text"), err}});
        setStatus(L("error"), err);
        emit turnFinished(lastAssistantText(), L("error"), err);
    }
    m_stopping = false;
    emit exited(code);
}

void ClaudeSession::writeJson(const QJsonObject &obj)
{
    if (m_proc)
        m_proc->write(QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n');
}

void ClaudeSession::controlResponse(const QString &requestId, const QJsonObject &response)
{
    writeJson({{L("type"), L("control_response")},
               {L("response"), QJsonObject{{L("subtype"), L("success")}, {L("request_id"), requestId}, {L("response"), response}}}});
}

void ClaudeSession::send(const QString &text)
{
    const QString t = text.trimmed();
    if (t.isEmpty())
        return;
    if (m_stopping) { // still winding down: start again once it has
        QPointer<ClaudeSession> self(this);
        connect(this, &EngineSession::exited, this, [self, t] { if (self) self->send(t); }, Qt::SingleShotConnection);
        return;
    }
    launch();
    if (!m_proc)
        return;
    m_interrupted = false;
    QJsonObject user{{L("kind"), L("user")}, {L("text"), t}};
    if (m_turnActive)
        user.insert(L("meta"), QJsonObject{{L("queued"), true}});
    m_rows.append(user);
    writeJson({{L("type"), L("user")},
               {L("message"), QJsonObject{{L("role"), L("user")}, {L("content"), t}}},
               {L("parent_tool_use_id"), QJsonValue::Null},
               {L("session_id"), m_sessionId}});
    m_started = true;
    m_turnActive = true;
    updateBusy();
}

void ClaudeSession::interrupt()
{
    if (!m_proc || m_stopping || !m_turnActive)
        return;
    m_interrupted = true;
    writeJson({{L("type"), L("control_request")}, {L("request_id"), L("agentkit-interrupt")}, {L("request"), QJsonObject{{L("subtype"), L("interrupt")}}}});
    denyAllPending(L("Interrupted"));
    setStatus(L("busy"), L("Interrupting…"));
    // Claude Code normally ends the turn at once; if it doesn't (hung on a tool or the API), end the process.
    QPointer<ClaudeSession> self(this);
    QTimer::singleShot(15000, this, [self] {
        if (self && self->m_proc && self->m_turnActive && self->m_interrupted)
            self->stop();
    });
}

void ClaudeSession::stop()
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

void ClaudeSession::shutdown()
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

void ClaudeSession::respondPermission(const QString &requestId, const QString &decision, const QString &message)
{
    if (!m_perm.contains(requestId))
        return;
    const QJsonObject req = m_perm.take(requestId);
    QJsonObject resp;
    if (decision == QLatin1String("deny")) {
        resp = {{L("behavior"), L("deny")}, {L("message"), message.isEmpty() ? QStringLiteral("The user denied this tool call.") : message}};
    } else {
        resp = {{L("behavior"), L("allow")}, {L("updatedInput"), req.value(L("input"))}};
        if (decision == QLatin1String("allowAlways") && req.contains(L("permission_suggestions")))
            resp.insert(L("updatedPermissions"), req.value(L("permission_suggestions")));
    }
    controlResponse(requestId, resp);
    const QString state = decision == QLatin1String("deny") ? L("denied") : L("allowed");
    for (int i = 0; i < m_rows.count(); ++i)
        if (m_rows.at(i).value(L("requestId")).toString() == requestId)
            m_rows.update(m_rows.at(i).value(L("id")).toString(), [&](QJsonObject &r) { r.insert(L("permissionState"), state); });
    publishPending();
    updateBusy();
}

void ClaudeSession::answerQuestion(const QString &requestId, const QVariantMap &answers)
{
    if (!m_perm.contains(requestId))
        return;
    const QJsonObject req = m_perm.take(requestId);
    QJsonObject input = req.value(L("input")).toObject();
    input.insert(L("answers"), QJsonObject::fromVariantMap(answers));
    controlResponse(requestId, {{L("behavior"), L("allow")}, {L("updatedInput"), input}});
    for (int i = 0; i < m_rows.count(); ++i)
        if (m_rows.at(i).value(L("requestId")).toString() == requestId)
            m_rows.update(m_rows.at(i).value(L("id")).toString(), [&](QJsonObject &r) {
                r.insert(L("permissionState"), L("allowed"));
                QJsonObject meta = r.value(L("meta")).toObject();
                meta.insert(L("answers"), QJsonObject::fromVariantMap(answers));
                r.insert(L("meta"), meta);
            });
    publishPending();
    updateBusy();
}

void ClaudeSession::denyAllPending(const QString &why)
{
    const QStringList ids = m_perm.keys();
    for (const QString &id : ids)
        respondPermission(id, L("deny"), why);
}

void ClaudeSession::publishPending()
{
    QVariantList out;
    for (int i = 0; i < m_rows.count(); ++i) {
        const QJsonObject &r = m_rows.at(i);
        if (r.value(L("kind")).toString() == QLatin1String("permission") && r.value(L("permissionState")).toString() == QLatin1String("pending"))
            out << QVariantMap{{L("requestId"), r.value(L("requestId")).toString()}, {L("itemId"), r.value(L("id")).toString()},
                               {L("toolName"), r.value(L("toolName")).toString()}, {L("toolKind"), r.value(L("toolKind")).toString()},
                               {L("toolSummary"), r.value(L("toolSummary")).toString()},
                               {L("toolDetail"), r.value(L("toolDetail")).toObject().toVariantMap()}, {L("text"), r.value(L("text")).toString()}};
    }
    setPending(out);
}

void ClaudeSession::updateBusy()
{
    if (!m_proc)
        return;
    if (!m_perm.isEmpty())
        setStatus(L("waiting"), QStringLiteral("Waiting for permission · %1").arg(m_perm.begin().value().value(L("tool_name")).toString()));
    else if (m_turnActive)
        setStatus(L("busy"), L("Thinking…"));
    else if (m_initialized)
        setStatus(L("idle"), L("Idle"));
}

QJsonObject ClaudeSession::toolRow(const QString &name, const QJsonObject &input) const
{
    return {{L("kind"), L("tool")},
            {L("toolName"), name},
            {L("toolKind"), toolKind(name)},
            {L("toolSummary"), toolSummary(name, input, m_opts.cwd)},
            {L("toolInput"), prettyJson(input)},
            {L("toolDetail"), input},
            {L("toolStatus"), L("running")}};
}

void ClaudeSession::onStdout()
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
        const QByteArray line = lines.mid(start, nl - start).trimmed();
        if (line.isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject())
            handle(doc.object());
    }
}

void ClaudeSession::handle(const QJsonObject &msg)
{
    const QString type = msg.value(L("type")).toString();
    if (type == QLatin1String("stream_event")) {
        if (!msg.value(L("parent_tool_use_id")).isString())
            handleStreamEvent(msg.value(L("event")).toObject());
    } else if (type == QLatin1String("assistant")) {
        handleAssistant(msg);
    } else if (type == QLatin1String("user")) {
        handleUser(msg);
    } else if (type == QLatin1String("result")) {
        handleResult(msg);
    } else if (type == QLatin1String("control_request")) {
        handleControlRequest(msg);
    } else if (type == QLatin1String("system")) {
        const QString sub = msg.value(L("subtype")).toString();
        if (sub == QLatin1String("init")) {
            setSessionId(msg.value(L("session_id")).toString());
            setModelValue(msg.value(L("model")).toString());
            if (!m_initialized) {
                m_initialized = true;
                m_rows.append({{L("kind"), L("system")},
                               {L("text"), QStringLiteral("Claude Code session · %1").arg(msg.value(L("model")).toString())}});
            }
            updateBusy();
        } else if (sub == QLatin1String("status")) {
            if (msg.value(L("status")).toString() == QLatin1String("compacting"))
                setStatus(L("busy"), L("Compacting context…"));
        } else if (sub == QLatin1String("compact_boundary")) {
            m_rows.append({{L("kind"), L("system")}, {L("text"), L("Context compacted")}});
        } else if (sub == QLatin1String("api_retry") || sub == QLatin1String("api_error")) {
            setStatus(L("busy"), L("Retrying API request…"));
        }
    }
}

void ClaudeSession::handleStreamEvent(const QJsonObject &ev)
{
    const QString t = ev.value(L("type")).toString();
    if (t == QLatin1String("message_start")) {
        const QJsonObject message = ev.value(L("message")).toObject();
        m_curMsgId = message.value(L("id")).toString();
        m_blockItems.clear();
        m_blockTypes.clear();
        const QJsonObject u = message.value(L("usage")).toObject();
        addUsage(0, u.value(L("input_tokens")).toInteger() + u.value(L("cache_read_input_tokens")).toInteger()
                        + u.value(L("cache_creation_input_tokens")).toInteger());
        return;
    }
    const int index = ev.value(L("index")).toInt();
    if (t == QLatin1String("content_block_start")) {
        const QJsonObject block = ev.value(L("content_block")).toObject();
        const QString btype = block.value(L("type")).toString();
        m_blockTypes.insert(index, btype);
        if (btype == QLatin1String("text")) {
            const QString id = m_rows.append({{L("kind"), L("assistant")}, {L("text"), QString()}, {L("streaming"), true}});
            m_blockItems.insert(index, id);
            m_msgTextItems[m_curMsgId] << id;
            setStatus(m_perm.isEmpty() ? L("busy") : L("waiting"), L("Writing…"));
        } else if (btype == QLatin1String("thinking")) {
            setStatus(L("busy"), L("Thinking…"));
        } else if (btype == QLatin1String("tool_use")) {
            QJsonObject row = toolRow(block.value(L("name")).toString(), {});
            row.insert(L("toolSummary"), QString());
            row.insert(L("streaming"), true);
            row.insert(L("meta"), QJsonObject{{L("toolUseId"), block.value(L("id")).toString()}});
            const QString id = m_rows.append(row);
            m_toolItems.insert(block.value(L("id")).toString(), id);
            m_blockItems.insert(index, id);
            setStatus(L("busy"), QStringLiteral("Preparing %1…").arg(block.value(L("name")).toString()));
        }
    } else if (t == QLatin1String("content_block_delta")) {
        const QJsonObject d = ev.value(L("delta")).toObject();
        const QString dt = d.value(L("type")).toString();
        if (dt == QLatin1String("text_delta")) {
            m_rows.appendText(m_blockItems.value(index), d.value(L("text")).toString());
        } else if (dt == QLatin1String("thinking_delta")) {
            const QString text = d.value(L("thinking")).toString();
            if (text.isEmpty())
                return;
            if (!m_blockItems.contains(index)) {
                const QString id = m_rows.append({{L("kind"), L("thinking")}, {L("text"), QString()}, {L("streaming"), true}});
                m_blockItems.insert(index, id);
                m_msgTextItems[m_curMsgId] << id;
            }
            m_rows.appendText(m_blockItems.value(index), text);
        }
    } else if (t == QLatin1String("content_block_stop")) {
        const QString id = m_blockItems.value(index);
        if (!id.isEmpty() && m_blockTypes.value(index) != QLatin1String("tool_use"))
            m_rows.update(id, [](QJsonObject &r) { r.insert(L("streaming"), false); });
    }
}

void ClaudeSession::handleAssistant(const QJsonObject &msg)
{
    if (msg.value(L("parent_tool_use_id")).isString())
        return; // a sub-agent's activity
    const QJsonObject m = msg.value(L("message")).toObject();
    QStringList &streamed = m_msgTextItems[m.value(L("id")).toString()];
    for (const QJsonValue &v : m.value(L("content")).toArray()) {
        const QJsonObject b = v.toObject();
        const QString type = b.value(L("type")).toString();
        if (type == QLatin1String("text") || type == QLatin1String("thinking")) {
            const QString kind = type == QLatin1String("text") ? L("assistant") : L("thinking");
            const QString text = b.value(type).toString();
            if (text.trimmed().isEmpty())
                continue;
            QString matched;
            for (int i = 0; i < streamed.size(); ++i) {
                const QJsonObject *row = m_rows.find(streamed[i]);
                if (row && row->value(L("kind")).toString() == kind) {
                    matched = streamed.takeAt(i);
                    break;
                }
            }
            if (!matched.isEmpty())
                m_rows.update(matched, [&](QJsonObject &r) {
                    r.insert(L("text"), text);
                    r.insert(L("streaming"), false);
                });
            else
                m_rows.append({{L("kind"), kind}, {L("text"), text}});
            if (kind == QLatin1String("assistant"))
                setLastAssistant(text);
        } else if (type == QLatin1String("tool_use")) {
            const QString toolId = b.value(L("id")).toString();
            const QString name = b.value(L("name")).toString();
            const QJsonObject input = b.value(L("input")).toObject();
            const QString existing = m_toolItems.value(toolId);
            QJsonObject row = toolRow(name, input);
            row.insert(L("meta"), QJsonObject{{L("toolUseId"), toolId}});
            if (!existing.isEmpty())
                m_rows.update(existing, [&](QJsonObject &r) {
                    const QString status = r.value(L("toolStatus")).toString();
                    r = row;
                    r.insert(L("id"), existing);
                    r.insert(L("toolStatus"), status.isEmpty() ? L("running") : status);
                    r.insert(L("streaming"), false);
                });
            else
                m_toolItems.insert(toolId, m_rows.append(row));
            if (m_perm.isEmpty())
                setStatus(L("busy"), QStringLiteral("%1 %2").arg(name, toolSummary(name, input, m_opts.cwd).left(60)));
        }
    }
    if (streamed.isEmpty())
        m_msgTextItems.remove(m.value(L("id")).toString());
}

void ClaudeSession::handleUser(const QJsonObject &msg)
{
    if (msg.value(L("parent_tool_use_id")).isString() || msg.value(L("isReplay")).toBool())
        return;
    const QJsonValue content = msg.value(L("message")).toObject().value(L("content"));
    if (!content.isArray())
        return;
    const QJsonObject toolResult = msg.value(L("tool_use_result")).toObject();
    for (const QJsonValue &v : content.toArray()) {
        const QJsonObject b = v.toObject();
        if (b.value(L("type")).toString() != QLatin1String("tool_result"))
            continue;
        const QString itemId = m_toolItems.value(b.value(L("tool_use_id")).toString());
        if (itemId.isEmpty())
            continue;
        QString out = contentText(b.value(L("content")));
        if (out.isEmpty() && toolResult.contains(L("stdout")))
            out = toolResult.value(L("stdout")).toString() + toolResult.value(L("stderr")).toString();
        const bool isError = b.value(L("is_error")).toBool();
        m_rows.update(itemId, [&](QJsonObject &r) {
            r.insert(L("toolOutput"), truncate(out, 40000));
            r.insert(L("toolStatus"), isError ? (out.contains(L("denied")) || out.contains(L("doesn't want to proceed")) ? L("denied") : L("error")) : L("done"));
            r.insert(L("streaming"), false);
        });
    }
    if (m_perm.isEmpty())
        setStatus(L("busy"), L("Thinking…"));
}

void ClaudeSession::handleResult(const QJsonObject &msg)
{
    const QString finalText = msg.value(L("result")).toString();
    const bool isError = msg.value(L("is_error")).toBool();
    const QString subtype = msg.value(L("subtype")).toString();

    const double total = msg.value(L("total_cost_usd")).toDouble();
    const double delta = total >= m_lastTotalCost ? total - m_lastTotalCost : total;
    m_lastTotalCost = total;
    addUsage(delta, 0);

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
    m_msgTextItems.clear();

    QString errText;
    if (isError && subtype != QLatin1String("success")) {
        errText = finalText;
        if (errText.isEmpty()) {
            QStringList errs;
            for (const QJsonValue &e : msg.value(L("errors")).toArray())
                errs << e.toString();
            errText = errs.isEmpty() ? subtype : errs.join(QLatin1Char('\n'));
        }
        if (subtype != QLatin1String("error_during_execution"))
            m_rows.append({{L("kind"), L("error")}, {L("text"), errText}});
    }
    if (isError && (finalText.contains(L("Not logged in")) || finalText.contains(L("Invalid API key")) || finalText.contains(L("authentication"))))
        m_rows.append({{L("kind"), L("error")},
                       {L("text"), L("Claude Code isn't signed in here. Add an account token (`claude setup-token`) or an API key in Settings → Sign-in.")}});
    m_rows.append({{L("kind"), L("result")},
                   {L("meta"), QJsonObject{{L("durationMs"), msg.value(L("duration_ms")).toInteger()},
                                           {L("costUsd"), delta},
                                           {L("turns"), msg.value(L("num_turns")).toInt()},
                                           {L("subtype"), subtype}}}});

    m_turnActive = false;
    denyAllPending(L("Turn ended"));
    updateBusy();
    const QString text = finalText.isEmpty() ? lastAssistantText() : finalText;
    QString reason = L("done");
    if (m_interrupted)
        reason = L("stopped");
    else if (isError)
        reason = isUsageLimitError(errText) ? L("usageLimit") : L("error");
    m_interrupted = false;
    emit turnFinished(text, reason, errText);
}

void ClaudeSession::handleMcpMessage(const QString &requestId, const QJsonObject &req)
{
    const QJsonObject message = req.value(L("message")).toObject();
    const SdkMcpServer server = m_opts.sdkMcpServers.value(req.value(L("server_name")).toString());
    // The answer may come after this process has ended (a tool still running): it is for this process only.
    auto reply = [self = QPointer<ClaudeSession>(this), proc = QPointer<AgentProcess>(m_proc), requestId,
                  id = message.value(L("id"))](const QJsonObject &r) {
        if (!self || !proc || self->m_proc != proc)
            return;
        // A notification has no reply; the CLI still waits for one, of any id.
        self->controlResponse(requestId, {{L("mcp_response"), r.isEmpty() ? QJsonObject{{L("jsonrpc"), L("2.0")}, {L("id"), 0}, {L("result"), QJsonObject{}}} : r}});
    };
    if (!server) {
        reply(message.contains(L("id"))
                  ? QJsonObject{{L("jsonrpc"), L("2.0")}, {L("id"), message.value(L("id"))},
                                {L("error"), QJsonObject{{L("code"), -32601}, {L("message"), L("No such SDK MCP server")}}}}
                  : QJsonObject{});
        return;
    }
    server(message, reply);
}

void ClaudeSession::handleControlRequest(const QJsonObject &msg)
{
    const QString requestId = msg.value(L("request_id")).toString();
    const QJsonObject req = msg.value(L("request")).toObject();
    const QString sub = req.value(L("subtype")).toString();
    if (sub == QLatin1String("mcp_message")) {
        handleMcpMessage(requestId, req);
        return;
    }
    if (sub != QLatin1String("can_use_tool")) {
        writeJson({{L("type"), L("control_response")},
                   {L("response"), QJsonObject{{L("subtype"), L("error")}, {L("request_id"), requestId},
                                               {L("error"), QStringLiteral("Unsupported control request: %1").arg(sub)}}}});
        return;
    }
    if (m_opts.permissionMode == QLatin1String("bypassPermissions") && !needsUserAnswer(req)) {
        controlResponse(requestId, {{L("behavior"), L("allow")}, {L("updatedInput"), req.value(L("input"))}});
        return;
    }
    m_perm.insert(requestId, req);
    QJsonObject row = toolRow(req.value(L("tool_name")).toString(), req.value(L("input")).toObject());
    row.insert(L("kind"), L("permission"));
    row.insert(L("requestId"), requestId);
    row.insert(L("permissionState"), L("pending"));
    row.insert(L("toolStatus"), QString());
    row.insert(L("text"), req.value(L("description")).toString());
    row.insert(L("meta"), QJsonObject{{L("hasSuggestions"), req.contains(L("permission_suggestions"))},
                                      {L("blockedPath"), req.value(L("blocked_path")).toString()},
                                      {L("decisionReason"), req.value(L("decision_reason")).toString()}});
    m_rows.append(row);
    publishPending();
    updateBusy();
}
