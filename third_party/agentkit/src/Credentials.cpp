#include "Credentials.h"
#include "AgentRuntime.h"

#include <QDir>
#include <QFile>

Credentials::Credentials(const QString &dir)
    : m_dir(dir)
{
}

QStringList Credentials::kinds()
{
    return {QStringLiteral("claude-account"), QStringLiteral("claude-apikey"), QStringLiteral("cursor-apikey"), QStringLiteral("openai-apikey")};
}

QString Credentials::path(const QString &kind) const
{
    return QDir(m_dir).filePath(kind);
}

QString Credentials::get(const QString &kind) const
{
    if (!kinds().contains(kind))
        return {};
    QFile f(path(kind));
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
}

QString Credentials::set(const QString &kind, const QString &value)
{
    if (!kinds().contains(kind))
        return QStringLiteral("unknown credential: %1").arg(kind);
    const QString v = value.trimmed();
    if (v.isEmpty()) {
        QFile::remove(path(kind));
        return {};
    }
    QString err;
    QDir().mkpath(m_dir);
    QFile::setPermissions(m_dir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    if (!AgentUtil::writeFileAtomic(path(kind), v.toUtf8(), &err))
        return err;
    QFile::setPermissions(path(kind), QFile::ReadOwner | QFile::WriteOwner);
    return {};
}

QMap<QString, QString> Credentials::environmentFor(const QString &engine, bool preferKey) const
{
    QMap<QString, QString> env;
    if (engine == QLatin1String("pi")) {
        // Pi signs in itself (`pi` → /login, kept in ~/.pi/agent); a key saved here is handed to it like the shell would.
        if (const QString key = get(QStringLiteral("claude-apikey")); !key.isEmpty())
            env.insert(QStringLiteral("ANTHROPIC_API_KEY"), key);
        if (const QString key = get(QStringLiteral("openai-apikey")); !key.isEmpty())
            env.insert(QStringLiteral("OPENAI_API_KEY"), key);
    } else if (engine == QLatin1String("claude")) {
        const QString account = get(QStringLiteral("claude-account")), key = get(QStringLiteral("claude-apikey"));
        if (!key.isEmpty() && (preferKey || account.isEmpty()))
            env.insert(QStringLiteral("ANTHROPIC_API_KEY"), key);
        else if (!account.isEmpty())
            env.insert(QStringLiteral("CLAUDE_CODE_OAUTH_TOKEN"), account);
    } else if (engine == QLatin1String("cursor")) {
        if (const QString key = get(QStringLiteral("cursor-apikey")); !key.isEmpty())
            env.insert(QStringLiteral("CURSOR_API_KEY"), key);
    } else if (engine == QLatin1String("codex")) {
        if (const QString key = get(QStringLiteral("openai-apikey")); !key.isEmpty()) {
            env.insert(QStringLiteral("OPENAI_API_KEY"), key);
            env.insert(QStringLiteral("CODEX_API_KEY"), key);
        }
    }
    return env;
}
