#pragma once

// Process and file helpers every agent CLI driver needs; no dependency on any app (shared by Orchestrator and heoagent).

#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QString>

namespace AgentUtil {

// The name of the private runtime directory under $XDG_RUNTIME_DIR ("orchestrator" unless an app sets its own).
QString runtimeName();
void setRuntimeName(const QString &name);

// An API / network failure that goes away by itself (outage, overload, 5xx, timeout, lost connection),
// as opposed to one that needs the user (auth, billing, usage limit, invalid request).
bool isTransientApiError(const QString &text);
bool isUsageLimitError(const QString &text);

// ANTHROPIC_CUSTOM_HEADERS ("Name: Value" lines) with one more header line; the user's own headers stay.
QString withCustomHeader(const QString &headers, const QString &line);

// Process environment for launching agent CLIs: the user's environment minus the
// session-scoped variables a parent Claude Code session injects (CLAUDECODE,
// CLAUDE_CODE_SESSION_ID, messaging socket, …). Without this, agents started from an
// app that was itself launched inside Claude Code become "child sessions" of it.
QProcessEnvironment agentEnvironment();

// Directory used for runtime files (mod copy, sockets…). Private to the user (mode 0700).
QString runtimeDir();

// Write <runtimeDir>/<prefix>-<our pid>-<name> readable by the user only, and return its path ("" on
// failure). For what must not go on a command line (visible in `ps`; 128 KB per argument), e.g. an
// agent's MCP config with its hub token, or a long system prompt.
QString writeRuntimeFile(const QString &prefix, const QString &name, const QByteArray &data);

// Replace `path` atomically (temp file + rename, parent directories created), so a crash,
// power loss or full disk leaves either the old or the new contents, never a truncated file.
// On failure the old file is untouched, a warning is logged and *error (if given) says why.
bool writeFileAtomic(const QString &path, const QByteArray &data, QString *error = nullptr);
// Read a JSON file. A file that exists but doesn't parse (e.g. cut off by a crash before saves were
// atomic) is copied aside as <name>.corrupt-<time> before anything can overwrite it, and *problem
// says so (for the user). Returns a null document when the file is missing or corrupt.
QJsonDocument readJsonFile(const QString &path, QString *problem = nullptr);

} // namespace AgentUtil
