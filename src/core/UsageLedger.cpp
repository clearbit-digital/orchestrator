#include "UsageLedger.h"

#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QTime>

#include <algorithm>

namespace {
// One row of a breakdown, summed up.
struct Bucket {
    QString name, engine;
    double cost = 0;
    qint64 in = 0, out = 0;
    int turns = 0;
    bool tokensOnly = true; // until an entry of an engine that reports USD lands in it
};

void add(Bucket &b, const UsageLedger::Entry &e)
{
    b.cost += e.costUsd;
    b.in += e.inTokens;
    b.out += e.outTokens;
    b.turns += e.turns;
    if (UsageLedger::reportsUsd(e.engine))
        b.tokensOnly = false;
}

QVariantList rows(const QHash<QString, Bucket> &buckets, double totalCost, qint64 totalTokens)
{
    QList<QPair<QString, Bucket>> sorted;
    for (auto it = buckets.cbegin(); it != buckets.cend(); ++it)
        sorted << qMakePair(it.key(), it.value());
    std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
        if (a.second.cost != b.second.cost)
            return a.second.cost > b.second.cost;
        const qint64 ta = a.second.in + a.second.out, tb = b.second.in + b.second.out;
        return ta != tb ? ta > tb : a.first < b.first;
    });
    QVariantList out;
    for (const auto &p : sorted) {
        const Bucket &b = p.second;
        out << QVariantMap{{QStringLiteral("key"), p.first},
                           {QStringLiteral("name"), b.name},
                           {QStringLiteral("engine"), b.engine},
                           {QStringLiteral("costUsd"), b.cost},
                           {QStringLiteral("inTokens"), b.in},
                           {QStringLiteral("outTokens"), b.out},
                           {QStringLiteral("turns"), b.turns},
                           {QStringLiteral("costShare"), totalCost > 0 ? b.cost / totalCost : 0.0},
                           {QStringLiteral("tokenShare"), totalTokens > 0 ? double(b.in + b.out) / double(totalTokens) : 0.0},
                           {QStringLiteral("tokensOnly"), b.tokensOnly}};
    }
    return out;
}
} // namespace

UsageLedger::UsageLedger(const QString &path, QObject *parent)
    : QObject(parent)
    , m_path(path)
{
    load(0);
}

qint64 UsageLedger::midnightMs(const QDate &day)
{
    return QDateTime(day, QTime(0, 0)).toMSecsSinceEpoch();
}

QByteArray UsageLedger::toLine(const Entry &e)
{
    const QJsonObject o{{QStringLiteral("t"), e.timestampMs},   {QStringLiteral("agent"), e.agentId},
                        {QStringLiteral("name"), e.agentName},  {QStringLiteral("role"), e.role},
                        {QStringLiteral("project"), e.project}, {QStringLiteral("engine"), e.engine},
                        {QStringLiteral("model"), e.model},     {QStringLiteral("cost"), e.costUsd},
                        {QStringLiteral("in"), e.inTokens},     {QStringLiteral("out"), e.outTokens},
                        {QStringLiteral("cached"), e.cachedTokens}, {QStringLiteral("turns"), e.turns}};
    return QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
}

bool UsageLedger::fromLine(const QByteArray &line, Entry *out)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    const QJsonObject o = doc.object();
    if (!o.contains(QStringLiteral("t")))
        return false;
    out->timestampMs = qint64(o.value(QStringLiteral("t")).toDouble());
    out->agentId = o.value(QStringLiteral("agent")).toString();
    out->agentName = o.value(QStringLiteral("name")).toString();
    out->role = o.value(QStringLiteral("role")).toString();
    out->project = o.value(QStringLiteral("project")).toString();
    out->engine = o.value(QStringLiteral("engine")).toString();
    out->model = o.value(QStringLiteral("model")).toString();
    out->costUsd = o.value(QStringLiteral("cost")).toDouble();
    out->inTokens = qint64(o.value(QStringLiteral("in")).toDouble());
    out->outTokens = qint64(o.value(QStringLiteral("out")).toDouble());
    out->cachedTokens = qint64(o.value(QStringLiteral("cached")).toDouble());
    out->turns = o.value(QStringLiteral("turns")).toInt();
    return true;
}

