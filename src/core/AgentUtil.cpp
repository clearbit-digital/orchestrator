#include "AgentUtil.h"
#include "BoxFs.h"

#include <QBuffer>
#include "Hashing.h"
#include <QDir>
#include <QDateTime>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <sys/stat.h>
#include <unistd.h>

namespace AgentUtil {









void fillTool(TranscriptItem &item, const QString &toolName, const QJsonObject &input, const QString &cwd)
{
    item.kind = QStringLiteral("tool");
    item.toolName = toolName.startsWith(QLatin1String("mcp__orchestrator__")) ? toolName.mid(19) : toolName;
    item.toolKind = toolKind(toolName);
    item.toolSummary = toolSummary(toolName, input, cwd);
    item.toolInput = prettyJson(input);
    item.toolDetail = input.toVariantMap();
    if (item.toolStatus.isEmpty())
        item.toolStatus = QStringLiteral("running");
}


// ---------------------------------------------------------------------------
// Transcript loaders
// ---------------------------------------------------------------------------

namespace {

struct Builder {
    QString cwd;
    QList<TranscriptItem> items;
    QHash<QString, int> toolIndex;
    QString lineId; // id/uuid of the transcript line being processed

    void userText(const QString &text, const QDateTime &ts)
    {
        const QString t = text.trimmed();
        if (t.isEmpty())
            return;
        TranscriptItem it;
        // Side-channel deliveries are rendered as bus items.
        if (t.startsWith(QLatin1String("<side-channel"))) {
            it.kind = QStringLiteral("bus");
            it.direction = QStringLiteral("in");
            const auto attr = [&](const QString &name) {
                const int i = t.indexOf(name + QStringLiteral("=\""));
                if (i < 0)
                    return QString();
                const int s = i + name.size() + 2;
                return t.mid(s, t.indexOf(QLatin1Char('"'), s) - s);
            };
            it.fromName = attr(QStringLiteral("from"));
            it.meta[QStringLiteral("msgKind")] = attr(QStringLiteral("kind"));
            const int body = t.indexOf(QLatin1Char('>')) + 1;
            const int end = t.lastIndexOf(QLatin1String("</side-channel>"));
            it.text = t.mid(body, end > body ? end - body : -1).trimmed();
        } else if (t.startsWith(QLatin1String("<command-")) || t.startsWith(QLatin1String("<local-command"))
                   || t.startsWith(QLatin1String("<system-reminder>")) || t.startsWith(QLatin1String("Caveat:"))) {
            return;
        } else {
            it.kind = QStringLiteral("user");
            it.text = t;
            if (!lineId.isEmpty())
                it.meta[QStringLiteral("entryId")] = lineId;
        }
        it.timestamp = ts;
        items << it;
    }

    void block(const QString &role, const QJsonObject &b, const QDateTime &ts)
    {
        const QString type = b.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("text")) {
            if (role == QLatin1String("user")) {
                userText(b.value(QStringLiteral("text")).toString(), ts);
                return;
            }
            const QString text = b.value(QStringLiteral("text")).toString();
            if (text.trimmed().isEmpty())
                return;
            TranscriptItem it;
            it.kind = QStringLiteral("assistant");
            it.text = text;
            it.timestamp = ts;
            items << it;
        } else if (type == QLatin1String("thinking")) {
            const QString text = b.value(QStringLiteral("thinking")).toString();
            if (text.trimmed().isEmpty())
                return;
            TranscriptItem it;
            it.kind = QStringLiteral("thinking");
            it.text = text;
            it.timestamp = ts;
            items << it;
        } else if (type == QLatin1String("tool_use")) {
            TranscriptItem it;
            fillTool(it, b.value(QStringLiteral("name")).toString(), b.value(QStringLiteral("input")).toObject(), cwd);
            it.toolStatus = QStringLiteral("done");
            it.timestamp = ts;
            it.meta[QStringLiteral("toolUseId")] = b.value(QStringLiteral("id")).toString();
            toolIndex.insert(b.value(QStringLiteral("id")).toString(), int(items.size()));
            items << it;
        } else if (type == QLatin1String("tool_result")) {
            const int idx = toolIndex.value(b.value(QStringLiteral("tool_use_id")).toString(), -1);
            if (idx < 0)
                return;
            items[idx].toolOutput = truncate(contentText(b.value(QStringLiteral("content"))), 20000);
            if (const QString image = saveToolImage(b.value(QStringLiteral("content"))); !image.isEmpty())
                items[idx].meta[QStringLiteral("image")] = image;
            if (b.value(QStringLiteral("is_error")).toBool())
                items[idx].toolStatus = QStringLiteral("error");
        }
    }

