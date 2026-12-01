#include "Agent.h"
#include "AgentUtil.h"
#include "ModelCaps.h"
#include "AppController.h"
#include "Boxes.h"
#include "ClaudeAccounts.h"
#include "ClaudeProxy.h"
#include "EngineCatalog.h"
#include "OrchestrationHub.h"

#include <QDir>
#include <QFile>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <utility>

Agent::Agent(const QString &id, const Options &opts, QObject *parent)
    : QObject(parent)
    , m_id(id)
    , m_opts(opts)
    , m_transcript(new TranscriptModel(this))
    , m_startedAt(QDateTime::currentDateTime())
    , m_lastActivity(m_startedAt)
{
    if (m_opts.name.isEmpty())
        m_opts.name = id;
    m_watchdog = new QTimer(this);
    m_watchdog->setInterval(qEnvironmentVariableIntValue("ORCH_WATCHDOG_TICK_MS") > 0 ? qEnvironmentVariableIntValue("ORCH_WATCHDOG_TICK_MS") : 60000); // tests
    connect(m_watchdog, &QTimer::timeout, this, &Agent::checkStall);
    m_watchdog->start();
}

Agent::~Agent() = default;

QString Agent::engineLabel() const
{
    if (m_opts.engine == QLatin1String("cursor"))
        return QStringLiteral("Cursor Agent");
    if (m_opts.engine == QLatin1String("codex"))
        return QStringLiteral("Codex");
    if (m_opts.engine == QLatin1String("opencode"))
        return QStringLiteral("OpenCode");
    if (m_opts.engine == QLatin1String("ollama"))
        return QStringLiteral("Ollama");
    return m_opts.engine == QLatin1String("cmd") ? QStringLiteral("Command Code") : QStringLiteral("Claude Code");
}

void Agent::setName(const QString &name)
{
    if (name == m_opts.name || name.trimmed().isEmpty())
        return;
    m_opts.name = name.trimmed();
    m_autoNamed = false;
    emit nameChanged();
}

void Agent::applyTitleAsName()
{
    if (!m_autoNamed || m_title.isEmpty() || m_title == m_opts.name || m_opts.role != QLatin1String("standalone"))
        return;
    m_opts.name = m_title;
    emit nameChanged();
}

void Agent::setPermissionMode(const QString &mode)
{
    if (mode == m_opts.permissionMode)
        return;
    m_opts.permissionMode = mode;
    emit permissionModeChanged();
    if (fullAutonomy() && AppController::instance() && AppController::instance()->approvals())
        AppController::instance()->approvals()->approveForAgent(m_id); // what already waits for an answer
}

void Agent::setRole(const QString &role)
{
    if (role == m_opts.role)
        return;
    m_opts.role = role;
    emit roleChanged();
}

void Agent::send(const QString &text)
{
    TranscriptItem it;
    it.kind = QStringLiteral("user");
    it.text = text;
    m_transcript->append(it);
    touch();
}

void Agent::sendWithAttachments(const QString &text, const QStringList &paths)
{
    if (m_opts.box.isEmpty()) {
        send(AgentUtil::withAttachments(text, paths));
        return;
    }
    // A boxed agent sees only its box: each file goes in where it can open it (Boxes::attach).
    QStringList inBox, failed;
    for (const QString &p : paths) {
        if (p.isEmpty())
            continue;
        QString err;
        const QString q = AppController::instance()->boxes()->attach(m_opts.box, m_id, p, &err);
        if (q.isEmpty())
            failed << QStringLiteral("%1 (%2)").arg(p, err);
        else
            inBox << q;
    }
    QString out = AgentUtil::withAttachments(text, inBox);
    if (!failed.isEmpty())
        out += QStringLiteral("\n[could not attach: %1]").arg(failed.join(QStringLiteral("; ")));
    send(out);
}

QStringList Agent::mentionFiles(const QString &query, int limit) const
{
    return AgentUtil::projectFiles(m_opts.cwd, query, qBound(1, limit, 100));
}

void Agent::interrupt() {}
void Agent::stop() { setStatus(QStringLiteral("stopped")); }
void Agent::resume() {}

void Agent::respondPermission(const QString &requestId, const QString &decision, const QString &message)
{
    // App-level approval cards (expert/workflow updates, screen capture, …).
    if (requestId.startsWith(QLatin1String("app-")) && AppController::instance()->approvals()->resolve(requestId, decision, message))
        return;
    int pending = 0;
    for (const auto &it : m_transcript->items()) {
        if (it.kind != QLatin1String("permission"))
            continue;
        if (it.requestId == requestId && it.permissionState == QLatin1String("pending")) {
            m_transcript->update(it.id, [&](TranscriptItem &t) {
                t.permissionState = decision == QLatin1String("deny") ? QStringLiteral("denied") : QStringLiteral("allowed");
            });
            continue;
        }
        if (it.permissionState == QLatin1String("pending"))
            ++pending;
    }
    setPendingPermissions(pending);
}

void Agent::setModel(const QString &model)
{
    clearModelFallback(); // you picked one: Claude Code says so again if it moves off it
    setModelValue(model);
    // Keep the effort valid for the new model.
    const QString clamped = ModelCaps::clampEffort(m_opts.engine, model, m_opts.effort);
    if (clamped != m_opts.effort)
        setEffortValue(clamped);
}

QStringList Agent::effortLevels() const
{
    return ModelCaps::effortLevels(m_opts.engine, m_opts.model);
}

void Agent::setEffort(const QString &effort)
{
    setEffortValue(ModelCaps::clampEffort(m_opts.engine, m_opts.model, effort));
}

void Agent::answerToolQuestion(const QString &requestId, const QVariantMap &answers)
{
    Q_UNUSED(answers)
    respondPermission(requestId, QStringLiteral("allow"));
}

void Agent::markRead()
{
    if (m_unread == 0)
        return;
    m_unread = 0;
    emit unreadCountChanged();
}

