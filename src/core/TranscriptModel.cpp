#include "TranscriptModel.h"

#include <QDataStream>
#include <QIODevice>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <algorithm>

TranscriptModel::TranscriptModel(QObject *parent)
    : QAbstractListModel(parent)
    , m_textTimer(new QTimer(this))
{
    m_textTimer->setSingleShot(true);
    connect(m_textTimer, &QTimer::timeout, this, &TranscriptModel::flushText);
}

void TranscriptModel::reindex()
{
    m_index.clear();
    for (int i = 0; i < m_items.size(); ++i)
        m_index.insert(m_items.at(i).id, i);
}

void TranscriptModel::flushText()
{
    m_textTimer->stop();
    const QSet<QString> dirty = std::exchange(m_textDirty, {});
    for (const QString &id : dirty) {
        const int row = m_index.value(id, -1);
        if (row >= 0)
            emit dataChanged(index(row), index(row), {TextRole});
    }
}

int TranscriptModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_items.size());
}

QVariant TranscriptModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size())
        return {};
    const TranscriptItem &it = m_items.at(index.row());
    switch (role) {
    case ItemIdRole: return it.id;
    case KindRole: return it.kind;
    case TextRole: return it.text;
    case ToolNameRole: return it.toolName;
    case ToolKindRole: return it.toolKind;
    case ToolSummaryRole: return it.toolSummary;
    case ToolInputRole: return it.toolInput;
    case ToolOutputRole: return it.toolOutput;
    case ToolStatusRole: return it.toolStatus;
    case ToolDetailRole: return it.toolDetail;
    case RequestIdRole: return it.requestId;
    case PermissionStateRole: return it.permissionState;
    case FromNameRole: return it.fromName;
    case ToNameRole: return it.toName;
    case DirectionRole: return it.direction;
    case TimestampRole: return it.timestamp;
    case StreamingRole: return it.streaming;
    case MetaRole: return it.meta;
    }
    return {};
}

QHash<int, QByteArray> TranscriptModel::roleNames() const
{
    return {
        {ItemIdRole, "itemId"},
        {KindRole, "kind"},
        {TextRole, "text"},
        {ToolNameRole, "toolName"},
        {ToolKindRole, "toolKind"},
        {ToolSummaryRole, "toolSummary"},
        {ToolInputRole, "toolInput"},
        {ToolOutputRole, "toolOutput"},
        {ToolStatusRole, "toolStatus"},
        {ToolDetailRole, "toolDetail"},
        {RequestIdRole, "requestId"},
        {PermissionStateRole, "permissionState"},
        {FromNameRole, "fromName"},
        {ToNameRole, "toName"},
        {DirectionRole, "direction"},
        {TimestampRole, "timestamp"},
        {StreamingRole, "streaming"},
        {MetaRole, "meta"},
    };
}

QVariantMap TranscriptModel::get(int row) const
{
    QVariantMap m;
    if (row < 0 || row >= m_items.size())
        return m;
    const auto roles = roleNames();
    for (auto it = roles.begin(); it != roles.end(); ++it)
        m.insert(QString::fromUtf8(it.value()), data(index(row), it.key()));
    return m;
}

int TranscriptModel::indexOfId(const QString &id) const
{
    return m_index.value(id, -1);
}

QString TranscriptModel::append(TranscriptItem item)
{
    if (item.id.isEmpty())
        item.id = QStringLiteral("t%1").arg(++m_seq);
    if (!item.timestamp.isValid())
        item.timestamp = QDateTime::currentDateTime();
    const int row = int(m_items.size());
    beginInsertRows({}, row, row);
    m_index.insert(item.id, row);
    m_items.append(std::move(item));
    endInsertRows();
    emit countChanged();
    return m_items.last().id;
}

QString TranscriptModel::insertFront(TranscriptItem item)
{
    if (item.id.isEmpty())
        item.id = QStringLiteral("t%1").arg(++m_seq);
    if (!item.timestamp.isValid())
        item.timestamp = m_items.isEmpty() ? QDateTime::currentDateTime() : m_items.first().timestamp;
    beginInsertRows({}, 0, 0);
    m_items.prepend(item);
    reindex();
    endInsertRows();
    emit countChanged();
    return item.id;
}

