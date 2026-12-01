#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// Which MCP servers and skills an agent is given.
//
// A selection is a map {mcp: [ids], skills: [ids]}. A category that is absent inherits (from the next layer: the
// agent's own choice, then its expert, its project's defaults, the app-wide default); a list restricts the agent to
// exactly those ids (an empty list = none); the single id "*" means everything. When no layer chooses a category
// the agent gets none of it. A resolved selection lists every restricted category (nothing chosen = an empty list)
// and drops the "*" ones, so a category missing from it is unrestricted (also what conversations that started
// before this existed have).
namespace Capabilities {

constexpr const char *kAll = "*";
// The skills that ship inside Claude Code (code-review, simplify, loop, …), as one switch.
constexpr const char *kBuiltinSkills = "@builtin";

// What an agent working in `cwd` could be given:
//   mcp:    [{id, name, source: "user"|"project", detail}]   (Claude Code's own config: ~/.claude.json, <project>/.mcp.json)
//   skills: [{id, name, description, source, path}]          (~/.claude/skills, the claude.ai synced ones, <project>/.claude/skills,
//                                                              Command Code's skill dirs; id = the name Claude lists it under)
// `root` is the project's root (falls back to cwd).
QVariantMap catalog(const QString &cwd, const QString &root);

// Config objects of the named MCP servers, as Claude Code's --mcp-config takes them (unknown names are skipped).
QJsonObject mcpServerConfigs(const QStringList &names, const QString &cwd, const QString &root);

// Directory of a catalogued skill by id ("" if gone).
QString skillPath(const QString &id, const QString &cwd, const QString &root);

// The layers in priority order (highest first) -> one resolved selection.
QVariantMap resolve(const QList<QVariantMap> &layers);

// Drops unknown keys and non-strings; keeps the shape resolve() expects.
QVariantMap sanitize(const QVariantMap &caps);

inline bool restricts(const QVariantMap &resolved, const QString &category) { return resolved.contains(category); }
inline QStringList ids(const QVariantMap &resolved, const QString &category) { return resolved.value(category).toStringList(); }

} // namespace Capabilities
