#include "ClaudeAccounts.h"

#include "AgentUtil.h"
#include "AppController.h"
#include "Boxes.h"
#include "ClaudeAgent.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>

namespace {
// The reset timer: re-armed at least hourly (sleep/suspend skews long timers).
int resetTimerMs(const QDateTime &at)
{
    return int(qBound(qint64(1000), QDateTime::currentDateTime().msecsTo(at), qint64(3600000)));
}
// Claude Code treats a window as reset a minute after resetsAt.
qint64 resetGraceMs()
{
    static const int ms = qEnvironmentVariableIntValue("ORCH_LIMIT_RESET_GRACE_MS"); // tests
    return ms > 0 ? ms : 60000;
}
bool isApiKey(const QByteArray &credential)
{
    return credential.startsWith("sk-ant-api");
}
// What is kept of a report across restarts (ClaudeAccounts::saveUsage).
const char *const kKeptUsage[] = {"fiveHour", "fiveHourResetsAt", "sevenDay", "sevenDayResetsAt", "updatedAt"};
bool isTimeKey(const QString &k)
{
    return k.endsWith(QLatin1String("ResetsAt")) || k == QLatin1String("updatedAt");
}
} // namespace

ClaudeAccounts::ClaudeAccounts(AppController *app)
    : QObject(app), m_app(app)
{
    const QJsonArray list = QJsonDocument::fromJson(m_app->setting(QStringLiteral("claude/accounts"), QString()).toString().toUtf8()).array();
    for (const QJsonValue &v : list) {
        const QJsonObject o = v.toObject();
        Extra e{o.value(QStringLiteral("id")).toString(), o.value(QStringLiteral("name")).toString(), o.value(QStringLiteral("kind")).toString()};
        if (!e.id.isEmpty() && !secret(e.id).isEmpty())
            m_extra << e;
    }
    const QJsonObject limits = QJsonDocument::fromJson(m_app->setting(QStringLiteral("claude/accountLimits"), QString()).toString().toUtf8()).object();
    for (auto it = limits.begin(); it != limits.end(); ++it) {
        const QJsonObject o = it.value().toObject();
        const QDateTime until = QDateTime::fromString(o.value(QStringLiteral("until")).toString(), Qt::ISODate);
        if (until.isValid() && until > QDateTime::currentDateTime() && order().contains(it.key()))
            m_limits.insert(it.key(), {until, o.value(QStringLiteral("type")).toString()});
    }
    const QJsonObject usage = QJsonDocument::fromJson(m_app->setting(QStringLiteral("claude/accountUsage"), QString()).toString().toUtf8()).object();
    for (auto it = usage.begin(); it != usage.end(); ++it) {
        if (!order().contains(it.key()))
            continue;
        QVariantMap u;
        const QJsonObject o = it.value().toObject();
        for (const char *key : kKeptUsage) {
            const QString k = QLatin1String(key);
            if (!o.contains(k))
                continue;
            u[k] = isTimeKey(k) ? QVariant(QDateTime::fromString(o.value(k).toString(), Qt::ISODate)) : QVariant(o.value(k).toDouble());
        }
        if (!u.isEmpty())
            m_usage.insert(it.key(), u);
    }
    const QString active = m_app->setting(QStringLiteral("claude/activeAccount"), QString::fromLatin1(kDefault)).toString();
    m_active = order().contains(active) ? active : QString::fromLatin1(kDefault);

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, &ClaudeAccounts::expireLimits);
    armTimer();
    // Which agents run on which account: looked at every few seconds (cheap; only a change is sent on).
    m_countTimer = new QTimer(this);
    m_countTimer->setInterval(3000);
    connect(m_countTimer, &QTimer::timeout, this, &ClaudeAccounts::refreshAgentCounts);
    m_countTimer->start();
}

QString ClaudeAccounts::resolve(const QString &idOrNameIn) const
{
    const QString idOrName = idOrNameIn.trimmed();
    if (idOrName.isEmpty())
        return {};
    if (order().contains(idOrName))
        return idOrName;
    for (const QString &id : order())
        if (nameOf(id).compare(idOrName, Qt::CaseInsensitive) == 0)
            return id;
    return {};
}

