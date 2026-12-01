#include "ToolText.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>

namespace AgentUtil {

QString toolKind(const QString &name)
{
    const QString n = name.toLower();
    // the code index's tools (see CodeIndex) are lookups, whoever serves them
    static const QStringList codeTools = {QStringLiteral("code_search"), QStringLiteral("file_outline"), QStringLiteral("find_references"),
                                          QStringLiteral("code_map"), QStringLiteral("ask_files")};
    if (codeTools.contains(n.startsWith(QLatin1String("mcp__orchestrator__")) ? n.mid(19) : n))
        return QStringLiteral("search");
    if (n.startsWith(QLatin1String("mcp__orchestrator__")))
        return QStringLiteral("orchestrate");
    if (n.startsWith(QLatin1String("goal_")))
        return QStringLiteral("todo");
    static const QStringList orchestrate = {
        QStringLiteral("spawn_agent"), QStringLiteral("spawn_agents"), QStringLiteral("list_agents"), QStringLiteral("send_message"),
        QStringLiteral("ask"), QStringLiteral("reply"), QStringLiteral("wait_for_agents"),
        QStringLiteral("get_agent_output"), QStringLiteral("stop_agent"), QStringLiteral("usage_status"), QStringLiteral("compact_agent"), QStringLiteral("save_workflow"), QStringLiteral("list_workflows"),
        QStringLiteral("save_expert"), QStringLiteral("list_experts"), QStringLiteral("get_expert"), QStringLiteral("add_backlog_items"),
        QStringLiteral("list_backlog_items"), QStringLiteral("list_backlogs"), QStringLiteral("add_to_backlog"),
        QStringLiteral("dispatch_change"), QStringLiteral("list_subprojects"), QStringLiteral("list_projects"), QStringLiteral("get_project_context"),
        QStringLiteral("set_project_context"), QStringLiteral("list_products"), QStringLiteral("save_product"), QStringLiteral("create_backlog"),
        QStringLiteral("list_models"), QStringLiteral("set_model_tier"), QStringLiteral("set_favourite_models"), QStringLiteral("list_all_agents"),
        QStringLiteral("start_agent"), QStringLiteral("propose_expert_update"), QStringLiteral("propose_workflow_update"),
        QStringLiteral("propose_context_update")};
    if (orchestrate.contains(n))
        return QStringLiteral("orchestrate");
    if (n.startsWith(QLatin1String("mcp__")))
        return QStringLiteral("mcp");
    if (n == QLatin1String("bash") || n.contains(QLatin1String("shell")) || n == QLatin1String("powershell")
        || n == QLatin1String("bashoutput") || n == QLatin1String("killshell") || n == QLatin1String("monitor"))
        return QStringLiteral("bash");
    if (n == QLatin1String("edit") || n == QLatin1String("multiedit") || n == QLatin1String("notebookedit")
        || n.contains(QLatin1String("edit_file")) || n == QLatin1String("apply_patch") || n.contains(QLatin1String("replace")))
        return QStringLiteral("edit");
    if (n == QLatin1String("write") || n.contains(QLatin1String("write_file")) || n.contains(QLatin1String("create_file")))
        return QStringLiteral("write");
    if (n == QLatin1String("read") || n.contains(QLatin1String("read_file")) || n.contains(QLatin1String("read_multiple"))
        || n == QLatin1String("view"))
        return QStringLiteral("read");
    if (n == QLatin1String("grep") || n == QLatin1String("glob") || n == QLatin1String("ls") || n.contains(QLatin1String("search_files"))
        || n.contains(QLatin1String("list_dir")) || n.contains(QLatin1String("find")) || n == QLatin1String("toolsearch")
        || n.contains(QLatin1String("grep")) || n.contains(QLatin1String("glob")))
        return QStringLiteral("search");
    if (n.startsWith(QLatin1String("web")) || n.contains(QLatin1String("fetch")) || n.contains(QLatin1String("browser")))
        return QStringLiteral("web");
    if (n == QLatin1String("task") || n == QLatin1String("agent") || n.contains(QLatin1String("subagent")))
        return QStringLiteral("task");
    if (n.contains(QLatin1String("todo")) || n.startsWith(QLatin1String("task")))
        return QStringLiteral("todo");
    return QStringLiteral("other");
}

QString relPath(const QString &path, const QString &cwd)
{
    if (path.isEmpty() || cwd.isEmpty())
        return path;
    if (path.startsWith(cwd + QLatin1Char('/')))
        return path.mid(cwd.size() + 1);
    const QString home = QDir::homePath();
    if (path.startsWith(home + QLatin1Char('/')))
        return QLatin1Char('~') + path.mid(home.size());
    return path;
}

QString truncate(const QString &s, int max)
{
    if (s.size() <= max)
        return s;
    return s.left(max - 1) + QChar(0x2026);
}

static QString firstString(const QJsonObject &in, std::initializer_list<const char *> keys)
{
    for (const char *k : keys) {
        const QJsonValue v = in.value(QLatin1String(k));
        if (v.isString() && !v.toString().isEmpty())
            return v.toString();
    }
    return {};
}

QString toolSummary(const QString &toolName, const QJsonObject &in, const QString &cwd)
{
    const QString kind = toolKind(toolName);
    const QString bare = toolName.startsWith(QLatin1String("mcp__orchestrator__")) ? toolName.mid(19) : toolName;
    if (kind == QLatin1String("bash")) {
        QString c = firstString(in, {"command", "cmd", "description"});
        return truncate(c.simplified(), 160);
    }
    if (kind == QLatin1String("edit") || kind == QLatin1String("write") || kind == QLatin1String("read")) {
        QString p = firstString(in, {"file_path", "path", "notebook_path", "filePath"});
        if (p.isEmpty()) {
            const QJsonArray arr = in.value(QStringLiteral("file_paths")).toArray();
            QStringList ps;
            for (const auto &v : arr)
                ps << relPath(v.toString(), cwd);
            if (arr.isEmpty()) {
                const QJsonArray files = in.value(QStringLiteral("files")).toArray();
                for (const auto &v : files)
                    ps << relPath(v.isObject() ? v.toObject().value(QStringLiteral("path")).toString() : v.toString(), cwd);
            }
            return truncate(ps.join(QStringLiteral(", ")), 160);
        }
        QString s = relPath(p, cwd);
        if (kind == QLatin1String("read") && in.contains(QStringLiteral("offset")))
            s += QStringLiteral(" :%1").arg(in.value(QStringLiteral("offset")).toInt());
        return s;
    }
    if (kind == QLatin1String("search") && bare == QLatin1String("find_references"))
        return truncate(QStringLiteral("%1%2").arg(firstString(in, {"symbol"}), firstString(in, {"direction"}) == QLatin1String("out") ? QStringLiteral(" (uses)") : QString()), 160);
    if (kind == QLatin1String("search") && bare == QLatin1String("ask_files")) {
        QStringList ps;
        for (const auto &v : in.value(QStringLiteral("paths")).toArray())
            ps << relPath(v.toString(), cwd);
        return truncate(QStringLiteral("%1  · %2").arg(firstString(in, {"question"}).simplified(), ps.join(QStringLiteral(", "))), 160);
    }
    if (kind == QLatin1String("search") && bare == QLatin1String("code_map"))
        return firstString(in, {"path"}).isEmpty() ? QStringLiteral("project") : relPath(firstString(in, {"path"}), cwd);
    if (kind == QLatin1String("search")) {
        QString pat = firstString(in, {"pattern", "query", "glob", "path"});
        QString where = firstString(in, {"path", "directory"});
        if (!where.isEmpty() && where != pat)
            return truncate(QStringLiteral("%1  in %2").arg(pat, relPath(where, cwd)), 160);
        return truncate(pat, 160);
    }
    if (kind == QLatin1String("web"))
        return truncate(firstString(in, {"url", "query", "prompt"}), 160);
    if (kind == QLatin1String("task"))
        return truncate(firstString(in, {"description", "prompt", "task"}), 160);
    if (kind == QLatin1String("todo")) {
        const QJsonArray todos = in.value(QStringLiteral("todos")).toArray();
        if (!todos.isEmpty()) {
            int done = 0;
            for (const auto &t : todos)
                if (t.toObject().value(QStringLiteral("status")).toString() == QLatin1String("completed"))
                    ++done;
            return QStringLiteral("%1/%2 done").arg(done).arg(todos.size());
        }
        return firstString(in, {"subject", "description", "title"});
    }
    if (kind == QLatin1String("orchestrate")) {
        if (bare == QLatin1String("spawn_agent"))
            return truncate(QStringLiteral("%1 · %2 · %3").arg(firstString(in, {"name"}).isEmpty() ? QStringLiteral("new agent") : firstString(in, {"name"}),
                                                               firstString(in, {"engine"}) == QLatin1String("cmd")      ? QStringLiteral("Command Code")
                                                               : firstString(in, {"engine"}) == QLatin1String("cursor") ? QStringLiteral("Cursor Agent")
                                                               : firstString(in, {"engine"}) == QLatin1String("codex")  ? QStringLiteral("Codex")
                                                                                                                        : QStringLiteral("Claude Code"),
                                                               firstString(in, {"task"}).simplified()), 160);
        if (bare == QLatin1String("spawn_agents")) {
            QStringList names;
            for (const auto &v : in.value(QStringLiteral("workers")).toArray())
                names << v.toObject().value(QStringLiteral("name")).toString();
            return truncate(QStringLiteral("%1 workers: %2").arg(names.size()).arg(names.join(QStringLiteral(", "))), 160);
        }
        if (bare == QLatin1String("send_message") || bare == QLatin1String("ask"))
            return truncate(QStringLiteral("→ %1: %2").arg(firstString(in, {"to"}), firstString(in, {"message", "question"}).simplified()), 160);
        if (bare == QLatin1String("reply"))
            return truncate(QStringLiteral("↩ %1: %2").arg(firstString(in, {"message_id"}), firstString(in, {"message"}).simplified()), 160);
        if (bare == QLatin1String("wait_for_agents")) {
            QStringList ids;
            for (const auto &v : in.value(QStringLiteral("agent_ids")).toArray())
                ids << v.toString();
            return ids.isEmpty() ? QStringLiteral("all workers") : ids.join(QStringLiteral(", "));
        }
        return firstString(in, {"agent_id", "to"});
    }
    if (toolName == QLatin1String("AskUserQuestion") || toolName == QLatin1String("ask_user_question")) {
        const QJsonArray qs = in.value(QStringLiteral("questions")).toArray();
        if (!qs.isEmpty())
            return truncate(qs.first().toObject().value(QStringLiteral("question")).toString(), 160);
    }
    // generic: first short string field
    for (auto it = in.begin(); it != in.end(); ++it)
        if (it.value().isString())
            return truncate(it.value().toString().simplified(), 160);
    return {};
}

QString prettyJson(const QJsonObject &obj)
{
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Indented)).trimmed();
}

QString contentText(const QJsonValue &content)
{
    if (content.isString())
        return content.toString();
    QStringList parts;
    if (content.isArray()) {
        for (const auto &v : content.toArray()) {
            const QJsonObject b = v.toObject();
            const QString type = b.value(QStringLiteral("type")).toString();
            if (type == QLatin1String("text"))
                parts << b.value(QStringLiteral("text")).toString();
            else if (type == QLatin1String("image"))
                parts << QStringLiteral("[image]");
            else if (type == QLatin1String("tool_reference"))
                parts << b.value(QStringLiteral("tool_name")).toString();
        }
    } else if (content.isObject()) {
        return prettyJson(content.toObject());
    }
    return parts.join(QLatin1Char('\n'));
}

} // namespace AgentUtil
