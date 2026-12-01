#include "CursorUsage.h"
#include "AppController.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

CursorUsage::CursorUsage(AppController *app)
    : QObject(app)
    , m_app(app)
{
    m_net = new QNetworkAccessManager(this);
    m_usage = m_app->setting(QStringLiteral("cursorUsage/last")).toMap();

    m_autoTimer = new QTimer(this);
    m_autoTimer->setInterval(30 * 60 * 1000);
    auto autoRefresh = [this] {
        if (m_app->setting(QStringLiteral("cursorUsage/autoRefresh"), true).toBool())
            refresh();
    };
    connect(m_autoTimer, &QTimer::timeout, this, autoRefresh);
    if (!QCoreApplication::arguments().contains(QStringLiteral("--demo"))) {
        QTimer::singleShot(20000, this, autoRefresh);
        m_autoTimer->start();
    }
}

QString CursorUsage::accessToken() const
{
    const QString path = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + QStringLiteral("/cursor/auth.json");
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("accessToken")).toString();
}

void CursorUsage::refresh()
{
    if (m_refreshing || !m_app->cursorAvailable())
        return;
    const QString token = accessToken();
    if (token.isEmpty()) {
        m_usage.insert(QStringLiteral("error"), QStringLiteral("Cursor Agent isn't signed in"));
        emit usageChanged();
        return;
    }
    m_refreshing = true;
    emit refreshingChanged();
    m_period = {};
    m_plan = {};
    m_stripe = {};
    m_periodError.clear();
    m_pending = 3;
    const QByteArray body = QByteArrayLiteral("{}");
    start(QStringLiteral("/aiserver.v1.DashboardService/GetCurrentPeriodUsage"), token, &body, &m_period, &m_periodError);
    start(QStringLiteral("/aiserver.v1.DashboardService/GetPlanInfo"), token, &body, &m_plan, nullptr);
    start(QStringLiteral("/auth/full_stripe_profile"), token, nullptr, &m_stripe, nullptr);
}

void CursorUsage::start(const QString &path, const QString &token, const QByteArray *body, QJsonObject *into, QString *error)
{
    QNetworkRequest req{QUrl(QStringLiteral("https://api2.cursor.sh") + path)};
    req.setRawHeader("Authorization", QByteArray("Bearer ") + token.toUtf8());
    req.setTransferTimeout(20000);
    QNetworkReply *reply = nullptr;
    if (!body) {
        reply = m_net->get(req);
    } else {
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        req.setRawHeader("Connect-Protocol-Version", "1");
        reply = m_net->post(req, *body);
    }
    connect(reply, &QNetworkReply::finished, this, [this, reply, into, error] {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray raw = reply->readAll();
        if (reply->error() != QNetworkReply::NoError || status >= 400) {
            if (error) {
                *error = (status == 401 || status == 403) ? QStringLiteral("Cursor Agent isn't signed in")
                                                          : reply->errorString();
            }
        } else if (into) {
            *into = QJsonDocument::fromJson(raw).object();
        }
        done();
    });
}

void CursorUsage::done()
{
    if (--m_pending > 0)
        return;
    m_refreshing = false;
    const QVariantMap parsed = parse(m_period, m_plan, m_stripe);
    const bool ok = parsed.contains(QStringLiteral("includedPercent")) || parsed.contains(QStringLiteral("totalPercent"))
                    || parsed.contains(QStringLiteral("autoPercent")) || parsed.contains(QStringLiteral("apiPercent"));
    if (!ok) {
        m_usage.insert(QStringLiteral("error"),
                       m_periodError.isEmpty() ? QStringLiteral("Cursor didn't return usage") : m_periodError);
        emit usageChanged();
        emit refreshingChanged();
        return;
    }
    QVariantMap next = parsed;
    next.insert(QStringLiteral("updatedAt"), QDateTime::currentDateTime());
    m_usage = next;
    m_app->setSetting(QStringLiteral("cursorUsage/last"), m_usage);
    emit usageChanged();
    emit refreshingChanged();
}

static QDateTime epochMs(const QJsonValue &v)
{
    bool ok = false;
    qint64 ms = 0;
    if (v.isString())
        ms = v.toString().toLongLong(&ok);
    else if (v.isDouble()) {
        ms = static_cast<qint64>(v.toDouble());
        ok = ms > 0;
    }
    return ok ? QDateTime::fromMSecsSinceEpoch(ms) : QDateTime();
}

QVariantMap CursorUsage::parse(const QJsonObject &period, const QJsonObject &planInfo, const QJsonObject &stripe)
{
    QVariantMap u;
    const QJsonObject plan = period.value(QStringLiteral("planUsage")).toObject();
    auto put = [&](const char *from, const char *to) {
        if (plan.contains(QLatin1String(from)))
            u.insert(QString::fromLatin1(to), plan.value(QLatin1String(from)).toDouble());
    };
    put("totalPercentUsed", "totalPercent");
    put("autoPercentUsed", "autoPercent");
    put("apiPercentUsed", "apiPercent");

    if (plan.contains(QStringLiteral("limit")) && plan.value(QStringLiteral("limit")).toDouble() > 0
        && plan.contains(QStringLiteral("includedSpend"))) {
        const double limit = plan.value(QStringLiteral("limit")).toDouble();
        const double included = plan.value(QStringLiteral("includedSpend")).toDouble();
        u.insert(QStringLiteral("limitCents"), limit);
        u.insert(QStringLiteral("includedSpendCents"), included);
        u.insert(QStringLiteral("includedPercent"), qBound(0.0, included / limit * 100.0, 100.0));
    }
    if (plan.contains(QStringLiteral("bonusSpend")))
        u.insert(QStringLiteral("bonusSpendCents"), plan.value(QStringLiteral("bonusSpend")).toDouble());

    const QJsonObject spend = period.value(QStringLiteral("spendLimitUsage")).toObject();
    if (spend.contains(QStringLiteral("individualLimit")) && spend.value(QStringLiteral("individualLimit")).toDouble() > 0) {
        const double limit = spend.value(QStringLiteral("individualLimit")).toDouble();
        const double used = spend.value(QStringLiteral("individualUsed")).toDouble();
        u.insert(QStringLiteral("onDemandPercent"), qBound(0.0, used / limit * 100.0, 100.0));
    }

    const QString msg = period.value(QStringLiteral("displayMessage")).toString();
    if (!msg.isEmpty())
        u.insert(QStringLiteral("message"), msg);
    const bool capped = u.contains(QStringLiteral("includedPercent")) && u.value(QStringLiteral("includedPercent")).toDouble() >= 99.5;
    const bool bonusLeft = plan.value(QStringLiteral("remainingBonus")).toBool();
    if (msg.contains(QStringLiteral("hit"), Qt::CaseInsensitive) || (capped && !bonusLeft))
        u.insert(QStringLiteral("limited"), true);

    const QDateTime resets = epochMs(period.value(QStringLiteral("billingCycleEnd")));
    if (resets.isValid())
        u.insert(QStringLiteral("resetsAt"), resets);

    const QString name = planInfo.value(QStringLiteral("planInfo")).toObject().value(QStringLiteral("planName")).toString();
    if (!name.isEmpty())
        u.insert(QStringLiteral("plan"), name);
    const QString status = stripe.value(QStringLiteral("subscriptionStatus")).toString();
    if (!status.isEmpty())
        u.insert(QStringLiteral("planStatus"), status);
    return u;
}