void ClaudeAccounts::refreshAgentCounts()
{
    if (!m_app->agents())
        return;
    QHash<QString, QPair<int, int>> counts;
    for (Agent *a : m_app->agents()->agents()) {
        auto *c = qobject_cast<ClaudeAgent *>(a);
        if (!c || c->launchedAccount().isEmpty() || !c->hasProcess())
            continue;
        auto &n = counts[c->launchedAccount()];
        ++n.first;
        n.second += c->turnInFlight() ? 1 : 0;
    }
    QVariantMap m;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it)
        m[it.key()] = QVariantMap{{QStringLiteral("live"), it->first}, {QStringLiteral("working"), it->second}};
    if (m == m_agentCounts)
        return;
    m_agentCounts = m;
    emit agentCountsChanged();
}

QStringList ClaudeAccounts::order() const
{
    QStringList ids{QString::fromLatin1(kDefault)};
    for (const Extra &e : m_extra)
        ids << e.id;
    return ids;
}

QString ClaudeAccounts::nameOf(const QString &id) const
{
    for (const Extra &e : m_extra)
        if (e.id == id)
            return e.name;
    return QStringLiteral("Default");
}

QVariantList ClaudeAccounts::accounts() const
{
    QVariantList out;
    const QDateTime now = QDateTime::currentDateTime();
    QHash<QString, int> working;
    for (auto it = m_agentCounts.cbegin(); it != m_agentCounts.cend(); ++it)
        working[it.key()] = it.value().toMap().value(QStringLiteral("working")).toInt();
    const QString autoPick = hasExtra() ? pickForWorker(working) : QString();
    for (const QString &id : order()) {
        QVariantMap m;
        m[QStringLiteral("id")] = id;
        m[QStringLiteral("name")] = nameOf(id);
        QString kind = QStringLiteral("default");
        for (const Extra &e : m_extra)
            if (e.id == id)
                kind = e.kind;
        m[QStringLiteral("kind")] = kind;
        m[QStringLiteral("active")] = id == m_active;
        const bool limited = isLimited(id);
        m[QStringLiteral("limited")] = limited;
        m[QStringLiteral("limitedUntil")] = limited ? m_limits.value(id).until : QDateTime();
        m[QStringLiteral("limitType")] = limited ? m_limits.value(id).type : QString();
        const QVariantMap usage = m_usage.value(id);
        for (const char *key : {"fiveHour", "sevenDay"}) {
            const QString k = QLatin1String(key);
            if (!usage.contains(k))
                continue;
            const QDateTime resets = usage.value(k + QStringLiteral("ResetsAt")).toDateTime();
            const bool renewed = resets.isValid() && resets <= now; // since the report: nothing used yet that we know of
            m[k] = renewed ? 0.0 : usage.value(k).toDouble();
            m[k + QStringLiteral("ResetsAt")] = renewed ? QDateTime() : resets;
        }
        m[QStringLiteral("updatedAt")] = usage.value(QStringLiteral("updatedAt")).toDateTime();
        m[QStringLiteral("autoPick")] = id == autoPick;
        m[QStringLiteral("checking")] = m_checking.contains(id);
        m[QStringLiteral("checkError")] = m_checkErrors.value(id);
        out << m;
    }
    return out;
}

bool ClaudeAccounts::autoSwitch() const
{
    return m_app->setting(QStringLiteral("claude/autoSwitchAccount"), true).toBool();
}

void ClaudeAccounts::setAutoSwitch(bool on)
{
    if (on == autoSwitch())
        return;
    m_app->setSetting(QStringLiteral("claude/autoSwitchAccount"), on);
    emit accountsChanged();
    if (on && isLimited(m_active)) {
        if (const QString next = nextUsable(m_active); !next.isEmpty())
            setActive(next, QStringLiteral("limit"));
    }
}

// ---------------------------------------------------------------------------
// Adding and arranging
// ---------------------------------------------------------------------------

QString ClaudeAccounts::secretFile(const QString &id) const
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.config/Orchestrator");
    return dir + QStringLiteral("/claude-accounts/") + id;
}

QByteArray ClaudeAccounts::secret(const QString &id) const
{
    if (id.isEmpty() || id.contains(QLatin1Char('/')) || id == QLatin1String(kDefault))
        return {};
    QFile f(secretFile(id));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.read(4096).trimmed();
}

