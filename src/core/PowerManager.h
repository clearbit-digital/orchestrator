#pragma once

#include <QObject>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class AppController;
class Agent;
class QTimer;

// "Power off when finished".   QML: `App.power`.
//
// Armed, it watches until nothing is left to do — no agent working, no active goal, no running
// backlog and (unless ignoreWaiting) nothing waiting for the user — for everything or for one agent
// and its team. Once that has held for a short settle period, a cancellable countdown runs, then:
//   poweroff  — save everything, quit the app cleanly, then `systemctl poweroff` (agents can be
//               resumed with "Resume all" next time)
//   hibernate / suspend — `systemctl hibernate|suspend` (the app keeps running)
//   quit      — just quit the app
// Any work starting again during the settle period or the countdown postpones it.
// ORCH_POWER_DRY_RUN=1 logs the command instead of running it (tests).
class PowerManager : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(bool armed READ armed NOTIFY changed)
    Q_PROPERTY(QString action READ action NOTIFY changed)
    Q_PROPERTY(QString scopeAgentId READ scopeAgentId NOTIFY changed)
    Q_PROPERTY(QString scopeName READ scopeName NOTIFY changed)
    Q_PROPERTY(bool ignoreWaiting READ ignoreWaiting NOTIFY changed)
    // off | watching | settling | countdown | executing
    Q_PROPERTY(QString phase READ phase NOTIFY changed)
    Q_PROPERTY(int secondsLeft READ secondsLeft NOTIFY changed)
    // what it's still waiting for: [{kind: working|waiting, name, agentId}]
    Q_PROPERTY(QVariantList blockers READ blockers NOTIFY changed)
    // {poweroff, hibernate, suspend: bool} from logind
    Q_PROPERTY(QVariantMap capabilities READ capabilities CONSTANT)
    Q_PROPERTY(int countdownSeconds READ countdownSeconds CONSTANT)

public:
    explicit PowerManager(AppController *app);

    bool armed() const { return m_armed; }
    QString action() const { return m_action; }
    QString scopeAgentId() const { return m_scopeAgentId; }
    QString scopeName() const;
    bool ignoreWaiting() const { return m_ignoreWaiting; }
    QString phase() const { return m_phase; }
    int secondsLeft() const { return m_secondsLeft; }
    QVariantList blockers() const { return m_blockers; }
    QVariantMap capabilities() const { return m_caps; }
    int countdownSeconds() const { return m_countdownSec; }

    // opts: {action: poweroff|hibernate|suspend|quit, scopeAgentId: "" = everything, ignoreWaiting}
    Q_INVOKABLE void arm(const QVariantMap &opts);
    Q_INVOKABLE void disarm();
    Q_INVOKABLE void executeNow();
    // Last choices, for the UI
    Q_INVOKABLE QVariantMap lastOptions() const;

    // For tests: shorter settle / countdown.
    void setTimings(int settleSec, int countdownSec);

signals:
    void changed();
    void countdownStarted();
    void postponed(const QString &reason);
    void executed(const QString &action, const QString &command);

private:
    void evaluate();
    QVariantList computeBlockers() const;
    bool inScope(const Agent *a) const;
    void setPhase(const QString &phase);
    void execute();
    QStringList commandFor(const QString &action) const;

    AppController *m_app;
    QTimer *m_tick = nullptr;
    bool m_armed = false;
    QString m_action = QStringLiteral("poweroff");
    QString m_scopeAgentId;
    QString m_scopeNameCache;
    bool m_ignoreWaiting = false;
    QString m_phase = QStringLiteral("off");
    QVariantList m_blockers;
    QVariantMap m_caps;
    int m_settleSec = 20;
    int m_countdownSec = 60;
    int m_secondsLeft = 0;
    qint64 m_idleSinceMs = 0;
};
