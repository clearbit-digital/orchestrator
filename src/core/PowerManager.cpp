#include "PowerManager.h"
#include "AgentUtil.h"
#include "AppController.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDateTime>
#include <QProcess>
#include <QTimer>

PowerManager::PowerManager(AppController *app)
    : QObject(app)
    , m_app(app)
{
    // What logind allows without a password prompt ("yes"); "challenge" would need interactive auth.
    QDBusInterface login1(QStringLiteral("org.freedesktop.login1"), QStringLiteral("/org/freedesktop/login1"),
                          QStringLiteral("org.freedesktop.login1.Manager"), QDBusConnection::systemBus());
    auto can = [&](const char *method) {
        if (!login1.isValid())
            return false;
        const QDBusReply<QString> r = login1.call(QLatin1String(method));
        return r.isValid() && r.value() == QLatin1String("yes");
    };
    m_caps = {{QStringLiteral("poweroff"), can("CanPowerOff")},
              {QStringLiteral("hibernate"), can("CanHibernate")},
              {QStringLiteral("suspend"), can("CanSuspend")},
              {QStringLiteral("quit"), true}};

    m_tick = new QTimer(this);
    m_tick->setInterval(1000);
    connect(m_tick, &QTimer::timeout, this, &PowerManager::evaluate);
}

QString PowerManager::scopeName() const
{
    if (m_scopeAgentId.isEmpty())
        return {};
    if (Agent *a = m_app->agentById(m_scopeAgentId))
        return a->name();
    return m_scopeNameCache;
}

QVariantMap PowerManager::lastOptions() const
{
    return {{QStringLiteral("action"), m_app->setting(QStringLiteral("power/action"), QStringLiteral("poweroff"))},
            {QStringLiteral("ignoreWaiting"), m_app->setting(QStringLiteral("power/ignoreWaiting"), false)}};
}

void PowerManager::setTimings(int settleSec, int countdownSec)
{
    m_settleSec = qMax(0, settleSec);
    m_countdownSec = qMax(1, countdownSec);
}

void PowerManager::arm(const QVariantMap &opts)
{
    QString action = opts.value(QStringLiteral("action"), QStringLiteral("poweroff")).toString();
    if (!m_caps.value(action).toBool())
        action = QStringLiteral("quit");
    m_action = action;
    m_scopeAgentId = opts.value(QStringLiteral("scopeAgentId")).toString();
    if (Agent *a = m_app->agentById(m_scopeAgentId))
        m_scopeNameCache = a->name();
    m_ignoreWaiting = opts.value(QStringLiteral("ignoreWaiting")).toBool();
    m_app->setSetting(QStringLiteral("power/action"), m_action);
    m_app->setSetting(QStringLiteral("power/ignoreWaiting"), m_ignoreWaiting);
    m_armed = true;
    m_idleSinceMs = 0;
    m_phase = QStringLiteral("watching");
    m_tick->start();
    evaluate();
    emit changed();
}

void PowerManager::disarm()
{
    if (!m_armed)
        return;
    m_armed = false;
    m_tick->stop();
    m_blockers.clear();
    m_secondsLeft = 0;
    m_phase = QStringLiteral("off");
    emit changed();
}

void PowerManager::setPhase(const QString &phase)
{
    if (m_phase == phase)
        return;
    m_phase = phase;
    emit changed();
}

bool PowerManager::inScope(const Agent *a) const
{
    if (m_scopeAgentId.isEmpty())
        return true;
    // the agent itself and everything it started (workers, goal workers, …)
    for (const Agent *x = a; x; x = m_app->agentById(x->parentId())) {
        if (x->id() == m_scopeAgentId)
            return true;
        if (x->parentId().isEmpty())
            break;
    }
    return false;
}