void TranscriptModel::insertMany(int row, QList<TranscriptItem> items)
{
    if (items.isEmpty())
        return;
    row = qBound(0, row, int(m_items.size()));
    for (TranscriptItem &item : items) {
        if (item.id.isEmpty())
            item.id = QStringLiteral("t%1").arg(++m_seq);
        if (!item.timestamp.isValid())
            item.timestamp = QDateTime::currentDateTime();
    }
    beginInsertRows({}, row, row + int(items.size()) - 1);
    QList<TranscriptItem> merged;
    merged.reserve(m_items.size() + items.size());
    merged << m_items.mid(0, row) << items << m_items.mid(row);
    m_items = std::move(merged);
    reindex();
    endInsertRows();
    emit countChanged();
}

TranscriptItem *TranscriptModel::find(const QString &id)
{
    const int row = m_index.value(id, -1);
    return row < 0 ? nullptr : &m_items[row];
}

const TranscriptItem *TranscriptModel::find(const QString &id) const
{
    const int row = m_index.value(id, -1);
    return row < 0 ? nullptr : &m_items[row];
}

void TranscriptModel::update(const QString &id, const std::function<void(TranscriptItem &)> &fn)
{
    const int row = m_index.value(id, -1);
    if (row < 0)
        return;
    fn(m_items[row]);
    m_textDirty.remove(id); // this update reports the text too
    const QModelIndex idx = index(row);
    emit dataChanged(idx, idx);
}

void TranscriptModel::appendText(const QString &id, const QString &delta)
{
    const int row = m_index.value(id, -1);
    if (row < 0 || delta.isEmpty())
        return;
    m_items[row].text += delta;
    m_textDirty.insert(id);
    // Each update re-renders the whole message (markdown, highlighting), so long texts update less often:
    // 50 ms, plus 10 ms per 1000 characters (10k characters: 150 ms).
    if (!m_textTimer->isActive())
        m_textTimer->start(50 + int(qMin<qsizetype>(m_items[row].text.size(), 200000) / 100));
}

void TranscriptModel::clear()
{
    m_textDirty.clear();
    beginResetModel();
    m_items.clear();
    m_index.clear();
    endResetModel();
    emit countChanged();
}

QByteArray TranscriptModel::serialize() const
{
    QByteArray out;
    QDataStream ds(&out, QIODevice::WriteOnly);
    ds.setVersion(QDataStream::Qt_6_8);
    ds << quint32(1) << m_seq << qint32(m_items.size());
    for (const TranscriptItem &t : m_items)
        ds << t.id << t.kind << t.text << t.toolName << t.toolKind << t.toolSummary << t.toolInput << t.toolOutput << t.toolStatus
           << t.toolDetail << t.requestId << t.permissionState << t.fromName << t.toName << t.direction << t.timestamp << t.streaming << t.meta;
    return out;
}

void TranscriptModel::deserialize(const QByteArray &data)
{
    QDataStream ds(data);
    ds.setVersion(QDataStream::Qt_6_8);
    quint32 version = 0;
    qint32 n = 0;
    quint64 seq = 0;
    ds >> version >> seq >> n;
    if (version != 1 || ds.status() != QDataStream::Ok)
        return;
    QList<TranscriptItem> items;
    for (qint32 i = 0; i < n && ds.status() == QDataStream::Ok; ++i) {
        TranscriptItem t;
        ds >> t.id >> t.kind >> t.text >> t.toolName >> t.toolKind >> t.toolSummary >> t.toolInput >> t.toolOutput >> t.toolStatus
           >> t.toolDetail >> t.requestId >> t.permissionState >> t.fromName >> t.toName >> t.direction >> t.timestamp >> t.streaming >> t.meta;
        items << t;
    }
    if (ds.status() != QDataStream::Ok)
        return;
    m_textDirty.clear();
    beginResetModel();
    m_items = items;
    reindex();
    m_seq = seq;
    endResetModel();
    emit countChanged();
}

void TranscriptModel::truncateFrom(const QString &id)
{
    const int row = m_index.value(id, -1);
    if (row < 0)
        return;
    beginRemoveRows({}, row, int(m_items.size()) - 1);
    m_items.erase(m_items.begin() + row, m_items.end());
    reindex();
    endRemoveRows();
    emit countChanged();
}

// Lines that differ between two texts, ignoring the common leading/trailing lines (a cheap stand-in for a real diff).
static void changedLineCounts(const QString &before, const QString &after, int &added, int &removed)
{
    const QStringList a = before.isEmpty() ? QStringList() : before.split(QLatin1Char('\n'));
    const QStringList b = after.isEmpty() ? QStringList() : after.split(QLatin1Char('\n'));
    int head = 0;
    while (head < a.size() && head < b.size() && a.at(head) == b.at(head))
        ++head;
    int tail = 0;
    while (tail < a.size() - head && tail < b.size() - head && a.at(a.size() - 1 - tail) == b.at(b.size() - 1 - tail))
        ++tail;
    removed += int(a.size()) - head - tail;
    added += int(b.size()) - head - tail;
}

