#pragma once

#include <QDate>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// Append-only record of what the agents spent: one entry per Agent::addUsage that carried cost or tokens.
// It outlives the agents (removing one keeps its entries) and the app (JSONL file, one object per line,
// appended per entry, entries older than retentionDays dropped when it is loaded).  Owned by AppController;
// the UI reads it through AppController::usageSummary.
//
// summary(fromMs, toMs, projectFilter) -> {fromMs, toMs, totals: {costUsd, inTokens, outTokens, cachedTokens, turns,
//   agentsCount, costKnownShare}, days: [{day "yyyy-MM-dd", dayMs (local midnight), costUsd, inTokens, outTokens, turns,
//   tokensOnly}], projects/engines/models: [{key, name, engine, costUsd, inTokens, outTokens, turns, tokenShare, costShare,
//   tokensOnly}], agents: top 10 by cost [{agentId, name, role, engine, project, costUsd, inTokens, outTokens, turns, tokensOnly}]}
// Only Claude reports USD; costKnownShare is the share of tokens (in + out) of the engines that do. Other
// engines' rows say tokensOnly: nothing here ever invents a price.
class UsageLedger : public QObject
{
    Q_OBJECT
public:
    struct Entry {
        qint64 timestampMs = 0;
        QString agentId, agentName;
        QString role;    // orchestrator | worker | standalone | backlog | goal
        QString project; // git root of the agent's cwd
        QString engine, model;
        double costUsd = 0;
        qint64 inTokens = 0, outTokens = 0, cachedTokens = 0;
        int turns = 0;
    };
    static constexpr int retentionDays = 400;
    static constexpr int topAgents = 10;

    // path "" = memory only (--demo, tests of the aggregation).
    explicit UsageLedger(const QString &path = {}, QObject *parent = nullptr);

    // Re-reads the file (replacing what is held): a new server after a live handover starts from the same entries.
    void reload(qint64 nowMs = 0);
    // Appends (and writes) the entry; entries with no cost and no tokens are ignored. Returns whether it was recorded.
    bool record(const Entry &e);
    // Drops entries older than retentionDays before nowMs (0 = now) and rewrites the file. Returns how many went.
    int compact(qint64 nowMs = 0);

    const QList<Entry> &entries() const { return m_entries; }
    QString path() const { return m_path; }
    // Does the engine report prices in USD (Claude only)?
    static bool reportsUsd(const QString &engine) { return engine == QLatin1String("claude"); }

    // project "" = all projects; toMs <= 0 = no upper bound; fromMs <= 0 = from the first entry.
    QVariantMap summary(qint64 fromMs, qint64 toMs, const QString &projectFilter = {}) const;
    // Sum over the entries of these agents: {costUsd, inTokens, outTokens, cachedTokens, turns, entries, tokensOnly}
    QVariantMap spendForAgents(const QStringList &agentIds) const;
    // Spend of the local calendar day: {costUsd, inTokens, outTokens}
    QVariantMap totalsForDay(const QDate &day) const;

    static qint64 midnightMs(const QDate &day);

signals:
    void recorded(const UsageLedger::Entry &entry);

private:
    void load(qint64 nowMs);
    void rewrite();
    static QByteArray toLine(const Entry &e);
    static bool fromLine(const QByteArray &line, Entry *out);

    QString m_path;
    QList<Entry> m_entries;
    bool m_needNewline = false; // the file ends in a cut-off line: the next append starts on a fresh one
};