void UsageLedger::load(qint64 nowMs)
{
    m_entries.clear();
    m_needNewline = false;
    if (m_path.isEmpty())
        return;
    QFile f(m_path);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QByteArray data = f.readAll();
    m_needNewline = !data.isEmpty() && !data.endsWith('\n');
    bool dropped = false;
    const qint64 cutoff = (nowMs > 0 ? nowMs : QDateTime::currentMSecsSinceEpoch()) - qint64(retentionDays) * 86400000;
    for (const QByteArray &line : data.split('\n')) {
        if (line.trimmed().isEmpty())
            continue;
        Entry e;
        if (!fromLine(line, &e)) {
            dropped = true; // a cut-off last line (crash mid-write) or garbage: skipped
            continue;
        }
        if (e.timestampMs < cutoff) {
            dropped = true;
            continue;
        }
        m_entries << e;
    }
    if (dropped)
        rewrite();
}

void UsageLedger::reload(qint64 nowMs)
{
    load(nowMs);
}

void UsageLedger::rewrite()
{
    if (m_path.isEmpty())
        return;
    QSaveFile f(m_path);
    if (!f.open(QIODevice::WriteOnly))
        return;
    for (const Entry &e : std::as_const(m_entries))
        f.write(toLine(e));
    f.commit();
    m_needNewline = false;
}

int UsageLedger::compact(qint64 nowMs)
{
    const qint64 cutoff = (nowMs > 0 ? nowMs : QDateTime::currentMSecsSinceEpoch()) - qint64(retentionDays) * 86400000;
    const qsizetype before = m_entries.size();
    m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [cutoff](const Entry &e) { return e.timestampMs < cutoff; }),
                    m_entries.end());
    const int gone = int(before - m_entries.size());
    if (gone > 0)
        rewrite();
    return gone;
}

bool UsageLedger::record(const Entry &e)
{
    if (e.costUsd == 0 && e.inTokens == 0 && e.outTokens == 0)
        return false;
    m_entries << e;
    if (!m_path.isEmpty()) {
        QFile f(m_path);
        if (f.open(QIODevice::Append)) {
            if (m_needNewline)
                f.write("\n");
            m_needNewline = false;
            f.write(toLine(e));
        }
    }
    emit recorded(e);
    return true;
}