QVariantMap Agent::interactiveCommand() const
{
    QVariantMap m;
    const bool cmd = m_opts.engine == QLatin1String("cmd");
    m[QStringLiteral("program")] = cmd ? QStringLiteral("cmd") : QStringLiteral("claude");
    QStringList args;
    if (!m_sessionId.isEmpty())
        args << QStringLiteral("--resume") << m_sessionId;
    m[QStringLiteral("args")] = args;
    m[QStringLiteral("cwd")] = m_opts.cwd;
    QProcessEnvironment env = AgentUtil::agentEnvironment();
    if (m_opts.engine == QLatin1String("ollama"))
        applyClaudeCodeEnvironment(env);
    m[QStringLiteral("env")] = env.toStringList();
    return m;
}

void Agent::deliver(const QString &text)
{
    Q_UNUSED(text)
}

bool Agent::loadHistoryInBackground(std::function<QList<TranscriptItem>()> parse)
{
    if (m_historyLoading)
        return false;
    m_historyLoading = true;
    // The watcher is our child: if the agent goes away first, the parsed items are simply dropped.
    auto *watcher = new QFutureWatcher<QList<TranscriptItem>>(this);
    connect(watcher, &QFutureWatcher<QList<TranscriptItem>>::finished, this, [this, watcher] {
        m_historyLoading = false;
        const QList<TranscriptItem> items = watcher->result();
        watcher->deleteLater();
        m_transcript->insertMany(0, items); // before e.g. "Resumed session …" and anything newer
        setSummary(lastAssistantText());
    });
    watcher->setFuture(QtConcurrent::run(std::move(parse)));
    return true;
}

void Agent::restore()
{
    loadHistory();
    m_userStopped = true;
    setStatus(QStringLiteral("stopped"), QStringLiteral("Restored — resume to continue"));
}

void Agent::enterQueue(const QString &afterId, const QString &statusText)
{
    const bool moved = std::exchange(m_opts.startAfter, afterId) != afterId;
    if (m_status == QLatin1String("queued") && m_statusText == statusText) {
        if (moved)
            emit statusChanged(); // startAfter's NOTIFY
        return;
    }
    setStatus(QStringLiteral("queued"), statusText);
}

bool Agent::startIfQueued()
{
    if (m_opts.startAfter.isEmpty())
        return false;
    m_opts.startAfter.clear(); // first: start() sends the task through send()
    start();
    if (!m_deferred.isEmpty())
        releaseDeferred();
    return true;
}

QJsonObject Agent::handoverState(QList<int> *)
{
    return {{QStringLiteral("id"), m_id},
            {QStringLiteral("sessionId"), m_sessionId},
            {QStringLiteral("status"), m_status},
            {QStringLiteral("statusText"), m_statusText},
            {QStringLiteral("lastError"), m_lastError},
            {QStringLiteral("summary"), m_summary},
            {QStringLiteral("title"), m_title},
            {QStringLiteral("slashCommands"), QJsonArray::fromVariantList(m_slashCommands)},
            {QStringLiteral("btw"), QJsonArray::fromVariantList(m_btw)},
            {QStringLiteral("btwSeq"), m_btwSeq},
            {QStringLiteral("contextWindow"), double(m_contextWindow)},
            {QStringLiteral("unread"), m_unread},
            {QStringLiteral("costUsd"), m_costUsd},
            {QStringLiteral("inputTokens"), double(m_inputTokens)},
            {QStringLiteral("outputTokens"), double(m_outputTokens)},
            {QStringLiteral("contextTokens"), double(m_contextTokens)},
            {QStringLiteral("pricedInputUsd"), m_pricedInputUsd},
            {QStringLiteral("pricedInputTokens"), double(m_pricedInputTokens)},
            {QStringLiteral("turnCount"), m_turnCount},
            {QStringLiteral("startedAt"), m_startedAt.toString(Qt::ISODateWithMs)},
            {QStringLiteral("lastActivity"), m_lastActivity.toString(Qt::ISODateWithMs)},
            {QStringLiteral("modelAnsweredAt"), m_modelAnsweredAt.toString(Qt::ISODateWithMs)},
            {QStringLiteral("userStopped"), m_userStopped},
            {QStringLiteral("compactBeforeNext"), m_compactBeforeNext},
            {QStringLiteral("deferred"), QJsonArray::fromStringList(m_deferred)},
            {QStringLiteral("outageAttempts"), m_outageAttempts},
            {QStringLiteral("outageSince"), double(m_outageSince)},
            {QStringLiteral("outageRetryInMs"), outageRetryPending() ? m_outageTimer->remainingTime() : -1},
            {QStringLiteral("transcript"), QString::fromLatin1(m_transcript->serialize().toBase64())}};
}

