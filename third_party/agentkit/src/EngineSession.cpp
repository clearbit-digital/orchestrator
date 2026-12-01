#include "EngineSession.h"

EngineSession::EngineSession(const EngineOptions &options, QObject *parent)
    : QObject(parent)
    , m_opts(options)
    , m_rows(this)
    , m_sessionId(options.resumeSessionId)
    , m_model(options.model)
{
}

EngineSession::~EngineSession() = default;

QVariantMap EngineSession::state() const
{
    const bool busy = m_status == QLatin1String("busy") || m_status == QLatin1String("starting") || m_status == QLatin1String("waiting");
    return {{QStringLiteral("status"), m_status},
            {QStringLiteral("statusText"), m_statusText},
            {QStringLiteral("busy"), busy},
            {QStringLiteral("alive"), m_status != QLatin1String("stopped") && m_status != QLatin1String("error")},
            {QStringLiteral("contextTokens"), m_contextTokens},
            {QStringLiteral("costUsd"), m_costUsd},
            {QStringLiteral("model"), m_model},
            {QStringLiteral("effort"), m_opts.effort},
            {QStringLiteral("pendingPermissions"), m_pending}};
}

void EngineSession::setStatus(const QString &status, const QString &text)
{
    if (status == m_status && text == m_statusText)
        return;
    m_status = status;
    m_statusText = text;
    emit stateChanged();
}

void EngineSession::setSessionId(const QString &id)
{
    if (id.isEmpty() || id == m_sessionId)
        return;
    m_sessionId = id;
    emit sessionIdChanged();
}

void EngineSession::addUsage(double costUsd, qint64 contextTokens)
{
    m_costUsd += costUsd;
    if (contextTokens > 0)
        m_contextTokens = contextTokens;
    emit stateChanged();
}

void EngineSession::setModelValue(const QString &model)
{
    if (model.isEmpty() || model == m_model)
        return;
    m_model = model;
    emit stateChanged();
}

void EngineSession::setPending(const QVariantList &pending)
{
    m_pending = pending;
    emit stateChanged();
}
