#pragma once

// An ordered transcript as JSON rows plus the incremental edits to it, in the shape UIs mirror
// ({"event":"rows","op":"insert|update|remove|reset","index":N,"rows":[...]}). App-independent.

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QVector>

#include <functional>

class RowLog : public QObject
{
    Q_OBJECT
public:
    explicit RowLog(QObject *parent = nullptr);

    int count() const { return int(m_rows.size()); }
    QJsonArray all() const;
    const QJsonObject *find(const QString &id) const;
    const QJsonObject &at(int i) const { return m_rows.at(i); }

    // Adds `row` (kind, text, …) at the end; gives it an id and a timestamp unless it has them. Returns the id.
    QString append(QJsonObject row);
    // Changes a row in place; false if there is no such row.
    bool update(const QString &id, const std::function<void(QJsonObject &)> &change);
    void appendText(const QString &id, const QString &text);
    void reset(const QJsonArray &rows);
    void clear() { reset({}); }

signals:
    void event(const QJsonObject &rowsEvent);

private:
    int indexOf(const QString &id) const;

    QVector<QJsonObject> m_rows;
    qint64 m_seq = 0;
};
