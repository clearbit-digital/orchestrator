#pragma once

#include <QObject>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

// Remote access: phones and tablets (the Android app, mobile/) use the server over the network.
// QML: `App.remoteAccess`.
//
// This is the switch and what the UI shows about it; the server does the serving (ObjectServer::
// listenTcp). orchestrator-server connects the two: it listens while `enabled`, starts again when
// the pairing code changes, and reports back with setStatus() / setDevices(). Without a server (tests,
// demo and private servers) `available` is false and switching does nothing.
//
// enabled is the setting remote/enabled (kept across restarts), or --listen for one run. The 6-digit
// pairing PIN lives in a file only the user can read (pairingCodePath); phones prove they know it
// without sending it (Wire::authProof), and only have to enter it once (the app remembers it).
class RemoteAccess : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    // serving right now (false while enabled when the port couldn't be opened: see error)
    Q_PROPERTY(bool listening READ listening NOTIFY changed)
    Q_PROPERTY(int port READ port NOTIFY changed)
    // the 6-digit PIN the phone types once when pairing
    Q_PROPERTY(QString pairingCode READ pairingCode NOTIFY changed)
    // this computer's LAN addresses (what to type on the phone if discovery doesn't find it)
    Q_PROPERTY(QStringList addresses READ addresses NOTIFY changed)
    // phones connected now ("Pixel 7 at 192.168.1.23")
    Q_PROPERTY(QStringList devices READ devices NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)

public:
    explicit RemoteAccess(QObject *parent = nullptr);

    bool available() const { return m_available; }
    bool enabled() const { return m_enabled; }
    void setEnabled(bool on);
    bool listening() const { return m_listening; }
    int port() const { return m_port; }
    QString pairingCode() const { return m_code; }
    QStringList addresses() const;
    QStringList devices() const { return m_devices; }
    QString error() const { return m_error; }

    // A new pairing PIN: phones paired with the old one are disconnected and have to pair again.
    Q_INVOKABLE void newPairingCode();

    // ---- the server's side ----
    void setAvailable(bool on);
    // for this run only (--listen), not saved
    void enableForThisRun();
    void setStatus(bool listening, int port, const QString &error);
    void setDevices(const QStringList &devices);

    // shared with the server's command line (--remote-access, --new-pairing-code)
    static QString pairingCodePath();
    static QString loadPairingCode(bool renew = false); // creates one when there is none
    static quint16 configuredPort();

signals:
    void changed();
    // the server should (re)start or stop serving: enabled or the pairing PIN changed
    void reconfigure();

private:
    bool m_available = false;
    bool m_enabled = false;
    bool m_listening = false;
    int m_port = 0;
    QString m_code;
    QStringList m_devices;
    QString m_error;
};