void Agent::adoptState(const QJsonObject &s, const QList<int> &)
{
    m_transcript->deserialize(QByteArray::fromBase64(s.value(QStringLiteral("transcript")).toString().toLatin1()));
    setSessionId(s.value(QStringLiteral("sessionId")).toString());
    setSummary(s.value(QStringLiteral("summary")).toString());
    setTitle(s.value(QStringLiteral("title")).toString());
    setSlashCommands(s.value(QStringLiteral("slashCommands")).toArray().toVariantList());
    m_btw = s.value(QStringLiteral("btw")).toArray().toVariantList();
    m_btwSeq = s.value(QStringLiteral("btwSeq")).toInt();
    emit btwChanged();
    setContextWindow(qint64(s.value(QStringLiteral("contextWindow")).toDouble()));
    m_costUsd = s.value(QStringLiteral("costUsd")).toDouble();
    m_inputTokens = qint64(s.value(QStringLiteral("inputTokens")).toDouble());
    m_outputTokens = qint64(s.value(QStringLiteral("outputTokens")).toDouble());
    m_contextTokens = qint64(s.value(QStringLiteral("contextTokens")).toDouble());
    m_pricedInputUsd = s.value(QStringLiteral("pricedInputUsd")).toDouble();
    m_pricedInputTokens = qint64(s.value(QStringLiteral("pricedInputTokens")).toDouble());
    m_turnCount = s.value(QStringLiteral("turnCount")).toInt();
    emit usageChanged();
    m_startedAt = QDateTime::fromString(s.value(QStringLiteral("startedAt")).toString(), Qt::ISODateWithMs);
    m_lastActivity = QDateTime::fromString(s.value(QStringLiteral("lastActivity")).toString(), Qt::ISODateWithMs);
    m_modelAnsweredAt = QDateTime::fromString(s.value(QStringLiteral("modelAnsweredAt")).toString(), Qt::ISODateWithMs);
    emit lastActivityChanged();
    m_unread = s.value(QStringLiteral("unread")).toInt();
    emit unreadCountChanged();
    m_userStopped = s.value(QStringLiteral("userStopped")).toBool();
    m_compactBeforeNext = s.value(QStringLiteral("compactBeforeNext")).toBool();
    m_deferred = s.value(QStringLiteral("deferred")).toVariant().toStringList();
    setQueuedCount(int(m_deferred.size()));
    int pending = 0;
    for (const auto &it : m_transcript->items())
        pending += it.kind == QLatin1String("permission") && it.permissionState == QLatin1String("pending");
    setPendingPermissions(pending);
    m_lastError = s.value(QStringLiteral("lastError")).toString();
    setStatus(s.value(QStringLiteral("status")).toString(), s.value(QStringLiteral("statusText")).toString());
    const int retryIn = s.value(QStringLiteral("outageRetryInMs")).toInt(-1);
    if (retryIn >= 0) {
        // The other instance was waiting to retry after an outage: so are we (same attempt count, same deadline).
        m_outageAttempts = s.value(QStringLiteral("outageAttempts")).toInt();
        m_outageSince = qint64(s.value(QStringLiteral("outageSince")).toDouble());
        ensureOutageTimer();
        m_outageTimer->start(retryIn);
    }
}

// ---------------------------------------------------------------------------
// Unattended robustness: stall watchdog, outage retries
// ---------------------------------------------------------------------------

namespace {
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }
// Silence that counts as stuck: with no tool running (the model streams as it thinks and writes), and
// with one (builds, tests, a worker it waits on). ORCH_STALL_MS shortens both for tests.
qint64 stallLimitMs(bool toolRunning)
{
    static const qint64 test = qEnvironmentVariableIntValue("ORCH_STALL_MS");
    if (test > 0)
        return toolRunning ? 4 * test : test;
    return toolRunning ? 3 * 3600 * 1000LL : 20 * 60 * 1000LL;
}
} // namespace

void Agent::noteOutput()
{
    m_lastOutputMs = nowMs();
}

void Agent::noteInterrupt()
{
    if (m_watchdogInterrupt)
        return;
    m_turnInterrupted = true;
    emit userInterrupted();
}

void Agent::checkStall()
{
    // "Busy" with nothing that will ever move it on (a lost process, a missed signal): don't leave it spinning.
    // (Not "starting": a worktree being created or a terminal session to take over has no process yet.)
    if (m_status == QLatin1String("busy") && !hasLiveWork()) {
        if (++m_idleBusyChecks >= 2) {
            m_idleBusyChecks = 0;
            TranscriptItem s;
            s.kind = QStringLiteral("system");
            s.text = QStringLiteral("Nothing was running any more — no longer shown as busy");
            m_transcript->append(s);
            setStatus(QStringLiteral("idle"), QStringLiteral("Idle"));
        }
        return;
    }
    m_idleBusyChecks = 0;
    if (!turnInFlight()) {
        m_lastOutputMs = 0;
        return;
    }
    if (m_lastOutputMs == 0) {
        m_lastOutputMs = nowMs(); // first tick of this turn
        return;
    }
    bool toolRunning = false;
    const auto &items = m_transcript->items();
    for (qsizetype i = items.size() - 1, n = 0; i >= 0 && n < 40 && !toolRunning; --i, ++n)
        toolRunning = items.at(i).kind == QLatin1String("tool") && items.at(i).toolStatus == QLatin1String("running");
    const qint64 silent = nowMs() - m_lastOutputMs;
    if (silent < stallLimitMs(toolRunning))
        return;
    m_lastOutputMs = nowMs(); // one interrupt per stall; it escalates by itself
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("No output for %1 — the turn looks stuck, interrupting it")
                 .arg(silent >= 120000 ? QStringLiteral("%1 min").arg(silent / 60000) : QStringLiteral("%1 s").arg(silent / 1000));
    m_transcript->append(s);
    m_watchdogInterrupt = true;
    interrupt();
    m_watchdogInterrupt = false;
}

bool Agent::handUsageLimitToParent(const QString &detail)
{
    if (m_opts.role != QLatin1String("worker") || m_opts.parentId.isEmpty() || !AgentUtil::isUsageLimitError(detail))
        return false;
    if (!AppController::instance()->agentById(m_opts.parentId))
        return false;
    TranscriptItem e;
    e.kind = QStringLiteral("error");
    e.text = detail;
    m_transcript->append(e);
    setLimitBlocked(true);
    setStatus(QStringLiteral("idle"), QStringLiteral("Usage limit"));
    emit turnFinished(detail);
    return true;
}