    void message(const QString &role, const QJsonValue &content, const QDateTime &ts)
    {
        if (content.isString()) {
            if (role == QLatin1String("user"))
                userText(content.toString(), ts);
            else
                block(role, QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), content}}, ts);
            return;
        }
        for (const auto &v : content.toArray())
            block(role, v.toObject(), ts);
    }
};

template<typename Fn>
void forEachJsonLine(const QString &path, Fn fn)
{
    QFile f;
    if (!BoxFs::openRead(path, &f)) // a box's transcript: only beneath its home, no FIFO, no link out
        return;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine();
        if (line.trimmed().isEmpty())
            continue;
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        if (doc.isObject())
            fn(doc.object());
    }
}

} // namespace

bool isModelFallback(const QString &subtype)
{
    return subtype == QLatin1String("model_refusal_fallback") || subtype == QLatin1String("model_fallback")
           || subtype == QLatin1String("model_consent_fallback");
}

ModelFallback parseModelFallback(const QString &subtype, const QJsonObject &m)
{
    const auto field = [&m](QLatin1StringView snake, QLatin1StringView camel) {
        const QString v = m.value(snake).toString();
        return v.isEmpty() ? m.value(camel).toString() : v;
    };
    ModelFallback f;
    f.from = field(QLatin1StringView("original_model"), QLatin1StringView("originalModel"));
    f.to = field(QLatin1StringView("fallback_model"), QLatin1StringView("fallbackModel"));
    f.detail = m.value(QLatin1StringView("content")).toString().trimmed();
    const QString from = f.from.isEmpty() ? QStringLiteral("The model") : claudeModelName(f.from);
    if (subtype == QLatin1String("model_refusal_fallback")) {
        f.local = m.value(QLatin1StringView("scope")).toString() == QLatin1String("local");
        const QString category = field(QLatin1StringView("api_refusal_category"), QLatin1StringView("apiRefusalCategory"));
        f.reason = QStringLiteral("%1's safeguards flagged a request").arg(from);
        if (!category.isEmpty())
            f.reason += QStringLiteral(" (%1)").arg(category);
    } else if (subtype == QLatin1String("model_fallback")) {
        f.turnOnly = true;
        const QString trigger = m.value(QLatin1StringView("trigger")).toString();
        if (trigger == QLatin1String("overloaded"))
            f.reason = QStringLiteral("%1 is overloaded").arg(from);
        else if (trigger == QLatin1String("model_not_found"))
            f.reason = QStringLiteral("%1 isn't available").arg(from);
        else if (trigger == QLatin1String("permission_denied"))
            f.reason = QStringLiteral("no access to %1").arg(from);
        else if (trigger == QLatin1String("server_error"))
            f.reason = QStringLiteral("%1 kept failing with server errors").arg(from);
        else if (trigger == QLatin1String("model_blocked"))
            f.reason = QStringLiteral("%1 is switched off for now").arg(from);
        else
            f.reason = QStringLiteral("%1 failed").arg(from);
    } else {
        f.reason = QStringLiteral("%1 needs usage credits").arg(from);
    }
    return f;
}

