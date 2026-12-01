#include "AgentRuntime.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <sys/stat.h>
#include <unistd.h>

namespace AgentUtil {

static QString &runtimeNameRef()
{
    static QString name = QStringLiteral("orchestrator");
    return name;
}

QString runtimeName()
{
    return runtimeNameRef();
}

void setRuntimeName(const QString &name)
{
    runtimeNameRef() = name;
}

bool isTransientApiError(const QString &text)
{
    static const QRegularExpression re(QStringLiteral(
        "unable to connect|connection (error|refused|reset|closed|lost)|network|timed? ?out|ETIMEDOUT|ECONNRESET|ECONNREFUSED|"
        "EAI_AGAIN|ENOTFOUND|EPIPE|socket hang up|fetch failed|overloaded|service unavailable|bad gateway|gateway timeout|"
        "internal server error|server error|temporarily|try again later|\\b(500|502|503|504|520|522|524|529)\\b"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression permanent(QStringLiteral(
        "usage limit|limit reached|hit your limit|billing|credit balance|quota|unauthori[sz]ed|authenticat|/login|"
        "invalid api key|forbidden|permission denied|invalid_request|prompt is too long|context length|model_not_found|not_found_error"),
        QRegularExpression::CaseInsensitiveOption);
    return !text.isEmpty() && re.match(text).hasMatch() && !permanent.match(text).hasMatch();
}

bool isUsageLimitError(const QString &text)
{
    static const QRegularExpression re(QStringLiteral(
        "usage limit|rate[_ ]limit|session limit|hit your limit|limit reached|\\bquota\\b"),
        QRegularExpression::CaseInsensitiveOption);
    return !text.isEmpty() && re.match(text).hasMatch();
}

QString withCustomHeader(const QString &headers, const QString &line)
{
    const QString name = line.section(QLatin1Char(':'), 0, 0).trimmed();
    QStringList lines;
    for (const QString &l : headers.split(QLatin1Char('\n'), Qt::SkipEmptyParts))
        if (l.section(QLatin1Char(':'), 0, 0).trimmed().compare(name, Qt::CaseInsensitive) != 0)
            lines << l.trimmed();
    lines << line;
    return lines.join(QLatin1Char('\n'));
}

QProcessEnvironment agentEnvironment()
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    static const QStringList exact = {QStringLiteral("CLAUDECODE"), QStringLiteral("CLAUDE_PID"), QStringLiteral("CLAUDE_EFFORT"),
                                      QStringLiteral("ORCH_SOCKET"), QStringLiteral("ORCH_AGENT_ID"), QStringLiteral("ORCH_TOKEN")};
    static const QStringList markers = {QStringLiteral("SESSION"), QStringLiteral("MESSAGING"), QStringLiteral("CHILD"),
                                        QStringLiteral("ENTRYPOINT"), QStringLiteral("EXECPATH"), QStringLiteral("SSE_PORT"),
                                        QStringLiteral("ATTENDED")};
    for (const QString &key : env.keys()) {
        if (exact.contains(key)) {
            env.remove(key);
            continue;
        }
        if (key.startsWith(QLatin1String("CLAUDE_CODE_")))
            for (const QString &m : markers)
                if (key.contains(m)) {
                    env.remove(key);
                    break;
                }
    }
    return env;
}

QString runtimeDir()
{
    // Sockets and the mod copy live here, so nobody else may be able to create or swap files in it.
    QString base = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    QString dir = base.isEmpty() ? QDir::tempPath() + QStringLiteral("/%1-%2").arg(runtimeName()).arg(::getuid())
                                 : base + QLatin1Char('/') + runtimeName();
    const QByteArray d = QFile::encodeName(dir);
    ::mkdir(d.constData(), 0700);
    struct stat st {};
    if (::lstat(d.constData(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != ::getuid()) {
        // Squatted (another user's directory or a symlink): use a fresh private directory instead.
        qWarning("runtime directory %s is not a directory owned by us; using a private one", d.constData());
        QByteArray tmpl = QFile::encodeName(QDir::tempPath() + QLatin1Char('/') + runtimeName() + QStringLiteral("-XXXXXX"));
        if (::mkdtemp(tmpl.data()))
            return QFile::decodeName(tmpl);
        return dir;
    }
    if ((st.st_mode & 0777) != 0700)
        ::chmod(d.constData(), 0700);
    return dir;
}

QJsonDocument readJsonFile(const QString &path, QString *problem)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QByteArray data = f.readAll();
    if (data.trimmed().isEmpty())
        return {};
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(data, &pe);
    if (pe.error == QJsonParseError::NoError)
        return doc;
    const QString backup = path + QStringLiteral(".corrupt-") + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    QFile::copy(path, backup);
    qWarning("%s is not valid JSON (%s); kept a copy as %s", qPrintable(path), qPrintable(pe.errorString()), qPrintable(backup));
    if (problem)
        *problem = QStringLiteral("%1 could not be read (%2). A copy was kept as %3.").arg(path, pe.errorString(), backup);
    return {};
}

QString writeRuntimeFile(const QString &prefix, const QString &name, const QByteArray &data)
{
    const QString path = runtimeDir() + QStringLiteral("/%1-%2-%3").arg(prefix).arg(::getpid()).arg(name);
    if (!writeFileAtomic(path, data))
        return {};
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    return path;
}

bool writeFileAtomic(const QString &path, const QByteArray &data, QString *error)
{
    QString err;
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        err = QStringLiteral("cannot create directory %1").arg(QFileInfo(path).absolutePath());
    } else {
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly))
            err = f.errorString();
        else if (f.write(data) != data.size())
            err = f.errorString();
        else if (!f.commit())
            err = f.errorString();
    }
    if (err.isEmpty())
        return true;
    qWarning("could not save %s: %s", qPrintable(path), qPrintable(err));
    if (error)
        *error = QStringLiteral("Could not save %1: %2").arg(path, err);
    return false;
}

} // namespace AgentUtil
