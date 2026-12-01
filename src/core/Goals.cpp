#include "Goals.h"
#include "EngineCatalog.h"
#include "AppController.h"
#include "Handover.h"
#include "OrchestrationHub.h"
#include <climits>
#include <QFileInfo>
#include "AgentUtil.h"
#include "BoxFs.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

Goals::Goals(AppController *app)
    : QObject(app)
    , m_app(app)
{
    load();
    // Goal agents come back with the restored roster (after this constructor runs): attach as they appear.
    connect(m_app->agents(), &AgentListModel::countChanged, this, &Goals::attachAgents);
}

void Goals::attachAgents()
{
    for (const Goal &g : std::as_const(m_goals)) {
        if (Agent *a = m_app->agentById(g.agentId))
            watch(a, g.id);
        for (const Todo &t : g.todos)
            if (t.status == QLatin1String("in_progress"))
                if (Agent *w = m_app->agentById(t.agentId))
                    watchWorker(w, g.id, t.id);
    }
}

QString Goals::dir() const
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/.local/share/Orchestrator");
    const QString d = base + QStringLiteral("/goals");
    QDir().mkpath(d);
    return d;
}

Goals::Goal *Goals::find(const QString &id)
{
    for (Goal &g : m_goals)
        if (g.id == id)
            return &g;
    return nullptr;
}

const Goals::Goal *Goals::find(const QString &id) const
{
    for (const Goal &g : m_goals)
        if (g.id == id)
            return &g;
    return nullptr;
}

Goals::Goal *Goals::byAgent(const QString &agentId)
{
    for (Goal &g : m_goals)
        if (g.agentId == agentId && g.status != QLatin1String("stopped"))
            return &g;
    return nullptr;
}

QVariantMap Goals::toMap(const Goal &g) const
{
    QVariantList todos;
    int done = 0, total = 0;
    for (const Todo &t : g.todos) {
        todos << QVariantMap{{QStringLiteral("id"), t.id}, {QStringLiteral("text"), t.text}, {QStringLiteral("status"), t.status},
                             {QStringLiteral("note"), t.note}, {QStringLiteral("byUser"), t.byUser}, {QStringLiteral("block"), t.block},
                             {QStringLiteral("brief"), t.brief}, {QStringLiteral("files"), t.files}, {QStringLiteral("agentId"), t.agentId},
                             {QStringLiteral("report"), t.report}};
        if (t.status != QLatin1String("dropped"))
            ++total;
        if (t.status == QLatin1String("done"))
            ++done;
    }
    return {{QStringLiteral("id"), g.id},
            {QStringLiteral("objective"), g.objective},
            {QStringLiteral("projectPath"), g.projectPath},
            {QStringLiteral("agentId"), g.agentId},
            {QStringLiteral("status"), g.status},
            {QStringLiteral("statusReason"), g.statusReason},
            {QStringLiteral("todos"), todos},
            {QStringLiteral("done"), done},
            {QStringLiteral("total"), total},
            {QStringLiteral("turns"), g.turns},
            {QStringLiteral("maxTurns"), g.maxTurns},
            {QStringLiteral("summary"), g.summary},
            {QStringLiteral("parallel"), g.parallel},
            {QStringLiteral("maxParallel"), g.maxParallel},
            {QStringLiteral("workerEngine"), g.workerEngine},
            {QStringLiteral("workerModel"), g.workerModel},
            {QStringLiteral("workerEffort"), g.workerEffort},
            {QStringLiteral("context"), g.context},
            {QStringLiteral("contextFiles"), g.contextFiles},
            {QStringLiteral("block"), g.parallel ? currentBlock(g) : 0},
            {QStringLiteral("awaitingLead"), g.awaitingLead},
            {QStringLiteral("createdAt"), g.createdAt},
            {QStringLiteral("updatedAt"), g.updatedAt}};
}

QVariantList Goals::goals() const
{
    QVariantList out;
    for (const Goal &g : m_goals)
        out << toMap(g);
    return out;
}

QVariantMap Goals::goal(const QString &id) const
{
    const Goal *g = find(id);
    return g ? toMap(*g) : QVariantMap();
}

QString Goals::goalForAgent(const QString &agentId) const
{
    for (const Goal &g : m_goals)
        if (g.agentId == agentId)
            return g.id;
    return {};
}

QStringList Goals::agentIds(const QString &goalId) const
{
    QStringList out;
    if (const Goal *g = find(goalId)) {
        out << g->agentId;
        for (const Todo &t : g->todos)
            if (!t.agentId.isEmpty() && !out.contains(t.agentId))
                out << t.agentId;
    }
    return out;
}

void Goals::changed(const Goal &g)
{
    save(g);
    emit goalChanged(g.id);
    emit goalsChanged();
}

void Goals::setStatus(Goal &g, const QString &status, const QString &reason)
{
    if (status != QLatin1String("paused"))
        g.interruptedByRestart = false;
    g.status = status;
    g.statusReason = reason;
    g.updatedAt = QDateTime::currentDateTime();
    changed(g);
}

QString Goals::startGoal(const QVariantMap &opts)
{
    const QString objective = opts.value(QStringLiteral("objective")).toString().trimmed();
    if (objective.isEmpty())
        return {};
    Goal g;
    g.id = QStringLiteral("goal-") + QUuid::createUuid().toString(QUuid::Id128).left(8);
    g.objective = objective;
    g.maxTurns = qBound(1, opts.value(QStringLiteral("maxTurns"), 30).toInt(), 500);
    g.parallel = opts.value(QStringLiteral("parallel")).toBool();
    g.maxParallel = qBound(1, opts.value(QStringLiteral("maxParallel"), 3).toInt(), 8);
    g.workerEngine = opts.value(QStringLiteral("workerEngine")).toString();
    g.workerModel = opts.value(QStringLiteral("workerModel")).toString();
    g.workerEffort = opts.value(QStringLiteral("workerEffort")).toString();
    g.createdAt = g.updatedAt = QDateTime::currentDateTime();
    m_goals << g;
    const QString goalId = g.id;

    QVariantMap a{{QStringLiteral("role"), QStringLiteral("goal")},
                  {QStringLiteral("cwd"), opts.value(QStringLiteral("cwd"), m_app->defaultCwd())},
                  {QStringLiteral("name"), opts.value(QStringLiteral("name"), QStringLiteral("goal"))},
                  {QStringLiteral("prompt"), g.parallel
                       ? QStringLiteral("GOAL: %1\n\nYou lead this goal in parallel-blocks mode. Explore what's relevant first (read the key files once), "
                                        "then share what every worker needs with goal_set_context and plan the todos in blocks with goal_set_todos "
                                        "(each with a brief and files). End your turn when the plan is ready: the first block starts then.").arg(objective)
                       : QStringLiteral("GOAL: %1\n\nStart by exploring what's relevant, then break the goal down into a todo list with "
                                        "goal_set_todos, and begin working on the first item.").arg(objective)}};
    // engine only when given (createAgent defaults to claude)
    for (const char *k : {"engine", "model", "effort", "permissionMode", "expertId"})
        if (opts.contains(QLatin1String(k)))
            a.insert(QLatin1String(k), opts.value(QLatin1String(k)));
    // The goal must exist before the agent starts so its prompt and tools see it.
    Agent *agent = m_app->createAgent(a);
    Goal *gp = find(goalId);
    if (!agent) {
        m_goals.removeIf([&](const Goal &x) { return x.id == goalId; });
        emit goalsChanged();
        return {};
    }
    gp->agentId = agent->id();
    gp->projectPath = agent->projectPath();
    watch(agent, goalId);
    changed(*gp);
    return goalId;
}

