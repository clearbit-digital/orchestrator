#pragma once

#include <QDateTime>
#include <QObject>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class AppController;
class QSocketNotifier;
class QTimer;

// Command Code plan usage / credits.   QML: `App.cmdUsage`.
//
// Command Code only shows usage in its interactive `/usage` panel, so we open `cmd` in a hidden
// pseudo-terminal (no prompt is sent, no model call is made), run `/usage`, read the panel and
// close it again. Command Code handles its own login; the app never touches its credentials.
//
// usage: {plan, planStatus, usedPercent, requestsThisMonth, daysToRenew,
//         fiveHour: {percent, resetsAt}, weekly: {percent, resetsAt}, updatedAt, error}
class CmdUsage : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(QVariantMap usage READ usage NOTIFY usageChanged)
    Q_PROPERTY(bool refreshing READ refreshing NOTIFY refreshingChanged)

public:
    explicit CmdUsage(AppController *app);
    ~CmdUsage() override;

    QVariantMap usage() const { return m_usage; }
    bool refreshing() const { return m_pid > 0; }

    Q_INVOKABLE void refresh();
    void setUsage(const QVariantMap &usage) { m_usage = usage; emit usageChanged(); } // demo data
    // Parse the text of the /usage panel (exposed for tests).
    static QVariantMap parse(const QString &panelText);

signals:
    void usageChanged();
    void refreshingChanged();

private:
    void onReadable();
    void step();
    void finish(const QString &error);
    QString plainText() const;

    AppController *m_app;
    QVariantMap m_usage;
    int m_pid = -1;
    int m_fd = -1;
    QSocketNotifier *m_notifier = nullptr;
    QTimer *m_stepTimer = nullptr;
    QTimer *m_autoTimer = nullptr;
    QByteArray m_raw;
    qint64 m_startedMs = 0;
    int m_phase = 0; // 0 wait for prompt, 1 typed /usage, 2 sent enter, 3 waiting for the panel
    int m_sentAtLen = 0;
};
