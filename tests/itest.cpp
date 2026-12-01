// orch-itest — headless driver for the integration layer.
//
//   orch-itest cc       <dir>   Claude Code: permission prompt, mid-turn injection
//   orch-itest cmd      <dir>   Command Code: permission via mod, steer injection, resume
//   orch-itest orch     <dir> [claude|cmd]   orchestrator spawning a worker, two-way dialogue
//   orch-itest cursor   <dir>   Cursor Agent: edit + shell, message queued mid-run, resume, transcript reload
//   orch-itest cursorworker <dir>   Claude orchestrator spawning a Cursor Agent worker (report forwarded)
//   orch-itest cursororch <dir>     Cursor orchestrator calls list_agents through orch-bridge (allowlist)
//   orch-itest clear    <dir> [claude|cmd|cursor]   /clear goes idle and really forgets the conversation
//   orch-itest bypassnoask <dir>   launched in bypass: writes to .git / .claude raise no permission prompt
//   orch-itest scan              list grab-able sessions
//
// Prints a live log of transcript / comms / status changes. Permissions are auto-approved.
#include "AppController.h"
#include "Approvals.h"
#include "PowerManager.h"
#include "OrchestrationHub.h"
#include "AgentUtil.h"
#include "CursorMcp.h"
#include "ModelCaps.h"
#include "Handover.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QProcess>
#include <QGuiApplication>
#include <QImage>
#include <QColor>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QSettings>
#include <QTimer>
#include <cstdio>
#include <optional>

// Tests must only use cheap / free models.
#define CHEAP_CMD_MODEL "stealth/space-bunny-alpha"
#define CHEAP_CURSOR_MODEL "gemini-3.7-flash-low"

static QElapsedTimer g_clock;
static bool g_autoAllow = true; // answer permission prompts automatically

static void logLine(const QString &who, const QString &what)
{
    std::printf("[%6.1f] %-12s %s\n", g_clock.elapsed() / 1000.0, qPrintable(who), qPrintable(what));
    std::fflush(stdout);
}

// Run an async call and spin the event loop until its callback has fired.
template<typename T, typename Start>
static T await(Start start, int timeoutMs = 120000)
{
    std::optional<T> result;
    start([&result](const T &r) { result = r; });
    QElapsedTimer t;
    t.start();
    while (!result && t.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 50);
    return result.value_or(T());
}

static QString oneLine(QString s, int max = 160)
{
    s = s.simplified();
    return s.size() > max ? s.left(max) + QStringLiteral("…") : s;
}