void Goals::watch(Agent *a, const QString &goalId)
{
    if (m_watched.contains(a->id()))
        return;
    m_watched.insert(a->id());
    QPointer<Agent> guard(a);
    connect(a, &Agent::turnFinished, this, [this, goalId, guard](const QString &) {
        if (guard)
            QTimer::singleShot(400, this, [this, goalId, interrupted = guard->turnInterrupted()] { onTurnFinished(goalId, interrupted); });
    });
    // Interrupting the goal's agent means "wait": no next turn until you resume the goal.
    connect(a, &Agent::userInterrupted, this, [this, goalId] {
        Goal *g = find(goalId);
        if (g && g->status == QLatin1String("active") && !m_app->isShuttingDown())
            setStatus(*g, QStringLiteral("paused"), QStringLiteral("You interrupted it — resume the goal to carry on with the todos"));
    });
    connect(a, &Agent::statusChanged, this, [this, goalId, guard] {
        Goal *g = find(goalId);
        if (!guard || !g || g->status != QLatin1String("active") || m_app->isShuttingDown())
            return;
        if (guard->status() == QLatin1String("error"))
            setStatus(*g, QStringLiteral("paused"), QStringLiteral("The agent hit an error: %1").arg(guard->lastError().left(200)));
        else if (guard->status() == QLatin1String("stopped") && guard->userStopped())
            setStatus(*g, QStringLiteral("paused"), QStringLiteral("The agent was stopped"));
    });
}

void Goals::continueAfterHandover()
{
    for (const Goal &g : std::as_const(m_goals)) {
        Agent *a = m_app->agentById(g.agentId);
        if (g.status == QLatin1String("active") && !g.parallel && a && a->status() == QLatin1String("idle"))
            QTimer::singleShot(400, this, [this, id = g.id] { onTurnFinished(id); });
    }
}

static bool isCompactTurn(const Agent *a)
{
    if (!a)
        return false;
    const auto &items = a->transcript()->items();
    for (auto it = items.crbegin(); it != items.crend(); ++it)
        if (it->kind == QLatin1String("user"))
            return it->text.trimmed() == QLatin1String("/compact");
    return false;
}

void Goals::onTurnFinished(const QString &goalId, bool interrupted)
{
    Goal *g = find(goalId);
    if (!g || interrupted)
        return; // an interrupted turn isn't a pass: not counted, and no next one (the goal is paused)
    if (g->parallel && isCompactTurn(m_app->agentById(g->agentId))) {
        // The lead's own /compact between blocks: not a pass, but anything that waited for the lead to be idle goes on.
        if (g->status == QLatin1String("active") && !g->todos.isEmpty())
            pumpParallel(*g);
        return;
    }
    if (Agent *a = m_app->agentById(g->agentId); a && a->limitBlocked() && g->status == QLatin1String("active")) {
        waitForLimitReset(goalId, a, {}); // not a pass either: the limit cut it off
        return;
    }
    ++g->turns;
    g->updatedAt = QDateTime::currentDateTime();
    if (g->status != QLatin1String("active")) {
        changed(*g);
        return;
    }
    g->awaitingLead = false; // the lead has had its turn after the last block report
    bool workersBusy = false;
    for (const Todo &t : g->todos)
        workersBusy = workersBusy || (g->parallel && t.status == QLatin1String("in_progress"));
    // Stall detection: no todo progress for several turns in a row (not while workers are busy).
    QString key;
    for (const Todo &t : g->todos)
        key += t.id + t.status + QLatin1Char('|');
    g->stalledTurns = key == g->lastProgressKey && !workersBusy ? g->stalledTurns + 1 : 0;
    g->lastProgressKey = key;
    if (g->turns >= g->maxTurns) {
        setStatus(*g, QStringLiteral("paused"), QStringLiteral("Reached the turn limit (%1). Resume or raise the limit to keep going.").arg(g->maxTurns));
        emit m_app->notify(QStringLiteral("Goal paused"), g->objective.left(120), g->agentId, QStringLiteral("attention"));
        return;
    }
    if (g->stalledTurns >= 3) {
        setStatus(*g, QStringLiteral("paused"), QStringLiteral("No todo progress for 3 turns — it may be stuck or need you."));
        emit m_app->notify(QStringLiteral("Goal looks stuck"), g->objective.left(120), g->agentId, QStringLiteral("attention"));
        return;
    }
    if (g->parallel && !g->todos.isEmpty()) {
        pumpParallel(*g); // next block (or fill free slots); the lead hears back after the block
        return;
    }
    continueGoal(*g, {});
}

void Goals::waitForLimitReset(const QString &goalId, Agent *a, const QString &todoId)
{
    if (m_limitWaits.contains(a->id()))
        return;
    m_limitWaits.insert(a->id());
    const QDateTime now = QDateTime::currentDateTime();
    QDateTime at = m_app->claudeUsage().value(QStringLiteral("limitResetsAt")).toDateTime();
    if (!at.isValid() || at <= now)
        at = now.addSecs(15 * 60); // unknown: look again in a while
    const qint64 ms = qBound<qint64>(60000, now.msecsTo(at) + 60000, 6 * 3600 * 1000LL);
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("Goal: usage limit reached — carrying on when it resets (%1)")
                 .arg(QLocale().toString(now.addMSecs(ms).time(), QLocale::ShortFormat));
    a->transcript()->append(s);
    QPointer<Agent> guard(a);
    QTimer::singleShot(int(ms), this, [this, goalId, todoId, guard, id = a->id()] {
        m_limitWaits.remove(id);
        Goal *g = find(goalId);
        // Busy or no longer blocked: it carried on by itself (lower priority, a message of yours).
        if (!g || !guard || g->status != QLatin1String("active") || guard->isBusy() || !guard->limitBlocked())
            return;
        if (!guard->isAlive())
            guard->resume();
        if (todoId.isEmpty() && !(g->parallel && !g->todos.isEmpty())) {
            continueGoal(*g, QStringLiteral("(The usage limit has reset.)"));
            return;
        }
        if (todoId.isEmpty()) {
            guard->pushMessage(QStringLiteral("(The usage limit has reset.) Continue where you left off.")); // a lead between blocks
            return;
        }
        for (const Todo &t : g->todos)
            if (t.id == todoId && t.status == QLatin1String("in_progress"))
                guard->pushMessage(QStringLiteral("(The usage limit has reset.) Continue where you left off."));
    });
}

void Goals::continueGoal(Goal &g, const QString &why)
{
    Agent *a = m_app->agentById(g.agentId);
    if (!a)
        return;
    int done = 0, total = 0;
    QString next;
    for (const Todo &t : g.todos) {
        if (t.status == QLatin1String("dropped"))
            continue;
        ++total;
        if (t.status == QLatin1String("done"))
            ++done;
        else if (next.isEmpty())
            next = QStringLiteral("[%1] %2").arg(t.id, t.text);
    }
    QString msg;
    if (g.parallel && g.todos.isEmpty())
        msg = QStringLiteral("[Goal — turn %1/%2] You haven't planned yet. Share what every worker needs with goal_set_context, plan the todos in "
                             "blocks with goal_set_todos (each with a brief and files), then end your turn to start the first block.")
                  .arg(g.turns + 1).arg(g.maxTurns);
    else if (g.todos.isEmpty())
        msg = QStringLiteral("[Goal — turn %1/%2] You haven't planned yet. Break the goal down with goal_set_todos, then start on the first todo.")
                  .arg(g.turns + 1).arg(g.maxTurns);
    else if (next.isEmpty())
        msg = QStringLiteral("[Goal — turn %1/%2] All %3 todos are done. Verify the goal is really achieved (\"%4\"). If it is, call goal_complete "
                             "with a summary; if not, add the missing work with goal_add_todos and continue.")
                  .arg(g.turns + 1).arg(g.maxTurns).arg(total).arg(g.objective.left(300));
    else
        msg = QStringLiteral("[Goal — turn %1/%2] Continue working toward the goal. Progress: %3/%4 todos done. Next: %5. Keep the todos updated "
                             "with goal_update_todo (add new ones as you discover them); call goal_complete only when the whole goal is achieved and verified, "
                             "or goal_pause if you need the user.")
                  .arg(g.turns + 1).arg(g.maxTurns).arg(done).arg(total).arg(next);
    if (!why.isEmpty())
        msg = why + QStringLiteral("\n") + msg;
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = g.todos.isEmpty() ? QStringLiteral("Goal: continuing (turn %1/%2)").arg(g.turns + 1).arg(g.maxTurns)
                               : QStringLiteral("Goal: continuing (turn %1/%2) · %3/%4 done%5")
                                     .arg(g.turns + 1).arg(g.maxTurns).arg(done).arg(total)
                                     .arg(next.isEmpty() ? QString() : QStringLiteral(" · next: ") + next.section(QLatin1String("] "), 1));
    a->transcript()->append(s);
    a->pushMessage(msg);
    changed(g);
}

