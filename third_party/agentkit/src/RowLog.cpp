#include "RowLog.h"

#include <QDateTime>

RowLog::RowLog(QObject *parent)
    : QObject(parent)
{
}

QJsonArray RowLog::all() const
{
    QJsonArray out;
    for (const QJsonObject &r : m_rows)
        out.append(r);
    return out;
}

int RowLog::indexOf(const QString &id) const
{
    for (int i = int(m_rows.size()) - 1; i >= 0; --i)
        if (m_rows.at(i).value(QStringLiteral("id")).toString() == id)
            return i;
    return -1;
}

const QJsonObject *RowLog::find(const QString &id) const
{
    const int i = indexOf(id);
    return i < 0 ? nullptr : &m_rows.at(i);
}

QString RowLog::append(QJsonObject row)
{
    QString id = row.value(QStringLiteral("id")).toString();
    if (id.isEmpty()) {
        id = QStringLiteral("r%1").arg(++m_seq);
        row.insert(QStringLiteral("id"), id);
    }
    if (!row.contains(QStringLiteral("timestamp")))
        row.insert(QStringLiteral("timestamp"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    const int index = int(m_rows.size());
    m_rows.append(row);
    emit event({{QStringLiteral("event"), QStringLiteral("rows")}, {QStringLiteral("op"), QStringLiteral("insert")},
                {QStringLiteral("index"), index}, {QStringLiteral("rows"), QJsonArray{row}}});
    return id;
}

bool RowLog::update(const QString &id, const std::function<void(QJsonObject &)> &change)
{
    const int i = indexOf(id);
    if (i < 0)
        return false;
    change(m_rows[i]);
    emit event({{QStringLiteral("event"), QStringLiteral("rows")}, {QStringLiteral("op"), QStringLiteral("update")},
                {QStringLiteral("index"), i}, {QStringLiteral("rows"), QJsonArray{m_rows.at(i)}}});
    return true;
}

void RowLog::appendText(const QString &id, const QString &text)
{
    update(id, [&](QJsonObject &r) { r.insert(QStringLiteral("text"), r.value(QStringLiteral("text")).toString() + text); });
}

void RowLog::reset(const QJsonArray &rows)
{
    m_rows.clear();
    for (const QJsonValue &v : rows) {
        m_rows.append(v.toObject());
        // keep new ids clear of restored ones ("r17")
        const QString id = v.toObject().value(QStringLiteral("id")).toString();
        if (id.startsWith(QLatin1Char('r')))
            m_seq = qMax(m_seq, id.mid(1).toLongLong());
    }
    emit event({{QStringLiteral("event"), QStringLiteral("rows")}, {QStringLiteral("op"), QStringLiteral("reset")}, {QStringLiteral("rows"), rows}});
}