QString ClaudeAccounts::add(const QString &nameIn, const QString &credentialIn)
{
    const QString credential = credentialIn.trimmed();
    static const QRegularExpression shape(QStringLiteral("^[A-Za-z0-9_\\-]{20,400}$"));
    if (!shape.match(credential).hasMatch())
        return QStringLiteral("Enter a token from `claude setup-token` or an Anthropic API key (one line).");
    for (const Extra &e : std::as_const(m_extra))
        if (secret(e.id) == credential.toLatin1())
            return QStringLiteral("That account is already added (%1).").arg(e.name);
    Extra e;
    e.id = QUuid::createUuid().toString(QUuid::Id128).left(12);
    e.kind = isApiKey(credential.toLatin1()) ? QStringLiteral("apikey") : QStringLiteral("token");
    e.name = nameIn.trimmed().left(60);
    if (e.name.isEmpty())
        e.name = QStringLiteral("Account %1").arg(m_extra.size() + 2);
    const QString path = secretFile(e.id);
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile::setPermissions(QFileInfo(path).absolutePath(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QString err;
    if (!AgentUtil::writeFileAtomic(path, credential.toLatin1(), &err))
        return err;
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    m_extra << e;
    save();
    emit accountsChanged();
    // The account in use is out of usage: the new one can take over right away.
    if (autoSwitch() && isLimited(m_active))
        setActive(e.id, QStringLiteral("limit"));
    return {};
}

QString ClaudeAccounts::addDemo(const QString &name)
{
    m_extra << Extra{QStringLiteral("demo%1").arg(m_extra.size() + 1), name, QStringLiteral("token")};
    emit accountsChanged();
    return m_extra.constLast().id;
}

void ClaudeAccounts::remove(const QString &id)
{
    for (int i = 0; i < m_extra.size(); ++i) {
        if (m_extra.at(i).id != id)
            continue;
        m_extra.removeAt(i);
        QFile::remove(secretFile(id));
        m_limits.remove(id);
        m_usage.remove(id);
        m_checkErrors.remove(id);
        save();
        saveLimits();
        saveUsage();
        if (m_active == id) {
            const QString next = nextUsable(id);
            setActive(next.isEmpty() ? QString::fromLatin1(kDefault) : next, QStringLiteral("user"));
        }
        emit accountsChanged();
        return;
    }
}

void ClaudeAccounts::rename(const QString &id, const QString &name)
{
    for (Extra &e : m_extra)
        if (e.id == id && !name.trimmed().isEmpty()) {
            e.name = name.trimmed().left(60);
            save();
            emit accountsChanged();
        }
}

void ClaudeAccounts::move(const QString &id, int delta)
{
    for (int i = 0; i < m_extra.size(); ++i) {
        if (m_extra.at(i).id != id)
            continue;
        const int to = i + (delta < 0 ? -1 : 1);
        if (to < 0 || to >= m_extra.size())
            return;
        m_extra.swapItemsAt(i, to);
        save();
        emit accountsChanged();
        return;
    }
}

void ClaudeAccounts::use(const QString &id)
{
    if (order().contains(id))
        setActive(id, QStringLiteral("user"));
}

void ClaudeAccounts::clearLimit(const QString &id)
{
    if (!m_limits.remove(id))
        return;
    saveLimits();
    armTimer();
    emit accountsChanged();
    emit limitReset(id);
}

bool ClaudeAccounts::canCheckUsage() const
{
    return !(m_app->boxes() && m_app->boxes()->enabled());
}

void ClaudeAccounts::checkUsage(const QString &id)
{
    if (!order().contains(id) || m_checking.contains(id))
        return;
    QString program = qEnvironmentVariable("ORCH_USAGE_CHECK_PROGRAM"); // tests
    if (program.isEmpty())
        program = m_app->claudePath();
    auto fail = [this, id](const QString &why) {
        m_checking.remove(id);
        m_checkErrors.insert(id, why);
        emit accountsChanged();
    };
    m_checking.insert(id);
    emit accountsChanged();
    if (!canCheckUsage())
        return fail(QStringLiteral("Not with basebox: nothing runs on the host. Its usage shows once an agent runs on it."));
    if (program.isEmpty())
        return fail(QStringLiteral("Claude Code isn't installed."));
    // The smallest call there is (one Haiku turn, no tools or settings): Claude Code reports the account's limits on the
    // way (rate_limit_event, as with agents).
    auto *p = new QProcess(this);
    QProcessEnvironment env = AgentUtil::agentEnvironment();
    applyTo(id, env);
    p->setProcessEnvironment(env);
    p->setWorkingDirectory(AgentUtil::runtimeDir());
    auto reported = std::make_shared<bool>(false);
    auto buffer = std::make_shared<QByteArray>();
    connect(p, &QProcess::readyReadStandardOutput, this, [this, p, id, reported, buffer] {
        buffer->append(p->readAllStandardOutput());
        for (qsizetype nl; (nl = buffer->indexOf('\n')) >= 0;) {
            const QJsonObject msg = QJsonDocument::fromJson(buffer->left(nl)).object();
            buffer->remove(0, nl + 1);
            if (msg.value(QStringLiteral("type")).toString() == QLatin1String("rate_limit_event")) {
                *reported = true;
                m_checking.remove(id);
                m_app->updateClaudeUsage(msg.value(QStringLiteral("rate_limit_info")).toObject(), id);
            }
        }
    });
    connect(p, &QProcess::finished, this, [this, p, id, reported, fail](int code) {
        p->deleteLater();
        if (*reported)
            return emit accountsChanged();
        const QString err = QString::fromUtf8(p->readAllStandardError()).trimmed().section(QLatin1Char('\n'), -1).left(200);
        fail(code == 0 ? QStringLiteral("Claude Code didn't report this account's limits (an API key has none).")
                       : err.isEmpty() ? QStringLiteral("Claude Code exited with code %1.").arg(code) : err);
    });
    connect(p, &QProcess::errorOccurred, this, [p, fail](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        p->deleteLater();
        fail(QStringLiteral("Couldn't start Claude Code."));
    });
    QTimer::singleShot(90000, p, [p] { p->kill(); });
    p->start(program, {QStringLiteral("-p"), QStringLiteral("--model"), QStringLiteral("haiku"), QStringLiteral("--no-session-persistence"),
                       QStringLiteral("--output-format"), QStringLiteral("stream-json"), QStringLiteral("--verbose"), QStringLiteral("--tools"),
                       QString(), QStringLiteral("--max-turns"), QStringLiteral("1"), QStringLiteral("--setting-sources"), QString(),
                       QStringLiteral("--strict-mcp-config"), QStringLiteral("--disable-slash-commands"), QStringLiteral("--system-prompt"),
                       QStringLiteral("Reply with one word.")});
    p->write("Hi");
    p->closeWriteChannel();
}

void ClaudeAccounts::checkMissingUsage()
{
    if (!canCheckUsage() || !m_app->persists()) // (demo runs: sample data, no calls on the user's accounts)
        return;
    for (const QString &id : order()) {
        const QVariantMap u = m_usage.value(id);
        if (u.contains(QStringLiteral("fiveHour")) || u.contains(QStringLiteral("sevenDay")) || m_checking.contains(id) || m_checkErrors.contains(id))
            continue;
        QString kind;
        if (credential(id, &kind, nullptr) ? kind == QLatin1String("apikey") : !m_app->claudeApiKeyForAgents().isEmpty())
            continue;
        checkUsage(id);
    }
}

void ClaudeAccounts::save()
{
    QJsonArray list;
    for (const Extra &e : std::as_const(m_extra))
        list << QJsonObject{{QStringLiteral("id"), e.id}, {QStringLiteral("name"), e.name}, {QStringLiteral("kind"), e.kind}};
    m_app->setSetting(QStringLiteral("claude/accounts"), QString::fromUtf8(QJsonDocument(list).toJson(QJsonDocument::Compact)));
}

void ClaudeAccounts::saveUsage()
{
    QJsonObject all;
    for (auto it = m_usage.cbegin(); it != m_usage.cend(); ++it) {
        QJsonObject o;
        for (const char *key : kKeptUsage) {
            const QString k = QLatin1String(key);
            if (!it->contains(k))
                continue;
            if (isTimeKey(k)) {
                if (const QDateTime t = it->value(k).toDateTime(); t.isValid())
                    o.insert(k, t.toString(Qt::ISODate));
            } else {
                o.insert(k, it->value(k).toDouble());
            }
        }
        all.insert(it.key(), o);
    }
    m_app->setSetting(QStringLiteral("claude/accountUsage"), QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact)));
}

