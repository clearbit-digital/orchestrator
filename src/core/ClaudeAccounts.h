#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QProcessEnvironment>
#include <QSet>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class AppController;
class QTimer;

// The Claude accounts agents can use, in order. "default" is what was set up before there were several: on the host
// the logged-in Claude account (or the API key of Settings → General), in boxes the credential saved for boxes. The
// others are added here: a token from `claude setup-token` (a Claude subscription) or an Anthropic API key, each
// stored on the host (0600) and never given to a box (its gateway puts it in, BoxGateway).
//
// One account is in use at a time. Host agents get it when their process starts (CLAUDE_CODE_OAUTH_TOKEN /
// ANTHROPIC_API_KEY; sessions stay in the same ~/.claude, so a session carries on under any account); boxes' gateways
// read it per request. When the account in use reaches a usage limit (5-hour, weekly) and autoSwitch is on, the next
// account that isn't limited takes over, and the agents the limit stopped carry on with it (ClaudeAgent relaunches
// on the same session). Only when every account is limited do the old ways apply (lower priority, waiting for the reset).
// QML: `App.claudeAccounts`.
class ClaudeAccounts : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    // [{id, name, kind ("default" | "token" | "apikey"), active, limited, limitedUntil, limitType, fiveHour, fiveHourResetsAt,
    //   sevenDay, sevenDayResetsAt, updatedAt, autoPick, checking, checkError}]
    // (fiveHour / sevenDay: utilization 0..1 from the account's last rate-limit report, when there was one — kept across
    // restarts; a window that has renewed since reads 0. autoPick: the account a new worker would get now, pickForWorker.)
    Q_PROPERTY(QVariantList accounts READ accounts NOTIFY accountsChanged)
    // Claude agents per account: {id: {live, working}} (live: a process runs on it; working: a turn under way).
    Q_PROPERTY(QVariantMap agentCounts READ agentCounts NOTIFY agentCountsChanged)
    // checkUsage() can run here (not with basebox: nothing runs on the host).
    Q_PROPERTY(bool canCheckUsage READ canCheckUsage CONSTANT)
    Q_PROPERTY(QString active READ active NOTIFY accountsChanged)
    Q_PROPERTY(QString activeName READ activeName NOTIFY accountsChanged)
    // Switch to the next account when the one in use reaches its limit (setting "claude/autoSwitchAccount", default on).
    Q_PROPERTY(bool autoSwitch READ autoSwitch WRITE setAutoSwitch NOTIFY accountsChanged)

