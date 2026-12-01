#pragma once

#include "AgentRuntime.h"
#include "ToolText.h"
#include "TranscriptModel.h"

#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QProcessEnvironment>
#include <QString>

namespace AgentUtil {

// Fill the tool fields of a transcript item from a tool_use block.
void fillTool(TranscriptItem &item, const QString &toolName, const QJsonObject &input, const QString &cwd);

// Parse a saved transcript (.jsonl) into transcript items.
QList<TranscriptItem> loadClaudeTranscript(const QString &path, const QString &cwd, QString *sessionId = nullptr);
QList<TranscriptItem> loadCmdTranscript(const QString &path, const QString &cwd, QString *sessionId = nullptr);
QList<TranscriptItem> loadCursorTranscript(const QString &path, const QString &cwd);
QList<TranscriptItem> loadCodexTranscript(const QString &path, const QString &cwd);

// Claude Code moved a session, or one answer, off its model: a `system` message of subtype model_refusal_fallback
// (the model's safeguards refused a request: e.g. Opus 5.5 -> Opus 4.8 for the rest of the session), model_fallback
// (overloaded, unavailable, …: this turn only) or model_consent_fallback (the model needs usage credits).
struct ModelFallback {
    QString from;          // the model it was on (id)
    QString to;            // the model answering instead (id)
    QString reason;        // one line, e.g. "Opus 5.5's safeguards flagged a request (cyber)"
    QString detail;        // Claude Code's own notice, may be long
    bool local = false;    // only a subagent's / side question's answer: the session keeps its model
    bool turnOnly = false; // this turn only: the next one tries the model you picked again
    bool valid() const { return !to.isEmpty(); }
};
bool isModelFallback(const QString &subtype);
// `m`: the message as streamed (snake_case fields) or as saved in the session's .jsonl (camelCase).
ModelFallback parseModelFallback(const QString &subtype, const QJsonObject &m);
// The transcript line that says so: a "system" item with meta.level "warning" (and meta.detail).
TranscriptItem modelFallbackItem(const ModelFallback &f);
// "claude-opus-4-8" / "claude-opus-4-8[1m]" -> "Opus 4.8"; other ids as they are.
QString claudeModelName(const QString &id);

// Locate transcripts on disk. `home`: where Claude Code keeps them (a box's home for an agent in a box), "" = ours.
QString findClaudeTranscript(const QString &sessionId, const QString &home = {});
QString findCmdTranscript(const QString &sessionId);
QString findCursorTranscript(const QString &sessionId);
QString findCodexTranscript(const QString &sessionId, const QString &home = QDir::homePath());


// Copy the directory `from` (recursively, hidden files included) to `to`. False if anything failed
// or `from` doesn't exist.
bool copyTree(const QString &from, const QString &to);

// A prompt with attachments: the files' paths go after the text as "[attached: /path]" lines, which
// every engine's agent can open itself (images included). The text may be empty.
QString withAttachments(const QString &text, const QStringList &paths);
// Writes `data` as a new file in `dir` named after `name` (made safe, unique) and returns its path
// ("" on failure). Files older than `keepDays` days in `dir` are removed first.
QString saveAttachment(const QString &dir, const QString &name, const QByteArray &data, int keepDays = 14);
// The first image in a tool result's content (Claude Code's Read of an image file returns it inline), kept as a file of
// ours: a boxed agent's file may be where the host can't reach it (its /tmp lives only as long as its run), and it may be
// overwritten or gone by the time anyone looks. Named by its content in AppData/tool-images; files unused for 30 days
// are removed. "" when there's no image.
QString saveToolImage(const QJsonValue &content);
// Files under `cwd` for @-mentions, as paths relative to it, best match for `query` first (prefix, substring,
// then fuzzy; an empty query lists the top-level ones first). Skips .git, node_modules, build and other
// generated directories. The listing of a directory is reused for a few seconds.
QStringList projectFiles(const QString &cwd, const QString &query, int limit);

} // namespace AgentUtil