TranscriptItem modelFallbackItem(const ModelFallback &f)
{
    TranscriptItem it;
    it.kind = QStringLiteral("system");
    const QString to = claudeModelName(f.to);
    if (f.local)
        it.text = QStringLiteral("A subagent's answer came from %1: %2").arg(to, f.reason);
    else if (f.turnOnly)
        it.text = QStringLiteral("%1 answers this turn: %2").arg(to, f.reason);
    else
        it.text = QStringLiteral("Switched to %1: %2").arg(to, f.reason);
    it.meta[QStringLiteral("level")] = QStringLiteral("warning");
    it.meta[QStringLiteral("detail")] = f.detail;
    it.meta[QStringLiteral("fallbackFrom")] = f.from;
    it.meta[QStringLiteral("fallbackTo")] = f.to;
    return it;
}

QString claudeModelName(const QString &id)
{
    // claude-<family>-<major>[-<minor>][-<yyyymmdd>], optionally with a suffix such as [1m]
    static const QRegularExpression re(QStringLiteral("^claude-([a-z]+)-(\\d+)(?:-(\\d{1,2}))?(?:-\\d{8})?(?:\\[[^\\]]*\\])?$"));
    const QRegularExpressionMatch mt = re.match(id.trimmed().toLower());
    if (!mt.hasMatch())
        return id;
    QString family = mt.captured(1);
    family[0] = family[0].toUpper();
    return mt.captured(3).isEmpty() ? QStringLiteral("%1 %2").arg(family, mt.captured(2))
                                    : QStringLiteral("%1 %2.%3").arg(family, mt.captured(2), mt.captured(3));
}

QList<TranscriptItem> loadClaudeTranscript(const QString &path, const QString &cwd, QString *sessionId)
{
    Builder b;
    b.cwd = cwd;
    forEachJsonLine(path, [&](const QJsonObject &o) {
        const QString type = o.value(QStringLiteral("type")).toString();
        if (sessionId && sessionId->isEmpty() && o.contains(QStringLiteral("sessionId")))
            *sessionId = o.value(QStringLiteral("sessionId")).toString();
        if (type == QLatin1String("attachment")) {
            // Messages sent while a turn was running are recorded as queued commands.
            const QJsonObject att = o.value(QStringLiteral("attachment")).toObject();
            if (att.value(QStringLiteral("type")).toString() == QLatin1String("queued_command") && !o.value(QStringLiteral("isSidechain")).toBool())
                b.userText(att.value(QStringLiteral("prompt")).toString(),
                           QDateTime::fromString(o.value(QStringLiteral("timestamp")).toString(), Qt::ISODate).toLocalTime());
            return;
        }
        if (type == QLatin1String("system")) {
            // Claude Code moved the session (or an answer) off its model: the same warning line as live.
            const QString sub = o.value(QStringLiteral("subtype")).toString();
            if (isModelFallback(sub) && !o.value(QStringLiteral("isSidechain")).toBool()) {
                if (const ModelFallback f = parseModelFallback(sub, o); f.valid()) {
                    TranscriptItem it = modelFallbackItem(f);
                    it.timestamp = QDateTime::fromString(o.value(QStringLiteral("timestamp")).toString(), Qt::ISODate).toLocalTime();
                    b.items << it;
                }
            }
            return;
        }
        if (type != QLatin1String("user") && type != QLatin1String("assistant"))
            return;
        if (o.value(QStringLiteral("isSidechain")).toBool() || o.value(QStringLiteral("isMeta")).toBool())
            return;
        const QJsonObject msg = o.value(QStringLiteral("message")).toObject();
        const QDateTime ts = QDateTime::fromString(o.value(QStringLiteral("timestamp")).toString(), Qt::ISODate).toLocalTime();
        b.lineId = o.value(QStringLiteral("uuid")).toString();
        b.message(msg.value(QStringLiteral("role")).toString(), msg.value(QStringLiteral("content")), ts);
    });
    return b.items;
}