void ClaudeAccounts::saveLimits()
{
    QJsonObject o;
    for (auto it = m_limits.cbegin(); it != m_limits.cend(); ++it)
        o.insert(it.key(), QJsonObject{{QStringLiteral("until"), it->until.toString(Qt::ISODate)}, {QStringLiteral("type"), it->type}});
    m_app->setSetting(QStringLiteral("claude/accountLimits"), QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

// ---------------------------------------------------------------------------
// Credentials
// ---------------------------------------------------------------------------

bool ClaudeAccounts::credential(const QString &id, QString *kind, QByteArray *secretOut) const
{
    for (const Extra &e : m_extra) {
        if (e.id != id)
            continue;
        const QByteArray s = secret(id);
        if (s.isEmpty())
            return false;
        if (kind)
            *kind = e.kind;
        if (secretOut)
            *secretOut = s;
        return true;
    }
    return false;
}

void ClaudeAccounts::applyTo(const QString &id, QProcessEnvironment &env) const
{
    QString kind;
    QByteArray s;
    if (!credential(id, &kind, &s)) {
        // As set up: the logged-in account, or (opted in, Settings → General) the API key instead.
        const QByteArray key = m_app->claudeApiKeyForAgents();
        if (!key.isEmpty())
            env.insert(QStringLiteral("ANTHROPIC_API_KEY"), QString::fromLatin1(key));
        return;
    }
    // Claude Code prefers an API key / auth token in the environment to the OAuth token: none of the user's own.
    env.remove(QStringLiteral("ANTHROPIC_AUTH_TOKEN"));
    if (kind == QLatin1String("apikey")) {
        env.remove(QStringLiteral("CLAUDE_CODE_OAUTH_TOKEN"));
        env.insert(QStringLiteral("ANTHROPIC_API_KEY"), QString::fromLatin1(s));
    } else {
        env.remove(QStringLiteral("ANTHROPIC_API_KEY"));
        env.insert(QStringLiteral("CLAUDE_CODE_OAUTH_TOKEN"), QString::fromLatin1(s));
    }
}

// ---------------------------------------------------------------------------
// Limits and switching
// ---------------------------------------------------------------------------

bool ClaudeAccounts::isLimited(const QString &id) const
{
    const auto it = m_limits.constFind(id);
    return it != m_limits.cend() && it->until > QDateTime::currentDateTime();
}

QString ClaudeAccounts::nextUsable(const QString &after) const
{
    const QStringList ids = order();
    const int from = qMax(0, ids.indexOf(after));
    for (int i = 1; i <= ids.size(); ++i) {
        const QString id = ids.at((from + i) % ids.size());
        if (id != after && !isLimited(id))
            return id;
    }
    return {};
}

QDateTime ClaudeAccounts::allLimitedUntil() const
{
    QDateTime first;
    for (const QString &id : order()) {
        if (!isLimited(id))
            return {};
        const QDateTime until = m_limits.value(id).until;
        if (!first.isValid() || until < first)
            first = until;
    }
    return first;
}

bool ClaudeAccounts::anyUsable() const
{
    for (const QString &id : order())
        if (!isLimited(id))
            return true;
    return false;
}

double ClaudeAccounts::urgency(const QString &id, int working) const
{
    if (!order().contains(id) || isLimited(id))
        return 0;
    const QVariantMap u = m_usage.value(id);
    const QDateTime now = QDateTime::currentDateTime();
    // Each window: what is left (0..1) and when it renews (unknown: a whole window from now).
    struct Window {
        double left;
        QDateTime renews;
    };
    auto window = [&](const char *key, qint64 lengthSecs) {
        const QString k = QLatin1String(key);
        const QDateTime reported = u.value(k + QStringLiteral("ResetsAt")).toDateTime();
        if (!u.contains(k) || (reported.isValid() && reported <= now))
            return Window{1.0, reported.isValid() && reported > now ? reported : now.addSecs(lengthSecs)}; // unknown, or renewed since
        return Window{1.0 - qBound(0.0, u.value(k).toDouble(), 1.0), reported.isValid() ? reported : now.addSecs(lengthSecs)};
    };
    const Window five = window("fiveHour", 5 * 3600), week = window("sevenDay", 7 * 24 * 3600);
    if (five.left < 0.02 || week.left < 0.02)
        return 0; // about used up: it would stop at once
    // Both in weekly-limit units: a whole 5-hour window is about this much of a week's (plans don't say exactly). The
    // constraining window is the one with less left in those units; its usage left per hour until it renews is what
    // would go unused.
    constexpr double kFiveHourOfWeek = 0.15;
    const double fiveLeft = five.left * kFiveHourOfWeek;
    const bool fiveConstrains = fiveLeft <= week.left;
    const double left = fiveConstrains ? fiveLeft : week.left;
    const double hours = qMax(0.25, now.secsTo(fiveConstrains ? five.renews : week.renews) / 3600.0);
    return left / hours / (1 + qMax(0, working));
}

QString ClaudeAccounts::pickForWorker(const QHash<QString, int> &working) const
{
    if (!hasExtra())
        return m_active;
    QString best;
    double bestScore = 0;
    for (const QString &id : order()) {
        const double score = urgency(id, working.value(id));
        if (score > bestScore || (score == bestScore && score > 0 && id == m_active)) {
            best = id;
            bestScore = score;
        }
    }
    return best.isEmpty() ? m_active : best;
}

void ClaudeAccounts::setActive(const QString &id, const QString &why)
{
    if (id == m_active)
        return;
    const QString from = std::exchange(m_active, id);
    m_app->setSetting(QStringLiteral("claude/activeAccount"), id);
    emit accountsChanged();
    emit switched(from, id, why);
}

void ClaudeAccounts::markLimited(const QString &id, const QDateTime &until, const QString &type)
{
    Limit &l = m_limits[id];
    if (l.until == until && l.type == type)
        return;
    l = {until, type};
    saveLimits();
    armTimer();
    emit accountsChanged();
}

bool ClaudeAccounts::report(const QString &idIn, const QVariantMap &usage)
{
    const QString id = order().contains(idIn) ? idIn : m_active;
    // A report without a window (some only carry the status) keeps what the last one said about it.
    QVariantMap merged = m_usage.value(id);
    for (auto it = usage.cbegin(); it != usage.cend(); ++it)
        merged.insert(it.key(), it.value());
    m_usage.insert(id, merged);
    m_checkErrors.remove(id);
    saveUsage();
    const QString status = usage.value(QStringLiteral("status")).toString();
    const QDateTime resetsAt = usage.value(QStringLiteral("limitResetsAt")).toDateTime();
    if (status == QLatin1String("rejected") && resetsAt > QDateTime::currentDateTime()) {
        markLimited(id, resetsAt, usage.value(QStringLiteral("limitType")).toString());
    } else if (status == QLatin1String("allowed") && m_limits.contains(id) && !usage.value(QStringLiteral("lowPriority")).toBool()) {
        clearLimit(id); // it got through at normal priority: no longer limited
    } else {
        emit accountsChanged(); // its usage
    }
    if (isLimited(m_active) && autoSwitch() && hasExtra()) {
        if (const QString next = nextUsable(m_active); !next.isEmpty())
            setActive(next, QStringLiteral("limit"));
    }
    return !isLimited(m_active);
}

bool ClaudeAccounts::limitHit(const QString &idIn)
{
    const QString id = order().contains(idIn) ? idIn : m_active;
    if (!isLimited(id)) {
        // No report said when it resets: the account's last known 5-hour reset, else try it again in an hour.
        QDateTime until = m_usage.value(id).value(QStringLiteral("fiveHourResetsAt")).toDateTime();
        if (!until.isValid() || until <= QDateTime::currentDateTime())
            until = QDateTime::currentDateTime().addSecs(3600);
        markLimited(id, until, QStringLiteral("unknown"));
    }
    if (isLimited(m_active) && autoSwitch() && hasExtra()) {
        if (const QString next = nextUsable(m_active); !next.isEmpty())
            setActive(next, QStringLiteral("limit"));
    }
    return !isLimited(m_active);
}

void ClaudeAccounts::armTimer()
{
    QDateTime first;
    for (auto it = m_limits.cbegin(); it != m_limits.cend(); ++it)
        if (!first.isValid() || it->until < first)
            first = it->until;
    if (!first.isValid()) {
        m_timer->stop();
        return;
    }
    m_timer->start(resetTimerMs(first.addMSecs(resetGraceMs())));
}

void ClaudeAccounts::expireLimits()
{
    const QDateTime now = QDateTime::currentDateTime();
    QStringList reset;
    for (auto it = m_limits.begin(); it != m_limits.end();) {
        if (it->until.addMSecs(resetGraceMs()) <= now) {
            reset << it.key();
            it = m_limits.erase(it);
        } else {
            ++it;
        }
    }
    armTimer();
    if (reset.isEmpty())
        return;
    saveLimits();
    emit accountsChanged();
    // Every account was limited: the first one back takes over (in the order they are listed).
    if (isLimited(m_active) || reset.contains(m_active)) {
        for (const QString &id : order())
            if (reset.contains(id)) {
                if (id != m_active && isLimited(m_active))
                    setActive(id, QStringLiteral("reset"));
                break;
            }
    }
    for (const QString &id : std::as_const(reset))
        emit limitReset(id);
}