void Goals::pause(const QString &id)
{
    if (Goal *g = find(id); g && g->status == QLatin1String("active"))
        setStatus(*g, QStringLiteral("paused"), QStringLiteral("Paused by you"));
}

int Goals::interruptedCount() const
{
    int n = 0;
    for (const Goal &g : m_goals)
        n += g.interruptedByRestart && g.status == QLatin1String("paused") && m_app->agentById(g.agentId);
    return n;
}

QStringList Goals::resumeInterrupted()
{
    QStringList ids;
    QStringList goalIds;
    for (const Goal &g : std::as_const(m_goals))
        if (g.interruptedByRestart && g.status == QLatin1String("paused") && m_app->agentById(g.agentId))
            goalIds << g.id;
    for (const QString &id : std::as_const(goalIds)) {
        Goal *g = find(id);
        ids << g->agentId;
        for (const Todo &t : g->todos)
            if (t.status == QLatin1String("in_progress") && !t.agentId.isEmpty())
                ids << t.agentId;
        resume(id); // resumes the agent's own session and sends the next todo (or the next block)
    }
    return ids;
}

void Goals::resume(const QString &id)
{
    Goal *g = find(id);
    if (!g || g->status == QLatin1String("done") || g->status == QLatin1String("stopped"))
        return;
    g->interruptedByRestart = false;
    if (g->turns >= g->maxTurns)
        g->maxTurns = g->turns + 10;
    g->stalledTurns = 0;
    setStatus(*g, QStringLiteral("active"));
    Agent *a = m_app->agentById(g->agentId);
    if (g->parallel && !g->todos.isEmpty()) {
        if (a && !a->isAlive())
            a->resume(); // same session; it's only messaged at the next block report
        // Workers that were mid-todo continue in their own sessions.
        for (Todo &t : g->todos) {
            if (t.status != QLatin1String("in_progress"))
                continue;
            Agent *w = m_app->agentById(t.agentId);
            if (!w) {
                t.status = QStringLiteral("pending"); // its session is gone: run it again
                t.agentId.clear();
                continue;
            }
            watchWorker(w, g->id, t.id);
            if (!w->isBusy()) {
                if (!w->isAlive())
                    w->resume();
                w->send(AppController::restartContinueNote());
            }
        }
        if (g->awaitingLead && a && !a->isBusy())
            g->awaitingLead = false; // its review turn was cut off: carry on with the plan
        pumpParallel(*g);
        changed(*g);
        return;
    }
    if (a && !a->isBusy()) {
        if (!a->isAlive())
            a->resume();
        continueGoal(*g, QStringLiteral("(The user resumed the goal.)"));
    }
}

void Goals::stop(const QString &id)
{
    if (Goal *g = find(id))
        setStatus(*g, QStringLiteral("stopped"), QStringLiteral("Stopped by you"));
}

void Goals::deleteGoal(const QString &id)
{
    m_goals.removeIf([&](const Goal &g) { return g.id == id; });
    QFile::remove(dir() + QLatin1Char('/') + id + QStringLiteral(".json"));
    emit goalsChanged();
}

void Goals::setMaxTurns(const QString &id, int maxTurns)
{
    if (Goal *g = find(id)) {
        g->maxTurns = qBound(1, maxTurns, 500);
        changed(*g);
    }
}

void Goals::setAgent(const QString &id, const QString &engine, const QString &model, const QString &effort)
{
    Goal *g = find(id);
    if (!g)
        return;
    if (g->parallel) {
        g->workerEngine = engine;
        g->workerModel = model.trimmed();
        g->workerEffort = effort;
        // Workers mid-todo: same engine → same session, new model; another engine can't take over a running session.
        for (const Todo &t : std::as_const(g->todos)) {
            Agent *w = t.status == QLatin1String("in_progress") ? m_app->agentById(t.agentId) : nullptr;
            if (!w || (!engine.isEmpty() && w->engine() != engine))
                continue;
            if (!model.trimmed().isEmpty())
                w->setModel(model.trimmed());
            if (!effort.isEmpty())
                w->setEffort(effort);
        }
    } else if (Agent *a = m_app->agentById(g->agentId)) {
        a->setModel(model.trimmed());
        a->setEffort(effort);
    }
    g->updatedAt = QDateTime::currentDateTime();
    changed(*g);
}

void Goals::addTodo(const QString &id, const QString &text)
{
    Goal *g = find(id);
    if (!g || text.trimmed().isEmpty())
        return;
    int n = 0;
    for (const Todo &t : std::as_const(g->todos))
        n = qMax(n, t.id.toInt());
    Todo t{QString::number(n + 1), text.trimmed(), QStringLiteral("pending"), {}, true};
    if (g->parallel) {
        // Joins the last block that hasn't started yet (or a new one after everything else).
        int last = 0;
        bool lastStarted = false;
        for (const Todo &x : std::as_const(g->todos)) {
            if (x.block > last) {
                last = x.block;
                lastStarted = false;
            }
            if (x.block == last && x.status != QLatin1String("pending") && x.status != QLatin1String("dropped"))
                lastStarted = true;
        }
        t.block = last == 0 ? 1 : lastStarted ? last + 1 : last;
    }
    g->todos << t;
    changed(*g);
}

QString Goals::startTodo(const QString &id, const QString &todoId)
{
    Goal *g = find(id);
    if (!g)
        return QStringLiteral("This goal no longer exists.");
    if (!g->parallel)
        return QStringLiteral("This goal works its todos itself — it has no worker to start.");
    if (g->status == QLatin1String("done") || g->status == QLatin1String("stopped"))
        return QStringLiteral("The goal is %1.").arg(g->status);
    Todo *t = nullptr;
    for (Todo &x : g->todos)
        if (x.id == todoId)
            t = &x;
    if (!t)
        return QStringLiteral("Unknown todo %1.").arg(todoId);
    if (t->status == QLatin1String("in_progress"))
        return QStringLiteral("Todo %1 is already running.").arg(todoId);
    if (t->status == QLatin1String("done"))
        return QStringLiteral("Todo %1 is already done.").arg(todoId);
    if (t->status == QLatin1String("dropped"))
        return QStringLiteral("Todo %1 was dropped.").arg(todoId);
    t->status = QStringLiteral("in_progress");
    t->agentId.clear();
    t->report.clear();
    if (Agent *lead = m_app->agentById(g->agentId)) {
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Goal: todo [%1] started by hand (block %2) — the block order and the parallel limit don't apply")
                     .arg(t->id).arg(t->block);
        lead->transcript()->append(s);
    }
    launchTodo(g->id, t->id, 0, true);
    changed(*g);
    return {};
}

// ---------------------------------------------------------------------------
// Agent tools
// ---------------------------------------------------------------------------