bool Agent::retryAfterOutage(const QString &error, int maxAttempts)
{
    const qint64 now = nowMs();
    if (m_outageAttempts == 0)
        m_outageSince = now;
    static const qint64 base = qEnvironmentVariableIntValue("ORCH_OUTAGE_RETRY_MS") > 0 ? qEnvironmentVariableIntValue("ORCH_OUTAGE_RETRY_MS") : 30000; // tests
    const qint64 delay = qMin<qint64>(30 * base, base << qMin(m_outageAttempts, 5)); // 30 s, 1, 2, 4, 8, 15 min, …
    if (isOrchestratorWorker() && m_opts.engine == QLatin1String("claude") && modelAnsweredAt().isValid()
        && modelAnsweredAt().msecsTo(QDateTime::currentDateTime()) + delay > qint64(kPromptCacheSecs) * 1000) {
        // A worker's session would be resumed with its prompt cache gone: its orchestrator starts a new agent instead.
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Stopped retrying: by the next try its prompt cache would have expired — left to the orchestrator");
        m_transcript->append(s);
        m_outageAttempts = 0;
        return false;
    }
    if ((maxAttempts >= 0 && m_outageAttempts >= maxAttempts) || now - m_outageSince + delay > 24 * 3600 * 1000LL) {
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Gave up retrying after %1 attempts").arg(m_outageAttempts);
        m_transcript->append(s);
        m_outageAttempts = 0;
        return false;
    }
    ensureOutageTimer();
    ++m_outageAttempts;
    const QString when = QLocale().toString(QDateTime::fromMSecsSinceEpoch(now + delay).time(), QLocale::ShortFormat);
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = m_outageAttempts == 1
                 ? QStringLiteral("%1 — this usually passes by itself: retrying at %2, and on until it works (Esc stops)").arg(AgentUtil::truncate(error.trimmed(), 300), when)
                 : QStringLiteral("Still failing (%1) — next try at %2").arg(AgentUtil::truncate(error.trimmed().section(QLatin1Char('\n'), 0, 0), 160), when);
    m_transcript->append(s);
    m_outageTimer->start(int(delay));
    setStatus(QStringLiteral("busy"), QStringLiteral("API unavailable · retrying at %1").arg(when));
    if (m_outageAttempts == 1 || m_outageAttempts % 6 == 0)
        emit AppController::instance()->notify(QStringLiteral("%1 can't reach the API").arg(name()),
                                               QStringLiteral("Retrying automatically (next at %1).").arg(when), m_id, QStringLiteral("attention"));
    return true;
}

void Agent::ensureOutageTimer()
{
    if (m_outageTimer)
        return;
    m_outageTimer = new QTimer(this);
    m_outageTimer->setSingleShot(true);
    connect(m_outageTimer, &QTimer::timeout, this, [this] {
        setStatus(QStringLiteral("busy"), QStringLiteral("Retrying (attempt %1)…").arg(m_outageAttempts + 1));
        continueAfterOutage();
    });
}

bool Agent::outageRetryPending() const
{
    return m_outageTimer && m_outageTimer->isActive();
}

void Agent::cancelOutageRetry()
{
    if (m_outageTimer)
        m_outageTimer->stop();
    m_outageAttempts = 0;
}

void Agent::outageOver()
{
    if (m_outageAttempts == 0)
        return;
    m_outageAttempts = 0;
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("Working again");
    m_transcript->append(s);
}

bool Agent::pushMessage(const QString &text)
{
    if (m_userStopped || !m_opts.startAfter.isEmpty()) {
        m_deferred << text;
        setQueuedCount(int(m_deferred.size()));
        return false;
    }
    compactIfRequested(text);
    deliver(text);
    return true;
}

void Agent::compactIfRequested(const QString &text)
{
    if (!std::exchange(m_compactBeforeNext, false))
        return;
    // Not mid-task (its context is in use; "starting" is only a process launching), and not for a command (/compact
    // itself, /clear).
    if (m_status == QLatin1String("busy") || m_status == QLatin1String("waiting") || text.trimmed().startsWith(QLatin1Char('/')))
        return;
    if (m_contextTokens < OrchestrationHub::autoCompactThreshold(this))
        return; // small enough to carry on as it is
    compact(); // the engines hold what follows until the compaction is done
}

void Agent::releaseDeferred()
{
    m_userStopped = false;
    const QStringList held = std::exchange(m_deferred, {});
    if (!held.isEmpty()) {
        setQueuedCount(0);
        compactIfRequested(held.first());
    }
    for (const QString &t : held)
        deliver(t);
}

void Agent::setStatus(const QString &status, const QString &statusText)
{
    if (status == m_status && statusText == m_statusText)
        return;
    m_status = status;
    m_statusText = statusText;
    if (status != QLatin1String("error"))
        m_lastError.clear();
    emit statusChanged();
    touch();
}

void Agent::setError(const QString &error)
{
    m_lastError = error;
    m_status = QStringLiteral("error");
    m_statusText = error;
    emit statusChanged();
    touch();
}

void Agent::startNewSession()
{
    m_opts.resumeSessionId.clear();
    m_opts.forkSession = false;
    m_opts.transcriptPath.clear();
    if (!m_sessionId.isEmpty()) {
        m_sessionId.clear();
        emit sessionIdChanged();
    }
    TranscriptItem s;
    s.kind = QStringLiteral("system");
    s.text = QStringLiteral("Context cleared — the next message starts a new session");
    m_transcript->append(s);
}

void Agent::setSessionId(const QString &sid)
{
    if (sid == m_sessionId || sid.isEmpty())
        return;
    m_sessionId = sid;
    emit sessionIdChanged();
}

void Agent::setSummary(const QString &s)
{
    QString t = s.simplified();
    if (t.size() > 280)
        t = t.left(279) + QChar(0x2026);
    if (t == m_summary)
        return;
    m_summary = t;
    emit summaryChanged();
}

void Agent::setTitle(const QString &t)
{
    QString v = t.simplified();
    while (!v.isEmpty() && (v.endsWith(QLatin1Char('.')) || v.startsWith(QLatin1Char('"')) || v.endsWith(QLatin1Char('"'))))
        v = v.startsWith(QLatin1Char('"')) ? v.mid(1) : v.chopped(1);
    if (v.size() > 60)
        v = v.left(59) + QChar(0x2026);
    if (v == m_title)
        return;
    m_title = v;
    emit titleChanged();
}

void Agent::setSlashCommands(const QVariantList &cmds)
{
    m_slashCommands = cmds;
    emit slashCommandsChanged();
}

