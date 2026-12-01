#include "RemoteAccess.h"

#include "remote/Wire.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QSettings>

#include <algorithm>

namespace {
const QString kEnabledKey = QStringLiteral("remote/enabled");

// Six digits, short enough to type on the phone. Phones prove they know it (HMAC over a
// per-connection challenge) without sending it.
QString newCode()
{
    return QStringLiteral("%1").arg(QRandomGenerator::system()->bounded(1000000), 6, 10, QLatin1Char('0'));
}

// A stored code is usable when it is exactly six digits; older, longer codes are replaced.
bool usable(const QString &code)
{
    const QString c = code.trimmed();
    return c.size() == 6 && std::all_of(c.cbegin(), c.cend(), [](QChar ch) { return ch.isDigit(); });
}
} // namespace

RemoteAccess::RemoteAccess(QObject *parent)
    : QObject(parent)
    , m_enabled(QSettings().value(kEnabledKey, false).toBool())
    , m_port(configuredPort())
{
}

void RemoteAccess::setEnabled(bool on)
{
    if (on == m_enabled)
        return;
    m_enabled = on;
    QSettings().setValue(kEnabledKey, on);
    if (on && m_code.isEmpty())
        m_code = loadPairingCode();
    if (!on)
        m_error.clear();
    emit changed();
    emit reconfigure();
}

void RemoteAccess::enableForThisRun()
{
    if (m_enabled)
        return;
    m_enabled = true;
    emit changed();
}

QStringList RemoteAccess::addresses() const
{
    QStringList out;
    for (const QHostAddress &a : QNetworkInterface::allAddresses())
        if (!a.isLoopback() && a.protocol() == QAbstractSocket::IPv4Protocol)
            out << a.toString();
    return out;
}

void RemoteAccess::newPairingCode()
{
    m_code = loadPairingCode(true);
    emit changed();
    emit reconfigure(); // the server starts over: phones with the old code are dropped
}

void RemoteAccess::setAvailable(bool on)
{
    if (on == m_available)
        return;
    m_available = on;
    if (on && m_code.isEmpty())
        m_code = loadPairingCode();
    emit changed();
}

void RemoteAccess::setStatus(bool listening, int port, const QString &error)
{
    if (listening == m_listening && port == m_port && error == m_error)
        return;
    m_listening = listening;
    m_port = port;
    m_error = error;
    emit changed();
}

void RemoteAccess::setDevices(const QStringList &devices)
{
    if (devices == m_devices)
        return;
    m_devices = devices;
    emit changed();
}

QString RemoteAccess::pairingCodePath()
{
    return QFileInfo(QSettings().fileName()).absoluteDir().filePath(QStringLiteral("remote-pairing-code"));
}

QString RemoteAccess::loadPairingCode(bool renew)
{
    QFile f(pairingCodePath());
    if (!renew && f.open(QIODevice::ReadOnly)) {
        const QString code = QString::fromUtf8(f.readAll()).trimmed();
        if (usable(code))
            return code;
        f.close();
    }
    const QString code = newCode();
    QDir().mkpath(QFileInfo(f).absolutePath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        f.write(code.toUtf8() + '\n');
    } else {
        qWarning("remote access: cannot save the pairing code to %s", qPrintable(f.fileName()));
    }
    return code;
}

quint16 RemoteAccess::configuredPort()
{
    const int p = QSettings().value(QStringLiteral("remote/port"), int(Wire::kDefaultPort)).toInt();
    return p > 0 && p < 65536 ? quint16(p) : Wire::kDefaultPort;
}
