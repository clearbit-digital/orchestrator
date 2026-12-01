#include "CommsModel.h"

CommsModel::CommsModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int CommsModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_msgs.size());
}

QVariant CommsModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_msgs.size())
        return {};
    const CommsMessage &m = m_msgs.at(index.row());
    switch (role) {
    case MsgIdRole: return m.id;
    case FromIdRole: return m.fromId;
    case FromNameRole: return m.fromName;
    case ToIdRole: return m.toId;
    case ToNameRole: return m.toName;
    case TextRole: return m.text;
    case KindRole: return m.kind;
    case ReplyToRole: return m.replyTo;
    case StateRole: return m.state;
    case TimestampRole: return m.timestamp;
    }
    return {};
}

QHash<int, QByteArray> CommsModel::roleNames() const
{
    return {
        {MsgIdRole, "msgId"},
        {FromIdRole, "fromId"},
        {FromNameRole, "fromName"},
        {ToIdRole, "toId"},
        {ToNameRole, "toName"},
        {TextRole, "text"},
        {KindRole, "kind"},
        {ReplyToRole, "replyTo"},
        {StateRole, "state"},
        {TimestampRole, "timestamp"},
    };
}

int CommsModel::openQuestions() const
{
    int n = 0;
    for (const auto &m : m_msgs)
        if (m.kind == QLatin1String("question") && m.state == QLatin1String("pending"))
            ++n;
    return n;
}

QVariantMap CommsModel::get(int row) const
{
    QVariantMap out;
    if (row < 0 || row >= m_msgs.size())
        return out;
    const auto roles = roleNames();
    for (auto it = roles.begin(); it != roles.end(); ++it)
        out.insert(QString::fromUtf8(it.value()), data(index(row), it.key()));
    return out;
}

QString CommsModel::append(CommsMessage msg)
{
    if (msg.id.isEmpty())
        msg.id = QStringLiteral("m%1").arg(++m_seq);
    if (!msg.timestamp.isValid())
        msg.timestamp = QDateTime::currentDateTime();
    const int row = int(m_msgs.size());
    beginInsertRows({}, row, row);
    m_msgs.append(msg);
    endInsertRows();
    emit countChanged();
    if (msg.kind == QLatin1String("question"))
        emit openQuestionsChanged();
    emit messageAdded(msg.id);
    return msg.id;
}

CommsMessage *CommsModel::find(const QString &id)
{
    for (auto &m : m_msgs)
        if (m.id == id)
            return &m;
    return nullptr;
}

void CommsModel::setState(const QString &id, const QString &state)
{
    for (int i = 0; i < m_msgs.size(); ++i) {
        if (m_msgs[i].id != id)
            continue;
        if (m_msgs[i].state == state)
            return;
        m_msgs[i].state = state;
        emit dataChanged(index(i), index(i), {StateRole});
        if (m_msgs[i].kind == QLatin1String("question"))
            emit openQuestionsChanged();
        return;
    }
}

void CommsModel::closeQuestionsInvolving(const QString &agentId)
{
    if (agentId.isEmpty())
        return;
    for (int i = 0; i < m_msgs.size(); ++i)
        if (m_msgs[i].kind == QLatin1String("question")
            && (m_msgs[i].state == QLatin1String("pending") || m_msgs[i].state == QLatin1String("queued"))
            && (m_msgs[i].fromId == agentId || m_msgs[i].toId == agentId))
            setState(m_msgs[i].id, QStringLiteral("closed"));
}

QVariantList CommsModel::toVariantList(int maxMessages) const
{
    QVariantList out;
    const int start = qMax(0, int(m_msgs.size()) - maxMessages);
    for (int i = start; i < m_msgs.size(); ++i) {
        const CommsMessage &m = m_msgs.at(i);
        out << QVariantMap{{QStringLiteral("id"), m.id},           {QStringLiteral("fromId"), m.fromId}, {QStringLiteral("fromName"), m.fromName},
                           {QStringLiteral("toId"), m.toId},       {QStringLiteral("toName"), m.toName}, {QStringLiteral("text"), m.text},
                           {QStringLiteral("kind"), m.kind},       {QStringLiteral("replyTo"), m.replyTo}, {QStringLiteral("state"), m.state},
                           {QStringLiteral("timestamp"), m.timestamp.toString(Qt::ISODate)}};
    }
    return out;
}

void CommsModel::restore(const QVariantList &list)
{
    beginResetModel();
    m_msgs.clear();
    for (const QVariant &v : list) {
        const QVariantMap m = v.toMap();
        CommsMessage c;
        c.id = m.value(QStringLiteral("id")).toString();
        c.fromId = m.value(QStringLiteral("fromId")).toString();
        c.fromName = m.value(QStringLiteral("fromName")).toString();
        c.toId = m.value(QStringLiteral("toId")).toString();
        c.toName = m.value(QStringLiteral("toName")).toString();
        c.text = m.value(QStringLiteral("text")).toString();
        c.kind = m.value(QStringLiteral("kind")).toString();
        c.replyTo = m.value(QStringLiteral("replyTo")).toString();
        c.state = m.value(QStringLiteral("state")).toString();
        c.timestamp = QDateTime::fromString(m.value(QStringLiteral("timestamp")).toString(), Qt::ISODate);
        // Keep ids unique after a restart: continue numbering after the highest restored id.
        bool ok = false;
        const quint64 n = c.id.mid(1).toULongLong(&ok);
        if (ok && n > m_seq)
            m_seq = n;
        m_msgs << c;
    }
    endResetModel();
    emit countChanged();
    emit openQuestionsChanged();
}