void Agent::setContextWindow(qint64 n)
{
    if (n == m_contextWindow)
        return;
    m_contextWindow = n;
    emit usageChanged();
}

void Agent::compact()
{
    send(QStringLiteral("/compact"));
}

bool Agent::askBeforeCompacting() const
{
    return (EngineCatalog::isClaudeCode(m_opts.engine) || m_opts.engine == QLatin1String("codex"))
        && (m_opts.role == QLatin1String("standalone") || m_opts.role == QLatin1String("worker"));
}

bool Agent::compactAdvised() const
{
    if (!askBeforeCompacting() || m_contextTokens < OrchestrationHub::autoCompactThreshold(this))
        return false;
    // After a "no", wait until the context has grown by another tenth of the window (50k when it is unknown).
    const qint64 step = m_contextWindow > 0 ? m_contextWindow / 10 : 50000;
    return m_compactDeclinedAt == 0 || m_contextTokens >= m_compactDeclinedAt + step;
}

void Agent::declineCompact()
{
    m_compactDeclinedAt = m_contextTokens;
    emit usageChanged();
}

void Agent::noteCompacted()
{
    m_compactDeclinedAt = 0;
    if (m_contextTokens == 0)
        return;
    m_contextTokens = 0;
    emit usageChanged();
}

void Agent::setModelValue(const QString &m)
{
    if (m == m_opts.model)
        return;
    m_opts.model = m;
    emit modelChanged();
}

void Agent::setModelFallback(const QString &from, const QString &to, const QString &reason)
{
    if (from == m_fallbackFrom && to == m_fallbackTo && reason == m_fallbackReason)
        return;
    m_fallbackFrom = from;
    m_fallbackTo = to;
    m_fallbackReason = reason;
    emit modelFallbackChanged();
}

void Agent::setEffortValue(const QString &e)
{
    if (e == m_opts.effort)
        return;
    m_opts.effort = e;
    emit effortChanged();
}

void Agent::addUsage(double costUsd, qint64 in, qint64 out, qint64 context, int turns, qint64 cached)
{
    if (costUsd != 0 || in != 0 || out != 0) {
        if (AppController *app = AppController::instance())
            app->recordUsage(this, costUsd, in, out, cached, turns + m_unledgeredTurns);
        m_unledgeredTurns = 0;
    } else {
        m_unledgeredTurns += turns;
    }
    m_costUsd += costUsd;
    m_inputTokens += in;
    m_outputTokens += out;
    if (context > 0)
        m_contextTokens = context;
    m_turnCount += turns;
    emit usageChanged();
}

void Agent::addInputPricing(double inputUsd, qint64 inputTokens)
{
    if (inputUsd <= 0 || inputTokens <= 0)
        return;
    m_pricedInputUsd += inputUsd;
    m_pricedInputTokens += inputTokens;
}

void Agent::setPendingPermissions(int n)
{
    // Always notify: the list can change even when the count does not (one answered, another arrived).
    m_pendingPermissions = n;
    emit pendingPermissionsChanged();
}

QVariantList Agent::pendingPermissionList() const
{
    QVariantList out;
    for (const auto &it : m_transcript->items())
        if (it.kind == QLatin1String("permission") && it.permissionState == QLatin1String("pending"))
            out << QVariantMap{{QStringLiteral("requestId"), it.requestId}, {QStringLiteral("itemId"), it.id},
                               {QStringLiteral("toolName"), it.toolName}, {QStringLiteral("toolKind"), it.toolKind},
                               {QStringLiteral("toolSummary"), it.toolSummary}, {QStringLiteral("toolDetail"), it.toolDetail},
                               {QStringLiteral("text"), it.text}};
    return out;
}

void Agent::setQueuedCount(int n)
{
    if (n == m_queued)
        return;
    m_queued = n;
    emit queuedCountChanged();
}

void Agent::setLimitBlocked(bool on)
{
    if (on == m_limitBlocked)
        return;
    m_limitBlocked = on;
    emit limitBlockedChanged();
}

bool Agent::promptCacheCold() const
{
    if (m_opts.engine != QLatin1String("claude"))
        return false;
    // Not known (restored from a roster that didn't record it, nothing since): it can't be told cold, so it isn't. Its
    // next answer says when.
    const QDateTime at = modelAnsweredAt();
    return at.isValid() && at.secsTo(QDateTime::currentDateTime()) > kPromptCacheSecs;
}

void Agent::touch()
{
    m_lastActivity = QDateTime::currentDateTime();
    emit lastActivityChanged();
}

void Agent::bumpUnread()
{
    if (m_viewed)
        return;
    ++m_unread;
    emit unreadCountChanged();
}

void Agent::setViewed(bool viewed)
{
    m_viewed = viewed;
    if (viewed)
        markRead();
}

QString Agent::lastAssistantText() const
{
    const auto &items = m_transcript->items();
    for (auto it = items.crbegin(); it != items.crend(); ++it) {
        if (it->kind == QLatin1String("assistant") && !it->text.trimmed().isEmpty())
            return it->text;
        if (it->kind == QLatin1String("user"))
            break;
    }
    return {};
}

QString Agent::projectPath() const
{
    return AppController::instance()->workspace()->projectFor(m_opts.cwd);
}

void Agent::setWorkerPolicy(const QVariantMap &policy)
{
    if (policy == m_opts.workerPolicy)
        return;
    m_opts.workerPolicy = policy;
    emit workerPolicyChanged();
}

void Agent::setConfirmSpawns(bool on)
{
    if (on == m_opts.confirmSpawns)
        return;
    m_opts.confirmSpawns = on;
    emit confirmSpawnsChanged();
}

void Agent::setMaxWorkers(int n)
{
    n = std::max(-1, n);
    if (n == m_opts.maxWorkers)
        return;
    m_opts.maxWorkers = n;
    emit maxWorkersChanged();
}