QList<TranscriptItem> loadCmdTranscript(const QString &path, const QString &cwd, QString *sessionId)
{
    Builder b;
    b.cwd = cwd;
    forEachJsonLine(path, [&](const QJsonObject &o) {
        const QString type = o.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("session")) {
            if (sessionId)
                *sessionId = o.value(QStringLiteral("id")).toString();
            return;
        }
        if (type != QLatin1String("message"))
            return;
        const QJsonObject msg = o.value(QStringLiteral("message")).toObject();
        const QDateTime ts = QDateTime::fromString(o.value(QStringLiteral("timestamp")).toString(), Qt::ISODate).toLocalTime();
        b.lineId = o.value(QStringLiteral("id")).toString();
        b.message(msg.value(QStringLiteral("role")).toString(), msg.value(QStringLiteral("content")), ts);
    });
    return b.items;
}

QList<TranscriptItem> loadCursorTranscript(const QString &path, const QString &cwd)
{
    // ~/.cursor/projects/<project>/agent-transcripts/<chat>/<chat>.jsonl: {role, message: {content: [text | tool_use]}}
    // lines, no tool results or timestamps. User text is wrapped as <timestamp>…</timestamp><user_query>…</user_query>.
    Builder b;
    b.cwd = cwd;
    forEachJsonLine(path, [&](const QJsonObject &o) {
        const QString role = o.value(QStringLiteral("role")).toString();
        if (role != QLatin1String("user") && role != QLatin1String("assistant"))
            return;
        QJsonArray content;
        for (const QJsonValue &v : o.value(QStringLiteral("message")).toObject().value(QStringLiteral("content")).toArray()) {
            QJsonObject blk = v.toObject();
            const QString type = blk.value(QStringLiteral("type")).toString();
            if (type == QLatin1String("text") && role == QLatin1String("user")) {
                QString t = blk.value(QStringLiteral("text")).toString();
                const qsizetype q = t.indexOf(QLatin1String("<user_query>"));
                const qsizetype qe = t.lastIndexOf(QLatin1String("</user_query>"));
                if (q >= 0 && qe > q)
                    t = t.mid(q + 12, qe - q - 12);
                // The app's instructions, sent ahead of a new chat's first prompt.
                const qsizetype ie = t.indexOf(QLatin1String("</instructions>"));
                if (t.trimmed().startsWith(QLatin1String("<instructions>")) && ie >= 0)
                    t = t.mid(ie + 15);
                blk.insert(QStringLiteral("text"), t);
            } else if (type == QLatin1String("tool_use")) {
                QJsonObject in = blk.value(QStringLiteral("input")).toObject();
                if (in.contains(QStringLiteral("path")) && !in.contains(QStringLiteral("file_path")))
                    in.insert(QStringLiteral("file_path"), in.value(QStringLiteral("path")));
                if (in.contains(QStringLiteral("contents")) && !in.contains(QStringLiteral("content")))
                    in.insert(QStringLiteral("content"), in.value(QStringLiteral("contents")));
                blk.insert(QStringLiteral("input"), in);
            }
            content << blk;
        }
        b.message(role, content, {});
    });
    return b.items;
}

static QString findJsonl(const QString &root, const QString &sessionId)
{
    static const QRegularExpression safe(QStringLiteral("^[A-Za-z0-9._-]{1,200}$"));
    if (sessionId.isEmpty() || !safe.match(sessionId).hasMatch() || sessionId.startsWith(QLatin1Char('.')))
        return {};
    const QString name = sessionId + QStringLiteral(".jsonl");
    // BoxFs: in a box's home, project directories that are links (out of it) aren't followed.
    for (const BoxFs::Entry &e : BoxFs::list(root)) {
        if (!e.isDir)
            continue;
        const QString candidate = root + QLatin1Char('/') + e.name + QLatin1Char('/') + name;
        if (BoxFs::isFile(candidate))
            return candidate;
    }
    return {};
}

QString findClaudeTranscript(const QString &sessionId, const QString &home)
{
    return findJsonl((home.isEmpty() ? QDir::homePath() : home) + QStringLiteral("/.claude/projects"), sessionId);
}