QVariantList PowerManager::computeBlockers() const
{
    QVariantList out;
    auto add = [&](const QString &kind, const QString &name, const QString &agentId = {}) {
        out << QVariantMap{{QStringLiteral("kind"), kind}, {QStringLiteral("name"), name}, {QStringLiteral("agentId"), agentId}};
    };
    QSet<QString> scoped;
    for (Agent *a : m_app->agents()->agents()) {
        if (!inScope(a) || a->role() == QLatin1String("helper"))
            continue;
        scoped.insert(a->id());
        const bool waiting = a->status() == QLatin1String("waiting") || a->pendingPermissions() > 0;
        if (waiting)
            add(QStringLiteral("waiting"), a->name(), a->id());
        else if (a->isBusy() || (a->isAlive() && a->queuedCount() > 0))
            add(QStringLiteral("working"), a->name(), a->id());
        else if (a->status() == QLatin1String("queued") && m_app->agentById(a->startAfter()))
            add(QStringLiteral("queued"), a->name(), a->id()); // starts by itself after that agent's turn
    }
    // Goals keep going between turns; running backlogs start new items.
    for (const QVariant &v : m_app->goals()->goals()) {
        const QVariantMap g = v.toMap();
        if (g.value(QStringLiteral("status")).toString() == QLatin1String("active") && scoped.contains(g.value(QStringLiteral("agentId")).toString()))
            add(QStringLiteral("working"), QStringLiteral("Goal: ") + AgentUtil::truncate(g.value(QStringLiteral("objective")).toString(), 60),
                g.value(QStringLiteral("agentId")).toString());
    }
    if (m_scopeAgentId.isEmpty()) {
        for (const QVariant &v : m_app->backlogs()->backlogs()) {
            const QVariantMap b = v.toMap();
            if (b.value(QStringLiteral("running")).toBool())
                add(QStringLiteral("working"), QStringLiteral("Backlog: ") + b.value(QStringLiteral("name")).toString());
        }
    }
    // Things only the user can unblock.
    int proposals = 0;
    for (int i = 0; i < m_app->spawnQueue()->count(); ++i) {
        const QVariantMap p = m_app->spawnQueue()->get(i);
        if (p.value(QStringLiteral("state")).toString() == QLatin1String("pending")
            && (m_scopeAgentId.isEmpty() || scoped.contains(p.value(QStringLiteral("orchestratorId")).toString())))
            ++proposals;
    }
    if (proposals > 0)
        add(QStringLiteral("waiting"), QStringLiteral("%1 proposed worker%2").arg(proposals).arg(proposals == 1 ? QString() : QStringLiteral("s")));
    if (m_scopeAgentId.isEmpty() && m_app->comms()->openQuestions() > 0)
        add(QStringLiteral("waiting"), QStringLiteral("%1 open question%2 for you").arg(m_app->comms()->openQuestions())
                                           .arg(m_app->comms()->openQuestions() == 1 ? QString() : QStringLiteral("s")));
    return out;
}

void PowerManager::evaluate()
{
    if (!m_armed || m_phase == QLatin1String("executing"))
        return;
    if (!m_scopeAgentId.isEmpty() && !m_app->agentById(m_scopeAgentId)) {
        // The agent it was watching is gone: nothing left to wait for in that scope.
        m_scopeAgentId.clear();
        m_scopeNameCache.clear();
        disarm();
        emit postponed(QStringLiteral("The agent was removed — power off cancelled."));
        return;
    }
    const QVariantList all = computeBlockers();
    QVariantList blocking;
    for (const QVariant &v : all)
        if (!(m_ignoreWaiting && v.toMap().value(QStringLiteral("kind")).toString() == QLatin1String("waiting")))
            blocking << v;
    const bool listChanged = all != m_blockers;
    m_blockers = all;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!blocking.isEmpty()) {
        if (m_phase == QLatin1String("countdown") || m_phase == QLatin1String("settling")) {
            const QString who = blocking.first().toMap().value(QStringLiteral("name")).toString();
            if (m_phase == QLatin1String("countdown"))
                emit postponed(QStringLiteral("%1 started working again — waiting until it's finished.").arg(who));
        }
        m_idleSinceMs = 0;
        m_secondsLeft = 0;
        setPhase(QStringLiteral("watching"));
        if (listChanged)
            emit changed();
        return;
    }
    if (m_idleSinceMs == 0)
        m_idleSinceMs = now;
    if (m_phase == QLatin1String("watching") || m_phase == QLatin1String("settling")) {
        // Make sure it stays quiet (an orchestrator may be woken by a report a moment later).
        const int settledFor = int((now - m_idleSinceMs) / 1000);
        if (settledFor < m_settleSec) {
            setPhase(QStringLiteral("settling"));
            if (listChanged)
                emit changed();
            return;
        }
        m_secondsLeft = m_countdownSec;
        setPhase(QStringLiteral("countdown"));
        emit countdownStarted();
        const QString what = m_action == QLatin1String("poweroff") ? QStringLiteral("Powering off")
                             : m_action == QLatin1String("hibernate") ? QStringLiteral("Hibernating")
                             : m_action == QLatin1String("suspend") ? QStringLiteral("Suspending") : QStringLiteral("Quitting");
        emit m_app->notify(QStringLiteral("%1 in %2 s").arg(what).arg(m_countdownSec),
                           m_scopeAgentId.isEmpty() ? QStringLiteral("All agents have finished. Open the app to cancel.")
                                                    : QStringLiteral("%1 has finished. Open the app to cancel.").arg(scopeName()),
                           {}, QStringLiteral("attention"));
        return;
    }
    if (m_phase == QLatin1String("countdown")) {
        if (--m_secondsLeft <= 0) {
            execute();
            return;
        }
        emit changed();
    }
}

