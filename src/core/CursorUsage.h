#pragma once

#include <QJsonObject>
#include <QObject>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class AppController;
class QNetworkAccessManager;
class QTimer;

class CursorUsage : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(QVariantMap usage READ usage NOTIFY usageChanged)
    Q_PROPERTY(bool refreshing READ refreshing NOTIFY refreshingChanged)

public:
    explicit CursorUsage(AppController *app);

    QVariantMap usage() const { return m_usage; }
    bool refreshing() const { return m_refreshing; }

    Q_INVOKABLE void refresh();
    void setUsage(const QVariantMap &usage) { m_usage = usage; emit usageChanged(); }

    static QVariantMap parse(const QJsonObject &period, const QJsonObject &planInfo, const QJsonObject &stripe);

signals:
    void usageChanged();
    void refreshingChanged();

private:
    void start(const QString &path, const QString &token, const QByteArray *body, QJsonObject *into, QString *error);
    void done();
    QString accessToken() const;

    AppController *m_app;
    QNetworkAccessManager *m_net = nullptr;
    QTimer *m_autoTimer = nullptr;
    QVariantMap m_usage;
    bool m_refreshing = false;
    int m_pending = 0;
    QJsonObject m_period, m_plan, m_stripe;
    QString m_periodError;
};
