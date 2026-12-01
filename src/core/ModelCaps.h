#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariantList>

// Per-model capabilities the UI and spawn tools need — currently reasoning effort.
//
// Claude Code (`claude --effort`): from the Claude API model table —
//   Fable 5/5.1, Mythos, Opus 5.5/5/4.8/4.7, Sonnet 5.5/5, Haiku 5.5 (and the "haiku" alias): low medium high xhigh max
//   Opus 4.6, Sonnet 4.6: low medium high max (no xhigh)     Opus 4.5: low medium high
//   Haiku 4.5, Sonnet 4.5 and older: no effort                Opus 5.5 defaults to medium, others high.
// Command Code (`cmd --effort`): read from the installed Command Code's own model table
// (it auto-updates), with a built-in snapshot as fallback; models it doesn't list have no effort.
// No model given = Command Code's configured default model (its config, else its built-in default).
// A short name (the id after the last '/') matches too: `cmd --model` accepts either form.
// Cursor Agent: no effort setting — the level is part of the model id.
// Codex: low / medium / high / xhigh, default medium.
namespace ModelCaps {

inline const QStringList kAllEfforts = {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"),
                                        QStringLiteral("xhigh"), QStringLiteral("max")};

// Supported effort levels, lowest first. Empty = the model takes no effort setting.
QStringList effortLevels(const QString &engine, const QString &model);
// The level the CLI uses when none is given ("" when effort isn't supported).
QString defaultEffort(const QString &engine, const QString &model);
// Where the Command Code effort table comes from: "installed" (read from the installed CLI),
// "snapshot" (built-in copy, because the installed bundle no longer has the expected shape — the
// table may be stale) or "none" (Command Code isn't installed; the snapshot is used).
QString cmdTableSource();
// The model -> efforts table found in Command Code's minified bundle (cli.mjs); empty if its shape changed.
QHash<QString, QStringList> parseCmdModelTable(const QString &bundle);

// Map a requested level onto one the model supports: unchanged if supported, else the highest
// supported level below it (or the lowest supported). "" when the model takes no effort.
QString clampEffort(const QString &engine, const QString &model, const QString &effort);

// Claude Code's "auto" permission mode (a classifier approves safe actions) only works on some
// models. Learned from Claude Code itself (the `initialize` response lists supportsAutoMode per
// model); before any session has run: Haiku and models older than 4.6 don't, the rest do.
bool claudeSupportsAutoMode(const QString &model);
// From an initialize response's "models": [{value, resolvedModel, supportsAutoMode}, …]
void learnClaudeModels(const QVariantList &models);
// A permission mode carried over to an agent on `engine` / `model` (a worker inheriting its parent's):
// translated between Claude Code, Command Code, Cursor Agent and Codex (auto → accept-edits / auto-review / on-request), and auto → acceptEdits on
// models without auto mode. "" for an unknown mode.
QString translatePermissionMode(const QString &mode, const QString &fromEngine, const QString &engine, const QString &model);

// Best guess at a Claude model's context window until Claude Code reports the real one (the first
// `result` carries modelUsage.contextWindow): 1M for the Claude 5 family, aliases and "[1m]"
// models; 200k for Haiku and 4.5-and-older.
qint64 claudeContextWindowGuess(const QString &model);

} // namespace ModelCaps