QString findCmdTranscript(const QString &sessionId)
{
    return findJsonl(QDir::homePath() + QStringLiteral("/.commandcode/projects"), sessionId);
}

QString findCursorTranscript(const QString &sessionId)
{
    if (sessionId.isEmpty())
        return {};
    QDirIterator it(QDir::homePath() + QStringLiteral("/.cursor/projects"), QDir::Dirs | QDir::NoDotAndDotDot);
    const QString rel = QStringLiteral("/agent-transcripts/%1/%1.jsonl").arg(sessionId);
    while (it.hasNext()) {
        const QString candidate = it.next() + rel;
        if (QFileInfo::exists(candidate))
            return candidate;
    }
    return {};
}

namespace {

QString codexText(const QJsonValue &v)
{
    if (v.isString())
        return v.toString();
    if (v.isArray()) {
        QStringList parts;
        for (const QJsonValue &x : v.toArray())
            parts << (x.isString() ? x.toString() : x.toObject().value(QStringLiteral("text")).toString());
        return parts.join(QString());
    }
    if (v.isObject()) {
        const QJsonObject o = v.toObject();
        if (o.contains(QStringLiteral("text")))
            return codexText(o.value(QStringLiteral("text")));
        if (o.contains(QStringLiteral("message")))
            return codexText(o.value(QStringLiteral("message")));
    }
    return {};
}

void appendCodexItem(QList<TranscriptItem> *out, const QJsonObject &item, const QString &cwd)
{
    const QString type = item.value(QStringLiteral("type")).toString();
    if (type == QLatin1String("user_message") || type == QLatin1String("userMessage")) {
        TranscriptItem it;
        it.kind = QStringLiteral("user");
        it.text = codexText(item.value(QStringLiteral("message")));
        if (it.text.isEmpty())
            it.text = codexText(item.value(QStringLiteral("text")));
        if (it.text.isEmpty())
            it.text = codexText(item.value(QStringLiteral("content")));
        if (!it.text.trimmed().isEmpty())
            *out << it;
        return;
    }
    if (type == QLatin1String("agent_message") || type == QLatin1String("agentMessage")) {
        TranscriptItem it;
        it.kind = QStringLiteral("assistant");
        it.text = codexText(item.value(QStringLiteral("message")));
        if (it.text.isEmpty())
            it.text = codexText(item.value(QStringLiteral("text")));
        if (!it.text.trimmed().isEmpty())
            *out << it;
        return;
    }
    if (type == QLatin1String("agent_reasoning") || type == QLatin1String("reasoning")) {
        TranscriptItem it;
        it.kind = QStringLiteral("thinking");
        it.text = codexText(item.value(QStringLiteral("text")));
        if (it.text.isEmpty())
            it.text = codexText(item.value(QStringLiteral("summary")));
        if (!it.text.trimmed().isEmpty())
            *out << it;
        return;
    }
    if (type == QLatin1String("exec_command_end") || type == QLatin1String("command_execution") || type == QLatin1String("commandExecution")) {
        TranscriptItem it;
        const QString command = item.value(QStringLiteral("command")).toString();
        fillTool(it, QStringLiteral("Shell"), {{QStringLiteral("command"), command}}, cwd);
        it.toolOutput = truncate(codexText(item.value(QStringLiteral("aggregated_output")).isUndefined() ? item.value(QStringLiteral("aggregatedOutput"))
                                                                                                        : item.value(QStringLiteral("aggregated_output"))),
                                 20000);
        if (it.toolOutput.isEmpty())
            it.toolOutput = truncate(item.value(QStringLiteral("stdout")).toString() + item.value(QStringLiteral("stderr")).toString(), 20000);
        const int code = item.value(QStringLiteral("exit_code")).toInt(item.value(QStringLiteral("exitCode")).toInt());
        it.toolStatus = code == 0 ? QStringLiteral("done") : QStringLiteral("error");
        *out << it;
        return;
    }
    if (type == QLatin1String("patch_apply_end") || type == QLatin1String("file_change") || type == QLatin1String("fileChange")) {
        QStringList paths;
        QString diff;
        for (const QJsonValue &c : item.value(QStringLiteral("changes")).toArray()) {
            const QJsonObject o = c.toObject();
            if (!o.value(QStringLiteral("path")).toString().isEmpty())
                paths << o.value(QStringLiteral("path")).toString();
            diff += o.value(QStringLiteral("diff")).toString();
        }
        TranscriptItem it;
        fillTool(it, QStringLiteral("Edit"), {{QStringLiteral("file_path"), paths.value(0)}}, cwd);
        it.toolOutput = truncate(diff, 20000);
        it.toolStatus = QStringLiteral("done");
        *out << it;
        return;
    }
    if (type == QLatin1String("view_image_tool_call") || type == QLatin1String("image_view") || type == QLatin1String("imageView")) {
        TranscriptItem it;
        fillTool(it, QStringLiteral("Read"), {{QStringLiteral("file_path"), item.value(QStringLiteral("path")).toString()}}, cwd);
        it.toolStatus = QStringLiteral("done");
        *out << it;
    }
}

} // namespace

