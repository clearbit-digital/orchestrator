#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QtQml/qqmlregistration.h>

// Every side-dialogue message exchanged between agents (and the user) — the
// "comms" feed. Agents also see these inline in their own transcript.
struct CommsMessage {
    QString id;        // e.g. "m12"
    QString fromId;    // agent id, or "user"
    QString fromName;
    QString toId;      // agent id, or "user"
    QString toName;
    QString text;
    QString kind;      // message | question | reply | event | limit   (event = automatic, e.g. "worker finished"; limit = usage-limit handoff)
    QString replyTo;   // message id this answers (kind == reply)
    QString state;     // delivered | queued | answered | pending (question awaiting answer) | closed (the agent it involved is gone)
    QDateTime timestamp;
};

class CommsModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int openQuestions READ openQuestions NOTIFY openQuestionsChanged)

public:
    enum Roles {
        MsgIdRole = Qt::UserRole + 1,
        FromIdRole,
        FromNameRole,
        ToIdRole,
        ToNameRole,
        TextRole,
        KindRole,
        ReplyToRole,
        StateRole,
        TimestampRole,
    };

    explicit CommsModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return int(m_msgs.size()); }
    int openQuestions() const;

    Q_INVOKABLE QVariantMap get(int row) const;

    QString append(CommsMessage msg);
    // Persistence (the app saves the feed and restores it after a restart).
    QVariantList toVariantList(int maxMessages = 1000) const;
    void restore(const QVariantList &list);
    CommsMessage *find(const QString &id);
    const QList<CommsMessage> &messages() const { return m_msgs; }
    void setState(const QString &id, const QString &state);
    // The agent is gone: its unresolved questions (asked by it, or asked of it) can never be
    // answered — close them, so nothing keeps counting them as waiting on the user.
    void closeQuestionsInvolving(const QString &agentId);

signals:
    void countChanged();
    void openQuestionsChanged();
    void messageAdded(const QString &id);

private:
    QList<CommsMessage> m_msgs;
    quint64 m_seq = 0;
};