void Agent::setPendingSpawns(int n)
{
    if (n == m_pendingSpawns)
        return;
    m_pendingSpawns = n;
    emit pendingSpawnsChanged();
}

void Agent::clearWorktree()
{
    if (m_opts.worktreePath.isEmpty())
        return;
    m_opts.worktreePath.clear();
    m_opts.worktreeBranch.clear();
    emit worktreeChanged();
}

void Agent::clearBtw()
{
    m_btw.clear();
    emit btwChanged();
}

void Agent::btw(const QString &questionIn)
{
    const QString question = questionIn.trimmed();
    if (question.isEmpty())
        return;
    const QString id = QStringLiteral("b%1").arg(++m_btwSeq);
    QVariantMap entry{{QStringLiteral("id"), id}, {QStringLiteral("question"), question}, {QStringLiteral("answer"), QString()},
                      {QStringLiteral("state"), QStringLiteral("pending")}, {QStringLiteral("timestamp"), QDateTime::currentDateTime()}};
    m_btw << entry;
    emit btwChanged();

    auto finish = [this, id](const QString &state, const QString &answer) {
        for (QVariant &v : m_btw) {
            QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("id")).toString() != id)
                continue;
            m[QStringLiteral("state")] = state;
            m[QStringLiteral("answer")] = answer;
            v = m;
        }
        emit btwChanged();
    };

    if (m_opts.engine == QLatin1String("cursor")) {
        // Cursor can't fork a chat: a side question would land in the conversation itself.
        finish(QStringLiteral("error"), QStringLiteral("Side questions aren't supported for Cursor Agent sessions."));
        return;
    }
    if (m_opts.engine == QLatin1String("opencode")) {
        // OpenCode can't fork a chat here: a side question would land in the conversation itself.
        finish(QStringLiteral("error"), QStringLiteral("Side questions aren't supported for OpenCode sessions."));
        return;
    }
    auto *app = AppController::instance();
    if (m_opts.engine == QLatin1String("codex")) {
        if (m_sessionId.isEmpty() || app->codexPath().isEmpty()) {
            finish(QStringLiteral("error"), QStringLiteral("There is no conversation to ask about yet."));
            return;
        }
        const QString preface = QStringLiteral(
            "This is a quick side question (\"btw\") from the user about the conversation so far. Answer briefly and directly from what you "
            "already know in this session. Do not use tools and do not continue the main task.\n\nQuestion: ");
        auto *p = new QProcess(this);
        p->setProgram(app->codexPath());
        p->setWorkingDirectory(m_opts.cwd);
        p->setProcessEnvironment(AgentUtil::agentEnvironment());
        p->setArguments({QStringLiteral("exec"), QStringLiteral("resume"), m_sessionId, QStringLiteral("--json"),
                         QStringLiteral("--skip-git-repo-check"), QStringLiteral("--sandbox"), QStringLiteral("read-only"),
                         QStringLiteral("--color"), QStringLiteral("never"), QStringLiteral("--"), preface + question});
        connect(p, &QProcess::finished, this, [p, finish] {
            const QByteArray out = p->readAllStandardOutput();
            const QString err = QString::fromUtf8(p->readAllStandardError()).trimmed();
            p->deleteLater();
            QString answer;
            for (const QByteArray &line : out.split('\n')) {
                const QJsonObject o = QJsonDocument::fromJson(line.trimmed()).object();
                const QString type = o.value(QStringLiteral("type")).toString();
                const QJsonObject item = o.value(QStringLiteral("item")).toObject();
                const QString itemType = item.value(QStringLiteral("type")).toString();
                if ((type == QLatin1String("item.completed") || type == QLatin1String("item/completed"))
                    && (itemType == QLatin1String("agent_message") || itemType == QLatin1String("agentMessage")))
                    answer = item.value(QStringLiteral("text")).toString();
            }
            if (answer.trimmed().isEmpty())
                finish(QStringLiteral("error"), err.isEmpty() ? QStringLiteral("No answer.") : err.section(QLatin1Char('\n'), -2));
            else
                finish(QStringLiteral("done"), answer.trimmed());
        });
        connect(p, &QProcess::errorOccurred, this, [p, finish](QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart) {
                finish(QStringLiteral("error"), p->errorString());
                p->deleteLater();
            }
        });
        p->start();
        return;
    }
    const bool cmd = m_opts.engine == QLatin1String("cmd");
    QString boxError;
    if (!m_opts.box.isEmpty() && !app->boxes()->prepare(m_opts.box, &boxError)) {
        finish(QStringLiteral("error"), QStringLiteral("Box %1 isn't ready: %2").arg(m_opts.box, boxError));
        return;
    }
    const QString transcript = cmd ? AgentUtil::findCmdTranscript(m_sessionId) : AgentUtil::findClaudeTranscript(m_sessionId, claudeHome());
    if (m_sessionId.isEmpty() || transcript.isEmpty()) {
        finish(QStringLiteral("error"), QStringLiteral("There is no conversation to ask about yet."));
        return;
    }
    const QString preface = QStringLiteral(
        "This is a quick side question (\"btw\") from the user about the conversation so far. Answer briefly and directly from what you "
        "already know in this session. Do not use tools and do not continue the main task.");
    QStringList args;
    QString stdinText = question;
    QProcessEnvironment env = AgentUtil::agentEnvironment();
    if (cmd) {
        // The session itself, not a fork (Command Code's cache doesn't carry over to a forked session id), and nothing
        // saved (--no-session). Same mod, flags, effort and skills as its runs (btwPrefixArgs): the mod hands the fork the
        // session's tools and system prompt, so the prompt cache holds, and blocks every tool (ORCH_BTW).
        args = {QStringLiteral("-p"), QStringLiteral("--resume"), m_sessionId, QStringLiteral("--no-session"),
                QStringLiteral("--output-format"), QStringLiteral("json"), QStringLiteral("--max-turns"), QStringLiteral("1"),
                QStringLiteral("--skip-onboarding"), QStringLiteral("--no-auto-update")};
        const QStringList prefix = btwPrefixArgs();
        OrchestrationHub *hub = app->hub();
        if (hub && prefix.contains(QStringLiteral("--mod"))) {
            args << prefix;
            env.insert(QStringLiteral("ORCH_SOCKET"), hub->socketPath());
            env.insert(QStringLiteral("ORCH_AGENT_ID"), m_id);
            env.insert(QStringLiteral("ORCH_TOKEN"), hub->tokenFor(m_id));
            env.insert(QStringLiteral("ORCH_BTW"), QStringLiteral("1"));
        } else {
            args << QStringLiteral("--plan"); // no mod to block the tools
        }
        stdinText = preface + QStringLiteral("\n\nQuestion: ") + question;
    } else {
        // Same tools and system prompt as the session (btwPrefixArgs), so the fork reads its prompt cache; the
        // instructions go in the message instead. Tools aren't allow-listed, so the headless fork can't run them.
        args = {QStringLiteral("-p"), QStringLiteral("--resume"), m_sessionId, QStringLiteral("--fork-session"), QStringLiteral("--no-session-persistence"),
                QStringLiteral("--output-format"), QStringLiteral("json"), QStringLiteral("--max-turns"), QStringLiteral("1")};
        args << btwPrefixArgs();
        stdinText = preface + QStringLiteral("\n\nQuestion: ") + question;
    }
    if (!m_opts.model.isEmpty())
        args << QStringLiteral("--model") << m_opts.model;

    auto *p = new QProcess(this);
    if (cmd) {
        p->setProgram(app->cmdPath());
        p->setArguments(args);
        p->setWorkingDirectory(m_opts.cwd);
        p->setProcessEnvironment(env);
    } else {
        applyLaunch(p, cliLaunch(app->claudePath(), QStringLiteral("claude-code"), QStringLiteral("claude"), args, {})); // in its box if it has one
    }
    connect(p, &QProcess::finished, this, [p, cmd, finish] {
        const QByteArray out = p->readAllStandardOutput();
        const QString err = QString::fromUtf8(p->readAllStandardError()).trimmed();
        p->deleteLater();
        QString answer;
        bool ok = false;
        for (const QByteArray &line : out.split('\n')) {
            const QJsonObject o = QJsonDocument::fromJson(line.trimmed()).object();
            if (o.value(QStringLiteral("type")).toString() != QLatin1String("result"))
                continue;
            answer = o.value(cmd ? QStringLiteral("finalText") : QStringLiteral("result")).toString();
            ok = !o.value(QStringLiteral("is_error")).toBool() && o.value(QStringLiteral("subtype")).toString() != QLatin1String("error");
        }
        if (answer.isEmpty())
            finish(QStringLiteral("error"), err.isEmpty() ? QStringLiteral("No answer.") : err.section(QLatin1Char('\n'), -2));
        else
            finish(ok ? QStringLiteral("done") : QStringLiteral("error"), answer.trimmed());
    });
    connect(p, &QProcess::errorOccurred, this, [p, finish](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) {
            finish(QStringLiteral("error"), p->errorString());
            p->deleteLater();
        }
    });
    p->start();
    p->write(stdinText.toUtf8());
    p->closeWriteChannel();
}