QList<TranscriptItem> loadCodexTranscript(const QString &path, const QString &cwd)
{
    QList<QJsonObject> lines;
    bool events = false;
    forEachJsonLine(path, [&](const QJsonObject &o) {
        lines << o;
        const QString type = o.value(QStringLiteral("type")).toString();
        const QString pt = o.value(QStringLiteral("payload")).toObject().value(QStringLiteral("type")).toString();
        if (type == QLatin1String("event_msg") && (pt == QLatin1String("user_message") || pt == QLatin1String("agent_message")))
            events = true;
    });
    QList<TranscriptItem> out;
    for (const QJsonObject &o : lines) {
        const QString type = o.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("event_msg")) {
            const QJsonObject payload = o.value(QStringLiteral("payload")).toObject();
            const QString pt = payload.value(QStringLiteral("type")).toString();
            if (pt == QLatin1String("exec_command_end") || pt == QLatin1String("patch_apply_end") || pt == QLatin1String("view_image_tool_call")
                || pt == QLatin1String("user_message")
                || pt == QLatin1String("agent_message") || pt == QLatin1String("agent_reasoning") || pt == QLatin1String("reasoning"))
                appendCodexItem(&out, payload, cwd);
            continue;
        }
        if (events)
            continue;
        if (type == QLatin1String("response_item")) {
            const QJsonObject payload = o.value(QStringLiteral("payload")).toObject();
            const QString pt = payload.value(QStringLiteral("type")).toString();
            if (pt == QLatin1String("message")) {
                const QString role = payload.value(QStringLiteral("role")).toString();
                QJsonObject item{{QStringLiteral("type"), role == QLatin1String("user") ? QStringLiteral("user_message") : QStringLiteral("agent_message")},
                                 {QStringLiteral("text"), codexText(payload.value(QStringLiteral("content")))}};
                if (role == QLatin1String("user") || role == QLatin1String("assistant"))
                    appendCodexItem(&out, item, cwd);
            }
            continue;
        }
        if (type == QLatin1String("item.completed") || type == QLatin1String("item/completed")) {
            appendCodexItem(&out, o.value(QStringLiteral("item")).toObject(), cwd);
            continue;
        }
        appendCodexItem(&out, o.contains(QStringLiteral("item")) ? o.value(QStringLiteral("item")).toObject() : o, cwd);
    }
    return out;
}

QString findCodexTranscript(const QString &sessionId, const QString &home)
{
    if (sessionId.isEmpty() || home.isEmpty())
        return {};
    const QStringList roots{home + QStringLiteral("/.codex/sessions"), home + QStringLiteral("/.codex/archived_sessions")};
    for (const QString &root : roots) {
        QDirIterator it(root, {QStringLiteral("*%1*").arg(sessionId)}, QDir::Files, QDirIterator::Subdirectories);
        if (it.hasNext())
            return it.next();
    }
    return {};
}







