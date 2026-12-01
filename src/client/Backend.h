#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

class RemoteClient;
class QQmlEngine;
class QJSEngine;

// QML singleton `Backend`: the UI's link to orchestrator-server. Finds the running server (or
// starts one), replaces a server that is older than this build (the new one takes its sessions
// over live), reconnects when the server goes away for a moment (a handover to a newer build),
// and lets the user stop the server — closing the window leaves it, and the agents, running.
class Backend : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    // connecting | connected | reconnecting | failed | outdated
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString message READ message NOTIFY stateChanged)
    Q_PROPERTY(QString socketPath READ socketPath CONSTANT)
    Q_PROPERTY(qint64 serverPid READ serverPid NOTIFY stateChanged)
    // demo / screenshot runs: a server of our own that ends with this window
    Q_PROPERTY(bool privateServer READ privateServer CONSTANT)

public:
    struct Options {
        QString socketPath;
        QStringList serverArgs;      // for a server we start
        bool privateServer = false;
        bool mayStart = true;        // start a server when none runs
        bool mayReplace = true;      // replace a running server older than this build
    };
    Backend(RemoteClient *client, const Options &opts, QObject *parent = nullptr);
    static Backend *instance();
    static Backend *create(QQmlEngine *, QJSEngine *);

    // First connection (blocking): "" once connected, else what went wrong.
    QString start(int timeoutMs);

    bool connected() const;
    QString state() const { return m_state; }
    QString message() const { return m_message; }
    QString socketPath() const { return m_opts.socketPath; }
    qint64 serverPid() const;
    bool privateServer() const { return m_opts.privateServer; }

    // Stop the server and every agent (they can be resumed next time); the UI closes with it.
    Q_INVOKABLE void quitServer();
    Q_INVOKABLE void retry();

    static QString runtimeDir();
    static QString defaultSocketPath();
    static QString serverExecutable(); // orchestrator-server next to this binary

signals:
    void stateChanged();

private:
    bool spawnServer();
    QString waitForServer(qint64 notPid, int timeoutMs);
    bool newerThan(const QVariantMap &server) const;
    bool serverRebuilt(const QVariantMap &server) const;
    bool reexecIfRebuilt();
    void onConnectedChanged();
    void reconnectTick();
    void setState(const QString &state, const QString &message = {});

    RemoteClient *m_client;
    Options m_opts;
    QString m_state = QStringLiteral("connecting");
    QString m_message;
    QDateTime m_exeMtime; // this UI's binary when it started
    QTimer m_reconnect;
    QElapsedTimer m_lost;
    bool m_spawnedSinceLost = false;
    bool m_quitting = false;
};