void PowerManager::executeNow()
{
    if (!m_armed)
        return;
    execute();
}

QStringList PowerManager::commandFor(const QString &action) const
{
    if (action == QLatin1String("poweroff"))
        return {QStringLiteral("systemctl"), QStringLiteral("poweroff")};
    if (action == QLatin1String("hibernate"))
        return {QStringLiteral("systemctl"), QStringLiteral("hibernate")};
    if (action == QLatin1String("suspend"))
        return {QStringLiteral("systemctl"), QStringLiteral("suspend")};
    return {};
}

void PowerManager::execute()
{
    const QString action = m_action;
    const QStringList cmd = commandFor(action);
    // Never really power off from the demo (sample data, screenshots) or when asked not to (tests).
    const bool dryRun = qEnvironmentVariableIntValue("ORCH_POWER_DRY_RUN") == 1 || QCoreApplication::arguments().contains(QStringLiteral("--demo"));
    setPhase(QStringLiteral("executing"));
    m_tick->stop();
    emit executed(action, cmd.join(QLatin1Char(' ')));

    if (action == QLatin1String("hibernate") || action == QLatin1String("suspend")) {
        // The app keeps running; agents simply resume when the machine wakes.
        m_app->saveNow();
        if (dryRun)
            qInfo("power: dry run, would run: %s", qPrintable(cmd.join(QLatin1Char(' '))));
        else if (!QProcess::startDetached(cmd.first(), cmd.mid(1)))
            emit m_app->notify(QStringLiteral("Couldn't %1").arg(action), cmd.join(QLatin1Char(' ')) + QStringLiteral(" failed to start"), {}, QStringLiteral("error"));
        disarm();
        return;
    }
    if (!cmd.isEmpty()) {
        // Power off after the app has quit cleanly (state saved, agents stopped): a detached helper
        // waits for this process to exit (at most 30 s), then powers off.
        const QString script = QStringLiteral("for i in $(seq 60); do kill -0 %1 2>/dev/null || break; sleep 0.5; done; %2")
                                   .arg(QCoreApplication::applicationPid())
                                   .arg(dryRun ? QStringLiteral("echo 'power: dry run, would run: %1' >> \"${ORCH_POWER_DRY_RUN_LOG:-/dev/null}\"").arg(cmd.join(QLatin1Char(' ')))
                                               : QStringLiteral("exec ") + cmd.join(QLatin1Char(' ')));
        if (!QProcess::startDetached(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), script})) {
            emit m_app->notify(QStringLiteral("Couldn't power off"), QStringLiteral("Could not start the power-off helper."), {}, QStringLiteral("error"));
            disarm();
            return;
        }
    }
    QTimer::singleShot(200, qApp, &QCoreApplication::quit); // aboutToQuit saves everything for "Resume all"
}
