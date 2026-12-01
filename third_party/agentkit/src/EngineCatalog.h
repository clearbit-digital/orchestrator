#pragma once

// The agent CLIs this kit can drive, with the models and permission modes each offers. App-independent.

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariantList>

namespace EngineCatalog {

QStringList engines(); // pi, claude, codex, cursor, ollama, mlx (pi on a local Ollama / MLX-Serve model)
// The engines EngineSession::create can drive so far (pi, claude, ollama, mlx).
bool supported(const QString &engine);
QString label(const QString &engine);
// Whether the engine runs Claude Code (claude only): its flags, tools and SDK MCP servers apply.
bool isClaudeCode(const QString &engine);
// Whether the engine runs Pi (pi, and ollama / mlx: pi on a local server).
bool runsPi(const QString &engine);
// The CLI's file name on PATH: pi (also for ollama, mlx) | claude | codex | cursor-agent (or "agent").
QString programName(const QString &engine);
// The CLI to run: `override` if set, else found on PATH or in the usual per-user install places. "" if there is none.
// ollama: never a basebox shim (it would run Claude Code in another box, which can't reach Ollama here).
QString findProgram(const QString &engine, const QString &overridePath = {});
// Why findProgram found none, for the user.
QString notFoundText(const QString &engine);
QStringList models(const QString &engine); // first entry "" = the CLI's default (ollama: the first pulled model)
// The Ollama server, from OLLAMA_HOST like the ollama CLI (default http://127.0.0.1:11434).
QString ollamaUrl();
// The models pulled into the local Ollama (name:tag, sorted), read from its model store ($OLLAMA_MODELS or the usual places).
QStringList ollamaModels();
// The MLX-Serve server (Apple-silicon MLX models), from MLX_SERVE_URL (default http://127.0.0.1:11234).
QString mlxUrl();
// The chat models the running server offers, the loaded one first; empty when it isn't answering.
QStringList mlxModels();
// The context window MLX-Serve reports for `model` (0 = unknown).
int mlxContextWindow(const QString &model);
QStringList effortLevels(const QString &engine, const QString &model);
QString defaultEffort(const QString &engine, const QString &model);
QStringList permissionModes(const QString &engine);
QString defaultPermissionMode(const QString &engine);

// [{engine, label, available, models: [{id, tier, efforts, defaultEffort}], permissionModes, defaultPermissionMode}]
QVariantList describe();

} // namespace EngineCatalog
