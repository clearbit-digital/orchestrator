#include "CliLogin.h"

#include "AgentUtil.h"
#include "BoxFs.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace CliLogin {

namespace {

constexpr qint64 kMaxBytes = 1 << 20;

bool isCodex(const QString &engine)
{
    return engine == QLatin1String("codex");
}

QJsonObject jwtClaims(const QString &token)
{
    const QStringList parts = token.split(QLatin1Char('.'));
    if (parts.size() != 3)
        return {};
    return QJsonDocument::fromJson(QByteArray::fromBase64(parts.at(1).toLatin1(), QByteArray::Base64UrlEncoding)).object();
}

QByteArray readHost(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > kMaxBytes)
        return {};
    return f.readAll();
}

} // namespace

QString hostPath(const QString &engine)
{
    if (isCodex(engine)) {
        const QString home = qEnvironmentVariable("CODEX_HOME");
        return (home.isEmpty() ? QDir::homePath() + QStringLiteral("/.codex") : home) + QStringLiteral("/auth.json");
    }
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/cursor/auth.json");
}

QString homeRelative(const QString &engine)
{
    return isCodex(engine) ? QStringLiteral(".codex/auth.json") : QStringLiteral(".config/cursor/auth.json");
}

Info parse(const QString &engine, const QByteArray &data)
{
    Info info;
    const QJsonObject o = QJsonDocument::fromJson(data).object();
    if (isCodex(engine)) {
        const QJsonObject t = o.value(QStringLiteral("tokens")).toObject();
        if (t.value(QStringLiteral("refresh_token")).toString().isEmpty() || t.value(QStringLiteral("access_token")).toString().isEmpty())
            return info;
        info.account = t.value(QStringLiteral("account_id")).toString();
        if (info.account.isEmpty())
            info.account = jwtClaims(t.value(QStringLiteral("access_token")).toString()).value(QStringLiteral("sub")).toString();
        info.fresh = QDateTime::fromString(o.value(QStringLiteral("last_refresh")).toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
    } else {
        const QString access = o.value(QStringLiteral("accessToken")).toString();
        if (access.isEmpty() || o.value(QStringLiteral("refreshToken")).toString().isEmpty())
            return info;
        const QJsonObject claims = jwtClaims(access);
        info.account = claims.value(QStringLiteral("sub")).toString();
        info.fresh = qint64(claims.value(QStringLiteral("exp")).toDouble()) * 1000;
    }
    info.valid = !info.account.isEmpty();
    return info;
}

bool signedIn(const QString &engine)
{
    return parse(engine, readHost(hostPath(engine))).valid;
}

bool signedInAt(const QString &engine, const QString &boxHome)
{
    if (boxHome.isEmpty())
        return false;
    return parse(engine, BoxFs::readAll(boxHome + QLatin1Char('/') + homeRelative(engine), kMaxBytes)).valid;
}

Sync sync(const QString &engine, const QString &boxHome, QString *error)
{
    if (boxHome.isEmpty())
        return Sync::None;
    const QString host = hostPath(engine);
    const QByteArray hostData = readHost(host);
    const Info hostInfo = parse(engine, hostData);
    if (!hostInfo.valid)
        return Sync::None;
    const QString inBox = boxHome + QLatin1Char('/') + homeRelative(engine);
    bool ok = false;
    const QByteArray boxData = BoxFs::readAll(inBox, kMaxBytes, &ok);
    if (ok && boxData == hostData)
        return Sync::None;
    if (ok) {
        const Info boxInfo = parse(engine, boxData);
        if (boxInfo.valid && boxInfo.account == hostInfo.account && boxInfo.fresh > hostInfo.fresh) {
            if (!AgentUtil::writeFileAtomic(host, boxData, error))
                return Sync::Failed;
            QFile::setPermissions(host, QFile::ReadOwner | QFile::WriteOwner);
            return Sync::ToHost;
        }
    }
    return BoxFs::writeFile(inBox, hostData, 0600, error) ? Sync::ToBox : Sync::Failed;
}

void removeFromHome(const QString &engine, const QString &boxHome, const QString &account)
{
    if (boxHome.isEmpty() || account.isEmpty())
        return;
    const QString inBox = boxHome + QLatin1Char('/') + homeRelative(engine);
    if (parse(engine, BoxFs::readAll(inBox, kMaxBytes)).account == account)
        BoxFs::removeFile(inBox);
}

} // namespace CliLogin