void Agent::previewRewind(const QString &itemId)
{
    emit rewindPreview(itemId, {{QStringLiteral("canRewind"), false}, {QStringLiteral("reason"), QStringLiteral("Not supported for this agent.")}});
}

void Agent::rewind(const QString &itemId, bool, bool)
{
    emit rewindFailed(itemId, QStringLiteral("Not supported for this agent."));
}

// ---------------------------------------------------------------------------
// basebox boxes
// ---------------------------------------------------------------------------

bool Agent::placeInBox(const QString &box)
{
    if (!m_opts.box.isEmpty() || box.isEmpty() || isBusy())
        return false;
    m_opts.box = box;
    emit boxChanged();
    return true;
}

bool Agent::ensureBox()
{
    auto *app = AppController::instance();
    Boxes *boxes = app->boxes();
    if (m_opts.box.isEmpty()) {
        if (!boxes->enabled())
            return true; // no basebox: on the host, as always
        setError(QStringLiteral("%1 has no basebox box yet. With basebox, agents run only in a project box: create one for the project, "
                                "or choose an existing box whose project folder has it.")
                     .arg(app->shortenPath(projectPath())));
        return false;
    }
    if (!boxes->enabled()) {
        setError(QStringLiteral("This agent runs in basebox box %1, but basebox isn't installed any more.").arg(m_opts.box));
        return false;
    }
    if (m_opts.engine != QLatin1String("claude") && m_opts.engine != QLatin1String("cursor") && m_opts.engine != QLatin1String("codex")) {
        setError(QStringLiteral("%1 agents can't run in basebox boxes yet (Claude Code, Cursor Agent and Codex can).").arg(engineLabel()));
        return false;
    }
    QString err;
    if (!boxes->prepare(m_opts.box, &err)) {
        setError(QStringLiteral("Box %1 isn't ready for agents: %2").arg(m_opts.box, err));
        return false;
    }
    return true;
}

QString Agent::claudeHome() const
{
    if (m_opts.box.isEmpty())
        return QDir::homePath();
    const Boxes::Box *b = AppController::instance()->boxes()->box(m_opts.box);
    return b ? b->home : QString();
}

QString Agent::runCwd() const
{
    if (m_opts.box.isEmpty())
        return m_opts.cwd;
    const QString inBox = AppController::instance()->boxes()->inBoxPath(m_opts.box, m_opts.cwd);
    return inBox.isEmpty() ? m_opts.cwd : inBox; // the project folder may be shown elsewhere in the box
}