// Character cap on the before/after texts changedFiles() hands the UI: a whole-file diff of a huge file
// would be megabytes of text through the wire on every rescan, and the diff view only ever shows a slice.
static constexpr int kMaxDiffChars = 200000;

QVariantList TranscriptModel::changedFiles() const
{
    QList<QVariantMap> files;
    QHash<QString, int> byPath;
    QList<QString> befores, afters;
    for (const TranscriptItem &it : m_items) {
        if (it.kind != QLatin1String("tool") || (it.toolKind != QLatin1String("edit") && it.toolKind != QLatin1String("write")))
            continue;
        if (it.toolStatus == QLatin1String("error") || it.toolStatus == QLatin1String("denied"))
            continue;
        QString path;
        for (const char *k : {"file_path", "path", "notebook_path", "filePath"}) {
            path = it.toolDetail.value(QLatin1String(k)).toString();
            if (!path.isEmpty())
                break;
        }
        if (path.isEmpty())
            continue;
        int added = 0, removed = 0;
        const bool isWrite = it.toolKind == QLatin1String("write");
        // Every edit's old/new text, in the order it happened, so the panel can diff the file as a whole.
        QString before, after;
        const auto addEdit = [&before, &after](const QString &b, const QString &a, int &added, int &removed) {
            changedLineCounts(b, a, added, removed);
            before += b + QLatin1Char('\n');
            after += a + QLatin1Char('\n');
        };
        if (isWrite) {
            after = it.toolDetail.value(QStringLiteral("content")).toString();
            added = after.isEmpty() ? 0 : int(after.split(QLatin1Char('\n')).size());
        } else if (it.toolDetail.contains(QStringLiteral("edits"))) {
            for (const QVariant &e : it.toolDetail.value(QStringLiteral("edits")).toList()) {
                const QVariantMap m = e.toMap();
                addEdit(m.value(QStringLiteral("old_string")).toString(), m.value(QStringLiteral("new_string")).toString(), added, removed);
            }
        } else {
            addEdit(it.toolDetail.value(QStringLiteral("old_string")).toString(), it.toolDetail.value(QStringLiteral("new_string")).toString(), added, removed);
        }
        int row = byPath.value(path, -1);
        if (row < 0) {
            row = int(files.size());
            byPath.insert(path, row);
            files.append({{QStringLiteral("path"), path}, {QStringLiteral("edits"), 0}, {QStringLiteral("added"), 0}, {QStringLiteral("removed"), 0},
                          {QStringLiteral("written"), isWrite}});
            befores.resize(files.size());
            afters.resize(files.size());
        }
        QVariantMap &f = files[row];
        f[QStringLiteral("edits")] = f.value(QStringLiteral("edits")).toInt() + 1;
        f[QStringLiteral("added")] = f.value(QStringLiteral("added")).toInt() + added;
        f[QStringLiteral("removed")] = f.value(QStringLiteral("removed")).toInt() + removed;
        f[QStringLiteral("itemId")] = it.id;
        f[QStringLiteral("order")] = int(&it - m_items.constData());
        befores[row] += before;
        afters[row] += after;
    }
    for (int row = 0; row < files.size(); ++row) {
        files[row][QStringLiteral("before")] = befores.at(row).left(kMaxDiffChars);
        files[row][QStringLiteral("after")] = afters.at(row).left(kMaxDiffChars);
    }
    std::sort(files.begin(), files.end(), [](const QVariantMap &x, const QVariantMap &y) { return x.value(QStringLiteral("order")).toInt() > y.value(QStringLiteral("order")).toInt(); });
    QVariantList out;
    for (const QVariantMap &f : std::as_const(files))
        out << f;
    return out;
}

// Longest tool output kept whole in an export: past this the transcript would carry megabytes of
// build logs and file contents nobody reads in a markdown copy.
static constexpr int kMaxExportOutputLines = 40;

