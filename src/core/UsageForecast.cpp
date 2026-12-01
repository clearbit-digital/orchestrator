#include "UsageForecast.h"
#include "AppController.h"

#include <QTimer>

UsageForecast::UsageForecast(AppController *app)
    : QObject(app)
    , m_app(app)
{
    load();
    m_tick = new QTimer(this);
    m_tick->setInterval(10 * 60 * 1000); // time passing changes hoursLeft / projections
    connect(m_tick, &QTimer::timeout, this, &UsageForecast::recompute);
    m_tick->start();
    recompute();
}

void UsageForecast::load()
{
    const QVariantList list = m_app->setting(QStringLiteral("usage/samples")).toList();
    for (const QVariant &v : list) {
        const QVariantMap m = v.toMap();
        Sample s;
        s.t = m.value(QStringLiteral("t")).toLongLong();
        s.fiveHour = m.value(QStringLiteral("h5"), -1).toDouble();
        s.sevenDay = m.value(QStringLiteral("d7"), -1).toDouble();
        s.fiveHourReset = m.value(QStringLiteral("h5r")).toLongLong();
        s.sevenDayReset = m.value(QStringLiteral("d7r")).toLongLong();
        if (s.t > 0)
            m_samples << s;
    }
}

void UsageForecast::save() const
{
    QVariantList list;
    for (const Sample &s : m_samples)
        list << QVariantMap{{QStringLiteral("t"), s.t}, {QStringLiteral("h5"), s.fiveHour}, {QStringLiteral("d7"), s.sevenDay},
                            {QStringLiteral("h5r"), s.fiveHourReset}, {QStringLiteral("d7r"), s.sevenDayReset}};
    m_app->setSetting(QStringLiteral("usage/samples"), list);
}

void UsageForecast::addSample(const QVariantMap &u, bool persist)
{
    Sample s;
    s.t = QDateTime::currentMSecsSinceEpoch();
    s.fiveHour = u.value(QStringLiteral("fiveHour"), -1).toDouble();
    s.sevenDay = u.value(QStringLiteral("sevenDay"), -1).toDouble();
    s.fiveHourReset = u.value(QStringLiteral("fiveHourResetsAt")).toDateTime().toSecsSinceEpoch();
    s.sevenDayReset = u.value(QStringLiteral("sevenDayResetsAt")).toDateTime().toSecsSinceEpoch();
    if (s.fiveHour < 0 && s.sevenDay < 0)
        return;
    // Rate-limit events arrive with every request; one sample per 2 minutes is plenty.
    if (!m_samples.isEmpty() && s.t - m_samples.last().t < 120000 && qFuzzyCompare(1 + s.sevenDay, 1 + m_samples.last().sevenDay)
        && qFuzzyCompare(1 + s.fiveHour, 1 + m_samples.last().fiveHour))
        return;
    m_samples << s;
    const qint64 cutoff = s.t - 9LL * 24 * 3600 * 1000;
    while (!m_samples.isEmpty() && (m_samples.first().t < cutoff || m_samples.size() > 2000))
        m_samples.removeFirst();
    if (persist)
        save();
    recompute();
}

