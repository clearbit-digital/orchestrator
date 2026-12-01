#pragma once

#include <QHash>
#include <QObject>

class AppController;

// System notifications while the app is in the background: freedesktop
// org.freedesktop.Notifications over D-Bus when a notification daemon runs,
// else Hyprland's built-in `hyprctl notify`. Clicking a D-Bus notification
// emits AppController::focusAgentRequested.
class DesktopNotifier : public QObject
{
    Q_OBJECT
public:
    explicit DesktopNotifier(AppController *app);

    // level: info | success | warning | error | attention
    void show(const QString &title, const QString &body, const QString &agentId, const QString &level);

private slots:
    void onActionInvoked(uint id, const QString &actionKey);

private:
    bool viaDBus(const QString &title, const QString &body, const QString &agentId, const QString &level);
    bool viaHyprland(const QString &title, const QString &body, const QString &level);

    AppController *m_app;
    bool m_enabled = true;
    QHash<uint, QString> m_agentFor; // notification id -> agent id
};
