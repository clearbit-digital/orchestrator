#pragma once

#include <QDateTime>
#include <QObject>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class AppController;
class QTimer;

// "Use it or lose it" estimates for the Claude subscription windows (5-hour and 7-day).
// Utilization samples come from Claude Code's rate_limit_event (whenever any Claude session
// runs); they are kept across restarts. For each window we estimate the burn rate, project
// usage at the reset, and turn that into advice.   QML: `App.usageForecast`.
//
// forecast: {
//   fiveHour / sevenDay: {used (0..1), resetsAt, hoursLeft, ratePerHour, projected (at reset, may exceed 1),
//                         exhaustAt (QDateTime, invalid if not before reset), unusedAtReset (0..1),
//                         status: "use" | "ok" | "conserve" | "unknown", advice},
//   status: "use" | "ok" | "conserve" | "unknown",   // overall recommendation
//   message, updatedAt, sampleCount }
class UsageForecast : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(QVariantMap forecast READ forecast NOTIFY forecastChanged)

public:
    explicit UsageForecast(AppController *app);

    QVariantMap forecast() const { return m_forecast; }
    // A short line for orchestrator prompts ("" when there's nothing worth saying).
    QString promptHint() const;

    void addSample(const QVariantMap &claudeUsage, bool persist = true);

signals:
    void forecastChanged();

private:
    struct Sample {
        qint64 t = 0; // ms since epoch
        double fiveHour = -1, sevenDay = -1;
        qint64 fiveHourReset = 0, sevenDayReset = 0; // secs since epoch
    };
    void load();
    void save() const;
    void recompute();
    QVariantMap window(double used, qint64 resetSecs, double lengthHours, bool weekly, double (Sample::*field), qint64 (Sample::*resetField)) const;

    AppController *m_app;
    QList<Sample> m_samples;
    QVariantMap m_forecast;
    QTimer *m_tick;
};
