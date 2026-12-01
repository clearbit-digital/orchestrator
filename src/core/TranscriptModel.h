#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QJsonArray>
#include <QSet>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

// One row in an agent's conversation view.
//
// kind:
//   "user"        — a prompt typed by the human (text)
//   "assistant"   — assistant prose, markdown (text, streaming)
//   "thinking"    — model reasoning, markdown (text, streaming)
//   "tool"        — a tool call (toolName/toolKind/toolSummary/toolInput/toolOutput/toolStatus/toolDetail)
//   "permission"  — a pending/answered permission request (requestId, permissionState, toolName, toolSummary, toolDetail)
//   "bus"         — a side-dialogue message between agents (fromName, toName, direction "in"|"out", text, meta.msgKind)
//   "system"      — informational line (session started, model switched, …)
//   "error"       — error text
//   "result"      — end-of-turn summary (meta: durationMs, costUsd, inputTokens, outputTokens, turns)
struct TranscriptItem {
    QString id;
    QString kind;
    QString text;

    QString toolName;
    QString toolKind;     // bash | edit | write | read | search | web | task | todo | mcp | orchestrate | other
    QString toolSummary;  // one-line human summary, e.g. "ls -la src" or "src/main.cpp"
    QString toolInput;    // pretty-printed JSON of the input
    QString toolOutput;   // plain-text result (may be long)
    QString toolStatus;   // running | done | error | denied
    QVariantMap toolDetail; // structured input fields (command, file_path, old_string, new_string, content, pattern, url, …)

    QString requestId;
    QString permissionState; // pending | allowed | denied

    QString fromName;
    QString toName;
    QString direction; // in | out

    QDateTime timestamp;
    bool streaming = false;
    QVariantMap meta;
};

class TranscriptModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by Agent")
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        ItemIdRole = Qt::UserRole + 1,
        KindRole,
        TextRole,
        ToolNameRole,
        ToolKindRole,
        ToolSummaryRole,
        ToolInputRole,
        ToolOutputRole,
        ToolStatusRole,
        ToolDetailRole,
        RequestIdRole,
        PermissionStateRole,
        FromNameRole,
        ToNameRole,
        DirectionRole,
        TimestampRole,
        StreamingRole,
        MetaRole,
    };

    explicit TranscriptModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return int(m_items.size()); }

    // QML helpers
    Q_INVOKABLE QVariantMap get(int row) const;
    Q_INVOKABLE int indexOfId(const QString &id) const;
    // Files the agent edited or wrote, in order of last touch:
    // {path, edits, added, removed, written, itemId, before, after} — before/after are the file's
    // edits' old/new texts in the order they happened, capped, for diffing.
    Q_INVOKABLE QVariantList changedFiles() const;
    // The rows [fromRow, toRow] (toRow -1 = the last one) as markdown, to copy or save: prompts and
    // prose under "## You" / "## Assistant", tool calls as a compact line plus a fenced output
    // (long ones cut off), errors and side-dialogue as blockquotes. Text selection can't cross
    // transcript items, so this is how a whole conversation leaves the app.
    Q_INVOKABLE QString toMarkdown(int fromRow = 0, int toRow = -1) const;
    // The whole conversation as structured messages, for datasets (e.g. AI training): nothing cut off,
    // {role: user|assistant, type: text|thinking|tool_call|agent_message, content, …, timestamp}.
    // Tool calls carry {name, input (parsed JSON), output, status}; system lines, permission prompts,
    // errors and turn results are left out.
    QJsonArray toTrainingJson() const;
    // Last row of the turn `row` belongs to: everything up to the row before the next user message.
    Q_INVOKABLE int turnEnd(int row) const;
    // The closest user message above `row`, -1 if there is none.
    Q_INVOKABLE int previousUserRow(int row) const;
    // Rows whose text (or tool name/summary/output) contains `query`, ascending, capped: the find bar
    // jumps to these. A row counts once however many times the query is in it.
    Q_INVOKABLE QVariantList search(const QString &query, bool caseSensitive = false) const;
    // Like search() (case-insensitive) but with what "Search all chats" shows: per matching row (first `maxHits`)
    // {row, turn (user prompts so far), kind, snippet (one line around the first match), matchStart, matchLength}.
    QVariantList searchHits(const QString &query, int maxHits, int context = 60) const;

    // C++ API (integration layer)
    QString append(TranscriptItem item); // returns item id (generated when empty)
    QString insertFront(TranscriptItem item);
    // Insert many items at `row` in one go (a loaded history: one model update instead of one per item).
    void insertMany(int row, QList<TranscriptItem> items);
    TranscriptItem *find(const QString &id);
    const TranscriptItem *find(const QString &id) const;
    void update(const QString &id, const std::function<void(TranscriptItem &)> &fn);
    // Streaming text: the item's text grows at once, but views hear about it at most every ~50 ms (more
    // seldom for long texts, whose re-render costs more), and right away on any other change to the item.
    void appendText(const QString &id, const QString &delta);
    void clear();
    // Remove the item with this id and everything after it (rewind).
    void truncateFrom(const QString &id);
    const QList<TranscriptItem> &items() const { return m_items; }
    // Exact copy (ids included) for a live handover to another instance of the app.
    QByteArray serialize() const;
    void deserialize(const QByteArray &data);

signals:
    void countChanged();

private:
    void flushText();
    void reindex();

    QList<TranscriptItem> m_items;
    QHash<QString, int> m_index;
    quint64 m_seq = 0;
    QSet<QString> m_textDirty; // ids whose text changed since views were last told
    class QTimer *m_textTimer = nullptr;
};