QVariantMap UsageForecast::window(double used, qint64 resetSecs, double lengthHours, bool weekly, double(Sample::*field), qint64(Sample::*resetField)) const
{
    QVariantMap w;
    const QDateTime now = QDateTime::currentDateTime();
    const QDateTime resetsAt = QDateTime::fromSecsSinceEpoch(resetSecs);
    double hoursLeft = resetSecs > 0 ? now.secsTo(resetsAt) / 3600.0 : -1;
    if (used < 0 || resetSecs <= 0 || hoursLeft < 0) {
        // No data, or the window already reset since the last sample: usage is unknown (likely low).
        w[QStringLiteral("status")] = QStringLiteral("unknown");
        w[QStringLiteral("used")] = used < 0 || hoursLeft < 0 ? QVariant() : QVariant(used);
        w[QStringLiteral("advice")] = hoursLeft < 0 && used >= 0 ? QStringLiteral("The window has reset since the last reading.") : QString();
        return w;
    }

    // Burn rate: recent samples from the same window (same reset time), else the average since the window started.
    const qint64 nowMs = now.toMSecsSinceEpoch();
    const qint64 lookbackMs = qint64((weekly ? 24.0 : 1.5) * 3600 * 1000);
    const Sample *first = nullptr;
    const Sample *last = nullptr;
    for (const Sample &s : m_samples) {
        if (s.*resetField != resetSecs || s.*field < 0)
            continue;
        if (!first && s.t >= nowMs - lookbackMs)
            first = &s;
        last = &s;
    }
    double rate = 0; // fraction per hour
    if (first && last && last->t - first->t >= 15 * 60 * 1000)
        rate = qMax(0.0, (last->*field - first->*field) / ((last->t - first->t) / 3600000.0));
    else {
        const double elapsed = lengthHours - hoursLeft;
        if (elapsed > 0.25)
            rate = used / elapsed;
    }
    const double projected = used + rate * hoursLeft;
    QDateTime exhaustAt;
    if (rate > 0 && projected > 1.0)
        exhaustAt = now.addSecs(qint64((1.0 - used) / rate * 3600));
    const double unused = qBound(0.0, 1.0 - projected, 1.0);

    QString status = QStringLiteral("ok");
    QString advice;
    const QString left = hoursLeft >= 48 ? QStringLiteral("%1 days").arg(int(hoursLeft / 24))
                                         : hoursLeft >= 1 ? QStringLiteral("%1 h").arg(int(hoursLeft)) : QStringLiteral("%1 min").arg(int(hoursLeft * 60));
    const QString name = weekly ? QStringLiteral("weekly") : QStringLiteral("5-hour");
    if (projected > 1.0 && used < 1.0) {
        status = QStringLiteral("conserve");
        const double hoursToExhaust = (1.0 - used) / qMax(rate, 1e-9);
        advice = QStringLiteral("At the current pace the %1 limit runs out in about %2, %3 before it resets — prefer Command Code / cheaper tiers.")
                     .arg(name, hoursToExhaust >= 24 ? QStringLiteral("%1 days").arg(qRound(hoursToExhaust / 24)) : QStringLiteral("%1 h").arg(qRound(hoursToExhaust)), left);
    } else if (used >= 1.0) {
        status = QStringLiteral("conserve");
        advice = QStringLiteral("The %1 limit is used up; it resets in %2.").arg(name, left);
    } else if (unused >= 0.25 && hoursLeft <= (weekly ? 48.0 : 2.0)) {
        status = QStringLiteral("use");
        advice = QStringLiteral("About %1% of the %2 limit will expire unused in %3 — a good time for Claude-heavy work (bigger models, backlogs, improvement searches).")
                     .arg(qRound(unused * 100)).arg(name, left);
    } else {
        advice = QStringLiteral("On track: projected %1% of the %2 limit at reset (in %3).").arg(qRound(qMin(projected, 1.0) * 100)).arg(name, left);
    }
    w[QStringLiteral("used")] = used;
    w[QStringLiteral("resetsAt")] = resetsAt;
    w[QStringLiteral("hoursLeft")] = hoursLeft;
    w[QStringLiteral("ratePerHour")] = rate;
    w[QStringLiteral("projected")] = projected;
    w[QStringLiteral("exhaustAt")] = exhaustAt;
    w[QStringLiteral("unusedAtReset")] = unused;
    w[QStringLiteral("status")] = status;
    w[QStringLiteral("advice")] = advice;
    return w;
}

void UsageForecast::recompute()
{
    QVariantMap f;
    if (m_samples.isEmpty()) {
        f[QStringLiteral("status")] = QStringLiteral("unknown");
        f[QStringLiteral("message")] = QStringLiteral("No Claude usage data yet — it appears after a Claude Code session runs.");
    } else {
        const Sample &s = m_samples.last();
        const QVariantMap h5 = window(s.fiveHour, s.fiveHourReset, 5.0, false, &Sample::fiveHour, &Sample::fiveHourReset);
        const QVariantMap d7 = window(s.sevenDay, s.sevenDayReset, 7 * 24.0, true, &Sample::sevenDay, &Sample::sevenDayReset);
        f[QStringLiteral("fiveHour")] = h5;
        f[QStringLiteral("sevenDay")] = d7;
        // Running out beats wasting; the weekly window decides "use it or lose it".
        QString status = QStringLiteral("ok");
        QString message = d7.value(QStringLiteral("advice")).toString();
        if (h5.value(QStringLiteral("status")) == QLatin1String("conserve")) {
            status = QStringLiteral("conserve");
            message = h5.value(QStringLiteral("advice")).toString();
        }
        if (d7.value(QStringLiteral("status")) == QLatin1String("conserve")) {
            status = QStringLiteral("conserve");
            message = d7.value(QStringLiteral("advice")).toString();
        } else if (status != QLatin1String("conserve") && d7.value(QStringLiteral("status")) == QLatin1String("use")) {
            status = QStringLiteral("use");
        } else if (d7.value(QStringLiteral("status")) == QLatin1String("unknown")) {
            status = QStringLiteral("unknown");
        }
        f[QStringLiteral("status")] = status;
        f[QStringLiteral("message")] = message;
        f[QStringLiteral("updatedAt")] = QDateTime::fromMSecsSinceEpoch(s.t);
    }
    f[QStringLiteral("sampleCount")] = int(m_samples.size());
    if (f != m_forecast) {
        m_forecast = f;
        emit forecastChanged();
    }
}

QString UsageForecast::promptHint() const
{
    const QString status = m_forecast.value(QStringLiteral("status")).toString();
    if (status == QLatin1String("use"))
        return QStringLiteral("Claude subscription: %1 Prefer Claude Code workers and higher tiers where they help.")
            .arg(m_forecast.value(QStringLiteral("message")).toString());
    if (status == QLatin1String("conserve"))
        return QStringLiteral("Claude subscription: %1 Prefer Command Code workers and cheaper tiers unless a task really needs Claude.")
            .arg(m_forecast.value(QStringLiteral("message")).toString());
    return {};
}
