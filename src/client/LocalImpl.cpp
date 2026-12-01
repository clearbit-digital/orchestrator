// Invokables the UI answers itself, from its mirror of the server's state (no round trip). Listed
// under "local" / "localWrite" in remote.json; each mirrors the server implementation in src/core.
#include "RemoteClient.h"
#include "RemoteTypes.h"

#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>

// ---- App --------------------------------------------------------------------

Agent *AppController::agentById(const QString &id) const
{
    return id.isEmpty() ? nullptr : qobject_cast<Agent *>(Remote::object(QStringLiteral("Agent:") + id));
}

void AppController::copyToClipboard(const QString &text) const
{
    if (auto *cb = QGuiApplication::clipboard())
        cb->setText(text);
}

QString AppController::homePath() const
{
    return QDir::homePath();
}

QString AppController::shortenPath(const QString &path) const
{
    const QString home = QDir::homePath();
    if (path == home)
        return QStringLiteral("~");
    if (path.startsWith(home + QLatin1Char('/')))
        return QLatin1Char('~') + path.mid(home.size());
    return path;
}

bool AppController::directoryExists(const QString &path) const
{
    QString p = path;
    if (p.startsWith(QLatin1Char('~')))
        p = QDir::homePath() + p.mid(1);
    return QFileInfo(p).isDir();
}

void AppController::setCurrentAgent(Agent *value)
{
    // The conversation shows at once: have its rows here first (normally prefetched long ago).
    if (value && value->transcript())
        value->transcript()->ensureLoaded(true);
    static const int prop = propIndex("currentAgent");
    remoteWrite(prop, QVariant::fromValue<QObject *>(value));
}

// ---- App.agents ---------------------------------------------------------------

Agent *AgentListModel::at(int row) const
{
    return qobject_cast<Agent *>(cell(row, column("agent")).value<QObject *>());
}

int AgentListModel::indexOf(const QString &agentId) const
{
    return findRow("agentId", agentId);
}

QList<QObject *> AgentListModel::childrenOf(const QString &agentId) const
{
    QList<QObject *> out;
    const int agentCol = column("agent"), parentCol = column("parentId");
    for (int r = 0; r < rows().size(); ++r)
        if (cell(r, parentCol).toString() == agentId)
            if (QObject *a = cell(r, agentCol).value<QObject *>())
                out.append(a);
    return out;
}

// ---- transcripts, comms, spawn queue ----------------------------------------------

QVariantMap TranscriptModel::get(int row) const
{
    return rowMap(row);
}

int TranscriptModel::indexOfId(const QString &id) const
{
    return findRow("itemId", id);
}

QVariantMap CommsModel::get(int row) const
{
    return rowMap(row);
}

QVariantMap SpawnQueue::get(int row) const
{
    return rowMap(row);
}

int SpawnQueue::pendingFor(const QString &orchestratorId) const
{
    const int stateCol = column("state"), orchCol = column("orchestratorId");
    int n = 0;
    for (int r = 0; r < rows().size(); ++r)
        if (cell(r, stateCol).toString() == QLatin1String("pending") && (orchestratorId.isEmpty() || cell(r, orchCol).toString() == orchestratorId))
            ++n;
    return n;
}

// ---- goals --------------------------------------------------------------------------

QVariantMap Goals::goal(const QString &id) const
{
    for (const QVariant &g : goals())
        if (g.toMap().value(QStringLiteral("id")).toString() == id)
            return g.toMap();
    return {};
}

QString Goals::goalForAgent(const QString &agentId) const
{
    for (const QVariant &g : goals())
        if (g.toMap().value(QStringLiteral("agentId")).toString() == agentId)
            return g.toMap().value(QStringLiteral("id")).toString();
    return {};
}