QVariantMap UsageLedger::summary(qint64 fromMs, qint64 toMs, const QString &projectFilter) const
{
    double cost = 0;
    qint64 in = 0, out = 0, cached = 0, usdTokens = 0;
    int turns = 0;
    QHash<QDate, Bucket> days;
    QHash<QString, Bucket> projects, engines, models;
    QHash<QString, Bucket> agents;
    QSet<QString> agentIds;
    qint64 firstMs = 0;
    for (const Entry &e : m_entries) {
        if ((fromMs > 0 && e.timestampMs < fromMs) || (toMs > 0 && e.timestampMs >= toMs))
            continue;
        if (!projectFilter.isEmpty() && e.project != projectFilter)
            continue;
        cost += e.costUsd;
        in += e.inTokens;
        out += e.outTokens;
        cached += e.cachedTokens;
        turns += e.turns;
        if (reportsUsd(e.engine))
            usdTokens += e.inTokens + e.outTokens;
        agentIds.insert(e.agentId);
        if (firstMs == 0 || e.timestampMs < firstMs)
            firstMs = e.timestampMs;
        add(days[QDateTime::fromMSecsSinceEpoch(e.timestampMs).date()], e);
        Bucket &p = projects[e.project];
        p.name = e.project;
        add(p, e);
        Bucket &g = engines[e.engine];
        g.name = g.engine = e.engine;
        add(g, e);
        Bucket &m = models[e.engine + QLatin1Char('/') + e.model];
        m.name = e.model;
        m.engine = e.engine;
        add(m, e);
        Bucket &a = agents[e.agentId];
        a.name = e.agentName;
        a.engine = e.engine;
        add(a, e);
    }
    const qint64 tokens = in + out;

    // days: every local calendar day of the range, empty ones included, so the chart has no gaps
    QVariantList dayRows;
    if (!days.isEmpty()) {
        QDate first = QDateTime::fromMSecsSinceEpoch(fromMs > 0 ? fromMs : firstMs).date();
        QDate last = toMs > 0 ? QDateTime::fromMSecsSinceEpoch(toMs - 1).date() : QDate::currentDate();
        for (auto it = days.cbegin(); it != days.cend(); ++it) {
            first = std::min(first, it.key());
            last = std::max(last, it.key());
        }
        for (QDate d = first; d <= last; d = d.addDays(1)) {
            const Bucket b = days.value(d);
            dayRows << QVariantMap{{QStringLiteral("day"), d.toString(Qt::ISODate)},
                                   {QStringLiteral("dayMs"), midnightMs(d)},
                                   {QStringLiteral("costUsd"), b.cost},
                                   {QStringLiteral("inTokens"), b.in},
                                   {QStringLiteral("outTokens"), b.out},
                                   {QStringLiteral("turns"), b.turns},
                                   {QStringLiteral("tokensOnly"), b.cost == 0 && b.in + b.out > 0}};
        }
    }

    // top agents: by cost, then tokens; role and project are those of the agent's latest entry
    struct Top {
        QString id;
        Bucket b;
    };
    QList<Top> top;
    for (auto it = agents.cbegin(); it != agents.cend(); ++it)
        top << Top{it.key(), it.value()};
    std::sort(top.begin(), top.end(), [](const Top &a, const Top &b) {
        if (a.b.cost != b.b.cost)
            return a.b.cost > b.b.cost;
        const qint64 ta = a.b.in + a.b.out, tb = b.b.in + b.b.out;
        return ta != tb ? ta > tb : a.id < b.id;
    });
    QHash<QString, const Entry *> latest;
    for (const Entry &e : m_entries) {
        if ((fromMs > 0 && e.timestampMs < fromMs) || (toMs > 0 && e.timestampMs >= toMs))
            continue;
        if (!projectFilter.isEmpty() && e.project != projectFilter)
            continue;
        latest[e.agentId] = &e;
    }
    QVariantList agentRows;
    for (const Top &t : std::as_const(top)) {
        if (agentRows.size() >= topAgents)
            break;
        const Entry *l = latest.value(t.id);
        agentRows << QVariantMap{{QStringLiteral("agentId"), t.id},
                                 {QStringLiteral("name"), l ? l->agentName : t.b.name},
                                 {QStringLiteral("role"), l ? l->role : QString()},
                                 {QStringLiteral("engine"), t.b.engine},
                                 {QStringLiteral("project"), l ? l->project : QString()},
                                 {QStringLiteral("costUsd"), t.b.cost},
                                 {QStringLiteral("inTokens"), t.b.in},
                                 {QStringLiteral("outTokens"), t.b.out},
                                 {QStringLiteral("turns"), t.b.turns},
                                 {QStringLiteral("tokensOnly"), t.b.tokensOnly}};
    }

    const QVariantMap totals{{QStringLiteral("costUsd"), cost},
                             {QStringLiteral("inTokens"), in},
                             {QStringLiteral("outTokens"), out},
                             {QStringLiteral("cachedTokens"), cached},
                             {QStringLiteral("turns"), turns},
                             {QStringLiteral("agentsCount"), int(agentIds.size())},
                             {QStringLiteral("costKnownShare"), tokens > 0 ? double(usdTokens) / double(tokens) : 1.0}};
    return {{QStringLiteral("fromMs"), fromMs},
            {QStringLiteral("toMs"), toMs},
            {QStringLiteral("totals"), totals},
            {QStringLiteral("days"), dayRows},
            {QStringLiteral("projects"), rows(projects, cost, tokens)},
            {QStringLiteral("engines"), rows(engines, cost, tokens)},
            {QStringLiteral("models"), rows(models, cost, tokens)},
            {QStringLiteral("agents"), agentRows}};
}

QVariantMap UsageLedger::spendForAgents(const QStringList &agentIds) const
{
    const QSet<QString> ids(agentIds.cbegin(), agentIds.cend());
    double cost = 0;
    qint64 in = 0, out = 0, cached = 0;
    int turns = 0, n = 0;
    bool tokensOnly = false;
    for (const Entry &e : m_entries) {
        if (!ids.contains(e.agentId))
            continue;
        cost += e.costUsd;
        in += e.inTokens;
        out += e.outTokens;
        cached += e.cachedTokens;
        turns += e.turns;
        ++n;
        if (!reportsUsd(e.engine))
            tokensOnly = true;
    }
    return {{QStringLiteral("costUsd"), cost},     {QStringLiteral("inTokens"), in}, {QStringLiteral("outTokens"), out},
            {QStringLiteral("cachedTokens"), cached}, {QStringLiteral("turns"), turns}, {QStringLiteral("entries"), n},
            {QStringLiteral("tokensOnly"), tokensOnly && cost == 0}};
}

QVariantMap UsageLedger::totalsForDay(const QDate &day) const
{
    double cost = 0;
    qint64 in = 0, out = 0;
    for (const Entry &e : m_entries)
        if (QDateTime::fromMSecsSinceEpoch(e.timestampMs).date() == day) {
            cost += e.costUsd;
            in += e.inTokens;
            out += e.outTokens;
        }
    return {{QStringLiteral("costUsd"), cost}, {QStringLiteral("inTokens"), in}, {QStringLiteral("outTokens"), out}};
}
