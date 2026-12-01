#include "DesktopNotifier.h"
#include "AppController.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QGuiApplication>
#include <QProcess>
#include <QStandardPaths>

static const char *kService = "org.freedesktop.Notifications";
static const char *kPath = "/org/freedesktop/Notifications";

DesktopNotifier::DesktopNotifier(AppController *app)
    : QObject(app)
    , m_app(app)
{
    // Demo and screenshot runs are for development: never pop up on the desktop.
    const QStringList args = QCoreApplication::arguments();
    m_enabled = !args.contains(QStringLiteral("--demo")) && !args.contains(QStringLiteral("--screenshot"));
    QDBusConnection::sessionBus().connect(QString::fromLatin1(kService), QString::fromLatin1(kPath), QString::fromLatin1(kService),
                                          QStringLiteral("ActionInvoked"), this, SLOT(onActionInvoked(uint, QString)));
}

void DesktopNotifier::show(const QString &title, const QString &body, const QString &agentId, const QString &level)
{
    if (!m_enabled || !m_app->setting(QStringLiteral("notifications/desktop"), true).toBool())
        return;
    // Only when the user isn't looking at the app; plain info stays in-app. In orchestrator-server
    // the UIs report whether one of their windows is in front (ObjectServer sets "orchUiActive").
    const QVariant uiActive = qApp->property("orchUiActive");
    const bool active = uiActive.isValid() ? uiActive.toBool() : QGuiApplication::applicationState() == Qt::ApplicationActive;
    if (active || level == QLatin1String("info"))
        return;
    if (!viaDBus(title, body, agentId, level))
        viaHyprland(title, body, level);
}

bool DesktopNotifier::viaDBus(const QString &title, const QString &body, const QString &agentId, const QString &level)
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return false;
    // NameHasOwner with a short timeout (isServiceRegistered would block up to 25 s on a stuck bus).
    QDBusMessage has = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                                                      QStringLiteral("org.freedesktop.DBus"), QStringLiteral("NameHasOwner"));
    has << QString::fromLatin1(kService);
    const QDBusReply<bool> owned = bus.call(has, QDBus::Block, 800);
    if (!owned.isValid() || !owned.value())
        return false;
    QDBusMessage m = QDBusMessage::createMethodCall(QString::fromLatin1(kService), QString::fromLatin1(kPath),
                                                    QString::fromLatin1(kService), QStringLiteral("Notify"));
    const uchar urgency = (level == QLatin1String("attention") || level == QLatin1String("error")) ? 2 : 1;
    QVariantMap hints{{QStringLiteral("urgency"), QVariant::fromValue(urgency)},
                      {QStringLiteral("desktop-entry"), QStringLiteral("orchestrator")}};
    m << QStringLiteral("Orchestrator") << uint(0) << QStringLiteral("orchestrator") << title << body
      << QStringList{QStringLiteral("default"), QStringLiteral("Open")} << hints << int(level == QLatin1String("attention") ? 0 : 8000);
    const QDBusReply<uint> reply = bus.call(m, QDBus::Block, 1500);
    if (!reply.isValid())
        return false;
    if (!agentId.isEmpty())
        m_agentFor.insert(reply.value(), agentId);
    return true;
}

bool DesktopNotifier::viaHyprland(const QString &title, const QString &body, const QString &level)
{
    if (qEnvironmentVariableIsEmpty("HYPRLAND_INSTANCE_SIGNATURE") || QStandardPaths::findExecutable(QStringLiteral("hyprctl")).isEmpty())
        return false;
    const QString color = level == QLatin1String("error") ? QStringLiteral("rgb(f16b6b)")
                          : level == QLatin1String("success") ? QStringLiteral("rgb(3fcf8e)")
                                                               : QStringLiteral("rgb(f2b544)");
    const int icon = level == QLatin1String("error") ? 3 : level == QLatin1String("success") ? 5 : 0; // warning/ok/… glyphs
    QString text = QStringLiteral("Orchestrator · %1").arg(title);
    if (!body.trimmed().isEmpty())
        text += QStringLiteral(" — ") + body.simplified().left(140);
    return QProcess::startDetached(QStringLiteral("hyprctl"), {QStringLiteral("notify"), QString::number(icon), QStringLiteral("7000"), color, text});
}

void DesktopNotifier::onActionInvoked(uint id, const QString &actionKey)
{
    Q_UNUSED(actionKey)
    const QString agentId = m_agentFor.take(id);
    if (!agentId.isEmpty())
        emit m_app->focusAgentRequested(agentId);
}