QString Goals::statusText(const Goal &g) const
{
    QStringList lines{QStringLiteral("Goal: %1").arg(g.objective), QStringLiteral("Status: %1, turn %2/%3").arg(g.status).arg(g.turns).arg(g.maxTurns)};
    if (g.todos.isEmpty())
        lines << QStringLiteral("No todos yet — plan with goal_set_todos.");
    if (g.parallel) {
        lines << QStringLiteral("Mode: parallel blocks (up to %1 workers at once). Current block: %2%3.")
                     .arg(g.maxParallel).arg(currentBlock(g) == INT_MAX ? QStringLiteral("none (all done)") : QString::number(currentBlock(g)),
                          g.awaitingLead ? QStringLiteral(" — waiting for your review") : QString());
        lines << QStringLiteral("Shared context: %1 chars%2").arg(g.context.size())
                     .arg(g.contextFiles.isEmpty() ? QString() : QStringLiteral(", files: ") + g.contextFiles.join(QStringLiteral(", ")));
        QList<Todo> sorted = g.todos;
        std::stable_sort(sorted.begin(), sorted.end(), [](const Todo &a, const Todo &b) { return a.block < b.block; });
        int lastBlock = -1;
        for (const Todo &t : sorted) {
            if (t.block != lastBlock)
                lines << QStringLiteral("Block %1:").arg(lastBlock = t.block);
            lines << QStringLiteral("- [%1] (%2) %3%4%5").arg(t.id, t.status, t.text, t.files.isEmpty() ? QString() : QStringLiteral(" · files: ") + t.files.join(QStringLiteral(", ")),
                                                             t.agentId.isEmpty() ? QString() : QStringLiteral(" · worker id ") + t.agentId);
            if (!t.report.isEmpty())
                lines << QStringLiteral("    report: ") + t.report.left(600).simplified();
        }
        return lines.join(QLatin1Char('\n'));
    }
    for (const Todo &t : g.todos)
        lines << QStringLiteral("- [%1] (%2) %3%4%5").arg(t.id, t.status, t.text, t.byUser ? QStringLiteral(" (added by the user)") : QString(),
                                                         t.note.isEmpty() ? QString() : QStringLiteral(" — ") + t.note);
    return lines.join(QLatin1Char('\n'));
}

bool Goals::handleTool(Agent *agent, const QString &tool, const QVariantMap &args, QString *result)
{
    Goal *g = byAgent(agent->id());
    if (!g) {
        *result = QStringLiteral("This agent has no active goal.");
        return false;
    }
    auto texts = [&](const char *k) {
        QStringList out;
        for (const QVariant &v : args.value(QLatin1String(k)).toList()) {
            const QString t = v.typeId() == QMetaType::QString ? v.toString() : v.toMap().value(QStringLiteral("text")).toString();
            if (!t.trimmed().isEmpty())
                out << t.trimmed();
        }
        return out;
    };
    if (tool == QLatin1String("goal_status")) {
        *result = statusText(*g);
        return true;
    }
    if (tool == QLatin1String("goal_set_todos") || tool == QLatin1String("goal_add_todos")) {
        QList<Todo> incoming;
        for (const QVariant &v : args.value(QStringLiteral("todos")).toList()) {
            Todo t;
            if (v.typeId() == QMetaType::QString) {
                t.text = v.toString().trimmed();
            } else {
                const QVariantMap m = v.toMap();
                t.text = m.value(QStringLiteral("text")).toString().trimmed();
                t.block = qMax(1, m.value(QStringLiteral("block"), 1).toInt());
                t.brief = m.value(QStringLiteral("brief")).toString().trimmed();
                for (const QVariant &f : m.value(QStringLiteral("files")).toList())
                    if (!f.toString().trimmed().isEmpty())
                        t.files << f.toString().trimmed();
            }
            if (!t.text.isEmpty())
                incoming << t;
        }
        if (incoming.isEmpty()) {
            *result = g->parallel ? QStringLiteral("todos must be a non-empty list of {text, block, brief, files}.")
                                  : QStringLiteral("todos must be a non-empty list of strings.");
            return false;
        }
        if (tool == QLatin1String("goal_set_todos")) {
            // Keep finished and running work; replace the open plan.
            QList<Todo> kept;
            for (const Todo &t : std::as_const(g->todos))
                if (t.status == QLatin1String("done") || t.status == QLatin1String("in_progress"))
                    kept << t;
            g->todos = kept;
        }
        int n = 0;
        for (const Todo &t : std::as_const(g->todos))
            n = qMax(n, t.id.toInt());
        for (Todo t : std::as_const(incoming)) {
            t.id = QString::number(++n);
            g->todos << t;
        }
        g->updatedAt = QDateTime::currentDateTime();
        changed(*g);
        *result = statusText(*g);
        if (g->parallel)
            *result += QStringLiteral("\n\nEnd your turn when the plan is ready; the next block starts then.");
        return true;
    }
    if (tool == QLatin1String("goal_set_context")) {
        g->context = args.value(QStringLiteral("context")).toString().trimmed();
        g->contextFiles.clear();
        for (const QVariant &f : args.value(QStringLiteral("files")).toList())
            if (!f.toString().trimmed().isEmpty())
                g->contextFiles << f.toString().trimmed();
        changed(*g);
        *result = QStringLiteral("Shared context saved (%1 chars%2). Every worker from now on gets it, identically.")
                      .arg(g->context.size())
                      .arg(g->contextFiles.isEmpty() ? QString() : QStringLiteral(" + %1 file(s)").arg(g->contextFiles.size()));
        return true;
    }
    if (tool == QLatin1String("goal_retry_todo")) {
        const QString id = args.value(QStringLiteral("id")).toString();
        for (Todo &t : g->todos)
            if (t.id == id) {
                if (t.status == QLatin1String("in_progress")) {
                    *result = QStringLiteral("Todo %1 is still running.").arg(id);
                    return false;
                }
                t.status = QStringLiteral("pending");
                t.agentId.clear();
                t.report.clear();
                if (args.contains(QStringLiteral("brief")))
                    t.brief = args.value(QStringLiteral("brief")).toString().trimmed();
                changed(*g);
                *result = QStringLiteral("Todo %1 will run again (fresh agent) in block %2.").arg(id).arg(t.block);
                return true;
            }
        *result = QStringLiteral("Unknown todo id %1 (see goal_status).").arg(id);
        return false;
    }
    if (tool == QLatin1String("goal_update_todo")) {
        const QString id = args.value(QStringLiteral("id")).toString();
        QString status = args.value(QStringLiteral("status")).toString();
        static const QStringList valid = {QStringLiteral("pending"), QStringLiteral("in_progress"), QStringLiteral("done"), QStringLiteral("dropped")};
        if (!valid.contains(status) && !(g->parallel && status.isEmpty())) { // parallel: may edit text/brief/block/files only
            *result = QStringLiteral("status must be pending|in_progress|done|dropped.");
            return false;
        }
        for (Todo &t : g->todos)
            if (t.id == id) {
                if (g->parallel && t.status == QLatin1String("in_progress")) {
                    *result = QStringLiteral("Todo %1 is being worked on by a worker right now; change it after its block.").arg(id);
                    return false;
                }
                if (g->parallel && status == QLatin1String("in_progress"))
                    status = QStringLiteral("pending"); // workers are started by the app
                if (!status.isEmpty())
                    t.status = status;
                if (args.contains(QStringLiteral("note")))
                    t.note = args.value(QStringLiteral("note")).toString().trimmed();
                if (args.contains(QStringLiteral("text")) && !args.value(QStringLiteral("text")).toString().trimmed().isEmpty())
                    t.text = args.value(QStringLiteral("text")).toString().trimmed();
                if (args.contains(QStringLiteral("brief")))
                    t.brief = args.value(QStringLiteral("brief")).toString().trimmed();
                if (args.contains(QStringLiteral("block")))
                    t.block = qMax(1, args.value(QStringLiteral("block")).toInt());
                if (args.contains(QStringLiteral("files"))) {
                    t.files.clear();
                    for (const QVariant &f : args.value(QStringLiteral("files")).toList())
                        if (!f.toString().trimmed().isEmpty())
                            t.files << f.toString().trimmed();
                }
                g->updatedAt = QDateTime::currentDateTime();
                changed(*g);
                *result = QStringLiteral("Todo %1 → %2.").arg(id, t.status);
                return true;
            }
        *result = QStringLiteral("Unknown todo id %1 (see goal_status).").arg(id);
        return false;
    }
    if (tool == QLatin1String("goal_pause")) {
        setStatus(*g, QStringLiteral("paused"), args.value(QStringLiteral("reason")).toString().trimmed());
        emit m_app->notify(QStringLiteral("Goal needs you"), g->statusReason.left(160), agent->id(), QStringLiteral("attention"));
        *result = QStringLiteral("Goal paused; the user has been notified. End your turn explaining what you need.");
        return true;
    }
    if (tool == QLatin1String("goal_complete")) {
        g->summary = args.value(QStringLiteral("summary")).toString().trimmed();
        setStatus(*g, QStringLiteral("done"), QStringLiteral("Completed"));
        emit m_app->notify(QStringLiteral("Goal achieved"), g->objective.left(160), agent->id(), QStringLiteral("success"));
        *result = QStringLiteral("Goal marked complete. End your turn with a short summary for the user.");
        return true;
    }
    return false;
}

