#pragma once

#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class AppController;

// Discovers Claude Code / Command Code sessions that live outside the app:
//   liveSessions   — processes running right now in some terminal (grab-able)
//   recentSessions — saved transcripts that can be resumed
//
// liveSessions entries (QVariantMap):
//   engine "claude"|"cmd", pid (int), sessionId, cwd, name, title (first prompt / name),
//   status "busy"|"idle"|"unknown", tty ("/dev/pts/3" or ""), startedAt (QDateTime),
//   transcriptPath, terminal (best-effort terminal app name, e.g. "kitty", "tmux")
// recentSessions entries:
//   engine, sessionId, cwd, title, updatedAt (QDateTime), sizeBytes, transcriptPath, live (bool)
class SessionScanner : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(QVariantList liveSessions READ liveSessions NOTIFY changed)
    Q_PROPERTY(QVariantList recentSessions READ recentSessions NOTIFY changed)
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)

public:
    explicit SessionScanner(AppController *app, QObject *parent = nullptr);

    QVariantList liveSessions() const { return m_live; }
    QVariantList recentSessions() const { return m_recent; }
    bool scanning() const { return m_scanning; }

    Q_INVOKABLE void refresh();

    // Take a session into the app.
    //   mode "takeover" — stop the terminal process, then resume the session here
    //        "whenIdle" — like takeover but waits until the terminal session is idle
    //        "fork"     — leave the original running; continue a forked copy here
    //        "resume"   — (recent sessions) resume a saved transcript
    // Returns the new Agent* (or nullptr on failure; see error signal).
    Q_INVOKABLE QObject *grab(const QVariantMap &session, const QString &mode);

signals:
    void changed();
    void scanningChanged();
    void error(const QString &message);
    void grabbed(QObject *agent);

private:
    void scanLive();
    void scanRecent();

    AppController *m_app;
    QVariantList m_live;
    QVariantList m_recent;
    bool m_scanning = false;
};
