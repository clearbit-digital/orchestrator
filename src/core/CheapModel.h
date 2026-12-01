#pragma once

#include <QObject>
#include <QString>

#include <functional>

// One-shot calls to a small, cheap model through an installed CLI, for the code index's file
// summaries and questions about files: no tools, no session, a short system prompt of our own.
//
//   Claude Code:  claude -p --model <m> --system-prompt <…> --tools "" --setting-sources "" --strict-mcp-config …
//                 (≈ 600 tokens of overhead per call; cost from total_cost_usd)
//   Command Code: cmd -p --no-session --model <m> --max-turns 1 --no-skills (its own system prompt; no cost reported)
//
// ORCH_CHEAP_MODEL_PROGRAM replaces the CLI (tests: a stub that prints the engine's JSON).
namespace CheapModel {

struct Result {
    bool ok = false;
    QString text;          // the model's reply
    QString error;
    bool limited = false;  // a usage limit stopped it (don't keep calling)
    qint64 inputTokens = 0;  // incl. cache reads / writes
    qint64 outputTokens = 0;
    double costUsd = 0;      // 0 when the engine doesn't report it
    qint64 ms = 0;
};

using Callback = std::function<void(const Result &)>;

// Engines that can run one-shot prompts here.
bool supported(const QString &engine);
QString defaultModel(const QString &engine);

// Run `prompt` (system text separately where the engine allows it). `context` owns the process: if it
// is destroyed first, the call is abandoned. `program` is the CLI's path. `box`: run it sealed in that basebox box
// (Claude Code only, Boxes::claudeOneShot); with basebox installed, a call without a box fails (nothing runs on the host).
void run(QObject *context, const QString &engine, const QString &program, const QString &model, const QString &system,
         const QString &prompt, int timeoutMs, Callback done, const QString &box = {});

inline void runInBox(const QString &box, QObject *context, const QString &engine, const QString &program, const QString &model,
                     const QString &system, const QString &prompt, int timeoutMs, Callback done)
{
    run(context, engine, program, model, system, prompt, timeoutMs, std::move(done), box);
}

// Parse a finished run's output (exposed for tests).
Result parse(const QString &engine, const QByteArray &out, const QByteArray &err, int exitCode);

} // namespace CheapModel