public:
    static constexpr const char *kDefault = "default";

    explicit ClaudeAccounts(AppController *app);

    QVariantList accounts() const;
    QString active() const { return m_active; }
    QString activeName() const { return nameOf(m_active); }
    QString nameOf(const QString &id) const;
    bool autoSwitch() const;
    void setAutoSwitch(bool on);
    bool hasExtra() const { return !m_extra.isEmpty(); }
    bool contains(const QString &id) const { return order().contains(id); }
    // An account by id or (case-insensitively) by name; "" if none.
    QString resolve(const QString &idOrName) const;
    QVariantMap agentCounts() const { return m_agentCounts; }
    bool canCheckUsage() const;

    // Adds an account: a token from `claude setup-token` or an API key (sk-ant-api…). "" = added, else why not.
    Q_INVOKABLE QString add(const QString &name, const QString &credential);
    Q_INVOKABLE void remove(const QString &id);
    Q_INVOKABLE void rename(const QString &id, const QString &name);
    // Earlier in the order (delta -1) or later (+1); the default account stays first.
    Q_INVOKABLE void move(const QString &id, int delta);
    // Use this account from now on (by hand: even a limited one).
    Q_INVOKABLE void use(const QString &id);
    // Forget that an account is limited (it was upgraded, the limit was lifted early).
    Q_INVOKABLE void clearLimit(const QString &id);
    // Ask the account for its current usage: one tiny Claude Code call on it (Haiku, no tools), whose rate-limit report
    // updates the account (accounts().checking while it runs, checkError when it failed).
    Q_INVOKABLE void checkUsage(const QString &id);
    // checkUsage() for every account with no usage known yet (the usage panel opening). Not API keys (they have no such
    // limits), nor an account whose check already failed (its refresh button retries).
    Q_INVOKABLE void checkMissingUsage();

    // ---- for the core ----
    // Sample data (DemoData): an account with no credential (demo runs save nothing). Returns its id.
    QString addDemo(const QString &name);
    // The credential of an added account: kind "token" | "apikey" and its secret. False for the default account.
    bool credential(const QString &id, QString *kind, QByteArray *secret) const;
    // The account's credential in a host Claude Code's environment (the default account: as it is set up).
    void applyTo(const QString &id, QProcessEnvironment &env) const;
    void applyActive(QProcessEnvironment &env) const { applyTo(m_active, env); }
    bool isLimited(const QString &id) const;
    QDateTime limitedUntil(const QString &id) const { return m_limits.value(id).until; }
    // The last rate-limit report of an account (as AppController::claudeUsage has it), {} if none.
    QVariantMap usageOf(const QString &id) const { return m_usage.value(id); }
    // A rate-limit report from an agent that ran on account `id` (its usage map as AppController builds it). A rejected
    // one marks the account limited until it resets; when that is the one in use, the next usable account takes over
    // (autoSwitch). Returns true when the account in use is (now) not limited: whoever the limit stopped can carry on.
    bool report(const QString &id, const QVariantMap &usage);
    // A turn on account `id` ended at a usage limit (whether or not a report said so): as report() for a rejection with
    // no reset time known (an hour from now, unless one is known). True when an account that isn't limited is in use.
    bool limitHit(const QString &id);
    // Every account is limited: the one that resets first (invalid when one isn't limited).
    QDateTime allLimitedUntil() const;
    bool anyUsable() const;
    // The account for a new worker of an orchestrator: usage is spread over the accounts that aren't limited, and the one
    // whose usage left would otherwise go unused soonest comes first — by its constraining window (the 5-hour or weekly
    // one with the least left, both counted in weekly-limit units): what is left of it per hour until it renews, shared by
    // the agents already working on it
    // (`working`: account -> count). Accounts with no report yet count as unused. Only the active one with a single account.
    QString pickForWorker(const QHash<QString, int> &working) const;
    // That score (tests, the settings page): higher = use it first. 0 = limited / used up.
    double urgency(const QString &id, int working = 0) const;

signals:
    void accountsChanged();
    void agentCountsChanged();
    // The account in use changed: `why` says what happened ("limit" = `from` reached its limit, "reset" = `to`'s limit
    // reset while every account was limited, "user").
    void switched(const QString &from, const QString &to, const QString &why);
    // An account's limit is over (its reset time passed).
    void limitReset(const QString &id);

private:
    struct Extra {
        QString id, name, kind; // kind: token | apikey
    };
    struct Limit {
        QDateTime until;
        QString type;
    };
    QStringList order() const; // "default" first, then the added ones
    QString secretFile(const QString &id) const;
    QByteArray secret(const QString &id) const;
    void setActive(const QString &id, const QString &why);
    QString nextUsable(const QString &after) const;
    void markLimited(const QString &id, const QDateTime &until, const QString &type);
    void save();
    void saveLimits();
    void armTimer();
    void expireLimits();
    void saveUsage();
    void refreshAgentCounts();

    AppController *m_app;
    QList<Extra> m_extra;
    QString m_active = QString::fromLatin1(kDefault);
    QHash<QString, Limit> m_limits;
    QHash<QString, QVariantMap> m_usage;
    QHash<QString, QString> m_checkErrors;
    QSet<QString> m_checking;
    QVariantMap m_agentCounts;
    QTimer *m_timer = nullptr;
    QTimer *m_countTimer = nullptr;
};