QString Goals::promptFor(const Agent *agent) const
{
    const Goal *g = nullptr;
    for (const Goal &x : m_goals)
        if (x.agentId == agent->id() || (x.agentId.isEmpty() && x.status == QLatin1String("active")))
            g = &x;
    const QString objective = g ? g->objective : QStringLiteral("(see the first message)");
    if (g && g->parallel)
        return QStringLiteral(
                   "# Goal mode — parallel blocks\n"
                   "You lead one long-running goal in the Orchestrator app: \"%1\". You plan and coordinate; fresh worker agents do the todos "
                   "(up to %2 at a time). Each worker starts with no context, so your briefs are what make them fast and cheap.\n"
                   "- Explore first: read the key files once yourself so you can brief the workers precisely.\n"
                   "- goal_set_context: what every worker needs (architecture, conventions, commands, shared interfaces) plus shared files. "
                   "It is sent identically to every worker, so it is prompt-cached once instead of re-read by each.\n"
                   "- goal_set_todos: each todo has text (what to do + acceptance criteria), block (1, 2, 3, …), brief and files. Todos in the "
                   "same block run at the same time in separate agents, so they must be independent and must not edit the same files. Work "
                   "that depends on earlier work goes in a later block; a blocker gets a block of its own. Every block waits until all "
                   "earlier blocks are finished.\n"
                   "- brief: what the worker needs so it doesn't search — files/functions, interfaces, how to verify. Short. No preamble or "
                   "niceties. files: paths whose current contents are attached to the worker's first message (only what it really needs).\n"
                   "- End your turn when the plan is ready: the next block starts then. After each block you get one combined report: review it "
                   "(check the work when it matters), update the remaining todos and the shared context with what changed (new files, names, "
                   "interfaces) using goal_update_todo / goal_add_todos / goal_set_context, retry or drop failed todos (goal_retry_todo / "
                   "goal_update_todo status dropped), then end your turn again.\n"
                   "- You lead the workers like an orchestrator its team (worker ids are in goal_status and list_agents). Their questions "
                   "arrive as <side-channel kind=\"question\"> messages: answer with reply. send_message gives a worker new information or "
                   "instructions, even mid-todo; ask asks one and waits for the answer. Briefs and messages to workers: the point only, no "
                   "preamble or niceties. A worker that finished its todo wakes up in its own "
                   "session when you message it, and its answer comes back to you. get_agent_output shows what a worker is doing; stop_agent "
                   "stops one that is going wrong (its todo is marked failed: retry or drop it). Small fixes you can do yourself.\n"
                   "- When every block is done, verify the whole goal and call goal_complete with a summary; goal_pause if you need the user. "
                   "goal_status shows the plan, blocks and reports.")
            .arg(objective)
            .arg(g->maxParallel);
    return QStringLiteral(
               "# Goal mode\n"
               "You are pursuing one long-running goal in the Orchestrator app, over many turns: \"%1\".\n"
               "- Plan it yourself: break the goal into concrete, verifiable todos with goal_set_todos (5-15 to start; refine as you learn).\n"
               "- Work through them one at a time; mark each in_progress / done with goal_update_todo (add a short note on what you did), add "
               "newly discovered work with goal_add_todos, drop todos that turn out unnecessary.\n"
               "- After each of your turns the app automatically tells you to continue with the next open todo, so keep each turn to a "
               "meaningful, verifiable step and end it with a one-line progress note.\n"
               "- If you need a decision only the user can make, call goal_pause with the question (and ask it in your reply).\n"
               "- Call goal_complete with a summary only when the whole goal is achieved and verified. goal_status shows the current plan.")
        .arg(objective);
}

// ---------------------------------------------------------------------------
// Parallel blocks
// ---------------------------------------------------------------------------

const Goals::Goal *Goals::goalOf(const Agent *lead) const
{
    const Goal *g = nullptr;
    for (const Goal &x : m_goals)
        if (x.agentId == lead->id() || (x.agentId.isEmpty() && x.status == QLatin1String("active")))
            g = &x; // (a goal being started has no agent id yet)
    return g;
}

bool Goals::isParallel(const Agent *lead) const
{
    const Goal *g = lead ? goalOf(lead) : nullptr;
    return g && g->parallel;
}

int Goals::currentBlock(const Goal &g) const
{
    int cur = INT_MAX;
    for (const Todo &t : g.todos)
        if (t.status == QLatin1String("pending") || t.status == QLatin1String("in_progress"))
            cur = qMin(cur, t.block);
    return cur;
}

// A parallel goal's lead carries the plan and every block's reviews, so its context only grows. Once a block is
// reviewed and the next block's workers are running (the lead is idle, waiting for their reports), compact it if it is large.
static void compactLeadIfLarge(Agent *lead)
{
    if (!lead || lead->engine() == QLatin1String("cursor") || lead->engine() == QLatin1String("opencode")
        || lead->contextTokens() < OrchestrationHub::autoCompactThreshold(lead))
        return;
    QTimer::singleShot(0, lead, [guard = QPointer<Agent>(lead)] {
        if (!guard || guard->isBusy() || !guard->isAlive() || guard->userStopped() || guard->queuedCount() > 0
            || guard->contextTokens() < OrchestrationHub::autoCompactThreshold(guard))
            return;
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Goal: context is %1k tokens — compacting it while the next block runs").arg(guard->contextTokens() / 1000);
        guard->transcript()->append(s);
        guard->compact();
    });
}

void Goals::pumpParallel(Goal &g)
{
    if (!g.parallel || g.status != QLatin1String("active") || m_app->isShuttingDown())
        return;
    Agent *lead = m_app->agentById(g.agentId);
    const int cur = currentBlock(g);
    if (cur == INT_MAX) {
        // Everything is done (or dropped / failed): the lead verifies and completes.
        if (lead && !lead->isBusy() && !g.awaitingLead) {
            g.awaitingLead = true;
            continueGoal(g, {});
        }
        return;
    }
    // Failures in earlier blocks hold everything after them until the lead decides.
    QStringList failed;
    for (const Todo &t : g.todos)
        if (t.status == QLatin1String("failed") && t.block < cur)
            failed << QStringLiteral("[%1] %2").arg(t.id, t.text);
    if (!failed.isEmpty()) {
        if (lead && !lead->isBusy() && !g.awaitingLead) {
            g.awaitingLead = true;
            lead->pushMessage(QStringLiteral("[Goal] Block %1 can't start: these todos from earlier blocks failed: %2. Retry them (goal_retry_todo, "
                                             "optionally with a better brief), drop them (goal_update_todo status dropped) or re-plan, then end your turn.")
                                  .arg(cur).arg(failed.join(QStringLiteral("; "))));
            changed(g);
        }
        return;
    }
    int running = 0;
    bool started = false; // has the current block begun?
    for (const Todo &t : g.todos) {
        running += t.status == QLatin1String("in_progress");
        if (t.block == cur && t.status != QLatin1String("pending") && t.status != QLatin1String("dropped"))
            started = true;
    }
    // A new block starts only between the lead's turns (it may still be re-planning).
    if (!started && (g.awaitingLead || (lead && lead->isBusy())))
        return;
    int free = g.maxParallel - running;
    int k = 0;
    for (Todo &t : g.todos) {
        if (free <= 0)
            break;
        if (t.block != cur || t.status != QLatin1String("pending"))
            continue;
        t.status = QStringLiteral("in_progress");
        t.report.clear();
        // The first worker writes the shared prompt prefix to the cache; the rest start a little later and read it.
        launchTodo(g.id, t.id, !started && k > 0 ? 4000 : 0);
        ++k;
        --free;
    }
    if (k > 0) {
        if (!started && lead) {
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            int n = 0;
            for (const Todo &t : g.todos)
                n += t.block == cur && t.status != QLatin1String("dropped");
            s.text = QStringLiteral("Goal: block %1 started · %2 todo%3, up to %4 at once").arg(cur).arg(n).arg(n == 1 ? QString() : QStringLiteral("s")).arg(g.maxParallel);
            lead->transcript()->append(s);
            for (const Todo &t : g.todos)
                if (t.block < cur) { // an earlier block was completed and reviewed
                    compactLeadIfLarge(lead);
                    break;
                }
        }
        changed(g);
    }
}

