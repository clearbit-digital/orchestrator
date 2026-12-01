#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include "RemoteTypes.h"

class QQmlEngine;
class QJSEngine;
class QUdpSocket;
class RemoteClient;

// QML singleton `Link`: the phone's connection to orchestrator-server on the desktop (remote access,
// see src/server/server_main.cpp). Pairs with a server (host, port, 6-digit PIN — remembered, so the
// PIN is only ever typed once), connects in the background, reconnects when the network or the server
// goes away for a while, finds servers on the local network (on start too, so a changed address fixes
// itself), and hands the QML the server's `App` once it's here.
//
// Demo mode shows the built-in sample data instead (Store.qml), for trying the app without a server.
class Link : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // unpaired | connecting | connected | reconnecting | failed
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    // what went wrong, or what's happening ("Orchestrator was closed on dan-desktop")
    Q_PROPERTY(QString message READ message NOTIFY stateChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    // the server's App (AppController proxy); null until the first connection. Stays (with the last
    // state it had) while reconnecting.
    Q_PROPERTY(AppController *app READ app NOTIFY appChanged)
    Q_PROPERTY(bool demo READ demo WRITE setDemo NOTIFY demoChanged)
    Q_PROPERTY(bool paired READ paired NOTIFY pairingChanged)
    Q_PROPERTY(QString host READ host NOTIFY pairingChanged)
    Q_PROPERTY(int port READ port NOTIFY pairingChanged)
    // the server's host name (from its welcome), else the address we connect to
    Q_PROPERTY(QString serverName READ serverName NOTIFY stateChanged)
    // TCP connect time of the last connection (about one network round trip)
    Q_PROPERTY(int latencyMs READ latencyMs NOTIFY stateChanged)
    // servers that answered discover(): [{name, host, port, compatible}]
    Q_PROPERTY(QVariantList servers READ servers NOTIFY serversChanged)
    Q_PROPERTY(bool discovering READ discovering NOTIFY serversChanged)

public:
    explicit Link(RemoteClient *client, QObject *parent = nullptr);
    ~Link() override;
    static Link *instance();
    static Link *create(QQmlEngine *, QJSEngine *);

    // Connect to the remembered server, if there is one.
    void start();

    QString state() const { return m_state; }
    QString message() const { return m_message; }
    bool connected() const { return m_state == QLatin1String("connected"); }
    AppController *app() const;
    bool demo() const { return m_demo; }
    void setDemo(bool on);
    bool paired() const { return !m_host.isEmpty(); }
    QString host() const { return m_host; }
    int port() const { return m_port; }
    QString serverName() const;
    int latencyMs() const { return m_latencyMs; }
    QVariantList servers() const { return m_servers; }
    bool discovering() const { return m_discovering; }

    // Remember this server and connect to it.
    Q_INVOKABLE void pair(const QString &host, int port, const QString &code);
    // Connect again now (after a failure, or to skip the wait between attempts).
    Q_INVOKABLE void reconnect();
    // Forget the server (and disconnect).
    Q_INVOKABLE void unpair();
    // Look for servers on the local network (results in `servers` over the next seconds).
    Q_INVOKABLE void discover();

signals:
    void stateChanged();
    void appChanged();
    void demoChanged();
    void pairingChanged();
    void serversChanged();

private:
    void connectNow();
    void onConnectFinished(const QString &error);
    void onConnectedChanged();
    void onShutdown(const QString &reason);
    void scheduleRetry(int ms = -1);
    void setState(const QString &state, const QString &message = {});
    void sendProbes();
    void onDiscoveryReply();
    // Look for the paired computer, unless a search is already running.
    void lookForServer();
    // A server we paired with answered discovery (its address may have changed): use it.
    void adoptServer(const QString &host, int port, const QString &name);

    RemoteClient *m_client;
    QString m_state = QStringLiteral("unpaired");
    QString m_message;
    bool m_demo = false;
    QString m_host;
    int m_port = 0;
    QString m_code;
    QString m_serverName;         // the paired computer's name (from its welcome), for discovery
    bool m_everConnected = false; // with these pairing details: then failures are retried
    int m_attempt = 0;            // retries since the connection was lost
    int m_latencyMs = 0;
    QElapsedTimer m_connectClock;
    QTimer m_retry;

    QUdpSocket *m_udp = nullptr;
    QVariantList m_servers;
    bool m_discovering = false;
    QTimer m_discoverEnd;
};