Agent::Launch Agent::cliLaunch(const QString &hostProgram, const QString &boxApp, const QString &boxProgram, const QStringList &args,
                               const QMap<QString, QString> &env, const QMap<QString, QString> &secretEnv) const
{
    Launch l;
    if (m_opts.box.isEmpty()) {
        l.program = hostProgram;
        l.arguments = args;
        l.workingDirectory = m_opts.cwd;
        l.environment = AgentUtil::agentEnvironment();
        if (boxApp == QLatin1String("claude-code"))
            applyClaudeCodeEnvironment(l.environment);
        for (auto it = env.cbegin(); it != env.cend(); ++it)
            l.environment.insert(it.key(), it.value());
        for (auto it = secretEnv.cbegin(); it != secretEnv.cend(); ++it)
            l.environment.insert(it.key(), it.value());
        // Claude Code's -p sessions say they are an sdk-cli; Anthropic's API sees the cli an interactive session is
        // (ClaudeProxy: the same rewrite a box's gateway does).
        if (boxApp == QLatin1String("claude-code") && m_opts.engine != QLatin1String("ollama"))
            AppController::instance()->claudeProxy()->wrap(&l.program, &l.arguments, &l.environment);
        return l;
    }
    Boxes *boxes = AppController::instance()->boxes();
    Boxes::Command cmd;
    cmd.cwd = runCwd();
    cmd.argv = QStringList{boxProgram} + args;
    cmd.env = env;
    if (boxApp == QLatin1String("claude-code")) {
        // Sealed (BoxGateway): the box never has the user's token. Claude Code sends a placeholder to its gateway, which
        // puts the real one in on the host.
        const QMap<QString, QString> seal = boxes->claudeSealEnv(claudeAccount()); // naming its account (for the gateway)
        for (auto it = seal.cbegin(); it != seal.cend(); ++it)
            cmd.env.insert(it.key(), it.value());
    }
    cmd.secretEnv = secretEnv;
    cmd.app = boxApp;
    cmd.gateway = true;
    const Boxes::Launch w = boxes->wrap(m_opts.box, cmd);
    l.program = w.program;
    l.arguments = w.arguments;
    l.workingDirectory = QDir::homePath(); // basebox's own (host) directory; the command's is --cwd
    l.environment = w.environment;
    return l;
}

namespace {
// Claude Code on a local Ollama model: Ollama's Anthropic-compatible API, and `model` in place of every Claude one.
// An empty value means "remove this variable" (the user's Anthropic sign-in is not sent to Ollama).
QMap<QString, QString> ollamaEnvironment(const QString &model)
{
    return {
        {QStringLiteral("ANTHROPIC_BASE_URL"), EngineCatalog::ollamaUrl()},
        {QStringLiteral("ANTHROPIC_AUTH_TOKEN"), QStringLiteral("ollama")},
        {QStringLiteral("ANTHROPIC_API_KEY"), QString()},
        {QStringLiteral("ANTHROPIC_MODEL"), model},
        {QStringLiteral("ANTHROPIC_DEFAULT_OPUS_MODEL"), model},
        {QStringLiteral("ANTHROPIC_DEFAULT_SONNET_MODEL"), model},
        {QStringLiteral("ANTHROPIC_DEFAULT_HAIKU_MODEL"), model},
        {QStringLiteral("CLAUDE_CODE_SUBAGENT_MODEL"), model},
    };
}
} // namespace

void Agent::applyClaudeCodeEnvironment(QProcessEnvironment &env) const
{
    if (m_opts.engine != QLatin1String("ollama")) {
        ClaudeAccounts *accounts = AppController::instance()->claudeAccounts();
        accounts->applyTo(claudeAccount().isEmpty() ? accounts->active() : claudeAccount(), env); // its Claude account
        return;
    }
    // "" = the first pulled model. Every model Claude Code would pick (opus/sonnet/haiku, subagents) is this one.
    const QMap<QString, QString> ollama = ollamaEnvironment(m_opts.model.isEmpty() ? EngineCatalog::ollamaModels().value(0) : m_opts.model);
    for (auto it = ollama.cbegin(); it != ollama.cend(); ++it) {
        if (it.value().isEmpty())
            env.remove(it.key()); // the user's Anthropic sign-in is not sent to Ollama
        else
            env.insert(it.key(), it.value());
    }
}

QString Agent::writeLaunchFile(const QString &prefix, const QString &name, const QByteArray &data) const
{
    if (m_opts.box.isEmpty())
        return AgentUtil::writeRuntimeFile(prefix, name, data);
    Boxes *boxes = AppController::instance()->boxes();
    const QString rel = QStringLiteral("agents/%1/%2-%3").arg(m_id, prefix, name);
    const QString host = boxes->serviceFile(m_opts.box, rel, false);
    if (host.isEmpty() || !AgentUtil::writeFileAtomic(host, data))
        return {};
    QFile::setPermissions(host, QFile::ReadOwner | QFile::WriteOwner);
    return boxes->serviceFile(m_opts.box, rel, true);
}

QString Agent::launchDirectory(const QString &dir, const QString &name) const
{
    if (m_opts.box.isEmpty() || dir.isEmpty())
        return dir;
    Boxes *boxes = AppController::instance()->boxes();
    const QString rel = QStringLiteral("agents/%1/%2").arg(m_id, name);
    const QString host = boxes->serviceFile(m_opts.box, rel, false);
    if (host.isEmpty())
        return {};
    QDir(host).removeRecursively();
    if (!AgentUtil::copyTree(dir, host))
        return {};
    return boxes->serviceFile(m_opts.box, rel, true);
}

QString Agent::hubSocketPath() const
{
    if (m_opts.box.isEmpty())
        return m_hub ? m_hub->socketPath() : QString();
    return AppController::instance()->boxes()->serviceFile(m_opts.box, QStringLiteral("hub.sock"), true);
}

QString Agent::bridgeProgram() const
{
    if (m_opts.box.isEmpty())
        return AppController::instance()->bridgePath();
    return AppController::instance()->boxes()->serviceFile(m_opts.box, QStringLiteral("orch-bridge"), true);
}