void Goals::launchTodo(const QString &goalId, const QString &todoId, int delayMs, bool manual)
{
    QTimer::singleShot(delayMs, this, [this, goalId, todoId, manual] {
        Goal *g = find(goalId);
        if (!g)
            return;
        Todo *t = nullptr;
        for (Todo &x : g->todos)
            if (x.id == todoId)
                t = &x;
        if (!t || t->status != QLatin1String("in_progress") || !t->agentId.isEmpty())
            return;
        if (g->status != QLatin1String("active") && !manual) {
            t->status = QStringLiteral("pending"); // paused / stopped before it started
            changed(*g);
            return;
        }
        Agent *lead = m_app->agentById(g->agentId);
        const QString engine = !g->workerEngine.isEmpty() ? g->workerEngine : lead ? lead->engine() : QStringLiteral("claude");
        QString model = g->workerModel;
        QString effort = g->workerEffort;
        if (g->workerEngine.isEmpty() && lead && model.isEmpty()) {
            model = lead->model();
            if (effort.isEmpty())
                effort = lead->effort();
        }
        // The lead's mode carried over to the worker's engine (bypass ↔ yolo ↔ force); a planning lead's workers still do the work.
        QString mode = lead && m_app->hub() ? m_app->hub()->inheritedPermissionMode(lead, engine, model) : QString();
        if (mode.isEmpty() || mode == QLatin1String("plan"))
            mode = m_app->defaultPermissionMode(engine, QStringLiteral("worker"));
        Agent::Options o;
        o.engine = engine;
        o.role = QStringLiteral("goal-worker");
        o.parentId = g->agentId;
        o.name = QStringLiteral("%1 · %2").arg(lead ? lead->name() : QStringLiteral("goal"), t->text.left(28).simplified());
        o.cwd = lead ? lead->cwd() : g->projectPath;
        o.permissionMode = mode;
        o.model = model;
        o.effort = effort;
        o.task = workerTask(*g, *t);
        Agent *w = m_app->spawn(o); // in the background: the user stays where they are
        if (!w) {
            t->status = QStringLiteral("failed");
            t->report = QStringLiteral("Could not start a worker agent.");
            changed(*g);
            onWorkerDone(goalId, todoId, t->report, false);
            return;
        }
        t->agentId = w->id();
        watchWorker(w, goalId, todoId);
        changed(*g);
    });
}

void Goals::watchWorker(Agent *a, const QString &goalId, const QString &todoId)
{
    if (m_watched.contains(a->id()))
        return;
    m_watched.insert(a->id());
    QPointer<Agent> guard(a);
    connect(a, &Agent::turnFinished, this, [this, goalId, todoId, guard](const QString &text) {
        if (!guard)
            return;
        if (!isTodoTurn(goalId, todoId, guard->id())) {
            followUpFinished(guard, text);
            return;
        }
        if (guard->turnInterrupted()) {
            // You stopped it mid-todo: that's not the todo done. It stays open until a turn of this worker finishes.
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("Goal: interrupted — the todo stays open; send a message to carry on (it's done when a turn finishes)");
            guard->transcript()->append(s);
            return;
        }
        if (guard->limitBlocked()) {
            waitForLimitReset(goalId, guard, todoId);
            return;
        }
        onWorkerDone(goalId, todoId, text.trimmed().isEmpty() ? QStringLiteral("(finished without a report)") : text.trimmed(), true);
    });
    connect(a, &Agent::statusChanged, this, [this, goalId, todoId, guard] {
        if (!guard || m_app->isShuttingDown())
            return;
        if (guard->status() == QLatin1String("error"))
            onWorkerDone(goalId, todoId, QStringLiteral("Error: %1").arg(guard->lastError().left(300)), false);
        else if (guard->status() == QLatin1String("stopped") && guard->userStopped())
            if (const Goal *g = find(goalId); g && g->status == QLatin1String("active"))
                // (Not while the goal is paused — e.g. restored after a restart: resuming the goal carries the todo on.)
                onWorkerDone(goalId, todoId, QStringLiteral("Stopped before finishing."), false);
    });
}

bool Goals::isTodoTurn(const QString &goalId, const QString &todoId, const QString &agentId) const
{
    if (const Goal *g = find(goalId))
        for (const Todo &t : g->todos)
            if (t.id == todoId)
                return t.agentId == agentId && t.status == QLatin1String("in_progress"); // (a retried todo has a new worker)
    return false;
}

const Goals::Todo *Goals::doneTodoOf(const Agent *w, QString *goalId) const
{
    for (const Goal &g : m_goals)
        for (const Todo &t : g.todos)
            if (t.agentId == w->id() && t.status == QLatin1String("done")) {
                if (goalId)
                    *goalId = g.id;
                return &t;
            }
    return nullptr;
}

void Goals::park(Agent *w)
{
    QPointer<Agent> guard(w);
    QTimer::singleShot(0, this, [guard] {
        if (guard && guard->isAlive() && !guard->isBusy()) // busy: more messages came in; parked after that turn
            guard->stop();
    });
}

void Goals::followUpFinished(Agent *w, const QString &text)
{
    if (w->turnInterrupted() || w->limitBlocked() || w->userStopped())
        return; // cut off, not an answer
    if (OrchestrationHub *hub = m_app->hub(); hub && !text.trimmed().isEmpty() && m_app->agentById(w->parentId()))
        hub->post(w->id(), w->parentId(), text.trimmed(), QStringLiteral("event"));
    if (doneTodoOf(w))
        park(w); // its todo stays done; the next message wakes it again
}

bool Goals::wakeWorker(Agent *worker)
{
    QString goalId;
    const Todo *t = worker && worker->role() == QLatin1String("goal-worker") && worker->userStopped() && !m_app->isShuttingDown()
                        ? doneTodoOf(worker, &goalId) : nullptr;
    if (!t)
        return false; // mid-todo (running), or stopped by you or its lead: messages wait until it is resumed
    watchWorker(worker, goalId, t->id); // (not watched yet after a restart)
    worker->resume();
    return true;
}

QString Goals::stopWorker(Agent *worker)
{
    QString goalId, todoId;
    for (const Goal &g : std::as_const(m_goals))
        for (const Todo &t : g.todos)
            if (t.agentId == worker->id() && t.status == QLatin1String("in_progress")) {
                goalId = g.id;
                todoId = t.id;
            }
    // Before the process goes: a turn it still ends on the way out must not count as the todo done.
    if (!todoId.isEmpty())
        onWorkerDone(goalId, todoId, QStringLiteral("Stopped by the lead before finishing."), false);
    worker->stop();
    return todoId.isEmpty() ? QString()
                            : QStringLiteral(" Its todo [%1] is marked failed: retry it (goal_retry_todo, optionally with a better brief) "
                                             "or drop it (goal_update_todo status dropped).").arg(todoId);
}

