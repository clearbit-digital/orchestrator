#pragma once

// How agent tool calls read in a UI: a kind, a one-line summary, flattened results. App-independent.

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace AgentUtil {

// Classify a tool name into a UI kind (bash, edit, write, read, search, web, task, todo, mcp, orchestrate, other).
QString toolKind(const QString &toolName);
// One-line human summary of a tool call, paths shown relative to cwd.
QString toolSummary(const QString &toolName, const QJsonObject &input, const QString &cwd);
// Flatten tool_result content (string or array of blocks) into plain text.
QString contentText(const QJsonValue &content);
QString prettyJson(const QJsonObject &obj);
QString relPath(const QString &path, const QString &cwd);
QString truncate(const QString &s, int max);

} // namespace AgentUtil