namespace {
// "> " on every line, for blockquotes.
QString quoteLines(const QString &text)
{
    QStringList quoted;
    const QStringList lines = text.split(QLatin1Char('\n'));
    quoted.reserve(lines.size());
    for (const QString &l : lines)
        quoted << (l.startsWith(QLatin1String("> ")) ? l : QStringLiteral("> ") + l);
    return quoted.join(QLatin1Char('\n'));
}

// The text of a tool call's output, without trailing blank lines and cut off at the line cap.
QString cappedOutput(const QString &output)
{
    QStringList lines = output.split(QLatin1Char('\n'));
    while (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    if (lines.size() > kMaxExportOutputLines) {
        const int dropped = lines.size() - kMaxExportOutputLines;
        lines = QStringList(lines.mid(0, kMaxExportOutputLines))
                + QStringList{QStringLiteral("… %1 more lines").arg(dropped)};
    }
    return lines.join(QLatin1Char('\n'));
}
} // namespace

QString TranscriptModel::toMarkdown(int fromRow, int toRow) const
{
    const int last = int(m_items.size()) - 1;
    const int first = std::max(0, fromRow);
    const int end = toRow < 0 ? last : std::min(toRow, last);
    QString out;
    QString section;
    // Blocks are separated by their own trailing blank line, so a new heading only adds its own line.
    const auto open = [&out, &section](const QString &title) {
        if (section != title) {
            out += QStringLiteral("## %1\n\n").arg(title);
            section = title;
        }
    };
    for (int row = first; row <= end; ++row) {
        const TranscriptItem &it = m_items.at(row);
        const QString text = it.text.trimmed();
        if (it.kind == QLatin1String("user")) {
            if (text.isEmpty())
                continue;
            open(QStringLiteral("You"));
            out += text + QStringLiteral("\n\n");
        } else if (it.kind == QLatin1String("assistant") || it.kind == QLatin1String("thinking")) {
            if (text.isEmpty())
                continue;
            open(it.kind == QLatin1String("thinking") ? QStringLiteral("Thinking") : QStringLiteral("Assistant"));
            out += text + QStringLiteral("\n\n");
        } else if (it.kind == QLatin1String("tool")) {
            QString label = it.toolName.isEmpty() ? QStringLiteral("tool") : it.toolName;
            if (!it.toolSummary.isEmpty())
                label += QStringLiteral(": ") + it.toolSummary;
            if (it.toolStatus == QLatin1String("error") || it.toolStatus == QLatin1String("denied"))
                label += QStringLiteral(" (%1)").arg(it.toolStatus);
            else if (it.toolStatus == QLatin1String("running"))
                label += QStringLiteral(" (running)");
            out += QStringLiteral("`%1`\n").arg(label);
            const QStringList lines = cappedOutput(it.toolOutput).split(QLatin1Char('\n'));
            if (!lines.isEmpty() && !lines.first().isEmpty()) {
                out += QStringLiteral("\n```\n") + lines.join(QLatin1Char('\n')) + QStringLiteral("\n```\n\n");
            } else {
                out += QLatin1Char('\n');
            }
        } else if (it.kind == QLatin1String("permission")) {
            out += QStringLiteral("> %1%2 — %3\n\n")
                       .arg(it.toolName, it.permissionState.isEmpty() ? QStringLiteral("") : QStringLiteral(" (%1)").arg(it.permissionState),
                            it.toolSummary);
        } else if (it.kind == QLatin1String("bus")) {
            const QString who = QStringLiteral("%1 → %2").arg(it.fromName, it.toName);
            out += quoteLines(QStringLiteral("**%1**: %2").arg(who, text)) + QStringLiteral("\n\n");
        } else if (it.kind == QLatin1String("error")) {
            out += quoteLines(QStringLiteral("**Error**: %1").arg(text)) + QStringLiteral("\n\n");
        } else if (it.kind == QLatin1String("system")) {
            if (!text.isEmpty())
                out += QStringLiteral("_%1_\n").arg(text) + QStringLiteral("\n");
        }
        // "result" is a turn divider (duration / cost in the UI's own chip): nothing worth exporting.
    }
    return out.trimmed() + QLatin1Char('\n');
}

QJsonArray TranscriptModel::toTrainingJson() const
{
    QJsonArray out;
    for (const TranscriptItem &it : m_items) {
        QJsonObject m;
        if (it.kind == QLatin1String("user") || it.kind == QLatin1String("assistant") || it.kind == QLatin1String("thinking")) {
            if (it.text.trimmed().isEmpty())
                continue;
            m.insert(QStringLiteral("role"), it.kind == QLatin1String("user") ? QStringLiteral("user") : QStringLiteral("assistant"));
            m.insert(QStringLiteral("type"), it.kind == QLatin1String("thinking") ? QStringLiteral("thinking") : QStringLiteral("text"));
            m.insert(QStringLiteral("content"), it.text);
        } else if (it.kind == QLatin1String("tool")) {
            m.insert(QStringLiteral("role"), QStringLiteral("assistant"));
            m.insert(QStringLiteral("type"), QStringLiteral("tool_call"));
            m.insert(QStringLiteral("name"), it.toolName);
            // toolInput is pretty-printed JSON; keep it structured when it parses, else as the text it is
            const QJsonDocument input = QJsonDocument::fromJson(it.toolInput.toUtf8());
            if (input.isObject())
                m.insert(QStringLiteral("input"), input.object());
            else if (input.isArray())
                m.insert(QStringLiteral("input"), input.array());
            else if (!it.toolInput.isEmpty())
                m.insert(QStringLiteral("input"), it.toolInput);
            else if (!it.toolDetail.isEmpty())
                m.insert(QStringLiteral("input"), QJsonObject::fromVariantMap(it.toolDetail));
            m.insert(QStringLiteral("output"), it.toolOutput);
            m.insert(QStringLiteral("status"), it.toolStatus);
        } else if (it.kind == QLatin1String("bus")) {
            if (it.text.trimmed().isEmpty())
                continue;
            // a message from another agent reaches this one as a prompt; one it sends is its own output
            m.insert(QStringLiteral("role"), it.direction == QLatin1String("out") ? QStringLiteral("assistant") : QStringLiteral("user"));
            m.insert(QStringLiteral("type"), QStringLiteral("agent_message"));
            m.insert(QStringLiteral("from"), it.fromName);
            m.insert(QStringLiteral("to"), it.toName);
            m.insert(QStringLiteral("content"), it.text);
        } else {
            continue;
        }
        if (it.timestamp.isValid())
            m.insert(QStringLiteral("timestamp"), it.timestamp.toUTC().toString(Qt::ISODateWithMs));
        out.append(m);
    }
    return out;
}

int TranscriptModel::turnEnd(int row) const
{
    const int last = int(m_items.size()) - 1;
    for (int i = std::max(0, row) + 1; i <= last; ++i)
        if (m_items.at(i).kind == QLatin1String("user"))
            return i - 1;
    return last;
}

// Matches past this many rows are dropped: the find bar only walks the list, and a very long
// transcript shouldn't spend its time answering a query that one-character is.
static constexpr int kMaxSearchRows = 2000;

QVariantList TranscriptModel::search(const QString &query, bool caseSensitive) const
{
    QVariantList rows;
    if (query.isEmpty())
        return rows;
    const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    for (int row = 0; row < m_items.size() && rows.size() < kMaxSearchRows; ++row) {
        const TranscriptItem &it = m_items.at(row);
        bool hit = false;
        const auto any = [&hit, &query, cs](const QString &s) {
            if (!hit && !s.isEmpty() && s.contains(query, cs))
                hit = true;
        };
        any(it.text);
        any(it.toolName);
        any(it.toolSummary);
        any(it.toolOutput);
        if (hit)
            rows << row;
    }
    return rows;
}

int TranscriptModel::previousUserRow(int row) const
{
    for (int i = std::min(row, int(m_items.size())) - 1; i >= 0; --i)
        if (m_items.at(i).kind == QLatin1String("user"))
            return i;
    return -1;
}

QVariantList TranscriptModel::searchHits(const QString &query, int maxHits, int context) const
{
    QVariantList hits;
    if (query.isEmpty() || maxHits <= 0)
        return hits;
    int turn = 0;   // user prompts up to and including the row; 0 = before the first prompt
    for (int row = 0; row < m_items.size() && hits.size() < maxHits; ++row) {
        const TranscriptItem &it = m_items.at(row);
        if (it.kind == QLatin1String("user"))
            ++turn;
        for (const QString *field : {&it.text, &it.toolName, &it.toolSummary, &it.toolOutput}) {
            const int pos = field->isEmpty() ? -1 : field->indexOf(query, 0, Qt::CaseInsensitive);
            if (pos < 0)
                continue;
            // a window around the first match, on one line (same length, so the offsets hold)
            const int from = qMax(0, pos - context);
            const int to = qMin(int(field->size()), pos + int(query.size()) + context);
            QString snippet = field->mid(from, to - from);
            for (QChar &c : snippet)
                if (c == u'\n' || c == u'\r' || c == u'\t')
                    c = u' ';
            const QString lead = from > 0 ? QStringLiteral("…") : QString();
            if (to < field->size())
                snippet += QStringLiteral("…");
            hits << QVariantMap{{QStringLiteral("row"), row},
                                {QStringLiteral("turn"), turn},
                                {QStringLiteral("kind"), it.kind},
                                {QStringLiteral("snippet"), lead + snippet},
                                {QStringLiteral("matchStart"), int(lead.size()) + pos - from},
                                {QStringLiteral("matchLength"), int(query.size())}};
            break;   // a row counts once
        }
    }
    return hits;
}