void Goals::onWorkerDone(const QString &goalId, const QString &todoId, const QString &report, bool ok)
{
    Goal *g = find(goalId);
    if (!g)
        return;
    Todo *t = nullptr;
    for (Todo &x : g->todos)
        if (x.id == todoId)
            t = &x;
    if (!t || t->status != QLatin1String("in_progress"))
        return;
    t->status = ok ? QStringLiteral("done") : QStringLiteral("failed");
    t->report = report;
    g->updatedAt = QDateTime::currentDateTime();
    const int block = t->block;
    // One todo per worker: free its process (the session stays, so it can be resumed, inspected or messaged).
    if (Agent *w = m_app->agentById(t->agentId); w && ok)
        park(w);
    bool blockOpen = false;
    for (const Todo &x : g->todos)
        if (x.block == block && (x.status == QLatin1String("pending") || x.status == QLatin1String("in_progress")))
            blockOpen = true;
    if (blockOpen)
        pumpParallel(*g); // fill the freed slot
    else
        reportBlock(*g, block);
    changed(*g);
}

void Goals::reportBlock(Goal &g, int block)
{
    Agent *lead = m_app->agentById(g.agentId);
    if (!lead || g.status != QLatin1String("active"))
        return;
    int done = 0, n = 0;
    QStringList lines;
    for (const Todo &t : g.todos) {
        if (t.block != block || t.status == QLatin1String("dropped"))
            continue;
        ++n;
        done += t.status == QLatin1String("done");
        lines << QStringLiteral("- [%1] %2 — %3%4").arg(t.id, t.status, t.text, t.agentId.isEmpty() ? QString() : QStringLiteral(" (worker id %1)").arg(t.agentId));
        if (!t.report.isEmpty())
            lines << QStringLiteral("  Report: ") + AgentUtil::truncate(t.report, 1500);
    }
    const int next = currentBlock(g);
    QStringList upcoming;
    for (const Todo &t : g.todos)
        if (t.block == next && t.status == QLatin1String("pending"))
            upcoming << QStringLiteral("[%1] %2").arg(t.id, t.text);
    const QString msg = QStringLiteral("[Goal — block %1 finished: %2/%3 done]\n%4\n\n%5\n\nReview (check the work where it matters), update the remaining todos and "
                                       "the shared context with what changed (goal_update_todo / goal_add_todos / goal_set_context), retry or drop failures, "
                                       "then end your turn — the next block starts when your turn ends.%6")
                            .arg(block).arg(done).arg(n).arg(lines.join(QLatin1Char('\n')),
                                 next == INT_MAX ? QStringLiteral("No more blocks are planned.")
                                                 : QStringLiteral("Next: block %1 — %2").arg(next).arg(upcoming.join(QStringLiteral("; "))),
                                 next == INT_MAX ? QStringLiteral(" If the goal is achieved, verify it and call goal_complete.") : QString());
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("Goal: block %1 finished · %2/%3 done").arg(block).arg(done).arg(n);
    lead->transcript()->append(s);
    g.awaitingLead = true;
    lead->pushMessage(msg);
}

QString Goals::attachFiles(const Goal &g, const QStringList &files, int budget) const
{
    const QString root = g.projectPath.isEmpty() ? m_app->defaultCwd() : g.projectPath;
    // The lead names these files. A boxed lead (whose workers run in its box) names them as its box sees them: they are
    // read from the box's folders only (BoxFs: no `..` or link out of them, no FIFO), never from the host's.
    const Agent *lead = m_app->agentById(g.agentId);
    const QString box = lead ? lead->box() : m_app->boxes()->boxFor(root);
    QStringList out;
    for (const QString &f : files) {
        const QString path = QFileInfo(f).isAbsolute() ? f : QDir(root).filePath(f);
        QFile file;
        bool opened = false;
        if (box.isEmpty()) {
            file.setFileName(path);
            opened = file.open(QIODevice::ReadOnly);
        } else {
            const QString host = QFileInfo(f).isAbsolute() ? m_app->boxes()->hostPath(box, f) : QDir::cleanPath(path);
            const QString boxDir = host.isEmpty() ? QString() : m_app->boxes()->boxDirFor(box, host);
            opened = !boxDir.isEmpty() && BoxFs::openReadIn(boxDir, host, &file);
        }
        if (!opened) {
            out << QStringLiteral("### %1\n(not found)").arg(f);
            continue;
        }
        QString text = QString::fromUtf8(file.read(qMax(0, budget) + 1));
        if (text.size() > budget) {
            text = text.left(qMax(0, budget)) + QStringLiteral("\n… (truncated; read the rest yourself if you need it)");
        }
        budget -= int(text.size());
        out << QStringLiteral("### %1\n```\n%2\n```").arg(f, text);
        if (budget <= 0)
            break;
    }
    return out.join(QStringLiteral("\n\n"));
}

QString Goals::workerTask(const Goal &g, const Todo &t) const
{
    QStringList siblings;
    for (const Todo &x : g.todos)
        if (x.block == t.block && x.id != t.id && x.status != QLatin1String("dropped"))
            siblings << QStringLiteral("[%1] %2").arg(x.id, x.text);
    QString msg = QStringLiteral("[Goal todo %1 · block %2] %3").arg(t.id).arg(t.block).arg(t.text);
    if (!t.brief.isEmpty())
        msg += QStringLiteral("\n\n## Brief from the lead\n") + t.brief;
    if (!siblings.isEmpty())
        msg += QStringLiteral("\n\n## Running in parallel (other agents — don't do these, and don't edit their files)\n") + siblings.join(QLatin1Char('\n'));
    if (!t.files.isEmpty())
        msg += QStringLiteral("\n\n## Files (current contents, already read for you)\n") + attachFiles(g, t.files, 60000);
    msg += QStringLiteral("\n\nDo only this todo. Done: short report — what changed (files, functions), how verified, what later todos must know. No preamble.");
    return msg;
}

QString Goals::workerPromptFor(const Agent *worker) const
{
    const Goal *g = nullptr;
    for (const Goal &x : m_goals)
        if (x.agentId == worker->parentId())
            g = &x;
    QString text = QStringLiteral(
        "# Goal worker\n"
        "You are one of several fresh agents working in parallel on parts of a larger goal, inside the Orchestrator desktop app. The goal's "
        "lead agent planned the work and gives you exactly one todo with a brief. Other agents are doing other todos in the same "
        "repository right now: change only what your todo needs.\n"
        "- The brief and the attached files were prepared so you don't have to search the codebase: start from them and read more only "
        "when you need to.\n"
        "- If something essential is unclear or you're blocked, ask the lead with the ask tool (to=\"lead\"); decide routine things yourself.\n"
        "- Messages from the lead, the other workers or the user are pushed into your context as <side-channel ...> blocks, sometimes "
        "mid-task: read them and adapt. Answer a <side-channel kind=\"question\"> with the reply tool. Use send_message (to=\"lead\", or a "
        "sibling from list_agents) only for important news mid-task, e.g. a shared interface. Brief: no greetings or niceties, just the point.\n"
        "- When done, verify your change if you can and end your turn with a short report: what changed, how verified, what later todos "
        "must know. No preamble. It goes to the lead automatically, so don't also send it. "
        "The lead may message you again later: then answer the same way, by ending your turn.");
    if (EngineCatalog::isClaudeCode(worker->engine()))
        text += QStringLiteral("\nThe team tools are MCP tools; if they are deferred, load them in ONE ToolSearch call: select:mcp__orchestrator__ask,"
                               "mcp__orchestrator__send_message,mcp__orchestrator__reply,mcp__orchestrator__list_agents");
    else if (worker->engine() == QLatin1String("cursor"))
        text += QStringLiteral("\nThis session (Cursor Agent) has no team tools: ask, send_message, reply and list_agents are NOT available, and "
                               "messages for you arrive at the start of your next turn. If you are blocked, say so in your report.");
    else if (worker->engine() == QLatin1String("codex"))
        text += QStringLiteral("\nThe team tools are the orchestrator MCP server's tools: ask, send_message, reply, list_agents.");
    else if (worker->engine() == QLatin1String("opencode"))
        text += QStringLiteral("\nThe team tools are MCP tools named mcp__orchestrator__<tool>: ask, send_message, reply, list_agents. "
                               "Messages for you arrive at the start of your next turn.");
    if (!g)
        return text;
    text += QStringLiteral("\n\nThe goal (for context): %1").arg(g->objective);
    if (!g->context.isEmpty())
        text += QStringLiteral("\n\n# Shared context from the lead\n") + g->context;
    if (!g->contextFiles.isEmpty())
        text += QStringLiteral("\n\n# Shared files (current contents)\n") + attachFiles(*g, g->contextFiles, 80000);
    return text;
}