bool copyTree(const QString &from, const QString &to)
{
    const QDir src(from);
    if (!src.exists() || !QDir().mkpath(to))
        return false;
    bool ok = true;
    QDirIterator it(from, QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString file = it.next();
        const QString dest = to + QLatin1Char('/') + src.relativeFilePath(file);
        ok = QDir().mkpath(QFileInfo(dest).absolutePath()) && QFile::copy(file, dest) && ok;
    }
    return ok;
}

QString withAttachments(const QString &text, const QStringList &paths)
{
    QString out = text.trimmed();
    for (const QString &p : paths) {
        if (p.isEmpty())
            continue;
        out += (out.isEmpty() ? QString() : QStringLiteral("\n")) + QStringLiteral("[attached: %1]").arg(p);
    }
    return out;
}

QString saveAttachment(const QString &dir, const QString &name, const QByteArray &data, int keepDays)
{
    if (data.isEmpty() || !QDir().mkpath(dir))
        return {};
    const QDateTime cutoff = QDateTime::currentDateTime().addDays(-keepDays);
    const QFileInfoList old = QDir(dir).entryInfoList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
    for (const QFileInfo &fi : old)
        if (fi.lastModified() < cutoff)
            QFile::remove(fi.absoluteFilePath());
    // Only the file name part, without anything that could point elsewhere or confuse a shell.
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9._-]+"));
    QString base = QFileInfo(name).fileName().replace(unsafe, QStringLiteral("_"));
    while (base.startsWith(QLatin1Char('.')))
        base.remove(0, 1);
    if (base.isEmpty())
        base = QStringLiteral("attachment");
    if (base.size() > 80)
        base = base.right(80);
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    for (int n = 0; n < 100; ++n) {
        const QString path = QStringLiteral("%1/%2-%3%4").arg(dir, stamp, n ? QString::number(n) + QLatin1Char('-') : QString(), base);
        if (QFileInfo::exists(path))
            continue;
        return writeFileAtomic(path, data) ? path : QString();
    }
    return {};
}

QString saveToolImage(const QJsonValue &content)
{
    static const QHash<QString, QString> exts{{QStringLiteral("image/png"), QStringLiteral("png")},
                                              {QStringLiteral("image/jpeg"), QStringLiteral("jpg")},
                                              {QStringLiteral("image/gif"), QStringLiteral("gif")},
                                              {QStringLiteral("image/webp"), QStringLiteral("webp")}};
    for (const auto &v : content.toArray()) {
        const QJsonObject b = v.toObject();
        const QJsonObject src = b.value(QStringLiteral("source")).toObject();
        if (b.value(QStringLiteral("type")).toString() != QLatin1String("image") || src.value(QStringLiteral("type")).toString() != QLatin1String("base64"))
            continue;
        const QString ext = exts.value(src.value(QStringLiteral("media_type")).toString());
        QByteArray data = QByteArray::fromBase64(src.value(QStringLiteral("data")).toString().toLatin1());
        QBuffer buf(&data);
        if (ext.isEmpty() || data.isEmpty() || !QImageReader(&buf).canRead())
            continue;
        QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (base.isEmpty())
            base = QDir::homePath() + QStringLiteral("/.local/share/Orchestrator");
        const QString dir = base + QStringLiteral("/tool-images");
        if (!QDir().mkpath(dir))
            return {};
        static bool pruned = false;
        if (!std::exchange(pruned, true)) {
            const QDateTime cutoff = QDateTime::currentDateTime().addDays(-30);
            for (const QFileInfo &fi : QDir(dir).entryInfoList(QDir::Files | QDir::NoDotAndDotDot))
                if (fi.lastModified() < cutoff)
                    QFile::remove(fi.absoluteFilePath());
        }
        const QString path = QStringLiteral("%1/%2.%3").arg(dir, QString::fromLatin1(hashing::sha256(data).toHex().left(32)), ext);
        if (QFile f(path); f.exists()) {
            if (f.open(QIODevice::ReadWrite)) // in use again: kept another 30 days
                f.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
            return path;
        }
        return writeFileAtomic(path, data) ? path : QString();
    }
    return {};
}