static void watch(AppController *app, Agent *a)
{
    auto *t = a->transcript();
    QObject::connect(t, &QAbstractItemModel::rowsInserted, a, [a, t](const QModelIndex &, int first, int last) {
        for (int r = first; r <= last; ++r) {
            const QVariantMap m = t->get(r);
            const QString kind = m.value(QStringLiteral("kind")).toString();
            QString desc;
            if (kind == QLatin1String("tool") || kind == QLatin1String("permission"))
                desc = QStringLiteral("%1 %2").arg(m.value(QStringLiteral("toolName")).toString(), m.value(QStringLiteral("toolSummary")).toString());
            else if (kind == QLatin1String("bus"))
                desc = QStringLiteral("%1 → %2 [%3] %4").arg(m.value(QStringLiteral("fromName")).toString(), m.value(QStringLiteral("toName")).toString(),
                                                              m.value(QStringLiteral("meta")).toMap().value(QStringLiteral("msgKind")).toString(),
                                                              m.value(QStringLiteral("text")).toString());
            else if (kind == QLatin1String("result"))
                desc = QStringLiteral("%1 ms").arg(m.value(QStringLiteral("meta")).toMap().value(QStringLiteral("durationMs")).toLongLong());
            else
                desc = m.value(QStringLiteral("text")).toString();
            if (kind != QLatin1String("assistant") && kind != QLatin1String("thinking"))
                logLine(a->name(), QStringLiteral("+%1 %2").arg(kind, oneLine(desc)));
        }
    });
    QObject::connect(t, &QAbstractItemModel::dataChanged, a, [a, t](const QModelIndex &tl, const QModelIndex &) {
        const QVariantMap m = t->get(tl.row());
        const QString kind = m.value(QStringLiteral("kind")).toString();
        if ((kind == QLatin1String("assistant") || kind == QLatin1String("thinking")) && !m.value(QStringLiteral("streaming")).toBool()) {
            static QHash<QString, QString> seen;
            const QString key = a->id() + m.value(QStringLiteral("itemId")).toString();
            const QString text = m.value(QStringLiteral("text")).toString();
            if (seen.value(key) != text) {
                seen[key] = text;
                logLine(a->name(), QStringLiteral("=%1 %2").arg(kind, oneLine(text, 240)));
            }
        } else if (kind == QLatin1String("tool")) {
            const QString st = m.value(QStringLiteral("toolStatus")).toString();
            if (st != QLatin1String("running"))
                logLine(a->name(), QStringLiteral("  tool %1 %2 → %3").arg(m.value(QStringLiteral("toolName")).toString(), st,
                                                                         oneLine(m.value(QStringLiteral("toolOutput")).toString(), 100)));
        }
    });
    QObject::connect(a, &Agent::statusChanged, a, [a] { logLine(a->name(), QStringLiteral("status %1 · %2").arg(a->status(), a->statusText())); });
    QObject::connect(a, &Agent::permissionRequested, a, [a](const QString &rid) {
        if (!g_autoAllow)
            return;
        QTimer::singleShot(800, a, [a, rid] {
            logLine(a->name(), QStringLiteral("auto-allow permission %1").arg(rid));
            a->respondPermission(rid, QStringLiteral("allow"));
        });
    });
    QObject::connect(a, &Agent::turnFinished, a, [a](const QString &txt) { logLine(a->name(), QStringLiteral("TURN FINISHED: %1").arg(oneLine(txt, 200))); });
    Q_UNUSED(app)
}

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication qapp(argc, argv);
    const QStringList args = qapp.arguments();
    const QString scenario = args.value(1);
    const QString dir = QDir(args.value(2, QDir::currentPath())).absolutePath();
    QDir().mkpath(dir);
    // INI under `dir`: on macOS the native format is the developer's real CFPreferences, which setPath() can't move.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir + QStringLiteral("/.settings"));
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, dir + QStringLiteral("/.settings"));
    g_clock.start();

    if (scenario == QLatin1String("handover-b") || scenario == QLatin1String("handover-relay")) {
        // Before the app exists, as main() does: take over what `handover-a` (or a relay) is running.
        Handover::setIncoming(Handover::takeOver());
        const Handover::Incoming *in = Handover::incoming();
        logLine(QStringLiteral("app"), QStringLiteral("takeover: %1, %2 fds, %3 agents")
                                           .arg(in && in->live ? QStringLiteral("live") : in && in->resumeAll ? QStringLiteral("resume all") : QStringLiteral("none"))
                                           .arg(in ? in->fds.size() : 0)
                                           .arg(in ? in->state.value(QStringLiteral("agents")).toArray().size() : 0));
    }
    AppController *app = AppController::instance();
    app->setSetting(QStringLiteral("cmdUsage/autoRefresh"), false); // no background `cmd` sessions in tests
    app->setSetting(QStringLiteral("cursorUsage/autoRefresh"), false);
    logLine(QStringLiteral("app"), QStringLiteral("hub socket %1, mod %2").arg(app->hubSocket(), app->hub()->modPath()));
    QObject::connect(app->agents(), &QAbstractItemModel::rowsInserted, app, [app] {
        static QSet<QString> watched;
        for (Agent *a : app->agents()->agents())
            if (!watched.contains(a->id())) {
                watched.insert(a->id());
                logLine(QStringLiteral("app"), QStringLiteral("agent %1 (%2, %3, %4)").arg(a->name(), a->engine(), a->role(), a->cwd()));
                watch(app, a);
            }
    });
    QObject::connect(app->agents(), &QAbstractItemModel::modelReset, app, [app] {
        static QSet<QString> watched;
        for (Agent *a : app->agents()->agents())
            if (!watched.contains(a->id())) {
                watched.insert(a->id());
                logLine(QStringLiteral("app"), QStringLiteral("agent %1 (%2, %3)").arg(a->name(), a->engine(), a->role()));
                watch(app, a);
            }
    });
    QObject::connect(app->comms(), &CommsModel::messageAdded, app, [app](const QString &id) {
        CommsMessage *m = app->comms()->find(id);
        logLine(QStringLiteral("comms"), QStringLiteral("%1 → %2 [%3] %4").arg(m->fromName, m->toName, m->kind, oneLine(m->text)));
    });
    QObject::connect(app, &AppController::notify, app, [](const QString &title, const QString &body, const QString &, const QString &level) {
        logLine(QStringLiteral("notify"), QStringLiteral("%1: %2 — %3").arg(level, title, oneLine(body, 100)));
    });

    int timeoutSec = 240;
    if (scenario == QLatin1String("cc")) {
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("default")},
                                     {QStringLiteral("prompt"), QStringLiteral("Use Bash to run `sleep 5; echo first > a.txt`, then in a separate Bash call run `cat a.txt`. Then reply in one short sentence.")}});
        QTimer::singleShot(9000, a, [a] {
            logLine(QStringLiteral("test"), QStringLiteral(">>> sending mid-turn message"));
            a->send(QStringLiteral("Also: end your reply with the word KIWI."));
        });
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, a] {
            QTimer::singleShot(1500, &qapp, [&qapp, a] {
                logLine(QStringLiteral("test"), QStringLiteral("session %1, cost $%2").arg(a->sessionId()).arg(a->costUsd()));
                qapp.quit();
            });
        });
    } else if (scenario == QLatin1String("cmd")) {
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("cmd")}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), QStringLiteral(CHEAP_CMD_MODEL)},
                                     {QStringLiteral("permissionMode"), QStringLiteral("ask")},
                                     {QStringLiteral("prompt"), QStringLiteral("Run the shell command `echo first > b.txt`, then run `cat b.txt` as a separate command, then reply in one short sentence.")}});
        QObject::connect(a, &Agent::permissionRequested, a, [a] {
            static bool sent = false;
            if (sent)
                return;
            sent = true;
            logLine(QStringLiteral("test"), QStringLiteral(">>> sending mid-run message"));
            a->send(QStringLiteral("Also: end your reply with the word MANGO."));
        });
        static int turns = 0;
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, a] {
            if (++turns == 1) {
                QTimer::singleShot(1000, a, [a] { a->send(QStringLiteral("What word did I ask you to end with? One word.")); });
                return;
            }
            QTimer::singleShot(1000, &qapp, [&qapp, a] {
                logLine(QStringLiteral("test"), QStringLiteral("session %1").arg(a->sessionId()));
                qapp.quit();
            });
        });
    } else if (scenario == QLatin1String("cursor")) {
        timeoutSec = 300;
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("cursor")}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), QStringLiteral(CHEAP_CURSOR_MODEL)},
                                     {QStringLiteral("permissionMode"), QStringLiteral("allowlist")},
                                     {QStringLiteral("prompt"), QStringLiteral("Create the file a.txt containing the line hello (use your file edit tool), then run the shell "
                                                                               "command `ls`, then reply in one short sentence.")}});
        logLine(QStringLiteral("test"), QStringLiteral("engine %1 (%2), mode %3, efforts [%4]").arg(a->engine(), a->engineLabel(), a->permissionMode(), a->effortLevels().join(QLatin1Char(','))));
        // Cursor can't take messages mid-run: this one must wait and start the next run.
        QObject::connect(a, &Agent::statusChanged, a, [a] {
            static bool sent = false;
            if (sent || !a->statusText().startsWith(QLatin1String("Edit")))
                return;
            sent = true;
            logLine(QStringLiteral("test"), QStringLiteral(">>> sending mid-run message"));
            a->send(QStringLiteral("Also: end your next reply with the word MANGO."));
            logLine(QStringLiteral("test"), QStringLiteral("queued: %1").arg(a->queuedCount()));
        });
        static int turns = 0;
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, a, dir] {
            ++turns;
            if (turns == 2) {
                QTimer::singleShot(500, a, [a] { a->send(QStringLiteral("What word did I ask you to end with? One word.")); });
                return;
            }
            if (turns < 3)
                return;
            QTimer::singleShot(500, &qapp, [&qapp, a, dir] {
                QFile f(dir + QStringLiteral("/a.txt"));
                logLine(QStringLiteral("test"), QStringLiteral("session %1 · a.txt: %2 · usage in %3 out %4 · turns %5")
                                                    .arg(a->sessionId(), f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QStringLiteral("(missing)"))
                                                    .arg(a->inputTokens()).arg(a->outputTokens()).arg(a->turnCount()));
                const QString path = AgentUtil::findCursorTranscript(a->sessionId());
                QHash<QString, int> kinds;
                QStringList users;
                for (const auto &it : AgentUtil::loadCursorTranscript(path, dir)) {
                    ++kinds[it.kind];
                    if (it.kind == QLatin1String("user"))
                        users << oneLine(it.text, 60);
                }
                QStringList parts;
                for (auto it = kinds.begin(); it != kinds.end(); ++it)
                    parts << QStringLiteral("%1=%2").arg(it.key()).arg(it.value());
                logLine(QStringLiteral("test"), QStringLiteral("reloaded %1: %2 · user: %3").arg(path, parts.join(QLatin1Char(' ')), users.join(QStringLiteral(" | "))));
                qapp.quit();
            });
        });
    } else if (scenario == QLatin1String("clear")) {
        const QString engine = args.value(3, QStringLiteral("claude"));
        const QString model = engine == QLatin1String("cmd") ? QStringLiteral(CHEAP_CMD_MODEL)
                              : engine == QLatin1String("cursor") ? QStringLiteral(CHEAP_CURSOR_MODEL) : QStringLiteral("haiku");
        Agent *a = app->createAgent({{QStringLiteral("engine"), engine}, {QStringLiteral("cwd"), dir}, {QStringLiteral("model"), model},
                                     {QStringLiteral("prompt"), QStringLiteral("Reply with just the word PAPAYA and nothing else.")}});
        static int turns = 0;
        static QString firstSession;
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, a](const QString &txt) {
            if (++turns == 1) {
                firstSession = a->sessionId();
                QTimer::singleShot(500, a, [a] {
                    logLine(QStringLiteral("test"), QStringLiteral(">>> /clear"));
                    a->send(QStringLiteral("/clear"));
                    // Must settle without another message (it used to stay "Thinking…" on Claude Code).
                    QTimer::singleShot(10000, a, [a] {
                        logLine(QStringLiteral("test"), QStringLiteral("after /clear: status %1 (%2) — %3").arg(a->status(), a->statusText(),
                                                            a->status() == QLatin1String("idle") ? QStringLiteral("ok") : QStringLiteral("FAIL")));
                        a->send(QStringLiteral("What was the last word you said in this conversation? Answer with that word, or NONE if you haven't said anything yet."));
                    });
                });
                return;
            }
            QTimer::singleShot(500, &qapp, [&qapp, a, txt] {
                const bool forgot = !txt.contains(QLatin1String("PAPAYA"), Qt::CaseInsensitive);
                logLine(QStringLiteral("test"), QStringLiteral("answer \"%1\" · session %2 → %3 · RESULT: %4")
                                                    .arg(oneLine(txt, 80), firstSession, a->sessionId(), forgot && a->sessionId() != firstSession ? QStringLiteral("PASS") : QStringLiteral("FAIL")));
                qapp.quit();
            });
        });
    } else if (scenario == QLatin1String("cursorworker")) {
        timeoutSec = 420;
        Agent *o = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("role"), QStringLiteral("orchestrator")},
                                     {QStringLiteral("cwd"), dir}, {QStringLiteral("confirmSpawns"), false},
                                     {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("acceptEdits")},
                                     {QStringLiteral("prompt"), QStringLiteral(
                                          "Test of a Cursor Agent worker. Spawn exactly one worker with engine \"cursor\" named \"scribe\" (model \"%1\") whose "
                                          "task is: 'Create the file poem.txt with a two-line poem about the Danube.' Then wait for scribe's final report, read "
                                          "poem.txt and tell me the poem in one line.").arg(QStringLiteral(CHEAP_CURSOR_MODEL))}});
        QObject::connect(o, &Agent::turnFinished, &qapp, [&qapp, app, o, dir] {
            if (!QFileInfo::exists(dir + QStringLiteral("/poem.txt")))
                return;
            QTimer::singleShot(2000, &qapp, [&qapp, app, o] {
                for (Agent *a : app->agents()->agents())
                    logLine(QStringLiteral("test"), QStringLiteral("%1: %2 %3 %4 mode %5").arg(a->name(), a->engine(), a->role(), a->model(), a->permissionMode()));
                logLine(QStringLiteral("test"), QStringLiteral("orchestrator cost $%1").arg(o->costUsd()));
                for (Agent *a : app->agents()->agents())
                    a->stop();
                QTimer::singleShot(1500, &qapp, &QCoreApplication::quit);
            });
        });
    } else if (scenario == QLatin1String("cursororch")) {
        timeoutSec = 240;
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("cursor")}, {QStringLiteral("role"), QStringLiteral("orchestrator")},
                                     {QStringLiteral("cwd"), dir}, {QStringLiteral("name"), QStringLiteral("lead")},
                                     {QStringLiteral("model"), QStringLiteral("gpt-5.4-nano-none")},
                                     {QStringLiteral("permissionMode"), QStringLiteral("allowlist")},
                                     {QStringLiteral("confirmSpawns"), false},
                                     {QStringLiteral("prompt"), QStringLiteral(
                                          "Call the list_agents tool once. It is an MCP tool on the server named orchestrator. "
                                          "Do not use the shell. Do not edit files. Do not spawn anyone. "
                                          "After it returns, reply with exactly the tool result and nothing else.")}});
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, app, a, dir] {
            const QString token = app->hub()->tokenFor(a->id());
            const QString root = CursorMcp::projectRoot(dir);
            QFile mcp(root + QStringLiteral("/.cursor/mcp.json"));
            const QByteArray mcpBytes = mcp.open(QIODevice::ReadOnly) ? mcp.readAll() : QByteArray();
            bool toolOk = false;
            QString toolNote;
            auto *t = a->transcript();
            for (int i = 0; i < t->rowCount(); ++i) {
                const QVariantMap m = t->get(i);
                if (m.value(QStringLiteral("kind")).toString() != QLatin1String("tool"))
                    continue;
                const QString name = m.value(QStringLiteral("toolName")).toString();
                if (!name.contains(QLatin1String("list_agents")))
                    continue;
                const QString out = m.value(QStringLiteral("toolOutput")).toString();
                const QString st = m.value(QStringLiteral("toolStatus")).toString();
                toolNote = name + QLatin1Char(' ') + st + QLatin1Char(' ') + oneLine(out, 80);
                toolOk = st == QLatin1String("done") && (out.contains(QStringLiteral("you")) || out.contains(QLatin1String("human")));
            }
            const bool secretOk = !token.isEmpty() && !mcpBytes.contains(token.toUtf8()) && mcpBytes.contains("${env:ORCH_TOKEN}");
            const QString id = CursorMcp::approvalId(root, app->bridgePath(), app->hub()->socketPath(), a->id(), token);
            bool approved = false;
            const QDir projects(CursorMcp::cursorDataDir() + QStringLiteral("/projects"));
            for (const QString &name : projects.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                QFile af(projects.filePath(name + QStringLiteral("/mcp-approvals.json")));
                if (af.open(QIODevice::ReadOnly) && af.readAll().contains(id.toUtf8()))
                    approved = true;
            }
            const bool pass = toolOk && secretOk && approved;
            logLine(QStringLiteral("test"), QStringLiteral("tool %1 · secret %2 · approved %3 · RESULT: %4")
                                                .arg(toolOk ? QStringLiteral("ok") : (toolNote.isEmpty() ? QStringLiteral("missing") : toolNote),
                                                     secretOk ? QStringLiteral("ok") : QStringLiteral("FAIL"),
                                                     approved ? id : QStringLiteral("missing"),
                                                     pass ? QStringLiteral("PASS") : QStringLiteral("FAIL")));
            qapp.exit(pass ? 0 : 1);
        });
    } else if (scenario == QLatin1String("orch")) {
        const QString orchEngine = args.value(3, QStringLiteral("claude"));
        const QString workerEngine = args.value(4, QStringLiteral("cmd"));
        timeoutSec = 420;
        Agent *o = app->createAgent({{QStringLiteral("engine"), orchEngine}, {QStringLiteral("role"), QStringLiteral("orchestrator")},
                                     {QStringLiteral("cwd"), dir}, {QStringLiteral("confirmSpawns"), false},
                                     {QStringLiteral("model"), orchEngine == QLatin1String("claude") ? QStringLiteral("haiku") : QStringLiteral(CHEAP_CMD_MODEL)},
                                     {QStringLiteral("permissionMode"), orchEngine == QLatin1String("claude") ? QStringLiteral("acceptEdits") : QStringLiteral("accept-edits")},
                                     {QStringLiteral("prompt"), QStringLiteral(
                                          "Test of the team tools. Spawn exactly one worker with engine \"%1\" named \"scribe\" (permission_mode %2, model \"%3\") "
                                          "whose task is: 'Create the file poem.txt with a two-line poem about rivers. Before writing it, use the ask tool "
                                          "to ask the orchestrator which river to write about, and use the answer.' When scribe asks you, reply \"the Danube\". "
                                          "Then %4 and tell me the poem in one line.")
                                                                         .arg(workerEngine, workerEngine == QLatin1String("cmd") ? QStringLiteral("yolo") : QStringLiteral("acceptEdits"),
                                                                              workerEngine == QLatin1String("cmd") ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku"),
                                                                              args.value(5) == QLatin1String("nowait")
                                                                                  ? QStringLiteral("do NOT call wait_for_agents: end your turn right after spawning (and again after replying) — you will be woken automatically when scribe asks or reports. Once you have scribe's final report, read poem.txt")
                                                                                  : QStringLiteral("wait for scribe's final report"))}});
        QObject::connect(o, &Agent::turnFinished, &qapp, [&qapp, app, o](const QString &txt) {
            if (!txt.contains(QLatin1String("Danube"), Qt::CaseInsensitive))
                return; // woken by intermediate events
            QTimer::singleShot(2000, &qapp, [&qapp, app, o] {
                logLine(QStringLiteral("test"), QStringLiteral("orchestrator cost $%1").arg(o->costUsd()));
                for (Agent *a : app->agents()->agents())
                    a->stop();
                QTimer::singleShot(1500, &qapp, &QCoreApplication::quit);
            });
        });
    } else if (scenario == QLatin1String("bypassnoask")) {
        // orch-itest bypassnoask <dir>: an agent launched in bypass writes into protected paths (.git, .claude), which
        // Claude Code can still ask about in bypass. It must finish without a single permission card.
        timeoutSec = 120;
        Agent *c = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("name"), QStringLiteral("cc-bypass")}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("bypassPermissions")},
                                     {QStringLiteral("prompt"), QStringLiteral("Use your tools to create these files with the content `x`: .git/itest.txt, .claude/itest.txt, "
                                                                               ".claude/settings.local.json, .gitconfig-itest in the current directory. Then reply with just: done")}});
        watch(app, c);
        {   // app-level approval cards (expert updates, screen capture, …) follow the mode too
            bool allowed = false, answered = false;
            const QString id = app->approvals()->request(c, QStringLiteral("expert.update"), QStringLiteral("t"), QStringLiteral("s"), {},
                                                         [&](bool ok, const QString &) { answered = true; allowed = ok; });
            logLine(QStringLiteral("test"), QStringLiteral("app approval in bypass: answered %1 allowed %2 card '%3' → %4")
                                                .arg(answered).arg(allowed).arg(id).arg(answered && allowed && id.isEmpty() ? "ok" : "WRONG"));
            c->setPermissionMode(QStringLiteral("default"));
            answered = false;
            const QString id2 = app->approvals()->request(c, QStringLiteral("expert.update"), QStringLiteral("t"), QStringLiteral("s"), {},
                                                          [&](bool ok, const QString &) { answered = true; allowed = ok; });
            logLine(QStringLiteral("test"), QStringLiteral("app approval in default: card %1 answered %2 → %3").arg(!id2.isEmpty()).arg(answered).arg(!id2.isEmpty() && !answered ? "ok" : "WRONG"));
            c->setPermissionMode(QStringLiteral("bypassPermissions"));
            logLine(QStringLiteral("test"), QStringLiteral("switch to bypass resolves the waiting card: answered %1 allowed %2 pending %3 → %4")
                                                .arg(answered).arg(allowed).arg(app->approvals()->pendingCount()).arg(answered && allowed && app->approvals()->pendingCount() == 0 ? "ok" : "WRONG"));
        }
        static int prompts = 0;
        QObject::connect(c, &Agent::permissionRequested, &qapp, [](const QString &id) {
            ++prompts;
            logLine(QStringLiteral("test"), QStringLiteral("PERMISSION PROMPT %1").arg(id));
        });
        QObject::connect(c, &Agent::turnFinished, &qapp, [&qapp, dir](const QString &) {
            logLine(QStringLiteral("test"), QStringLiteral("files: .git/itest.txt=%1 .claude/itest.txt=%2 settings.local.json=%3; prompts %4")
                                                .arg(QFileInfo::exists(dir + QStringLiteral("/.git/itest.txt"))).arg(QFileInfo::exists(dir + QStringLiteral("/.claude/itest.txt")))
                                                .arg(QFileInfo::exists(dir + QStringLiteral("/.claude/settings.local.json"))).arg(prompts));
            logLine(QStringLiteral("test"), prompts == 0 ? QStringLiteral("RESULT: PASS (no permission prompt in bypass)") : QStringLiteral("RESULT: FAIL (prompted in bypass)"));
            QTimer::singleShot(1000, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("quitmid")) {
        // orch-itest quitmid <dir>: a CC and a CMD agent start a slow task; the app quits mid-task.
        // Then run `resumeall` in the same dir.
        timeoutSec = 120;
        const QString task = QStringLiteral("Run this exact shell command: sleep 20 && echo ok > done-%1.txt  (it takes about 20 seconds; wait for it). "
                                            "Then reply with just: all done");
        Agent *c = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("name"), QStringLiteral("cc-slow")}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("bypassPermissions")},
                                     {QStringLiteral("prompt"), task.arg(QStringLiteral("cc"))}});
        Agent *m = app->createAgent({{QStringLiteral("engine"), QStringLiteral("cmd")}, {QStringLiteral("name"), QStringLiteral("cmd-slow")}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), QStringLiteral(CHEAP_CMD_MODEL)}, {QStringLiteral("permissionMode"), QStringLiteral("yolo")},
                                     {QStringLiteral("prompt"), task.arg(QStringLiteral("cmd"))}});
        auto *poll = new QTimer(&qapp);
        QObject::connect(poll, &QTimer::timeout, &qapp, [&qapp, c, m, poll] {
            auto running = [](Agent *a) {
                for (const auto &it : a->transcript()->items())
                    if (it.kind == QLatin1String("tool") && it.toolStatus == QLatin1String("running"))
                        return true;
                return false;
            };
            if (!running(c) || !running(m))
                return;
            poll->stop();
            logLine(QStringLiteral("test"), QStringLiteral("both mid-task: cc %1 (%2), cmd %3 (%4) — quitting").arg(c->sessionId(), c->status(), m->sessionId(), m->status()));
            QTimer::singleShot(1500, &qapp, &QCoreApplication::quit);
        });
        poll->start(500);
    } else if (scenario == QLatin1String("resumeall")) {
        // orch-itest resumeall <dir> [each|send]: every agent's own Resume button / a message to it, instead of "Resume all".
        timeoutSec = 180;
        const QString how = args.value(3);
        QTimer::singleShot(500, &qapp, [&qapp, app, dir, how] {
            logLine(QStringLiteral("test"), QStringLiteral("lastSession %1").arg(QString::fromUtf8(QJsonDocument::fromVariant(app->lastSession()).toJson(QJsonDocument::Compact))));
            static QHash<QString, QString> sessionsBefore;
            static int finished = 0;
            static qint64 resumedAtMs = 0;
            for (Agent *a : app->agents()->agents()) {
                sessionsBefore.insert(a->id(), a->sessionId());
                logLine(QStringLiteral("test"), QStringLiteral("%1: %2, session %3, %4 transcript items").arg(a->name(), a->status(), a->sessionId()).arg(a->transcript()->count()));
                watch(app, a);
                QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, app, a, dir](const QString &) {
                    logLine(QStringLiteral("test"), QStringLiteral("%1 finished: same session %2 (%3); done file: %4")
                                                        .arg(a->name()).arg(sessionsBefore.value(a->id()) == a->sessionId()).arg(a->sessionId())
                                                        .arg(QFileInfo::exists(dir + (a->engine() == QLatin1String("cmd") ? QStringLiteral("/done-cmd.txt") : QStringLiteral("/done-cc.txt")))));
                    if (a->engine() == QLatin1String("claude")) {
                        // Prompt-cache check: the first model call after the resume.
                        QFile f(AgentUtil::findClaudeTranscript(a->sessionId()));
                        if (f.open(QIODevice::ReadOnly)) {
                            while (!f.atEnd()) {
                                const QJsonObject o = QJsonDocument::fromJson(f.readLine()).object();
                                const QJsonObject u = o.value(QStringLiteral("message")).toObject().value(QStringLiteral("usage")).toObject();
                                if (o.value(QStringLiteral("type")).toString() != QLatin1String("assistant") || u.isEmpty())
                                    continue;
                                if (QDateTime::fromString(o.value(QStringLiteral("timestamp")).toString(), Qt::ISODate).toMSecsSinceEpoch() < resumedAtMs)
                                    continue;
                                logLine(QStringLiteral("test"), QStringLiteral("cc first call after resume: cache read %1, cache write %2, uncached input %3")
                                                                    .arg(u.value(QStringLiteral("cache_read_input_tokens")).toInt())
                                                                    .arg(u.value(QStringLiteral("cache_creation_input_tokens")).toInt())
                                                                    .arg(u.value(QStringLiteral("input_tokens")).toInt()));
                                break;
                            }
                        }
                    }
                    if (++finished >= 2)
                        QTimer::singleShot(1000, &qapp, &QCoreApplication::quit);
                });
            }
            resumedAtMs = QDateTime::currentMSecsSinceEpoch();
            if (how == QLatin1String("each") || how == QLatin1String("send")) {
                for (Agent *a : app->agents()->agents()) {
                    if (how == QLatin1String("each"))
                        a->resume();
                    else
                        a->send(QStringLiteral("Carry on with the task."));
                }
            } else {
                app->resumeAll();
            }
            logLine(QStringLiteral("test"), QStringLiteral("after resume: lastSession %1").arg(QString::fromUtf8(QJsonDocument::fromVariant(app->lastSession()).toJson(QJsonDocument::Compact))));
        });
    } else if (scenario == QLatin1String("restore")) {
        // Run after `cc` in the same dir: the agent comes back stopped with history, then resumes.
        QTimer::singleShot(300, &qapp, [&qapp, app] {
            const auto agents = app->agents()->agents();
            logLine(QStringLiteral("test"), QStringLiteral("restored %1 agent(s)").arg(agents.size()));
            if (agents.isEmpty()) {
                qapp.exit(1);
                return;
            }
            Agent *a = agents.first();
            logLine(QStringLiteral("test"), QStringLiteral("%1: status %2, %3 transcript items, session %4")
                                                .arg(a->name(), a->status()).arg(a->transcript()->count()).arg(a->sessionId()));
            watch(app, a);
            a->send(QStringLiteral("What text did the file a.txt contain? Answer with just the word."));
            QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp] { QTimer::singleShot(500, &qapp, &QCoreApplication::quit); });
        });
    } else if (scenario == QLatin1String("grab")) {
        const QString mode = args.value(3, QStringLiteral("takeover"));
        QObject::connect(app->scanner(), &SessionScanner::error, &qapp, [](const QString &e) { logLine(QStringLiteral("grab"), QStringLiteral("ERROR %1").arg(e)); });
        QObject::connect(app->scanner(), &SessionScanner::changed, &qapp, [&qapp, app, dir, mode] {
            static bool done = false;
            if (done)
                return;
            for (const QVariant &v : app->scanner()->liveSessions()) {
                const QVariantMap m = v.toMap();
                if (m.value(QStringLiteral("cwd")).toString() != dir)
                    continue;
                done = true;
                logLine(QStringLiteral("grab"), QStringLiteral("found %1 pid %2 status %3 tty %4 title %5").arg(m.value(QStringLiteral("engine")).toString())
                                                    .arg(m.value(QStringLiteral("pid")).toInt()).arg(m.value(QStringLiteral("status")).toString(),
                                                         m.value(QStringLiteral("tty")).toString(), m.value(QStringLiteral("title")).toString()));
                auto *a = qobject_cast<Agent *>(app->scanner()->grab(m, mode));
                if (!a) {
                    qapp.exit(1);
                    return;
                }
                QObject::connect(app->scanner(), &SessionScanner::grabbed, a, [a](QObject *) {
                    logLine(QStringLiteral("grab"), QStringLiteral("grabbed; %1 history items").arg(a->transcript()->count()));
                    a->send(QStringLiteral("What exact word did you reply with earlier? One word."));
                });
                if (mode == QLatin1String("fork"))
                    a->send(QStringLiteral("What exact word did you reply with earlier? One word."));
                QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp] { QTimer::singleShot(500, &qapp, &QCoreApplication::quit); });
                return;
            }
            logLine(QStringLiteral("grab"), QStringLiteral("no live session in %1").arg(dir));
            qapp.exit(1);
        });
        app->scanner()->refresh();
        timeoutSec = 90;
    } else if (scenario == QLatin1String("native")) {
        // Titles, slash commands, context window, usage, /compact.  orch-itest native <dir> claude|cmd
        const QString engine = args.value(3, QStringLiteral("claude"));
        Agent *a = app->createAgent({{QStringLiteral("engine"), engine}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), engine == QLatin1String("cmd") ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku")},
                                     {QStringLiteral("permissionMode"), engine == QLatin1String("cmd") ? QStringLiteral("yolo") : QStringLiteral("acceptEdits")},
                                     {QStringLiteral("prompt"), QStringLiteral("Write a haiku about lighthouses into lighthouse.txt, then reply with just: saved")}});
        QObject::connect(a, &Agent::titleChanged, a, [a] { logLine(QStringLiteral("test"), QStringLiteral("TITLE: %1").arg(a->title())); });
        QObject::connect(a, &Agent::slashCommandsChanged, a, [a] { logLine(QStringLiteral("test"), QStringLiteral("%1 slash commands").arg(a->slashCommands().size())); });
        QObject::connect(app, &AppController::claudeUsageChanged, app, [app] {
            logLine(QStringLiteral("test"), QStringLiteral("usage %1").arg(QString::fromUtf8(QJsonDocument::fromVariant(app->claudeUsage()).toJson(QJsonDocument::Compact))));
        });
        static int turns = 0;
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, a] {
            logLine(QStringLiteral("test"), QStringLiteral("context %1 / %2").arg(a->contextTokens()).arg(a->contextWindow()));
            if (++turns == 1) {
                logLine(QStringLiteral("test"), QStringLiteral(">>> compact"));
                a->compact();
                QObject::connect(a->transcript(), &QAbstractItemModel::rowsInserted, a, [a] {
                    const QVariantMap m = a->transcript()->get(a->transcript()->count() - 1);
                    if (m.value(QStringLiteral("text")).toString() == QLatin1String("Context compacted"))
                        emit a->turnFinished(QStringLiteral("(compacted)"));
                });
                return;
            }
            QTimer::singleShot(9000, &qapp, [&qapp, a] {
                for (int i = 0; i < a->transcript()->count(); ++i) {
                    const QVariantMap m = a->transcript()->get(i);
                    logLine(QStringLiteral("dump"), QStringLiteral("%1 %2").arg(m.value(QStringLiteral("kind")).toString(), oneLine(m.value(QStringLiteral("text")).toString() + m.value(QStringLiteral("toolSummary")).toString(), 80)));
                }
                qapp.quit();
            }); // let the title arrive
        });
    } else if (scenario == QLatin1String("askuser")) {
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("default")},
                                     {QStringLiteral("prompt"), QStringLiteral("Use the AskUserQuestion tool to ask me which colour I prefer (options: Red, Blue). Then reply with only the colour I picked.")}});
        QObject::disconnect(a, &Agent::permissionRequested, nullptr, nullptr);
        QObject::connect(a, &Agent::permissionRequested, a, [a](const QString &rid) {
            for (int i = 0; i < a->transcript()->count(); ++i) {
                const QVariantMap m = a->transcript()->get(i);
                if (m.value(QStringLiteral("requestId")).toString() != rid)
                    continue;
                if (m.value(QStringLiteral("toolName")).toString() != QLatin1String("AskUserQuestion")) {
                    a->respondPermission(rid, QStringLiteral("allow"));
                    return;
                }
                const QVariantList qs = m.value(QStringLiteral("toolDetail")).toMap().value(QStringLiteral("questions")).toList();
                QVariantMap answers;
                for (const QVariant &q : qs)
                    answers.insert(q.toMap().value(QStringLiteral("question")).toString(), QStringLiteral("Blue"));
                logLine(QStringLiteral("test"), QStringLiteral("answering %1 question(s) with Blue").arg(qs.size()));
                a->answerToolQuestion(rid, answers);
            }
        });
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp] { QTimer::singleShot(500, &qapp, &QCoreApplication::quit); });
    } else if (scenario == QLatin1String("btw")) {
        // orch-itest btw <dir> claude|cmd — side question must not touch the main transcript
        const QString engine = args.value(3, QStringLiteral("claude"));
        Agent *a = app->createAgent({{QStringLiteral("engine"), engine}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), engine == QLatin1String("cmd") ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku")},
                                     {QStringLiteral("prompt"), QStringLiteral("Remember the code word ZEBRA. Reply with just: ok")}});
        static int before = 0;
        QObject::connect(a, &Agent::turnFinished, a, [a] {
            before = a->transcript()->count();
            logLine(QStringLiteral("test"), QStringLiteral(">>> btw (transcript has %1 items)").arg(before));
            a->btw(QStringLiteral("What was the code word I told you?"));
        });
        QObject::connect(a, &Agent::btwChanged, &qapp, [&qapp, a] {
            const QVariantMap b = a->btwHistory().last().toMap();
            logLine(QStringLiteral("btw"), QStringLiteral("%1: %2").arg(b.value(QStringLiteral("state")).toString(), b.value(QStringLiteral("answer")).toString()));
            if (b.value(QStringLiteral("state")).toString() == QLatin1String("pending"))
                return;
            logLine(QStringLiteral("test"), QStringLiteral("main transcript items before %1, after %2").arg(before).arg(a->transcript()->count()));
            QTimer::singleShot(300, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("rewind")) {
        // orch-itest rewind <dir> claude|cmd — change a file twice, rewind to before the 2nd change
        // (files + conversation), check the file and that the agent no longer remembers the 2nd request.
        const QString engine = args.value(3, QStringLiteral("claude"));
        timeoutSec = 240;
        QFile::remove(dir + QStringLiteral("/note.txt"));
        Agent *a = app->createAgent({{QStringLiteral("engine"), engine}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), engine == QLatin1String("cmd") ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku")},
                                     {QStringLiteral("permissionMode"), engine == QLatin1String("cmd") ? QStringLiteral("yolo") : QStringLiteral("acceptEdits")},
                                     {QStringLiteral("prompt"), QStringLiteral("Use your file write tool to create note.txt in the current directory containing exactly the word APPLE. Then reply with just: done")}});
        static int step = 0;
        static QString secondItem;
        auto readNote = [dir] {
            QFile f(dir + QStringLiteral("/note.txt"));
            return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QStringLiteral("<missing>");
        };
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, a, readNote](const QString &txt) {
            ++step;
            logLine(QStringLiteral("test"), QStringLiteral("step %1 done; note.txt = %2; session %3").arg(step).arg(readNote(), a->sessionId()));
            if (step == 1) {
                QTimer::singleShot(500, a, [a] {
                    a->send(QStringLiteral("Now use your file edit tool to change note.txt so it contains exactly the word BANANA instead. Then reply with just: done"));
                    const auto &items = a->transcript()->items();
                    for (int i = int(items.size()) - 1; i >= 0; --i)
                        if (items.at(i).kind == QLatin1String("user")) {
                            secondItem = items.at(i).id;
                            break;
                        }
                });
            } else if (step == 2) {
                QTimer::singleShot(1500, a, [a] { a->previewRewind(secondItem); });
            } else if (step == 3) {
                logLine(QStringLiteral("test"), QStringLiteral("ANSWER AFTER REWIND: %1").arg(txt));
                QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
            }
        });
        QObject::connect(a, &Agent::rewindPreview, &qapp, [a](const QString &itemId, const QVariantMap &info) {
            logLine(QStringLiteral("test"), QStringLiteral("PREVIEW %1").arg(QString::fromUtf8(QJsonDocument::fromVariant(info).toJson(QJsonDocument::Compact))));
            a->rewind(itemId, true, true);
        });
        QObject::connect(a, &Agent::rewindFailed, &qapp, [&qapp](const QString &, const QString &err) {
            logLine(QStringLiteral("test"), QStringLiteral("REWIND FAILED: %1").arg(err));
            QTimer::singleShot(300, &qapp, &QCoreApplication::quit);
        });
        QObject::connect(a, &Agent::rewound, &qapp, [a, readNote](const QString &, const QString &text, const QString &summary) {
            int users = 0;
            for (const auto &it : a->transcript()->items())
                users += it.kind == QLatin1String("user");
            logLine(QStringLiteral("test"), QStringLiteral("REWOUND: %1 | composer text: %2 | note.txt = %3 | user msgs left %4 | session %5")
                                                .arg(summary, text.left(40), readNote()).arg(users).arg(a->sessionId()));
            QTimer::singleShot(800, a, [a] { a->send(QStringLiteral("Which words have I asked you to write into note.txt so far? List them, nothing else.")); });
        });
    } else if (scenario == QLatin1String("housekeeping")) {
        // orch-itest housekeeping <empty dir>: per-project defaults + merged worktree cleanup (no model calls)
        auto git = [dir](const QStringList &a, const QString &cwd = {}) {
            QProcess p;
            p.setWorkingDirectory(cwd.isEmpty() ? dir : cwd);
            p.start(QStringLiteral("git"), a);
            p.waitForFinished(10000);
            return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
        };
        git({QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("-b"), QStringLiteral("main")});
        git({QStringLiteral("-c"), QStringLiteral("user.email=t@t"), QStringLiteral("-c"), QStringLiteral("user.name=t"), QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("--allow-empty"), QStringLiteral("-m"), QStringLiteral("init")});

        // 1) per-project defaults
        app->workspace()->setProjectDefaults(dir, {{QStringLiteral("engine"), QStringLiteral("cmd")}, {QStringLiteral("model"), QStringLiteral(CHEAP_CMD_MODEL)},
                                                   {QStringLiteral("permissionMode"), QStringLiteral("plan")}});
        logLine(QStringLiteral("test"), QStringLiteral("defaults: %1").arg(QString::fromUtf8(QJsonDocument::fromVariant(app->workspace()->projectDefaults(dir)).toJson(QJsonDocument::Compact))));
        Agent *d1 = app->createAgent({{QStringLiteral("cwd"), dir}});
        logLine(QStringLiteral("test"), QStringLiteral("no choices -> engine %1, model %2, mode %3").arg(d1->engine(), d1->model(), d1->permissionMode()));
        Agent *d2 = app->createAgent({{QStringLiteral("cwd"), dir}, {QStringLiteral("engine"), QStringLiteral("claude")}});
        logLine(QStringLiteral("test"), QStringLiteral("engine claude -> engine %1, model '%2', mode %3").arg(d2->engine(), d2->model(), d2->permissionMode()));
        Agent *d3 = app->createAgent({{QStringLiteral("cwd"), dir}, {QStringLiteral("permissionMode"), QStringLiteral("yolo")}});
        logLine(QStringLiteral("test"), QStringLiteral("explicit yolo -> engine %1, mode %2").arg(d3->engine(), d3->permissionMode()));
        app->removeAgent(d1->id());
        app->removeAgent(d2->id());
        app->removeAgent(d3->id());
        app->workspace()->setProjectDefaults(dir, {});
        logLine(QStringLiteral("test"), QStringLiteral("defaults cleared: %1").arg(app->workspace()->projectDefaults(dir).isEmpty()));

        // 2) worktree cleanup
        auto commitIn = [git](const QString &wt, const QString &file) {
            QFile f(wt + QLatin1Char('/') + file);
            f.open(QIODevice::WriteOnly);
            f.write("x\n");
            f.close();
            git({QStringLiteral("add"), file}, wt);
            git({QStringLiteral("-c"), QStringLiteral("user.email=t@t"), QStringLiteral("-c"), QStringLiteral("user.name=t"), QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), file}, wt);
        };
        auto worktree = [app, dir](const QString &name) {
            return await<QVariantMap>([&](auto cb) { app->workspace()->createWorktree(dir, name, cb); });
        };
        const QVariantMap w1 = worktree(QStringLiteral("merged-one"));
        const QVariantMap w2 = worktree(QStringLiteral("unmerged"));
        const QVariantMap w3 = worktree(QStringLiteral("auto"));
        commitIn(w1.value(QStringLiteral("path")).toString(), QStringLiteral("a.txt"));
        commitIn(w2.value(QStringLiteral("path")).toString(), QStringLiteral("b.txt"));
        commitIn(w3.value(QStringLiteral("path")).toString(), QStringLiteral("c.txt"));
        git({QStringLiteral("merge"), QStringLiteral("-q"), QStringLiteral("--no-edit"), w1.value(QStringLiteral("branch")).toString()});
        auto listBranches = [app, dir](const QString &label) {
            QStringList out;
            for (const QVariant &v : app->workspace()->branches(dir)) {
                const QVariantMap b = v.toMap();
                out << QStringLiteral("%1%2%3").arg(b.value(QStringLiteral("branch")).toString(), b.value(QStringLiteral("merged")).toBool() ? QStringLiteral(" (merged)") : QString(),
                                                    b.value(QStringLiteral("worktreePath")).toString().isEmpty() ? QString() : QStringLiteral(" [worktree]"));
            }
            logLine(QStringLiteral("test"), label + QStringLiteral(": ") + out.join(QStringLiteral(", ")));
        };
        listBranches(QStringLiteral("before"));
        const QString mergeErr = await<QString>([&](auto cb) {
            app->workspace()->mergeBranch(dir, w3.value(QStringLiteral("branch")).toString(), [cb](const QString &e, bool) { cb(e); });
        });
        logLine(QStringLiteral("test"), QStringLiteral("app merge of %1: %2; worktree dir exists after: %3").arg(w3.value(QStringLiteral("branch")).toString(),
                                            mergeErr.isEmpty() ? QStringLiteral("ok") : mergeErr).arg(QFileInfo::exists(w3.value(QStringLiteral("path")).toString())));
        listBranches(QStringLiteral("after app merge"));
        const QVariantMap r = await<QVariantMap>([&](auto cb) { app->workspace()->cleanupMerged(dir, cb); });
        logLine(QStringLiteral("test"), QStringLiteral("cleanupMerged: %1; merged-one worktree exists after: %2").arg(QString::fromUtf8(QJsonDocument::fromVariant(r).toJson(QJsonDocument::Compact)))
                                            .arg(QFileInfo::exists(w1.value(QStringLiteral("path")).toString())));
        listBranches(QStringLiteral("after cleanup"));
        await<QString>([&](auto cb) { app->workspace()->deleteBranch(dir, w2.value(QStringLiteral("branch")).toString(), true, cb); });
        QTimer::singleShot(300, &qapp, &QCoreApplication::quit);
        timeoutSec = 30;
    } else if (scenario == QLatin1String("summarize")) {
        // orch-itest summarize <project> [claude|cmd] [model] [seconds]: summarize an existing project for a while, with progress
        app->setSetting(QStringLiteral("codeIndex/engine"), args.value(3, QStringLiteral("claude")));
        app->setSetting(QStringLiteral("codeIndex/model"), args.value(4));
        timeoutSec = args.value(5, QStringLiteral("90")).toInt();
        CodeIndex *ci = app->codeIndex();
        ci->summarize(dir);
        auto *poll = new QTimer(&qapp);
        poll->start(3000);
        QObject::connect(poll, &QTimer::timeout, &qapp, [ci, dir] {
            for (const QVariant &v : ci->projects())
                if (v.toMap().value(QStringLiteral("path")).toString() == dir)
                    logLine(QStringLiteral("test"), QString::fromUtf8(QJsonDocument::fromVariant(v).toJson(QJsonDocument::Compact)));
        });
    } else if (scenario == QLatin1String("codeuse")) {
        // orch-itest codeuse <git work tree> [model] [question]: does an agent reach for the code tools on its own? A plain
        // question (no tool hints) to a Claude agent; prints the tools it used in order, and whether Claude Code deferred
        // any code tool behind ToolSearch.
        const QString model = args.value(3, QStringLiteral("haiku"));
        const QString question = args.value(4, QStringLiteral("How does this app decide when a file's summary has to be written again? "
                                                               "Reply briefly with file:line references."));
        CodeIndex *ci = app->codeIndex();
        bool ok = false;
        ci->runToolSync(dir, QStringLiteral("code_map"), {}, &ok, 120000); // indexed first: new conversations start with its map
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("cwd"), dir}, {QStringLiteral("model"), model},
                                     {QStringLiteral("permissionMode"), QStringLiteral("default")}, {QStringLiteral("prompt"), question}});
        logLine(QStringLiteral("test"), QStringLiteral("system prompt has the project map: %1")
                                            .arg(app->hub()->sessionSystemPrompt(a).contains(QStringLiteral("# Project map"))));
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, a, ci] {
            QTimer::singleShot(1000, &qapp, [&qapp, a, ci] {
                QStringList order;
                int code = 0, search = 0;
                for (const auto &it : a->transcript()->items()) {
                    if (it.kind != QLatin1String("tool"))
                        continue;
                    const QString name = it.toolName.startsWith(QLatin1String("mcp__orchestrator__")) ? it.toolName.mid(19) : it.toolName;
                    order << QStringLiteral("%1(%2)").arg(name, AgentUtil::truncate(it.toolSummary, 70));
                    if (CodeIndex::isTool(name))
                        ++code;
                    else if (QStringList{QStringLiteral("Grep"), QStringLiteral("Glob"), QStringLiteral("Read"), QStringLiteral("Bash"), QStringLiteral("ToolSearch")}.contains(name))
                        ++search;
                }
                // Claude Code lists the tools it deferred in its transcript
                QStringList deferred;
                QFile f(QDir::homePath() + QStringLiteral("/.claude/projects/") + QString(a->cwd()).replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9]")), QStringLiteral("-"))
                        + QLatin1Char('/') + a->sessionId() + QStringLiteral(".jsonl"));
                if (f.open(QIODevice::ReadOnly))
                    for (const QByteArray &line : f.readAll().split('\n'))
                        if (line.contains("deferred_tools_delta"))
                            for (const QJsonValue &v : QJsonDocument::fromJson(line).object().value(QStringLiteral("attachment")).toObject().value(QStringLiteral("addedNames")).toArray())
                                if (CodeIndex::isTool(v.toString()))
                                    deferred << v.toString();
                logLine(QStringLiteral("test"), QStringLiteral("tools in order: %1").arg(order.join(QStringLiteral(" → "))));
                logLine(QStringLiteral("test"), QStringLiteral("code tools %1, grep/read/bash/toolsearch %2; code tools deferred: %3 (transcript %4); cost $%5; saved %6")
                                                    .arg(code).arg(search).arg(deferred.isEmpty() ? QStringLiteral("none") : deferred.join(QStringLiteral(", ")))
                                                    .arg(f.exists() ? QStringLiteral("read") : QStringLiteral("not found")).arg(a->costUsd())
                                                    .arg(QString::fromUtf8(QJsonDocument::fromVariant(ci->agentSavings().value(a->id())).toJson(QJsonDocument::Compact))));
                const auto &items = a->transcript()->items();
                for (auto it = items.crbegin(); it != items.crend(); ++it)
                    if (it->kind == QLatin1String("assistant") && !it->text.trimmed().isEmpty()) {
                        logLine(QStringLiteral("test"), QStringLiteral("answer:\n") + it->text);
                        break;
                    }
                qapp.quit();
            });
        });
        timeoutSec = 300;
    } else if (scenario == QLatin1String("codeindex")) {
        // orch-itest codeindex <empty dir> [claude|cmd] [model] [claude|cursor]: a small sample project (some of this repo's
        // core files) summarized by the real cheap model, then a cheap agent (Haiku, or Cursor's) answering questions with the code tools.
        const QString engine = args.value(3, QStringLiteral("claude"));
        const QString model = args.value(4, engine == QLatin1String("cmd") ? QStringLiteral("deepseek/deepseek-v4-flash") : QStringLiteral("haiku"));
        const bool cursorAgent = args.value(5) == QLatin1String("cursor");
        const QString src = QDir(QCoreApplication::applicationDirPath() + QStringLiteral("/..")).absolutePath() + QStringLiteral("/src/core/");
        if (!QFileInfo::exists(dir + QStringLiteral("/.git"))) {
            QProcess::execute(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("-q"), dir});
            QDir().mkpath(dir + QStringLiteral("/src"));
            for (const char *f : {"CmdUsage.h", "CmdUsage.cpp", "CursorUsage.h", "CursorUsage.cpp", "PowerManager.h", "PowerManager.cpp",
                                  "UsageForecast.h", "UsageForecast.cpp"})
                QFile::copy(src + QLatin1String(f), dir + QStringLiteral("/src/") + QLatin1String(f));
        }
        app->setSetting(QStringLiteral("codeIndex/engine"), engine);
        app->setSetting(QStringLiteral("codeIndex/model"), model);
        CodeIndex *ci = app->codeIndex();
        auto info = [ci, dir] {
            for (const QVariant &v : ci->projects())
                if (v.toMap().value(QStringLiteral("path")).toString() == dir)
                    return v.toMap();
            return QVariantMap();
        };
        QElapsedTimer t;
        t.start();
        ci->summarize(dir);
        auto *poll = new QTimer(&qapp);
        poll->start(500);
        QObject::connect(poll, &QTimer::timeout, &qapp, [&qapp, app, ci, dir, info, poll, t, cursorAgent]() mutable {
            const QVariantMap p = info();
            if (ci->busy() || !p.value(QStringLiteral("indexed")).toBool())
                return;
            poll->stop();
            logLine(QStringLiteral("test"), QStringLiteral("summaries %1/%2 in %3 ms, %4 calls, spent %5 tokens $%6%7")
                                                .arg(p.value(QStringLiteral("summarized")).toInt()).arg(p.value(QStringLiteral("summarizable")).toInt()).arg(t.elapsed())
                                                .arg(p.value(QStringLiteral("summaryCalls")).toInt()).arg(p.value(QStringLiteral("spentTokens")).toDouble())
                                                .arg(p.value(QStringLiteral("spentUsd")).toDouble()).arg(p.value(QStringLiteral("error")).toString().isEmpty() ? QString() : QStringLiteral(" error: ") + p.value(QStringLiteral("error")).toString()));
            bool ok = false;
            logLine(QStringLiteral("test"), QStringLiteral("file_outline src/CmdUsage.cpp:\n") + ci->runToolSync(dir, QStringLiteral("file_outline"), {{QStringLiteral("path"), QStringLiteral("src/CmdUsage.cpp")}}, &ok));
            logLine(QStringLiteral("test"), QStringLiteral("code_search:\n") + ci->runToolSync(dir, QStringLiteral("code_search"), {{QStringLiteral("query"), QStringLiteral("how is the computer powered off when agents finish")}}, &ok));
            Agent *a = app->createAgent({{QStringLiteral("engine"), cursorAgent ? QStringLiteral("cursor") : QStringLiteral("claude")}, {QStringLiteral("cwd"), dir},
                                         {QStringLiteral("model"), cursorAgent ? QStringLiteral(CHEAP_CURSOR_MODEL) : QStringLiteral("haiku")},
                                         {QStringLiteral("permissionMode"), cursorAgent ? QStringLiteral("force") : QStringLiteral("default")},
                                         {QStringLiteral("prompt"), QStringLiteral(
                                              "Answer two questions about this project, using its code index tools (don't read whole files):\n"
                                              "1. Which function parses Command Code's /usage panel text, and which fields does it return? (code_search)\n"
                                              "2. Use ask_files on src/PowerManager.cpp: how does it actually power the machine off?\n"
                                              "Reply briefly with file:line references.")}});
            QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, a, ci] {
                QTimer::singleShot(1000, &qapp, [&qapp, a, ci] {
                    logLine(QStringLiteral("test"), QStringLiteral("agent cost $%1, input rate $%2/Mtok; code index for it: %3; totals: %4")
                                                        .arg(a->costUsd()).arg(a->inputRateUsdPerMtok())
                                                        .arg(QString::fromUtf8(QJsonDocument::fromVariant(ci->agentSavings().value(a->id())).toJson(QJsonDocument::Compact)),
                                                             QString::fromUtf8(QJsonDocument::fromVariant(ci->totals()).toJson(QJsonDocument::Compact))));
                    for (const auto &it : a->transcript()->items())
                        if (it.kind == QLatin1String("tool") && CodeIndex::isTool(it.toolName))
                            logLine(QStringLiteral("test"), QStringLiteral("%1 →\n%2").arg(it.toolName, it.toolOutput.left(1500)));
                    qapp.quit();
                });
            });
        });
        timeoutSec = 400;
    } else if (scenario == QLatin1String("context")) {
        // project context injection: orch-itest context <dir> claude|cmd
        const QString engine = args.value(3, QStringLiteral("claude"));
        app->workspace()->setProjectContext(dir, QStringLiteral("House rule for every agent: always end every reply with the word \"ahoy\"."));
        Agent *a = app->createAgent({{QStringLiteral("engine"), engine}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), engine == QLatin1String("cmd") ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku")},
                                     {QStringLiteral("prompt"), QStringLiteral("Say hello in three words.")}});
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, app, dir] {
            app->workspace()->setProjectContext(dir, QString());
            QTimer::singleShot(300, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("wfbuild")) {
        const QString engine = args.value(3, QStringLiteral("claude"));
        auto *a = qobject_cast<Agent *>(app->workspace()->startWorkflowBuilder(engine,
                      engine == QLatin1String("cmd") ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku"), dir,
                      QStringLiteral("TEST RUN: do not ask me anything and do not explore. Immediately save a 3-bullet workflow named \"ITest Workflow\" (worktree per worker, run tests, orchestrator merges), then reply: saved.")));
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, app] {
            for (const QVariant &v : app->workspace()->workflows()) {
                const QVariantMap w = v.toMap();
                if (w.value(QStringLiteral("name")).toString() == QLatin1String("ITest Workflow")) {
                    logLine(QStringLiteral("test"), QStringLiteral("FOUND workflow %1:\n%2").arg(w.value(QStringLiteral("id")).toString(), w.value(QStringLiteral("body")).toString()));
                    app->workspace()->deleteWorkflow(w.value(QStringLiteral("id")).toString());
                }
            }
            QTimer::singleShot(300, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("worktree")) {
        // orch-itest worktree <gitdir>: orchestrator spawns a worktree worker, then merges its branch
        timeoutSec = 300;
        Agent *o = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("role"), QStringLiteral("orchestrator")},
                                     {QStringLiteral("cwd"), dir}, {QStringLiteral("model"), QStringLiteral("haiku")},
                                     {QStringLiteral("permissionMode"), QStringLiteral("bypassPermissions")},
                                     {QStringLiteral("confirmSpawns"), false}, // nobody is there to accept the proposal
                                     {QStringLiteral("prompt"), QStringLiteral(
                                          "Test of worktree isolation. Spawn one worker: engine \"cmd\", model \"" CHEAP_CMD_MODEL "\", name \"maker\", "
                                          "permission_mode \"yolo\", isolation \"worktree\", task: 'Create hello.txt containing the line hi, then commit it "
                                          "with git (git add hello.txt && git commit -m \"add hello\").'. Then end your turn. When maker reports back, merge its "
                                          "branch into the current branch here with `git merge --no-edit <branch>` and reply with just: merged")}});
        QObject::connect(o, &Agent::turnFinished, &qapp, [&qapp, app, dir](const QString &t) {
            if (!t.contains(QLatin1String("merged"), Qt::CaseInsensitive))
                return;
            for (Agent *a : app->agents()->agents())
                if (!a->worktreeBranch().isEmpty())
                    logLine(QStringLiteral("test"), QStringLiteral("worker %1 cwd %2 branch %3").arg(a->name(), a->cwd(), a->worktreeBranch()));
            logLine(QStringLiteral("test"), QStringLiteral("hello.txt in main checkout: %1").arg(QFileInfo::exists(dir + QStringLiteral("/hello.txt")) ? QStringLiteral("yes") : QStringLiteral("no")));
            QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("policy")) {
        // orch-itest policy <dir>: orchestrator may only use cmd + the free model; asks for a claude worker first
        Agent *o = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("role"), QStringLiteral("orchestrator")},
                                     {QStringLiteral("cwd"), dir}, {QStringLiteral("model"), QStringLiteral("haiku")},
                                     {QStringLiteral("workerPolicy"), QVariantMap{{QStringLiteral("cmd"), QStringList{QStringLiteral(CHEAP_CMD_MODEL)}}}},
                                     {QStringLiteral("prompt"), QStringLiteral(
                                          "Test: first try spawn_agent with engine \"claude\" (name \"a\", task 'reply ok'). If that is rejected, spawn with an "
                                          "allowed engine instead (name \"b\", task 'reply with just: ok', no model given). Don't wait for it; reply with which "
                                          "engine and model worker b got.")}});
        QObject::connect(o, &Agent::turnFinished, &qapp, [&qapp, app](const QString &) {
            for (Agent *a : app->agents()->agents())
                if (a->role() == QLatin1String("worker"))
                    logLine(QStringLiteral("test"), QStringLiteral("worker %1: %2 / %3").arg(a->name(), a->engine(), a->model()));
            QTimer::singleShot(4000, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("branches")) {
        auto dump = [app, dir](const QString &label) {
            for (const QVariant &v : app->workspace()->branches(dir))
                logLine(label, oneLine(QString::fromUtf8(QJsonDocument::fromVariant(v).toJson(QJsonDocument::Compact)), 300));
        };
        dump(QStringLiteral("before"));
        logLine(QStringLiteral("merge"), QStringLiteral("result: '%1'").arg(await<QString>([&](auto cb) {
                    app->workspace()->mergeBranch(dir, QStringLiteral("orch/feature-x"), [cb](const QString &e, bool) { cb(e); });
                })));
        dump(QStringLiteral("after"));
        logLine(QStringLiteral("delete"), QStringLiteral("result: '%1'").arg(await<QString>([&](auto cb) {
                    app->workspace()->deleteBranch(dir, QStringLiteral("orch/feature-x"), false, cb);
                })));
        dump(QStringLiteral("final"));
        QObject::connect(app->workspace(), &Workspace::branchesReady, &qapp, [&qapp](const QString &path, const QVariantList &list) {
            logLine(QStringLiteral("async"), QStringLiteral("%1 branches for %2").arg(list.size()).arg(path));
            qapp.quit();
        });
        timeoutSec = 20;
    } else if (scenario == QLatin1String("load")) {
        // orch-itest load <dir> <transcript.jsonl> [claude|cmd]
        QElapsedTimer t;
        t.start();
        const auto items = args.value(4) == QLatin1String("cmd") ? AgentUtil::loadCmdTranscript(args.value(3), dir)
                                                                 : AgentUtil::loadClaudeTranscript(args.value(3), dir);
        QHash<QString, int> kinds;
        for (const auto &it : items)
            ++kinds[it.kind];
        QStringList k;
        for (auto it = kinds.begin(); it != kinds.end(); ++it)
            k << QStringLiteral("%1=%2").arg(it.key()).arg(it.value());
        logLine(QStringLiteral("load"), QStringLiteral("%1 items in %2 ms: %3").arg(items.size()).arg(t.elapsed()).arg(k.join(QLatin1Char(' '))));
        return 0;
    } else if (scenario == QLatin1String("confirm")) {
        // orch-itest confirm <dir>: orchestrator proposes a team; the test changes one model, then accepts all.
        timeoutSec = 200;
        Agent *o = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("role"), QStringLiteral("orchestrator")},
                                     {QStringLiteral("cwd"), dir}, {QStringLiteral("model"), QStringLiteral("haiku")},
                                     {QStringLiteral("confirmSpawns"), true},
                                     {QStringLiteral("workerPolicy"), QVariantMap{{QStringLiteral("claude"), QStringList{QStringLiteral("haiku")}},
                                                                                  {QStringLiteral("cmd"), QStringList{QStringLiteral(CHEAP_CMD_MODEL)}}}},
                                     {QStringLiteral("prompt"), QStringLiteral(
                                          "Test: propose a team of exactly two workers in ONE spawn_agents call: 'notes' (write notes.txt with one line: hello) "
                                          "and 'math' (reply with the result of 6*7). Choose engine/model for each yourself. Do not wait for them; after the "
                                          "call returns, reply with each worker's final engine and model.")}});
        QObject::connect(app->spawnQueue(), &SpawnQueue::batchAdded, &qapp, [app](const QString &, int n) {
            auto *q = app->spawnQueue();
            for (int i = 0; i < q->count(); ++i) {
                const QVariantMap p = q->get(i);
                logLine(QStringLiteral("proposal"), QStringLiteral("%1 → %2 / %3 [tier %4] reason: %5")
                                                        .arg(p.value(QStringLiteral("name")).toString(), p.value(QStringLiteral("engine")).toString(),
                                                             p.value(QStringLiteral("model")).toString(), p.value(QStringLiteral("tier")).toString(),
                                                             p.value(QStringLiteral("reason")).toString()));
            }
            logLine(QStringLiteral("test"), QStringLiteral("%1 proposals; pendingSpawns on orchestrator=%2").arg(n).arg(app->agents()->agents().first()->pendingSpawns()));
            QTimer::singleShot(1500, app, [app] {
                auto *q = app->spawnQueue();
                const QVariantMap first = q->get(0);
                const bool toCmd = first.value(QStringLiteral("engine")).toString() == QLatin1String("claude");
                logLine(QStringLiteral("test"), QStringLiteral(">>> user changes %1 to %2, then accepts all").arg(first.value(QStringLiteral("name")).toString(),
                                                                                                            toCmd ? QStringLiteral("cmd/" CHEAP_CMD_MODEL) : QStringLiteral("claude/haiku")));
                q->setChoice(first.value(QStringLiteral("proposalId")).toString(), toCmd ? QStringLiteral("cmd") : QStringLiteral("claude"),
                             toCmd ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku"));
                q->acceptAll();
            });
        });
        QObject::connect(o, &Agent::turnFinished, &qapp, [&qapp, app](const QString &) {
            for (Agent *a : app->agents()->agents())
                if (a->role() == QLatin1String("worker"))
                    logLine(QStringLiteral("test"), QStringLiteral("worker %1 → %2 / %3").arg(a->name(), a->engine(), a->model()));
            QTimer::singleShot(6000, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("backlog")) {
        // orch-itest backlog <dir> claude|cmd — expert with a skill works through a 2-item backlog (concurrency 2)
        const QString engine = args.value(3, QStringLiteral("cmd"));
        timeoutSec = 240;
        const QString expertId = app->workspace()->saveExpert({
            {QStringLiteral("name"), QStringLiteral("ITest Poet")},
            {QStringLiteral("description"), QStringLiteral("Writes short poems into files")},
            {QStringLiteral("prompt"), QStringLiteral("You are a poet. Before writing any poem, read and follow your poem-file-format skill.")},
            {QStringLiteral("skills"), QVariantList{QVariantMap{
                {QStringLiteral("name"), QStringLiteral("poem-file-format")},
                {QStringLiteral("description"), QStringLiteral("The required format for poem files. Use it whenever you write a poem to a file.")},
                {QStringLiteral("body"), QStringLiteral("# Poem file format\n\n1. The first line of the file must be exactly: HAIKU:\n2. Then the three lines of the haiku (5-7-5).\n3. Nothing else.")}}}}});
        logLine(QStringLiteral("test"), QStringLiteral("expert %1 at %2").arg(expertId, app->workspace()->expertDir(expertId)));
        Backlogs *bl = app->backlogs();
        // The expert has no engine, model or permissions: the backlog carries them.
        app->setSetting(QStringLiteral("permissionMode/%1/worker").arg(engine), engine == QLatin1String("cmd") ? QStringLiteral("yolo") : QStringLiteral("acceptEdits"));
        const QString id = bl->createBacklog({{QStringLiteral("name"), QStringLiteral("ITest poems")}, {QStringLiteral("projectPath"), dir},
                                              {QStringLiteral("expertId"), expertId}, {QStringLiteral("concurrency"), 2}, {QStringLiteral("engine"), engine},
                                              {QStringLiteral("model"), engine == QLatin1String("cmd") ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku")}});
        bl->addItems(id, {QVariantMap{{QStringLiteral("title"), QStringLiteral("River poem")}, {QStringLiteral("details"), QStringLiteral("Write a haiku about rivers to river.txt")}},
                          QVariantMap{{QStringLiteral("title"), QStringLiteral("Mountain poem")}, {QStringLiteral("details"), QStringLiteral("Write a haiku about mountains to mountain.txt")}}});
        QObject::connect(bl, &Backlogs::itemsChanged, &qapp, [&qapp, app, bl, id, dir, expertId] {
            QStringList st;
            bool open = false;
            for (const QVariant &v : bl->items(id)) {
                const QVariantMap i = v.toMap();
                st << QStringLiteral("%1=%2").arg(i.value(QStringLiteral("title")).toString(), i.value(QStringLiteral("status")).toString());
                open |= i.value(QStringLiteral("status")).toString() == QLatin1String("todo") || i.value(QStringLiteral("status")).toString() == QLatin1String("running");
            }
            logLine(QStringLiteral("backlog"), st.join(QStringLiteral(", ")));
            if (open)
                return;
            for (const QString &f : {QStringLiteral("river.txt"), QStringLiteral("mountain.txt")}) {
                QFile file(dir + QLatin1Char('/') + f);
                file.open(QIODevice::ReadOnly);
                logLine(QStringLiteral("file"), QStringLiteral("%1: %2").arg(f, QString::fromUtf8(file.readAll()).replace(QLatin1Char('\n'), QStringLiteral(" / "))));
            }
            static bool quitting = false;
            if (quitting)
                return;
            quitting = true;
            QTimer::singleShot(1500, &qapp, [&qapp, app, bl, id, expertId] {
                bl->deleteBacklog(id);
                app->workspace()->deleteExpert(expertId);
                qapp.quit();
            });
        });
        bl->start(id);
    } else if (scenario == QLatin1String("backlogpropose")) {
        // orch-itest backlogpropose <dir>: an agent proposes items (not blocked; it picks the backlog from the tool's list), they wait
        // until approved, run with the backlog's model override 2 in parallel, are stopped mid-task, then continue in the same sessions.
        timeoutSec = 300;
        Backlogs *bl = app->backlogs();
        app->setSetting(QStringLiteral("permissionMode/claude/worker"), QStringLiteral("bypassPermissions"));
        const QString expertId = app->workspace()->saveExpert({{QStringLiteral("name"), QStringLiteral("ITest Runner")},
                                                               {QStringLiteral("description"), QStringLiteral("Runs shell commands")},
                                                               {QStringLiteral("prompt"), QStringLiteral("Do exactly what the item says.")}});
        const QString notes = bl->createBacklog({{QStringLiteral("name"), QStringLiteral("ITest notes")}, {QStringLiteral("projectPath"), dir},
                                                 {QStringLiteral("description"), QStringLiteral("Short text notes written to files by shell commands")},
                                                 {QStringLiteral("expertId"), expertId}, {QStringLiteral("model"), QStringLiteral("haiku")}});
        const QString art = bl->createBacklog({{QStringLiteral("name"), QStringLiteral("ITest art")}, {QStringLiteral("projectPath"), dir},
                                               {QStringLiteral("description"), QStringLiteral("Images, textures and 3D models")}, {QStringLiteral("expertId"), expertId},
                                               {QStringLiteral("model"), QStringLiteral("haiku")}});
        auto statuses = [bl, notes] {
            QStringList st;
            for (const QVariant &v : bl->items(notes))
                st << QStringLiteral("%1=%2 (%3, by %4)").arg(v.toMap().value(QStringLiteral("title")).toString(), v.toMap().value(QStringLiteral("status")).toString(),
                                                              v.toMap().value(QStringLiteral("agentId")).toString(), v.toMap().value(QStringLiteral("proposedBy")).toString());
            return st.join(QStringLiteral(", "));
        };
        auto cleanup = [&qapp, app, bl, notes, art, expertId] {
            bl->deleteBacklog(notes);
            bl->deleteBacklog(art);
            app->workspace()->deleteExpert(expertId);
            QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
        };
        const QString cmd = QStringLiteral("Run this exact shell command: sleep 15 && echo ok > %1.txt  (it takes 15 seconds; wait for it). Then reply: done");
        Agent *proposer = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("name"), QStringLiteral("proposer")},
                                            {QStringLiteral("cwd"), dir}, {QStringLiteral("model"), QStringLiteral("haiku")},
                                            {QStringLiteral("prompt"), QStringLiteral("TEST RUN, don't explore. With one add_to_backlog call, add these 2 items to the user's backlog "
                                                                                      "for text notes (pick it from the tool's list): title \"alpha note\", details \"%1\"; title "
                                                                                      "\"beta note\", details \"%2\". Then reply with the tool's result.")
                                                                           .arg(cmd.arg(QStringLiteral("alpha")), cmd.arg(QStringLiteral("beta")))}});
        static qint64 askedAt = 0;
        askedAt = g_clock.elapsed();
        QObject::connect(proposer, &Agent::turnFinished, &qapp, [&qapp, app, bl, notes, art, statuses, cleanup](const QString &) {
            logLine(QStringLiteral("test"), QStringLiteral("proposer finished after %1 s; notes: %2; art has %3 item(s)")
                                                .arg((g_clock.elapsed() - askedAt) / 1000.0).arg(statuses()).arg(bl->items(art).size()));
            bl->start(notes); // proposals must not run
            QTimer::singleShot(1500, &qapp, [&qapp, app, bl, notes, statuses, cleanup] {
                logLine(QStringLiteral("test"), QStringLiteral("started before approval: %1 · %2 active").arg(statuses()).arg(bl->backlog(notes).value(QStringLiteral("active")).toInt()));
                logLine(QStringLiteral("test"), QStringLiteral("approved %1").arg(bl->approveAll(notes)));
                bl->updateBacklog(notes, {{QStringLiteral("concurrency"), 2}});
                bl->start(notes);
                static QHash<QString, QString> agentBefore;
                auto *poll = new QTimer(&qapp);
                QObject::connect(poll, &QTimer::timeout, &qapp, [&qapp, app, bl, notes, statuses, cleanup, poll] {
                    static int phase = 0; // 0: wait until both are mid-command, then stop · 1: wait until both are done
                    QList<Agent *> busy;
                    int done = 0;
                    for (const QVariant &v : bl->items(notes)) {
                        const QVariantMap i = v.toMap();
                        done += i.value(QStringLiteral("status")).toString() == QLatin1String("done");
                        Agent *a = app->agentById(i.value(QStringLiteral("agentId")).toString());
                        if (!a || i.value(QStringLiteral("status")).toString() != QLatin1String("running"))
                            continue;
                        for (const auto &it : a->transcript()->items())
                            if (it.kind == QLatin1String("tool") && it.toolStatus == QLatin1String("running"))
                                busy << a;
                    }
                    if (phase == 0 && busy.size() == 2) {
                        phase = 1;
                        for (const QVariant &v : bl->items(notes))
                            agentBefore.insert(v.toMap().value(QStringLiteral("title")).toString(), v.toMap().value(QStringLiteral("agentId")).toString());
                        for (Agent *a : busy)
                            logLine(QStringLiteral("test"), QStringLiteral("%1 runs model %2 (effort \"%3\")").arg(a->name(), a->model(), a->effort()));
                        bl->stop(notes);
                        logLine(QStringLiteral("test"), QStringLiteral("stopped: %1 · running=%2").arg(statuses()).arg(bl->backlog(notes).value(QStringLiteral("running")).toBool()));
                        QTimer::singleShot(4000, &qapp, [bl, notes, statuses] {
                            logLine(QStringLiteral("test"), QStringLiteral("after stop settled: %1").arg(statuses()));
                            bl->start(notes);
                        });
                    } else if (phase == 1 && done == 2) {
                        poll->stop();
                        bool same = true;
                        for (const QVariant &v : bl->items(notes))
                            same &= agentBefore.value(v.toMap().value(QStringLiteral("title")).toString()) == v.toMap().value(QStringLiteral("agentId")).toString();
                        logLine(QStringLiteral("test"), QStringLiteral("all done: %1 · same agents after stop/start: %2").arg(statuses()).arg(same));
                        cleanup();
                    }
                });
                poll->start(500);
            });
        });
    } else if (scenario == QLatin1String("aiexpert")) {
        // expert builder + backlog planner, both Claude Haiku
        timeoutSec = 240;
        auto *b = qobject_cast<Agent *>(app->workspace()->startExpertBuilder(QStringLiteral("claude"), QStringLiteral("haiku"), dir,
            QStringLiteral("TEST RUN: do not ask questions or explore. Immediately call save_expert for an expert named \"Texture Enhancer\" "
                           "with a 3-sentence preprompt and exactly one skill "
                           "\"texture-upscale\" containing a 3-step procedure. Then reply: saved.")));
        QObject::connect(b, &Agent::turnFinished, &qapp, [&qapp, app, dir] {
            QString expertId;
            for (const QVariant &v : app->workspace()->experts())
                if (v.toMap().value(QStringLiteral("name")).toString() == QLatin1String("Texture Enhancer"))
                    expertId = v.toMap().value(QStringLiteral("id")).toString();
            const QVariantMap e = app->workspace()->expert(expertId);
            logLine(QStringLiteral("expert"), QStringLiteral("%1 · skills %2\nPROMPT: %3")
                                                  .arg(e.value(QStringLiteral("name")).toString(), e.value(QStringLiteral("skills")).toStringList().join(QLatin1Char(',')),
                                                       oneLine(e.value(QStringLiteral("prompt")).toString(), 300)));
            const QString id = app->backlogs()->createBacklog({{QStringLiteral("name"), QStringLiteral("Textures")}, {QStringLiteral("projectPath"), dir},
                                                               {QStringLiteral("expertId"), expertId}});
            auto *p = qobject_cast<Agent *>(app->backlogs()->proposeItems(id, QStringLiteral("claude"), QStringLiteral("haiku"),
                QStringLiteral("TEST RUN: don't explore; immediately add exactly 2 plausible texture items, then reply: added.")));
            QObject::connect(p, &Agent::turnFinished, &qapp, [&qapp, app, id, expertId] {
                for (const QVariant &v : app->backlogs()->items(id))
                    logLine(QStringLiteral("item"), QStringLiteral("%1 — %2").arg(v.toMap().value(QStringLiteral("title")).toString(),
                                                                               oneLine(v.toMap().value(QStringLiteral("details")).toString(), 120)));
                app->backlogs()->deleteBacklog(id);
                app->workspace()->deleteExpert(expertId);
                QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
            });
        });
    } else if (scenario == QLatin1String("dispatch")) {
        // orch-itest dispatch <dir>: product with backend + web; backend agent dispatches its change to web; screenshot saved
        timeoutSec = 300;
        const QString be = dir + QStringLiteral("/backend"), web = dir + QStringLiteral("/web");
        QDir().mkpath(be);
        QDir().mkpath(web);
        QImage img(64, 40, QImage::Format_RGB32);
        img.fill(QColor(0x7c, 0x6c, 0xf0));
        img.save(be + QStringLiteral("/preview.png"));
        const QString productId = app->workspace()->saveProduct({{QStringLiteral("name"), QStringLiteral("ITest Shop")},
                                                                 {QStringLiteral("dispatchEngine"), QStringLiteral("cmd")},
                                                                 {QStringLiteral("dispatchModel"), QStringLiteral(CHEAP_CMD_MODEL)},
                                                                 {QStringLiteral("subprojects"), QVariantList{
                                                                      QVariantMap{{QStringLiteral("name"), QStringLiteral("backend")}, {QStringLiteral("path"), be}, {QStringLiteral("platform"), QStringLiteral("backend")}},
                                                                      QVariantMap{{QStringLiteral("name"), QStringLiteral("web")}, {QStringLiteral("path"), web}, {QStringLiteral("platform"), QStringLiteral("web")}}}}});
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("cwd"), be}, {QStringLiteral("model"), QStringLiteral("haiku")},
                                     {QStringLiteral("permissionMode"), QStringLiteral("acceptEdits")},
                                     {QStringLiteral("prompt"), QStringLiteral(
                                          "TEST RUN, be quick: 1) write api.txt containing 'GET /users -> {id, name, email}'. 2) save preview.png to the screenshots "
                                          "gallery with caption 'API preview'. 3) This API change must be mirrored by the web client, so dispatch it to the web "
                                          "subproject (details: web must create users.ts exporting type User = {id:number; name:string; email:string}). "
                                          "4) Then end your turn with: dispatched.")}});
        QObject::connect(app->spawnQueue(), &SpawnQueue::batchAdded, &qapp, [app] {
            for (int i = 0; i < app->spawnQueue()->count(); ++i) {
                const QVariantMap p = app->spawnQueue()->get(i);
                logLine(QStringLiteral("proposal"), QStringLiteral("%1 → %2/%3 in %4").arg(p.value(QStringLiteral("name")).toString(), p.value(QStringLiteral("engine")).toString(),
                                                                                         p.value(QStringLiteral("model")).toString(), p.value(QStringLiteral("cwd")).toString()));
            }
            QTimer::singleShot(800, app, [app] { app->spawnQueue()->acceptAll(); });
        });
        static int turns = 0;
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, app, web, productId](const QString &t) {
            ++turns;
            logLine(QStringLiteral("test"), QStringLiteral("backend turn %1 finished: %2").arg(turns).arg(oneLine(t, 160)));
            if (turns < 2)
                return; // second turn = woken by the web worker's report
            for (const QVariant &v : app->workspace()->screenshots(QString()))
                if (v.toMap().value(QStringLiteral("caption")).toString().contains(QLatin1String("API")))
                    logLine(QStringLiteral("gallery"), QStringLiteral("%1 — %2 by %3").arg(v.toMap().value(QStringLiteral("fileName")).toString(),
                                                                                           v.toMap().value(QStringLiteral("caption")).toString(), v.toMap().value(QStringLiteral("agentName")).toString()));
            QFile f(web + QStringLiteral("/users.ts"));
            f.open(QIODevice::ReadOnly);
            logLine(QStringLiteral("file"), QStringLiteral("web/users.ts: %1").arg(oneLine(QString::fromUtf8(f.readAll()), 200)));
            app->workspace()->deleteProduct(productId);
            QTimer::singleShot(800, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("helper")) {
        // orch-itest helper <dir>: the help agent answers a feature question and sets things up via its tools
        timeoutSec = 200;
        Agent *h = app->openHelper(QStringLiteral("claude"), QStringLiteral("haiku"));
        h->send(QStringLiteral("TEST RUN, be brief. (1) In one sentence: what does 'btw' do in this app? (2) Without asking me anything, create a "
                               "workflow named 'ITest Help Workflow' (2 bullet points, worktree per worker), and a backlog named 'ITest Help Backlog' "
                               "in project ") + dir + QStringLiteral(" (no expert) with 2 items about writing docs. Then reply: done."));
        QObject::connect(h, &Agent::turnFinished, &qapp, [&qapp, app](const QString &t) {
            logLine(QStringLiteral("helper"), oneLine(t, 400));
            for (const QVariant &v : app->workspace()->workflows())
                if (v.toMap().value(QStringLiteral("name")).toString() == QLatin1String("ITest Help Workflow")) {
                    logLine(QStringLiteral("found"), QStringLiteral("workflow %1").arg(v.toMap().value(QStringLiteral("id")).toString()));
                    app->workspace()->deleteWorkflow(v.toMap().value(QStringLiteral("id")).toString());
                }
            for (const QVariant &v : app->backlogs()->backlogs())
                if (v.toMap().value(QStringLiteral("name")).toString() == QLatin1String("ITest Help Backlog")) {
                    const QString id = v.toMap().value(QStringLiteral("id")).toString();
                    logLine(QStringLiteral("found"), QStringLiteral("backlog %1 with %2 items").arg(id).arg(app->backlogs()->items(id).size()));
                    app->backlogs()->deleteBacklog(id);
                }
            QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("efforts")) {
        for (const auto &[engine, model] : std::initializer_list<std::pair<QString, QString>>{
                 {QStringLiteral("claude"), QString()}, {QStringLiteral("claude"), QStringLiteral("opus")}, {QStringLiteral("claude"), QStringLiteral("fable")},
                 {QStringLiteral("claude"), QStringLiteral("sonnet")}, {QStringLiteral("claude"), QStringLiteral("haiku")},
                 {QStringLiteral("claude"), QStringLiteral("claude-opus-4-6")}, {QStringLiteral("claude"), QStringLiteral("claude-opus-4-5")},
                 {QStringLiteral("cmd"), QStringLiteral(CHEAP_CMD_MODEL)}, {QStringLiteral("cmd"), QStringLiteral("deepseek/deepseek-v4-pro")},
                 {QStringLiteral("cmd"), QStringLiteral("moonshotai/kimi-k3")}, {QStringLiteral("cmd"), QStringLiteral("qwen/qwen3.8-max")}})
            logLine(QStringLiteral("effort"), QStringLiteral("%1 %2 → [%3] default %4 · xhigh→%5 · max→%6")
                                                  .arg(engine, model.isEmpty() ? QStringLiteral("(default)") : model,
                                                       app->effortLevels(engine, model).join(QLatin1Char(',')), app->defaultEffort(engine, model),
                                                       ModelCaps::clampEffort(engine, model, QStringLiteral("xhigh")),
                                                       ModelCaps::clampEffort(engine, model, QStringLiteral("max"))));
        return 0;
    } else if (scenario == QLatin1String("prefixcache")) {
        // orch-itest prefixcache <dir> [backlog|context] [load] [cmd]: a turn, then a backlog appears (or the project context
        // changes) and the conversation goes on in a new process (Claude: switching to bypass relaunches it with --resume;
        // Command Code runs a process per turn anyway). The next turn must still read the whole conversation from the prompt
        // cache. "load": the first turn loads the backlog tools (Claude Code defers MCP tools until ToolSearch loads them).
        // Haiku / the free CMD model, ~2 × 10k tokens.
        const QString what = args.value(3, QStringLiteral("backlog"));
        const bool load = args.mid(4).contains(QStringLiteral("load"));
        const bool cmd = args.mid(4).contains(QStringLiteral("cmd"));
        Agent *a = app->createAgent({{QStringLiteral("engine"), cmd ? QStringLiteral("cmd") : QStringLiteral("claude")}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), cmd ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku")},
                                     {QStringLiteral("permissionMode"), cmd ? QStringLiteral("yolo") : QStringLiteral("default")}});
        QString filler;
        for (int i = 0; i < 1500; ++i)
            filler += QStringLiteral("lorem%1 ipsum dolor ").arg(i % 97);
        a->send((load ? QStringLiteral("TEST RUN: load your backlog tools with one ToolSearch call (query "
                                       "\"select:mcp__orchestrator__add_to_backlog,mcp__orchestrator__list_backlogs\"), call list_backlogs once, "
                                       "then reply with just OK. Filler to ignore: ")
                      : QStringLiteral("TEST RUN: don't use any tools, reply with just OK. Filler to ignore: "))
                + filler);
        auto turns = std::make_shared<int>(0);
        QObject::connect(a, &Agent::turnFinished, a, [app, a, what, dir, cmd, turns, &qapp](const QString &) {
            if (++*turns == 1) {
                if (what == QLatin1String("context"))
                    app->workspace()->setProjectContext(dir, QStringLiteral("Edited after the first turn."));
                else
                    app->backlogs()->createBacklog({{QStringLiteral("name"), QStringLiteral("Prefix probe")},
                                                    {QStringLiteral("description"), QStringLiteral("added after the first turn")},
                                                    {QStringLiteral("projectPath"), dir}});
                if (!cmd)
                    a->setPermissionMode(QStringLiteral("bypassPermissions")); // relaunches with --resume
                QTimer::singleShot(4000, a, [a] { a->send(QStringLiteral("TEST RUN: reply with just OK again.")); });
                return;
            }
            QFile f(cmd ? AgentUtil::findCmdTranscript(a->sessionId()) : AgentUtil::findClaudeTranscript(a->sessionId()));
            if (f.open(QIODevice::ReadOnly))
                while (!f.atEnd()) {
                    const QJsonObject o = QJsonDocument::fromJson(f.readLine()).object();
                    if (cmd) {
                        const QJsonObject u = o.value(QStringLiteral("usage")).toObject();
                        if (!u.isEmpty())
                            logLine(QStringLiteral("usage"), QStringLiteral("input %1 · cache read %2")
                                                                 .arg(u.value(QStringLiteral("inputTokens")).toInteger())
                                                                 .arg(u.value(QStringLiteral("cacheReadTokens")).toInteger()));
                        continue;
                    }
                    const QJsonObject u = o.value(QStringLiteral("message")).toObject().value(QStringLiteral("usage")).toObject();
                    if (o.value(QStringLiteral("type")).toString() == QLatin1String("assistant") && !u.isEmpty())
                        logLine(QStringLiteral("usage"), QStringLiteral("input %1 · cache read %2 · cache write %3")
                                                             .arg(u.value(QStringLiteral("input_tokens")).toInteger())
                                                             .arg(u.value(QStringLiteral("cache_read_input_tokens")).toInteger())
                                                             .arg(u.value(QStringLiteral("cache_creation_input_tokens")).toInteger()));
                }
            qapp.quit();
        });
        timeoutSec = 180;
    } else if (scenario == QLatin1String("effortrestart")) {
        // No message is ever sent, so no tokens are spent: only the process relaunch is checked.
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("cwd"), dir}, {QStringLiteral("model"), QStringLiteral("haiku")},
                                     {QStringLiteral("effort"), QStringLiteral("max")}});
        auto dumpArgs = [](const QString &label) {
            for (const QString &pid : QDir(QStringLiteral("/proc")).entryList(QDir::Dirs)) {
                QFile f(QStringLiteral("/proc/%1/cmdline").arg(pid));
                if (!f.open(QIODevice::ReadOnly))
                    continue;
                const QStringList args = QString::fromUtf8(f.readAll()).split(QChar(0));
                if (args.contains(QStringLiteral("stream-json")) && QFileInfo(QFile::symLinkTarget(QStringLiteral("/proc/%1/cwd").arg(pid))).fileName() == QLatin1String("it-effr")) {
                    const int e = int(args.indexOf(QStringLiteral("--effort")));
                    const int m = int(args.indexOf(QStringLiteral("--model")));
                    const int r = int(args.indexOf(QStringLiteral("--resume")));
                    logLine(label, QStringLiteral("pid %1 model=%2 effort=%3 resume=%4").arg(pid, m >= 0 ? args.value(m + 1) : QStringLiteral("-"),
                                                                                           e >= 0 ? args.value(e + 1) : QStringLiteral("(none)"),
                                                                                           r >= 0 ? args.value(r + 1) : QStringLiteral("-")));
                }
            }
        };
        QTimer::singleShot(4000, a, [a, dumpArgs] {
            dumpArgs(QStringLiteral("before"));
            logLine(QStringLiteral("test"), QStringLiteral("levels for haiku: [%1]; effort now '%2'").arg(a->effortLevels().join(QLatin1Char(',')), a->effort()));
            a->setModel(QStringLiteral("sonnet"));
            a->setEffort(QStringLiteral("xhigh"));
            logLine(QStringLiteral("test"), QStringLiteral("levels for sonnet: [%1]; effort now '%2'").arg(a->effortLevels().join(QLatin1Char(',')), a->effort()));
        });
        QTimer::singleShot(10000, &qapp, [&qapp, dumpArgs] { dumpArgs(QStringLiteral("after")); qapp.quit(); });
        timeoutSec = 30;
    } else if (scenario == QLatin1String("bypass")) {
        // orch-itest bypass <dir> [claude|cmd]: switch a running session to bypass / yolo mid-turn. Pending and later prompts
        // in that turn are approved; Claude Code then relaunches with --resume on the same session (prompt cache kept).
        timeoutSec = 180;
        const bool cmd = args.value(3) == QLatin1String("cmd");
        static QString bypassMode;
        bypassMode = cmd ? QStringLiteral("yolo") : QStringLiteral("bypassPermissions");
        Agent *a = app->createAgent({{QStringLiteral("engine"), cmd ? QStringLiteral("cmd") : QStringLiteral("claude")}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), cmd ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku")},
                                     {QStringLiteral("permissionMode"), cmd ? QStringLiteral("ask") : QStringLiteral("default")},
                                     {QStringLiteral("prompt"), QStringLiteral(
                                          "Test: use your shell tool to run `touch one.txt`, then in a second, separate shell call run `touch two.txt`. "
                                          "Then reply with just: done")}});
        static int prompts = 0, turns = 0;
        static QString sessionBefore;
        static qint64 relaunchedAtMs = 0;
        auto launchArgs = [dir] {
            for (const QString &pid : QDir(QStringLiteral("/proc")).entryList(QDir::Dirs)) {
                QFile f(QStringLiteral("/proc/%1/cmdline").arg(pid));
                if (!f.open(QIODevice::ReadOnly))
                    continue;
                const QStringList args = QString::fromUtf8(f.readAll()).split(QChar(0));
                if (args.contains(QStringLiteral("stream-json")) && QFile::symLinkTarget(QStringLiteral("/proc/%1/cwd").arg(pid)) == dir) {
                    const int m = int(args.indexOf(QStringLiteral("--permission-mode")));
                    const int r = int(args.indexOf(QStringLiteral("--resume")));
                    return QStringLiteral("pid %1 permission-mode=%2 resume=%3").arg(pid, m >= 0 ? args.value(m + 1) : QStringLiteral("-"),
                                                                                    r >= 0 ? args.value(r + 1) : QStringLiteral("-"));
                }
            }
            return QStringLiteral("(no process)");
        };
        QObject::connect(a, &Agent::permissionRequested, &qapp, [a](const QString &) {
            if (++prompts == 1) {
                logLine(QStringLiteral("test"), QStringLiteral(">>> first prompt: switching to %1 instead of answering it").arg(bypassMode));
                sessionBefore = a->sessionId();
                a->setPermissionMode(bypassMode);
            }
        });
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, a, dir, launchArgs](const QString &) {
            ++turns;
            logLine(QStringLiteral("test"), QStringLiteral("turn %1 done: prompts so far %2; files one=%3 two=%4 three=%5; %6")
                                                .arg(turns).arg(prompts).arg(QFileInfo::exists(dir + QStringLiteral("/one.txt")))
                                                .arg(QFileInfo::exists(dir + QStringLiteral("/two.txt"))).arg(QFileInfo::exists(dir + QStringLiteral("/three.txt")))
                                                .arg(launchArgs()));
            if (turns == 1) {
                QTimer::singleShot(8000, a, [a, launchArgs] {
                    relaunchedAtMs = QDateTime::currentMSecsSinceEpoch();
                    logLine(QStringLiteral("test"), QStringLiteral("after the relaunch: %1; mode %2; same session %3")
                                                        .arg(launchArgs(), a->permissionMode()).arg(a->sessionId() == sessionBefore));
                    a->send(QStringLiteral("Test: use your shell tool to run `touch three.txt`, then reply with just: done"));
                });
                return;
            }
            QFile f(AgentUtil::findClaudeTranscript(a->sessionId()));
            if (f.open(QIODevice::ReadOnly)) {
                while (!f.atEnd()) {
                    const QJsonObject o = QJsonDocument::fromJson(f.readLine()).object();
                    const QJsonObject u = o.value(QStringLiteral("message")).toObject().value(QStringLiteral("usage")).toObject();
                    if (o.value(QStringLiteral("type")).toString() != QLatin1String("assistant") || u.isEmpty()
                        || QDateTime::fromString(o.value(QStringLiteral("timestamp")).toString(), Qt::ISODate).toMSecsSinceEpoch() < relaunchedAtMs)
                        continue;
                    logLine(QStringLiteral("test"), QStringLiteral("first call after relaunch: cache read %1, cache write %2, uncached input %3")
                                                        .arg(u.value(QStringLiteral("cache_read_input_tokens")).toInt())
                                                        .arg(u.value(QStringLiteral("cache_creation_input_tokens")).toInt())
                                                        .arg(u.value(QStringLiteral("input_tokens")).toInt()));
                    break;
                }
            }
            logLine(QStringLiteral("test"), QStringLiteral("RESULT: %1 (expected exactly 1 permission prompt, all three files)")
                                                .arg(prompts == 1 && QFileInfo::exists(dir + QStringLiteral("/three.txt")) ? QStringLiteral("PASS") : QStringLiteral("FAIL")));
            QTimer::singleShot(1000, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("handover-a")) {
        // orch-itest handover-a <dir>: agents mid-task (prompts pending, a command running) until `handover-b <dir>`
        // takes them over live. Run both with the same XDG_RUNTIME_DIR / XDG_DATA_HOME (an isolated one).
        timeoutSec = 600;
        g_autoAllow = false;
        static Handover::Server server([app](QList<int> *fds) { return app->buildHandover(fds); }, [] { QCoreApplication::quit(); });
        server.listen();
        app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("role"), QStringLiteral("orchestrator")},
                          {QStringLiteral("name"), QStringLiteral("asker")}, {QStringLiteral("cwd"), dir},
                          {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("default")},
                          {QStringLiteral("confirmSpawns"), false},
                          {QStringLiteral("prompt"), QStringLiteral(
                               "Test, do exactly this: 1) use the Bash tool to run `touch one.txt`. 2) call the MCP tool mcp__orchestrator__list_agents "
                               "(not the built-in ListAgents). "
                               "3) use the Bash tool to run `touch two.txt`. Then reply with just: done")}});
        app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("name"), QStringLiteral("runner")}, {QStringLiteral("cwd"), dir},
                          {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("bypassPermissions")},
                          {QStringLiteral("prompt"), QStringLiteral("Test: use the Bash tool to run `sleep 15 && touch slow.txt` (in the foreground), then reply with just: done")}});
        app->createAgent({{QStringLiteral("engine"), QStringLiteral("cmd")}, {QStringLiteral("name"), QStringLiteral("cmder")}, {QStringLiteral("cwd"), dir},
                          {QStringLiteral("model"), QStringLiteral(CHEAP_CMD_MODEL)}, {QStringLiteral("permissionMode"), QStringLiteral("ask")},
                          {QStringLiteral("prompt"), QStringLiteral(
                               "Test: use your shell tool to run `touch cmd-one.txt`, then in a second, separate shell call run "
                               "`touch cmd-two.txt`. Then reply with just: done")}});
    } else if (scenario == QLatin1String("handover-relay")) {
        // Takes over from `handover-a`, touches nothing, and hands over again to `handover-b` (a second hop:
        // processes and connections this instance itself adopted).
        timeoutSec = 600;
        g_autoAllow = false;
        static Handover::Server server([app](QList<int> *fds) { return app->buildHandover(fds); }, [] { QCoreApplication::quit(); });
        server.listen();
    } else if (scenario == QLatin1String("handover-b")) {
        timeoutSec = 240;
        static QHash<QString, QString> sessions;
        QTimer::singleShot(1500, &qapp, [app] {
            for (Agent *a : app->agents()->agents()) {
                QStringList pending;
                for (const auto &it : a->transcript()->items())
                    if (it.kind == QLatin1String("permission") && it.permissionState == QLatin1String("pending"))
                        pending << it.requestId;
                logLine(QStringLiteral("test"), QStringLiteral("adopted %1: %2 · %3, %4 transcript items, %5 pending prompt(s)")
                                                    .arg(a->name(), a->status(), a->statusText())
                                                    .arg(a->transcript()->count()).arg(pending.size()));
                for (const QString &rid : pending) {
                    logLine(QStringLiteral("test"), QStringLiteral(">>> %1: approving the prompt taken over (%2)").arg(a->name(), rid));
                    a->respondPermission(rid, QStringLiteral("allow"));
                }
            }
        });
        auto check = [&qapp, app, dir] {
            QStringList files;
            bool ok = true;
            for (const char *f : {"one.txt", "two.txt", "slow.txt", "cmd-one.txt", "cmd-two.txt"}) {
                const bool there = QFileInfo::exists(dir + QLatin1Char('/') + QLatin1String(f));
                ok &= there;
                files << QStringLiteral("%1=%2").arg(QLatin1String(f)).arg(there);
            }
            bool mcp = false, sameSessions = true, busy = false;
            for (Agent *x : app->agents()->agents()) {
                sameSessions &= sessions.value(x->id()) == x->sessionId();
                busy |= x->isBusy();
                for (const auto &it : x->transcript()->items())
                    mcp |= it.kind == QLatin1String("tool") && it.toolName.contains(QLatin1String("list_agents")) && it.toolStatus == QLatin1String("done");
            }
            logLine(QStringLiteral("test"), QStringLiteral("files: %1; mcp list_agents over the adopted link: %2; same sessions: %3; any busy: %4")
                                                .arg(files.join(QLatin1Char(' '))).arg(mcp).arg(sameSessions).arg(busy));
            if (ok && !busy) {
                logLine(QStringLiteral("test"), QStringLiteral("RESULT: %1").arg(mcp && sameSessions ? QStringLiteral("PASS") : QStringLiteral("FAIL")));
                QTimer::singleShot(1000, &qapp, &QCoreApplication::quit);
            }
        };
        QTimer::singleShot(0, &qapp, [&qapp, app, check] { // right after the roster was adopted
            for (Agent *a : app->agents()->agents()) {
                sessions.insert(a->id(), a->sessionId());
                QObject::connect(a, &Agent::turnFinished, &qapp, [check](const QString &) { QTimer::singleShot(500, check); });
            }
        });
    } else if (scenario == QLatin1String("inherit")) {
        // orch-itest inherit <dir>: workers inherit / follow their orchestrator's permission mode (no processes, no model calls).
        auto make = [app, dir](const QString &engine, const QString &role, const QString &model, const QString &mode, const QString &parent) {
            Agent::Options o;
            o.engine = engine;
            o.role = role;
            o.cwd = dir;
            o.model = model;
            o.permissionMode = mode;
            o.parentId = parent;
            return app->spawn(o, false);
        };
        Agent *orch = make(QStringLiteral("claude"), QStringLiteral("orchestrator"), QStringLiteral("sonnet"), QStringLiteral("auto"), {});
        int fails = 0;
        auto expect = [&fails](const QString &what, const QString &got, const QString &want) {
            fails += got != want;
            logLine(QStringLiteral("test"), QStringLiteral("%1 %2: %3 (want %4)").arg(got == want ? QStringLiteral("ok  ") : QStringLiteral("FAIL"), what, got, want));
        };
        OrchestrationHub *hub = app->hub();
        expect(QStringLiteral("auto → claude/sonnet"), hub->inheritedPermissionMode(orch, QStringLiteral("claude"), QStringLiteral("sonnet")), QStringLiteral("auto"));
        expect(QStringLiteral("auto → claude/haiku"), hub->inheritedPermissionMode(orch, QStringLiteral("claude"), QStringLiteral("haiku")), QStringLiteral("acceptEdits"));
        expect(QStringLiteral("auto → cmd"), hub->inheritedPermissionMode(orch, QStringLiteral("cmd"), QStringLiteral(CHEAP_CMD_MODEL)), QStringLiteral("accept-edits"));
        Agent *follower = make(QStringLiteral("claude"), QStringLiteral("worker"), QStringLiteral("sonnet"), QStringLiteral("auto"), orch->id());
        Agent *cmdWorker = make(QStringLiteral("cmd"), QStringLiteral("worker"), QStringLiteral(CHEAP_CMD_MODEL), QStringLiteral("accept-edits"), orch->id());
        Agent *strict = make(QStringLiteral("claude"), QStringLiteral("worker"), QStringLiteral("sonnet"), QStringLiteral("plan"), orch->id());
        Agent *other = make(QStringLiteral("claude"), QStringLiteral("standalone"), QStringLiteral("sonnet"), QStringLiteral("default"), {});
        orch->setPermissionMode(QStringLiteral("bypassPermissions"));
        expect(QStringLiteral("→ bypass: claude follower"), follower->permissionMode(), QStringLiteral("bypassPermissions"));
        expect(QStringLiteral("→ bypass: cmd follower"), cmdWorker->permissionMode(), QStringLiteral("yolo"));
        expect(QStringLiteral("→ bypass: stricter worker keeps its mode"), strict->permissionMode(), QStringLiteral("plan"));
        expect(QStringLiteral("→ bypass: unrelated agent"), other->permissionMode(), QStringLiteral("default"));
        follower->setPermissionMode(QStringLiteral("acceptEdits")); // the user sets one worker by hand
        orch->setPermissionMode(QStringLiteral("default"));
        expect(QStringLiteral("→ default: cmd follower"), cmdWorker->permissionMode(), QStringLiteral("ask"));
        expect(QStringLiteral("→ default: hand-set worker capped"), follower->permissionMode(), QStringLiteral("default"));
        expect(QStringLiteral("→ default: stricter worker"), strict->permissionMode(), QStringLiteral("plan"));
        logLine(QStringLiteral("test"), QStringLiteral("RESULT: %1").arg(fails ? QStringLiteral("FAIL") : QStringLiteral("PASS")));
        return fails ? 1 : 0;
    } else if (scenario == QLatin1String("goal")) {
        timeoutSec = 400;
        const QString id = app->goals()->startGoal({{QStringLiteral("objective"), QStringLiteral(
                                                        "Create the files one.txt, two.txt and three.txt containing the words one, two and three. Do exactly ONE file per turn "
                                                        "(end your turn after each file), then verify all three exist and complete the goal.")},
                                                    {QStringLiteral("cwd"), dir}, {QStringLiteral("engine"), QStringLiteral("claude")},
                                                    {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("acceptEdits")},
                                                    {QStringLiteral("maxTurns"), 8}});
        QObject::connect(app->goals(), &Goals::goalChanged, &qapp, [&qapp, app, id](const QString &gid) {
            if (gid != id)
                return;
            const QVariantMap g = app->goals()->goal(id);
            QStringList todos;
            for (const QVariant &v : g.value(QStringLiteral("todos")).toList())
                todos << QStringLiteral("%1:%2").arg(v.toMap().value(QStringLiteral("id")).toString(), v.toMap().value(QStringLiteral("status")).toString());
            logLine(QStringLiteral("goal"), QStringLiteral("%1 turn %2/%3 %4/%5 [%6] %7").arg(g.value(QStringLiteral("status")).toString())
                                                .arg(g.value(QStringLiteral("turns")).toInt()).arg(g.value(QStringLiteral("maxTurns")).toInt())
                                                .arg(g.value(QStringLiteral("done")).toInt()).arg(g.value(QStringLiteral("total")).toInt())
                                                .arg(todos.join(QLatin1Char(' ')), g.value(QStringLiteral("statusReason")).toString()));
            const QString st = g.value(QStringLiteral("status")).toString();
            if (st == QLatin1String("done") || st == QLatin1String("paused")) {
                static bool q = false;
                if (!q) {
                    q = true;
                    logLine(QStringLiteral("summary"), oneLine(g.value(QStringLiteral("summary")).toString(), 200));
                    QTimer::singleShot(4000, &qapp, [&qapp, app, id] { app->goals()->deleteGoal(id); qapp.quit(); });
                }
            }
        });
    } else if (scenario == QLatin1String("goalquit") || scenario == QLatin1String("goalresume")) {
        // goalquit <dir>: start a goal, quit during its 2nd turn. goalresume <dir>: Resume all → the goal carries on.
        timeoutSec = 300;
        auto logGoal = [app](const QString &gid) {
            const QVariantMap g = app->goals()->goal(gid);
            QStringList todos;
            for (const QVariant &v : g.value(QStringLiteral("todos")).toList())
                todos << QStringLiteral("%1:%2").arg(v.toMap().value(QStringLiteral("id")).toString(), v.toMap().value(QStringLiteral("status")).toString());
            logLine(QStringLiteral("goal"), QStringLiteral("%1 turn %2 [%3] %4").arg(g.value(QStringLiteral("status")).toString()).arg(g.value(QStringLiteral("turns")).toInt())
                                                .arg(todos.join(QLatin1Char(' ')), g.value(QStringLiteral("statusReason")).toString()));
            return g.value(QStringLiteral("status")).toString();
        };
        if (scenario == QLatin1String("goalquit")) {
            const QString id = app->goals()->startGoal({{QStringLiteral("objective"), QStringLiteral(
                                                            "Create the files one.txt, two.txt and three.txt containing the words one, two and three. Do exactly ONE file per turn "
                                                            "(end your turn after each file), then verify all three exist and complete the goal.")},
                                                        {QStringLiteral("cwd"), dir}, {QStringLiteral("engine"), QStringLiteral("claude")},
                                                        {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("acceptEdits")},
                                                        {QStringLiteral("maxTurns"), 8}});
            QObject::connect(app->goals(), &Goals::goalChanged, &qapp, [&qapp, app, id, logGoal](const QString &gid) {
                if (gid != id)
                    return;
                logGoal(gid);
                const QVariantMap g = app->goals()->goal(id);
                Agent *a = app->agentById(g.value(QStringLiteral("agentId")).toString());
                static bool quitting = false;
                if (!quitting && g.value(QStringLiteral("turns")).toInt() >= 1 && a) {
                    quitting = true;
                    QTimer::singleShot(1200, &qapp, [&qapp, a] {
                        logLine(QStringLiteral("test"), QStringLiteral("quitting while %1 is %2").arg(a->name(), a->status()));
                        qapp.quit();
                    });
                }
            });
        } else {
            QTimer::singleShot(500, &qapp, [&qapp, app, logGoal] {
                logLine(QStringLiteral("test"), QStringLiteral("lastSession %1").arg(QString::fromUtf8(QJsonDocument::fromVariant(app->lastSession()).toJson(QJsonDocument::Compact))));
                const QVariantList gs = app->goals()->goals();
                if (gs.isEmpty()) {
                    qapp.exit(1);
                    return;
                }
                const QString id = gs.first().toMap().value(QStringLiteral("id")).toString();
                logGoal(id);
                QObject::connect(app->goals(), &Goals::goalChanged, &qapp, [&qapp, app, id, logGoal](const QString &gid) {
                    if (gid != id)
                        return;
                    const QString st = logGoal(gid);
                    static bool q = false;
                    if (!q && (st == QLatin1String("done") || st == QLatin1String("paused"))) {
                        q = true;
                        QTimer::singleShot(3000, &qapp, [&qapp, app, id] { app->goals()->deleteGoal(id); qapp.quit(); });
                    }
                });
                app->resumeAll();
            });
        }
    } else if (scenario == QLatin1String("goalpar")) {
        // orch-itest goalpar <dir> [claude|cmd]: parallel-blocks goal; workers are fresh agents per todo.
        timeoutSec = 600;
        const QString workerEngine = args.value(3, QStringLiteral("claude"));
        const QString id = app->goals()->startGoal({{QStringLiteral("objective"), QStringLiteral(
                                                        "In this directory create: add.py defining add(a, b); mul.py defining mul(a, b); then calc.py that imports both "
                                                        "and prints add(2, 3) and mul(2, 3) on two lines; then run `python3 calc.py` and check it prints 5 and 6. "
                                                        "Keep every file tiny. TEST RUN: don't ask the user anything.")},
                                                    {QStringLiteral("cwd"), dir}, {QStringLiteral("engine"), QStringLiteral("claude")},
                                                    {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("acceptEdits")},
                                                    {QStringLiteral("parallel"), true}, {QStringLiteral("maxParallel"), 3},
                                                    {QStringLiteral("workerEngine"), workerEngine},
                                                    {QStringLiteral("workerModel"), workerEngine == QLatin1String("cmd") ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku")},
                                                    {QStringLiteral("maxTurns"), 12}});
        QObject::connect(app->goals(), &Goals::goalChanged, &qapp, [&qapp, app, id, dir](const QString &gid) {
            if (gid != id)
                return;
            const QVariantMap g = app->goals()->goal(id);
            QStringList todos;
            for (const QVariant &v : g.value(QStringLiteral("todos")).toList()) {
                const QVariantMap t = v.toMap();
                todos << QStringLiteral("b%1#%2:%3").arg(t.value(QStringLiteral("block")).toInt()).arg(t.value(QStringLiteral("id")).toString(), t.value(QStringLiteral("status")).toString());
            }
            static QString last;
            const QString line = QStringLiteral("%1 turn %2 block %3%4 [%5] %6").arg(g.value(QStringLiteral("status")).toString()).arg(g.value(QStringLiteral("turns")).toInt())
                                     .arg(g.value(QStringLiteral("block")).toInt()).arg(g.value(QStringLiteral("awaitingLead")).toBool() ? QStringLiteral(" (lead reviewing)") : QString())
                                     .arg(todos.join(QLatin1Char(' ')), g.value(QStringLiteral("statusReason")).toString());
            if (line != last)
                logLine(QStringLiteral("goal"), last = line);
            const QString st = g.value(QStringLiteral("status")).toString();
            static bool q = false;
            if (!q && (st == QLatin1String("done") || st == QLatin1String("paused"))) {
                q = true;
                logLine(QStringLiteral("test"), QStringLiteral("context: %1 chars; files: %2").arg(g.value(QStringLiteral("context")).toString().size())
                                                    .arg(QDir(dir).entryList({QStringLiteral("*.py")}).join(QLatin1Char(' '))));
                // Each worker's first model call: how much of its prompt came from the cache.
                for (const QVariant &v : g.value(QStringLiteral("todos")).toList()) {
                    const QVariantMap t = v.toMap();
                    Agent *w = app->agentById(t.value(QStringLiteral("agentId")).toString());
                    if (!w || w->engine() != QLatin1String("claude"))
                        continue;
                    QFile f(AgentUtil::findClaudeTranscript(w->sessionId()));
                    if (!f.open(QIODevice::ReadOnly))
                        continue;
                    while (!f.atEnd()) {
                        const QJsonObject o = QJsonDocument::fromJson(f.readLine()).object();
                        const QJsonObject u = o.value(QStringLiteral("message")).toObject().value(QStringLiteral("usage")).toObject();
                        if (o.value(QStringLiteral("type")).toString() != QLatin1String("assistant") || u.value(QStringLiteral("cache_read_input_tokens")).toInt() + u.value(QStringLiteral("cache_creation_input_tokens")).toInt() == 0)
                            continue;
                        logLine(QStringLiteral("test"), QStringLiteral("worker #%1 (block %2) first call: cache read %3, cache write %4 · %5")
                                                            .arg(t.value(QStringLiteral("id")).toString()).arg(t.value(QStringLiteral("block")).toInt())
                                                            .arg(u.value(QStringLiteral("cache_read_input_tokens")).toInt()).arg(u.value(QStringLiteral("cache_creation_input_tokens")).toInt())
                                                            .arg(o.value(QStringLiteral("timestamp")).toString().mid(11, 8)));
                        break;
                    }
                }
                logLine(QStringLiteral("summary"), oneLine(g.value(QStringLiteral("summary")).toString(), 300));
                QTimer::singleShot(3000, &qapp, [&qapp, app, id] { app->goals()->deleteGoal(id); qapp.quit(); });
            }
        });
    } else if (scenario == QLatin1String("goalteam")) {
        // orch-itest goalteam <dir> [claude|cmd]: a parallel goal's lead and worker talk: the worker asks the lead mid-todo,
        // and after the block the lead messages the (parked) worker, which wakes up and answers.
        timeoutSec = 600;
        const QString workerEngine = args.value(3, QStringLiteral("claude"));
        const QString id = app->goals()->startGoal({{QStringLiteral("objective"), QStringLiteral(
                                                        "TEST of the team tools; keep everything tiny and don't ask the user anything. Plan exactly ONE todo, in block 1, with "
                                                        "the brief: 'Create river.txt containing one line: the name of a river. You don't know which river: before writing, "
                                                        "ask the lead with the ask tool (to=\"lead\") and write exactly what it answers.' When the worker asks you, answer "
                                                        "with the reply tool: \"Danube\". After the block report, send the worker (its id is in goal_status) the message "
                                                        "'Which line did you write?' with send_message and end your turn. When its answer arrives, check river.txt says "
                                                        "Danube and call goal_complete.")},
                                                    {QStringLiteral("cwd"), dir}, {QStringLiteral("engine"), QStringLiteral("claude")},
                                                    {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("acceptEdits")},
                                                    {QStringLiteral("parallel"), true}, {QStringLiteral("maxParallel"), 1},
                                                    {QStringLiteral("workerEngine"), workerEngine},
                                                    {QStringLiteral("workerModel"), workerEngine == QLatin1String("cmd") ? QStringLiteral(CHEAP_CMD_MODEL) : QStringLiteral("haiku")},
                                                    {QStringLiteral("maxTurns"), 12}});
        QObject::connect(app->goals(), &Goals::goalChanged, &qapp, [&qapp, app, id, dir](const QString &gid) {
            if (gid != id)
                return;
            const QVariantMap g = app->goals()->goal(id);
            const QString st = g.value(QStringLiteral("status")).toString();
            static bool q = false;
            if (q || (st != QLatin1String("done") && st != QLatin1String("paused")))
                return;
            q = true;
            QFile f(dir + QStringLiteral("/river.txt"));
            logLine(QStringLiteral("test"), QStringLiteral("goal %1 (%2) · river.txt: %3").arg(st, g.value(QStringLiteral("statusReason")).toString(),
                                                                                          f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QStringLiteral("(missing)")));
            QStringList kinds;
            for (int i = 0; i < app->comms()->count(); ++i) {
                const QVariantMap m = app->comms()->get(i);
                kinds << QStringLiteral("%1→%2:%3").arg(m.value(QStringLiteral("fromName")).toString().section(QStringLiteral(" · "), 0, 0),
                                                        m.value(QStringLiteral("toName")).toString().section(QStringLiteral(" · "), 0, 0),
                                                        m.value(QStringLiteral("kind")).toString());
            }
            logLine(QStringLiteral("test"), QStringLiteral("comms: ") + kinds.join(QStringLiteral(", ")));
            QTimer::singleShot(3000, &qapp, [&qapp, app, id] {
                for (Agent *a : app->agents()->agents())
                    a->stop();
                app->goals()->deleteGoal(id);
                QTimer::singleShot(1500, &qapp, &QCoreApplication::quit);
            });
        });
    } else if (scenario == QLatin1String("automode")) {
        // orch-itest automode <dir>: Claude Code "auto" permission mode. Sonnet supports it (no prompts expected for safe
        // actions); Haiku doesn't (Claude Code falls back to asking; the app says so).
        timeoutSec = 180;
        static int finished = 0;
        for (const QString &model : {QStringLiteral("sonnet"), QStringLiteral("haiku")}) {
            const QString sub = dir + QLatin1Char('/') + model;
            QDir().mkpath(sub);
            Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("name"), QStringLiteral("auto-") + model},
                                         {QStringLiteral("cwd"), sub}, {QStringLiteral("model"), model}, {QStringLiteral("permissionMode"), QStringLiteral("auto")},
                                         {QStringLiteral("prompt"), QStringLiteral("Create the file x.txt containing hi using your Write tool, then run the shell command `ls -la`. "
                                                                                   "Reply with just: done")}});
            QObject::connect(a, &Agent::permissionModeChanged, &qapp, [a] { logLine(QStringLiteral("test"), QStringLiteral("%1 mode now %2").arg(a->name(), a->permissionMode())); });
            QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, a, sub] {
                logLine(QStringLiteral("test"), QStringLiteral("%1 finished in mode %2; x.txt exists: %3").arg(a->name(), a->permissionMode()).arg(QFileInfo::exists(sub + QStringLiteral("/x.txt"))));
                if (++finished >= 2)
                    QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
            });
        }
    } else if (scenario == QLatin1String("poweroff")) {
        // orch-itest poweroff <dir>: arm "power off when finished" (dry run), let a Haiku agent finish a task,
        // check it waits, settles, counts down, and quits the app; the helper logs the command instead of running it.
        timeoutSec = 120;
        qputenv("ORCH_POWER_DRY_RUN", "1");
        qputenv("ORCH_POWER_DRY_RUN_LOG", (dir + QStringLiteral("/power.log")).toLocal8Bit());
        app->power()->setTimings(3, 4);
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("name"), QStringLiteral("finisher")}, {QStringLiteral("cwd"), dir},
                                     {QStringLiteral("model"), QStringLiteral("haiku")}, {QStringLiteral("permissionMode"), QStringLiteral("acceptEdits")},
                                     {QStringLiteral("prompt"), QStringLiteral("Run the shell command `sleep 6` and then reply with just: finished")}});
        Q_UNUSED(a)
        app->power()->arm({{QStringLiteral("action"), QStringLiteral("poweroff")}});
        QObject::connect(app->power(), &PowerManager::changed, &qapp, [app] {
            static QString last;
            QStringList b;
            for (const QVariant &v : app->power()->blockers())
                b << v.toMap().value(QStringLiteral("kind")).toString() + QLatin1Char(':') + v.toMap().value(QStringLiteral("name")).toString();
            const QString line = QStringLiteral("%1 %2 [%3]").arg(app->power()->phase()).arg(app->power()->secondsLeft()).arg(b.join(QStringLiteral(", ")));
            if (line != last)
                logLine(QStringLiteral("power"), last = line);
        });
        QObject::connect(app->power(), &PowerManager::executed, &qapp, [](const QString &action, const QString &cmd) {
            logLine(QStringLiteral("power"), QStringLiteral("EXECUTE %1: %2").arg(action, cmd));
        });
        logLine(QStringLiteral("power"), QStringLiteral("capabilities %1").arg(QString::fromUtf8(QJsonDocument::fromVariant(app->power()->capabilities()).toJson(QJsonDocument::Compact))));
    } else if (scenario == QLatin1String("agile")) {
        // Expert agent proposes an update to its own expert; the test approves the card ("allow").
        timeoutSec = 150;
        const QString expertId = app->workspace()->saveExpert({{QStringLiteral("name"), QStringLiteral("ITest Agile")},
                                                               {QStringLiteral("prompt"), QStringLiteral("You write small text files.")}});
        Agent *a = app->createAgent({{QStringLiteral("engine"), QStringLiteral("claude")}, {QStringLiteral("cwd"), dir}, {QStringLiteral("expertId"), expertId},
                                     {QStringLiteral("model"), QStringLiteral("haiku")},
                                     {QStringLiteral("prompt"), QStringLiteral("TEST RUN: don't do any other work. Call propose_expert_update with summary 'Always end files with a newline' and "
                                                                               "upsert_skills containing one skill named 'file-endings' (description: 'Rules for ending text files', body: "
                                                                               "'Always end every text file with a single trailing newline.'). Then reply with the tool result.")}});
        QObject::connect(a, &Agent::turnFinished, &qapp, [&qapp, app, expertId](const QString &t) {
            const QVariantMap e = app->workspace()->expert(expertId);
            logLine(QStringLiteral("expert"), QStringLiteral("skills now: [%1]").arg(e.value(QStringLiteral("skills")).toStringList().join(QLatin1Char(','))));
            logLine(QStringLiteral("reply"), oneLine(t, 200));
            app->workspace()->deleteExpert(expertId);
            QTimer::singleShot(500, &qapp, &QCoreApplication::quit);
        });
    } else if (scenario == QLatin1String("usage")) {
        // Synthetic rate-limit readings: weekly window resetting in 30 h at 40% used, burning slowly.
        auto feed = [app](double h5, double d7, qint64 h5reset, qint64 d7reset) {
            app->updateClaudeUsage(QJsonObject{{QStringLiteral("status"), QStringLiteral("allowed")},
                                               {QStringLiteral("unifiedWindows"), QJsonObject{
                                                    {QStringLiteral("five_hour"), QJsonObject{{QStringLiteral("utilization"), h5}, {QStringLiteral("resetsAt"), h5reset}}},
                                                    {QStringLiteral("seven_day"), QJsonObject{{QStringLiteral("utilization"), d7}, {QStringLiteral("resetsAt"), d7reset}}}}}});
        };
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        feed(0.10, 0.40, now + 4 * 3600, now + 30 * 3600);
        auto show = [app](const QString &label) {
            const QVariantMap f = app->usageForecast()->forecast();
            logLine(label, QStringLiteral("%1 — %2").arg(f.value(QStringLiteral("status")).toString(), f.value(QStringLiteral("message")).toString()));
            const QVariantMap d7 = f.value(QStringLiteral("sevenDay")).toMap();
            logLine(label, QStringLiteral("  weekly used %1 rate %2/h projected %3").arg(d7.value(QStringLiteral("used")).toDouble())
                                .arg(d7.value(QStringLiteral("ratePerHour")).toDouble(), 0, 'f', 4).arg(d7.value(QStringLiteral("projected")).toDouble(), 0, 'f', 2));
        };
        show(QStringLiteral("idle-ish"));
        feed(0.95, 0.97, now + 3 * 3600, now + 5 * 24 * 3600);
        show(QStringLiteral("heavy"));
        return 0;
    } else if (scenario == QLatin1String("commssave")) {
        for (int i = 0; i < 3; ++i) {
            CommsMessage m;
            m.fromId = QStringLiteral("a1");
            m.fromName = QStringLiteral("orchestrator");
            m.toId = QStringLiteral("a2");
            m.toName = QStringLiteral("worker");
            m.text = QStringLiteral("persisted message %1").arg(i);
            m.kind = i == 2 ? QStringLiteral("question") : QStringLiteral("message");
            m.state = i == 2 ? QStringLiteral("pending") : QStringLiteral("delivered");
            app->comms()->append(m);
        }
        QTimer::singleShot(2500, &qapp, &QCoreApplication::quit);
        timeoutSec = 10;
    } else if (scenario == QLatin1String("commsload")) {
        QTimer::singleShot(500, &qapp, [&qapp, app] {
            for (int i = 0; i < app->comms()->count(); ++i) {
                const QVariantMap m = app->comms()->get(i);
                logLine(QStringLiteral("comms"), QStringLiteral("%1 %2 [%3/%4] %5").arg(m.value(QStringLiteral("msgId")).toString(), m.value(QStringLiteral("fromName")).toString(),
                                                                                       m.value(QStringLiteral("kind")).toString(), m.value(QStringLiteral("state")).toString(), m.value(QStringLiteral("text")).toString()));
            }
            logLine(QStringLiteral("comms"), QStringLiteral("open questions: %1").arg(app->comms()->openQuestions()));
            qapp.quit();
        });
        timeoutSec = 10;
    } else if (scenario == QLatin1String("cmdusage")) {
        QObject::connect(app->cmdUsage(), &CmdUsage::refreshingChanged, &qapp, [&qapp, app] {
            if (app->cmdUsage()->refreshing())
                return;
            logLine(QStringLiteral("cmdusage"), QString::fromUtf8(QJsonDocument::fromVariant(app->cmdUsage()->usage()).toJson(QJsonDocument::Compact)));
            QTimer::singleShot(2000, &qapp, &QCoreApplication::quit);
        });
        app->cmdUsage()->refresh();
        timeoutSec = 45;
    } else if (scenario == QLatin1String("scan")) {
        QObject::connect(app->scanner(), &SessionScanner::changed, &qapp, [&qapp, app] {
            for (const QVariant &v : app->scanner()->liveSessions())
                logLine(QStringLiteral("live"), oneLine(QString::fromUtf8(QJsonDocument::fromVariant(v).toJson(QJsonDocument::Compact)), 400));
            int n = 0;
            for (const QVariant &v : app->scanner()->recentSessions())
                if (n++ < 6)
                    logLine(QStringLiteral("recent"), oneLine(QString::fromUtf8(QJsonDocument::fromVariant(v).toJson(QJsonDocument::Compact)), 300));
            logLine(QStringLiteral("scan"), QStringLiteral("%1 live, %2 recent").arg(app->scanner()->liveSessions().size()).arg(app->scanner()->recentSessions().size()));
            qapp.quit();
        });
        app->scanner()->refresh();
        timeoutSec = 30;
    } else {
        std::fprintf(stderr, "usage: orch-itest cc|cmd|orch|cursor|cursororch|scan <dir> [orchEngine] [workerEngine]\n");
        return 2;
    }

    QTimer::singleShot(timeoutSec * 1000, &qapp, [&qapp] {
        logLine(QStringLiteral("test"), QStringLiteral("TIMEOUT"));
        qapp.exit(3);
    });
    return qapp.exec();
}
