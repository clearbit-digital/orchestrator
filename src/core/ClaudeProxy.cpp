#include "ClaudeProxy.h"

#include "AgentRuntime.h"
#include "AppController.h"
#include "BoxGateway.h"

#include <QCoreApplication>
#include <QFileInfo>

ClaudeProxy::ClaudeProxy(AppController *app, QObject *parent)
    : QObject(parent)
    , m_app(app)
    , m_socketPath(AgentUtil::runtimeDir() + QStringLiteral("/claude-proxy-%1.sock").arg(QCoreApplication::applicationPid()))
{
}

void ClaudeProxy::adoptIdentity(const QJsonObject &state)
{
    // A live handover: the agents that kept running have a relay pointed at the old instance's socket path, so listen
    // there again now — they call it as soon as their next request starts, whether or not another launch follows.
    const QString path = state.value(QStringLiteral("socketPath")).toString();
    if (path.isEmpty())
        return;
    m_socketPath = path;
    ensureListening();
}

QJsonObject ClaudeProxy::handoverState() const
{
    if (!m_gateway)
        return {}; // never used: nothing of ours is listening for the next instance to take over
    return {{QStringLiteral("socketPath"), m_socketPath}};
}

bool ClaudeProxy::ensureListening()
{
    if (m_gateway)
        return true;
    if (m_failed)
        return false;
    BoxGateway::Settings s;
    s.passCredentials = true; // the host's Claude Code keeps the account it was launched on
    // Tests: the same plain local stand-in for the API the boxes' gateways use.
    if (const QString up = qEnvironmentVariable("ORCH_GATEWAY_UPSTREAM"); !up.isEmpty()) {
        s.upstreamHost = up.section(QLatin1Char(':'), 0, 0);
        s.upstreamPort = quint16(up.section(QLatin1Char(':'), 1).toUInt());
        s.upstreamTls = false;
    }
    auto *gw = new BoxGateway(QStringLiteral("host"), m_socketPath, s, this);
    QString err;
    if (!gw->listen(&err)) {
        qWarning("claude proxy: can't listen on %s: %s", qPrintable(m_socketPath), qPrintable(err));
        delete gw;
        m_failed = true;
        return false;
    }
    m_gateway = gw;
    return true;
}

bool ClaudeProxy::wrap(QString *program, QStringList *args, QProcessEnvironment *env)
{
    if (program->isEmpty() || env->contains(QStringLiteral("ANTHROPIC_BASE_URL"))) {
        if (!program->isEmpty()) // TEMP-CLAUDE-PROXY
            qInfo("TEMP-CLAUDE-PROXY not wrapping %s: ANTHROPIC_BASE_URL is already set", qPrintable(*program));
        return false; // the user runs their own API gateway
    }
    if (!ensureListening())
        return false;
    const QString bridge = m_app->bridgePath();
    if (!QFileInfo::exists(bridge))
        return false;
    qInfo("TEMP-CLAUDE-PROXY wrap %s via %s", qPrintable(*program), qPrintable(m_socketPath)); // TEMP-CLAUDE-PROXY
    QStringList relay{QStringLiteral("run"), QStringLiteral("--proxy"), m_socketPath,
                      QStringLiteral("--url-env"), QStringLiteral("ANTHROPIC_BASE_URL"), QStringLiteral("--"), *program};
    relay += *args;
    *program = bridge;
    *args = relay;
    // The relay's loopback address is never for a proxy the user configured.
    for (const char *name : {"NO_PROXY", "no_proxy"}) {
        QStringList hosts = env->value(QString::fromLatin1(name)).split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (const QString &host : {QStringLiteral("127.0.0.1"), QStringLiteral("localhost"), QStringLiteral("::1")})
            if (!hosts.contains(host))
                hosts << host;
        env->insert(QString::fromLatin1(name), hosts.join(QLatin1Char(',')));
    }
    return true;
}