namespace {
struct FileListing {
    qint64 at = 0;
    QStringList files;
};

bool skipDirectory(const QString &name)
{
    static const QStringList skip = {QStringLiteral("node_modules"), QStringLiteral("build"), QStringLiteral("dist"), QStringLiteral("out"),
                                     QStringLiteral("target"), QStringLiteral("__pycache__"), QStringLiteral("venv"), QStringLiteral("vendor")};
    return name.startsWith(QLatin1Char('.')) || name.startsWith(QLatin1String("build-")) || skip.contains(name);
}

void listFiles(const QString &root, const QString &rel, int depth, QStringList &out)
{
    constexpr int kMaxFiles = 20000, kMaxDepth = 10;
    // BoxFs: regular files and directories as they are, no symlink listed or followed (in a box's folder one may lead
    // anywhere), each directory opened beneath the box's folder. Sorted by name, as QDir would.
    QList<BoxFs::Entry> entries = BoxFs::list(rel.isEmpty() ? root : root + QLatin1Char('/') + rel);
    std::sort(entries.begin(), entries.end(), [](const BoxFs::Entry &a, const BoxFs::Entry &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    QStringList dirs;
    for (const BoxFs::Entry &e : std::as_const(entries)) {
        const QString path = rel.isEmpty() ? e.name : rel + QLatin1Char('/') + e.name;
        if (e.isDir) {
            if (!skipDirectory(e.name))
                dirs << path;
        } else if (e.isFile && out.size() < kMaxFiles) {
            out << path;
        }
    }
    if (depth >= kMaxDepth)
        return;
    for (const QString &d : std::as_const(dirs)) // breadth-first per level would be nicer; this keeps it simple
        if (out.size() < kMaxFiles)
            listFiles(root, d, depth + 1, out);
}

// -1: no match. Prefix of the name > in the name > in the path > letters in order.
int mentionScore(const QString &path, const QString &query)
{
    const QString p = path.toLower();
    const int slash = int(p.lastIndexOf(QLatin1Char('/')));
    const QString name = p.mid(slash + 1);
    if (name.startsWith(query))
        return 4000 - name.size();
    if (const int i = int(name.indexOf(query)); i >= 0)
        return 3000 - i;
    if (const int i = int(p.indexOf(query)); i >= 0)
        return 2000 - i;
    int pos = -1, first = -1;
    for (const QChar ch : query) {
        pos = int(p.indexOf(ch, pos + 1));
        if (pos < 0)
            return -1;
        if (first < 0)
            first = pos;
    }
    return 1000 - (pos - first);
}
} // namespace

QStringList projectFiles(const QString &cwd, const QString &query, int limit)
{
    static QHash<QString, FileListing> cache;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    FileListing &l = cache[cwd];
    if (l.at == 0 || now - l.at > 5000) {
        l.files.clear();
        if (BoxFs::isDir(cwd))
            listFiles(QDir::cleanPath(cwd), {}, 0, l.files);
        std::stable_sort(l.files.begin(), l.files.end(), [](const QString &a, const QString &b) {
            const int da = int(a.count(QLatin1Char('/'))), db = int(b.count(QLatin1Char('/')));
            return da != db ? da < db : a < b;
        });
        l.at = now;
    }
    const QString q = query.trimmed().toLower();
    if (q.isEmpty())
        return l.files.mid(0, limit);
    QList<QPair<int, QString>> hits;
    for (const QString &f : std::as_const(l.files))
        if (const int s = mentionScore(f, q); s >= 0)
            hits.append({s, f});
    std::stable_sort(hits.begin(), hits.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
    QStringList out;
    for (int i = 0; i < hits.size() && i < limit; ++i)
        out << hits.at(i).second;
    return out;
}

} // namespace AgentUtil