// ---------------------------------------------------------------------------
// Persistence
// ---------------------------------------------------------------------------

void Goals::addDemoGoal(const QString &objective, Agent *agent, const QVariantList &todos, int turns, int maxTurns)
{
    m_persist = false;
    Goal g;
    g.id = QStringLiteral("goal-demo-%1").arg(m_goals.size() + 1);
    g.objective = objective;
    g.agentId = agent->id();
    g.projectPath = agent->projectPath();
    g.turns = turns;
    g.maxTurns = maxTurns;
    g.createdAt = g.updatedAt = QDateTime::currentDateTime();
    int n = 0;
    for (const QVariant &v : todos) {
        const QVariantMap m = v.toMap();
        Todo t{QString::number(++n), m.value(QStringLiteral("text")).toString(), m.value(QStringLiteral("status")).toString(),
               m.value(QStringLiteral("note")).toString(), m.value(QStringLiteral("byUser")).toBool()};
        if (m.contains(QStringLiteral("block"))) { // parallel-blocks demo
            g.parallel = true;
            t.block = m.value(QStringLiteral("block")).toInt();
            t.agentId = m.value(QStringLiteral("agentId")).toString();
            t.report = m.value(QStringLiteral("report")).toString();
        }
        g.todos << t;
    }
    m_goals.prepend(g);
    emit goalsChanged();
}

void Goals::save(const Goal &g) const
{
    if (!m_persist)
        return;
    QJsonArray todos;
    for (const Todo &t : g.todos)
        todos << QJsonObject{{QStringLiteral("id"), t.id}, {QStringLiteral("text"), t.text}, {QStringLiteral("status"), t.status},
                             {QStringLiteral("note"), t.note}, {QStringLiteral("byUser"), t.byUser}, {QStringLiteral("block"), t.block},
                             {QStringLiteral("brief"), t.brief}, {QStringLiteral("files"), QJsonArray::fromStringList(t.files)},
                             {QStringLiteral("agentId"), t.agentId}, {QStringLiteral("report"), t.report}};
    const QJsonObject o{{QStringLiteral("id"), g.id},
                        {QStringLiteral("objective"), g.objective},
                        {QStringLiteral("projectPath"), g.projectPath},
                        {QStringLiteral("agentId"), g.agentId},
                        {QStringLiteral("status"), g.status},
                        {QStringLiteral("statusReason"), g.statusReason},
                        {QStringLiteral("summary"), g.summary},
                        {QStringLiteral("turns"), g.turns},
                        {QStringLiteral("maxTurns"), g.maxTurns},
                        {QStringLiteral("createdAt"), g.createdAt.toString(Qt::ISODate)},
                        {QStringLiteral("updatedAt"), g.updatedAt.toString(Qt::ISODate)},
                        {QStringLiteral("todos"), todos},
                        {QStringLiteral("interruptedByRestart"), g.interruptedByRestart},
                        {QStringLiteral("parallel"), g.parallel},
                        {QStringLiteral("maxParallel"), g.maxParallel},
                        {QStringLiteral("workerEngine"), g.workerEngine},
                        {QStringLiteral("workerModel"), g.workerModel},
                        {QStringLiteral("workerEffort"), g.workerEffort},
                        {QStringLiteral("context"), g.context},
                        {QStringLiteral("contextFiles"), QJsonArray::fromStringList(g.contextFiles)},
                        {QStringLiteral("awaitingLead"), g.awaitingLead}};
    QString err;
    if (!AgentUtil::writeFileAtomic(dir() + QLatin1Char('/') + g.id + QStringLiteral(".json"), QJsonDocument(o).toJson(), &err))
        emit m_app->notify(QStringLiteral("Couldn't save the goal"), err, {}, QStringLiteral("error"));
}

void Goals::load()
{
    // Taken over live from another instance (Handover.h): its agents keep working, so do the goals.
    const bool liveHandover = Handover::incoming() && Handover::incoming()->live;
    QDirIterator it(dir(), {QStringLiteral("*.json")}, QDir::Files);
    while (it.hasNext()) {
        QString problem;
        const QJsonObject o = AgentUtil::readJsonFile(it.next(), &problem).object();
        if (!problem.isEmpty())
            QTimer::singleShot(0, m_app, [app = m_app, problem] { emit app->notify(QStringLiteral("A goal file was damaged"), problem, {}, QStringLiteral("error")); });
        Goal g;
        g.id = o.value(QStringLiteral("id")).toString();
        if (g.id.isEmpty())
            continue;
        g.objective = o.value(QStringLiteral("objective")).toString();
        g.projectPath = o.value(QStringLiteral("projectPath")).toString();
        g.agentId = o.value(QStringLiteral("agentId")).toString();
        g.status = o.value(QStringLiteral("status")).toString(QStringLiteral("paused"));
        g.interruptedByRestart = o.value(QStringLiteral("interruptedByRestart")).toBool();
        if (g.status == QLatin1String("active") && !liveHandover) {
            g.status = QStringLiteral("paused"); // never auto-continue on its own after an app restart
            g.statusReason = QStringLiteral("App restarted — resume to continue");
            g.interruptedByRestart = true;
        } else {
            g.statusReason = o.value(QStringLiteral("statusReason")).toString();
        }
        g.summary = o.value(QStringLiteral("summary")).toString();
        g.turns = o.value(QStringLiteral("turns")).toInt();
        g.maxTurns = o.value(QStringLiteral("maxTurns")).toInt(30);
        g.parallel = o.value(QStringLiteral("parallel")).toBool();
        g.maxParallel = qBound(1, o.value(QStringLiteral("maxParallel")).toInt(3), 8);
        g.workerEngine = o.value(QStringLiteral("workerEngine")).toString();
        g.workerModel = o.value(QStringLiteral("workerModel")).toString();
        g.workerEffort = o.value(QStringLiteral("workerEffort")).toString();
        g.context = o.value(QStringLiteral("context")).toString();
        for (const auto &f : o.value(QStringLiteral("contextFiles")).toArray())
            g.contextFiles << f.toString();
        g.awaitingLead = o.value(QStringLiteral("awaitingLead")).toBool();
        g.createdAt = QDateTime::fromString(o.value(QStringLiteral("createdAt")).toString(), Qt::ISODate);
        g.updatedAt = QDateTime::fromString(o.value(QStringLiteral("updatedAt")).toString(), Qt::ISODate);
        for (const auto &v : o.value(QStringLiteral("todos")).toArray()) {
            const QJsonObject t = v.toObject();
            Todo td{t.value(QStringLiteral("id")).toString(), t.value(QStringLiteral("text")).toString(),
                    t.value(QStringLiteral("status")).toString(), t.value(QStringLiteral("note")).toString(),
                    t.value(QStringLiteral("byUser")).toBool()};
            td.block = qMax(1, t.value(QStringLiteral("block")).toInt(1));
            td.brief = t.value(QStringLiteral("brief")).toString();
            for (const auto &f : t.value(QStringLiteral("files")).toArray())
                td.files << f.toString();
            td.agentId = t.value(QStringLiteral("agentId")).toString();
            td.report = t.value(QStringLiteral("report")).toString();
            g.todos << td;
        }
        m_goals << g;
    }
    std::sort(m_goals.begin(), m_goals.end(), [](const Goal &a, const Goal &b) { return a.createdAt > b.createdAt; });
}
