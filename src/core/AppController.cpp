#include "AppController.h"
#include <QDebug>
#include "AgentProcess.h"
#include "OrchestrationHub.h"
#include "ClaudeAgent.h"
#include "ClaudeProxy.h"
#include "CmdAgent.h"
#include "CursorAgent.h"
#include "CodexAgent.h"
#include "OpenCodeAgent.h"
#include "AgentUtil.h"
#include "Capabilities.h"
#include "DesktopNotifier.h"
#include "ModelCaps.h"
#include "EngineCatalog.h"

#include <QClipboard>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QPointer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QProcess>
#include <QRegularExpression>
#include <QQmlEngine>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

#include <utility>

static AppController *s_instance = nullptr;

namespace {
// The 5-hour limit's reset timer: re-armed at least hourly (sleep/suspend skews long timers).
int limitResetTimerMs(const QDateTime &at)
{
    return int(qBound(qint64(1000), QDateTime::currentDateTime().msecsTo(at), qint64(3600000)));
}
// Claude Code treats the window as reset a minute after resetsAt.
qint64 limitResetGraceMs()
{
    static const int ms = qEnvironmentVariableIntValue("ORCH_LIMIT_RESET_GRACE_MS"); // tests
    return ms > 0 ? ms : 60000;
}
} // namespace

AppController::AppController(QObject *parent)
    : QObject(parent)
    , m_agents(new AgentListModel(this))
    , m_comms(new CommsModel(this))
    , m_scanner(nullptr)
    , m_hub(nullptr)
    // In the default format, not QSettings(org, app) (always the native one): tests point it at a throwaway INI file.
    // On macOS the native format is CFPreferences, which QSettings::setPath() cannot move (TestEnv::isolateApp).
    , m_settings(QSettings::defaultFormat(), QSettings::UserScope, QStringLiteral("Orchestrator"), QStringLiteral("Orchestrator"))
{
    s_instance = this;
    m_scanner = new SessionScanner(this, this);
    m_hub = new OrchestrationHub(this);
    if (const Handover::Incoming *in = Handover::incoming(); in && in->live)
        m_hub->adoptIdentity(in->state.value(QStringLiteral("hub")).toObject()); // running sessions keep their socket
    m_hub->listen();
    m_claudeAccounts = new ClaudeAccounts(this); // before Boxes: their gateways send its credential
    connect(m_claudeAccounts, &ClaudeAccounts::switched, this, &AppController::claudeAccountSwitched);
    connect(m_claudeAccounts, &ClaudeAccounts::limitReset, this, [this](const QString &id) {
        if (id == m_claudeAccounts->active()) {
            claudeLimitReset(); // (a weekly limit too: the agents it stopped carry on)
            return;
        }
        // Agents kept on that account (not the one in use) waited for it.
        for (Agent *a : m_agents->agents())
            if (auto *c = qobject_cast<ClaudeAgent *>(a); c && c->claudeAccountPin() == id)
                c->continueAfterLimitReset(QStringLiteral("Claude account %1's limit has reset — carrying on").arg(m_claudeAccounts->nameOf(id)));
    });
    m_boxes = new Boxes(this); // before anything places an agent or looks at a project's files
    m_claudeProxy = new ClaudeProxy(this); // host Claude Code's -p requests: the entrypoint proxy (no basebox)
    if (const Handover::Incoming *in = Handover::incoming(); in && in->live)
        m_claudeProxy->adoptIdentity(in->state.value(QStringLiteral("proxy")).toObject());
    m_workspace = new Workspace(this);
    m_notifier = new DesktopNotifier(this);
    connect(this, &AppController::notify, m_notifier, &DesktopNotifier::show);
    connect(this, &AppController::focusAgentRequested, this, [this](const QString &id) {
        if (Agent *a = agentById(id))
            setCurrentAgent(a);
    });
    m_spawnQueue = new SpawnQueue(this);
    m_backlogs = new Backlogs(this);
    m_goals = new Goals(this);
    m_approvals = new Approvals(this);
    m_usageForecast = new UsageForecast(this);
    m_cmdUsage = new CmdUsage(this);
    m_cursorUsage = new CursorUsage(this);
    m_power = new PowerManager(this);
    m_remoteAccess = new RemoteAccess(this);
    m_codeIndex = new CodeIndex(this);
    m_spawnQueue->tierOf = [this](const QString &engine, const QString &model) { return modelTier(engine, model); };
    connect(this, &AppController::modelTiersChanged, m_spawnQueue, &SpawnQueue::refreshTiers);
    connect(m_spawnQueue, &SpawnQueue::pendingChanged, this, [this](const QString &orchId) {
        if (Agent *o = agentById(orchId))
            o->setPendingSpawns(m_spawnQueue->pendingFor(orchId));
    });
    connect(m_spawnQueue, &SpawnQueue::batchAdded, this, [this](const QString &orchId, int n) {
        Agent *o = agentById(orchId);
        emit notify(QStringLiteral("%1 proposes %2 worker%3").arg(o ? o->name() : QStringLiteral("Orchestrator")).arg(n).arg(n == 1 ? QString() : QStringLiteral("s")),
                    QStringLiteral("Review the jobs and models, then accept"), orchId, QStringLiteral("attention"));
    });
    connect(m_agents, &AgentListModel::countChanged, m_workspace, &Workspace::scheduleRefresh);
    connect(this, &AppController::countsChanged, m_workspace, &Workspace::scheduleRefresh);
    m_defaultCwd = m_settings.value(QStringLiteral("defaultCwd"), QDir::homePath()).toString();
    detectEngines();

    m_commsSaveTimer = new QTimer(this);
    m_commsSaveTimer->setSingleShot(true);
    m_commsSaveTimer->setInterval(1500);
    connect(m_commsSaveTimer, &QTimer::timeout, this, &AppController::saveComms);
    connect(m_comms, &CommsModel::messageAdded, this, [this] { if (m_persist && !m_restoring && !m_shuttingDown) m_commsSaveTimer->start(); });
    connect(m_comms, &QAbstractItemModel::dataChanged, this, [this] { if (m_persist && !m_restoring && !m_shuttingDown) m_commsSaveTimer->start(); });
    connect(m_agents, &AgentListModel::countChanged, this, [this] { if (!m_lastSession.isEmpty()) emit lastSessionChanged(); });
    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(800);
    connect(m_saveTimer, &QTimer::timeout, this, &AppController::saveState);
    if (QCoreApplication::arguments().contains(QStringLiteral("--demo")))
        m_persist = false;
    {
        QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (m_persist)
            QDir().mkpath(dataDir);
        m_ledger = new UsageLedger(m_persist ? QDir(dataDir).filePath(QStringLiteral("usage-ledger.jsonl")) : QString(), this);
    }
    // The 5-hour window resets: lower priority ends and the agents the limit stopped carry on.
    m_limitResetTimer = new QTimer(this);
    m_limitResetTimer->setSingleShot(true);
    connect(m_limitResetTimer, &QTimer::timeout, this, [this] {
        const QDateTime due = m_claudeLimitResetAt.addMSecs(limitResetGraceMs());
        if (QDateTime::currentDateTime() >= due)
            claudeLimitReset();
        else if (m_claudeLimitResetAt.isValid())
            m_limitResetTimer->start(limitResetTimerMs(due));
    });
    if (m_persist) {
        const QDateTime until = m_settings.value(QStringLiteral("claude/lowPriorityUntil")).toDateTime();
        if (until.isValid() && until > QDateTime::currentDateTime()) {
            m_claudeLowPriorityUntil = until;
            armClaudeLimitReset(until);
        }
    }
    // After main() had a chance to load demo data.
    QTimer::singleShot(0, this, &AppController::restoreState);
    // Command Code's model/effort table is read from its minified bundle. When an update changes the
    // bundle's shape, say so rather than quietly using the built-in (possibly stale) copy.
    if (!m_cmdPath.isEmpty()) {
        auto *check = new QFutureWatcher<QString>(this);
        connect(check, &QFutureWatcher<QString>::finished, this, [this, check] {
            if (check->result() == QLatin1String("snapshot"))
                emit notify(QStringLiteral("Command Code's model list may be out of date"),
                            QStringLiteral("Its model table couldn't be read from the installed Command Code (%1), so effort levels come "
                                           "from a built-in copy that may miss new models.")
                                .arg(m_cmdVersion.isEmpty() ? m_cmdPath : m_cmdVersion),
                            {}, QStringLiteral("warning"));
            check->deleteLater();
        });
        check->setFuture(QtConcurrent::run([] { return ModelCaps::cmdTableSource(); }));
    }
    // Snapshot what every agent was doing before they're stopped for the quit.
    connect(qApp, &QCoreApplication::aboutToQuit, this, &AppController::onAboutToQuit);
}

void AppController::saveNow()
{
    saveState();
    saveComms();
}

void AppController::onAboutToQuit()
{
    if (m_shuttingDown)
        return;
    saveState(); // includes who was working and undelivered messages
    if (m_persist)
        m_settings.setValue(QStringLiteral("session/closedAt"), QDateTime::currentDateTime());
    saveComms();
    m_saveTimer->stop();
    m_commsSaveTimer->stop();
    m_shuttingDown = true; // from here on, agents stopping is not news (no failures, paused goals, …)
}

QString AppController::restartContinueNote()
{
    return QStringLiteral("(The app was closed while you were working, so your last step may have been cut off. "
                          "Continue where you left off; if you were waiting on something, check its status first.)");
}

AppController::~AppController()
{
    if (m_saveTimer->isActive())
        saveState();
    if (m_commsSaveTimer->isActive())
        saveComms();
    m_persist = false;
    const QList<Agent *> agents = m_agents->agents();
    for (Agent *a : agents) {
        // No more UI/bookkeeping reactions: the event loop is already gone.
        disconnect(a, nullptr, this, nullptr);
        disconnect(a, nullptr, m_agents, nullptr);
        a->stop();
    }
    // stop() only asks (stdin closed / interrupted). Wait for all agents together, then terminate and
    // finally kill stragglers, so quitting with N agents takes ~2 s at most rather than N × 2 s.
    const auto waitAll = [&agents](int budgetMs) {
        QElapsedTimer t;
        t.start();
        for (Agent *a : agents)
            a->waitForExit(int(qMax<qint64>(0, budgetMs - t.elapsed())));
    };
    waitAll(1500);
    for (Agent *a : agents)
        a->terminateProcess(false);
    waitAll(700);
    for (Agent *a : agents)
        a->terminateProcess(true);
    waitAll(300);
    s_instance = nullptr;
}

AppController *AppController::instance()
{
    if (!s_instance)
        new AppController(qApp);
    return s_instance;
}

AppController *AppController::create(QQmlEngine *, QJSEngine *)
{
    AppController *a = instance();
    QQmlEngine::setObjectOwnership(a, QQmlEngine::CppOwnership);
    return a;
}

void AppController::setCurrentAgent(Agent *a)
{
    if (m_current == a)
        return;
    if (m_current)
        m_current->setViewed(false);
    m_current = a;
    if (m_current)
        m_current->setViewed(true);
    emit currentAgentChanged();
}

QString AppController::bridgePath() const
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("orch-bridge"));
}

QString AppController::hubSocket() const
{
    return m_hub ? m_hub->socketPath() : QString();
}

int AppController::busyCount() const
{
    int n = 0;
    for (Agent *a : m_agents->agents())
        if (a->status() == QLatin1String("busy") || a->status() == QLatin1String("starting"))
            ++n;
    return n;
}

int AppController::waitingCount() const
{
    int n = 0;
    for (Agent *a : m_agents->agents())
        if (a->status() == QLatin1String("waiting"))
            ++n;
    return n;
}

double AppController::totalCostUsd() const
{
    double c = 0;
    for (Agent *a : m_agents->agents())
        c += a->costUsd();
    return c;
}

void AppController::setDefaultCwd(const QString &cwd)
{
    if (cwd == m_defaultCwd)
        return;
    m_defaultCwd = cwd;
    m_settings.setValue(QStringLiteral("defaultCwd"), cwd);
    emit defaultCwdChanged();
}

void AppController::detectEngines()
{
    m_claudePath = QStandardPaths::findExecutable(QStringLiteral("claude"));
    if (m_claudePath.isEmpty()) {
        const QString nvm = QDir::homePath() + QStringLiteral("/.local/bin/claude");
        if (QFileInfo(nvm).isExecutable())
            m_claudePath = nvm;
    }
    m_cmdPath = QStandardPaths::findExecutable(QStringLiteral("cmd"));
    if (m_cmdPath.isEmpty())
        m_cmdPath = QStandardPaths::findExecutable(QStringLiteral("command-code"));
    m_ollamaInstalled = !QStandardPaths::findExecutable(QStringLiteral("ollama")).isEmpty();
    m_ollamaModels = EngineCatalog::ollamaModels();

    auto versionOf = [](const QString &exe, QString *out) {
        auto *p = new QProcess;
        QObject::connect(p, &QProcess::finished, p, [p, out] {
            const QString s = QString::fromUtf8(p->readAllStandardOutput()).trimmed();
            *out = s.section(QLatin1Char('\n'), 0, 0).section(QLatin1Char(' '), 0, 0);
            p->deleteLater();
            if (s_instance)
                emit s_instance->enginesChanged();
        });
        QObject::connect(p, &QProcess::errorOccurred, p, &QObject::deleteLater);
        p->start(exe, {QStringLiteral("--version")});
    };
    if (!m_claudePath.isEmpty())
        versionOf(m_claudePath, &m_claudeVersion);
    if (!m_cmdPath.isEmpty())
        versionOf(m_cmdPath, &m_cmdVersion);
    if (!m_cmdPath.isEmpty()) {
        // Every model Command Code can run: `cmd --list-models` prints "<id>   <description>" rows under group headings.
        auto *p = new QProcess;
        QObject::connect(p, &QProcess::finished, p, [this, p] {
            static const QRegularExpression row(QStringLiteral("^(\\S+)\\s{2,}\\S"));
            QStringList models;
            for (const QString &line : QString::fromUtf8(p->readAllStandardOutput()).split(QLatin1Char('\n'))) {
                const QRegularExpressionMatch m = row.match(line);
                if (m.hasMatch() && !models.contains(m.captured(1)))
                    models << m.captured(1);
            }
            p->deleteLater();
            if (!models.isEmpty()) {
                m_cmdModels = models;
                emit enginesChanged();
            }
        });
        QObject::connect(p, &QProcess::errorOccurred, p, &QObject::deleteLater);
        p->setProcessEnvironment(AgentUtil::agentEnvironment());
        p->start(m_cmdPath, {QStringLiteral("--list-models")});
    }
    // Cursor Agent installs itself as `agent` (and `cursor-agent`) in ~/.local/bin; in a basebox it is user software
    // under /opt/basebox/software, which is not on the box's PATH unless the app's definition lists it.
    for (const QString &name : {QStringLiteral("agent"), QStringLiteral("cursor-agent")}) {
        m_cursorPath = QStandardPaths::findExecutable(name);
        if (m_cursorPath.isEmpty()) {
            for (const QString &dir : {QDir::homePath() + QStringLiteral("/.local/bin/"),
                                       QStringLiteral("/opt/basebox/software/cursor-agent/.local/bin/")}) {
                if (QFileInfo(dir + name).isExecutable()) {
                    m_cursorPath = dir + name;
                    break;
                }
            }
        }
        if (!m_cursorPath.isEmpty())
            break;
    }
    if (!m_cursorPath.isEmpty()) {
        versionOf(m_cursorPath, &m_cursorVersion);
        // The models this account may use ("<id> - <label>" lines).
        auto *p = new QProcess;
        QObject::connect(p, &QProcess::finished, p, [this, p] {
            QStringList models;
            for (const QString &line : QString::fromUtf8(p->readAllStandardOutput()).split(QLatin1Char('\n'))) {
                const qsizetype sep = line.indexOf(QLatin1String(" - "));
                const QString id = line.left(sep).trimmed();
                if (sep > 0 && !id.contains(QLatin1Char(' ')))
                    models << id;
            }
            p->deleteLater();
            if (!models.isEmpty()) {
                m_cursorModels = models;
                emit enginesChanged();
            }
        });
        QObject::connect(p, &QProcess::errorOccurred, p, &QObject::deleteLater);
        p->setProcessEnvironment(AgentUtil::agentEnvironment());
        p->start(m_cursorPath, {QStringLiteral("models")});
    }
    m_codexPath = QStandardPaths::findExecutable(QStringLiteral("codex"));
    if (m_codexPath.isEmpty()) {
        const QString local = QDir::homePath() + QStringLiteral("/.local/bin/codex");
        if (QFileInfo(local).isExecutable())
            m_codexPath = local;
    }
    if (!m_codexPath.isEmpty()) {
        auto *ver = new QProcess;
        QObject::connect(ver, &QProcess::finished, ver, [this, ver] {
            const QString s = QString::fromUtf8(ver->readAllStandardOutput() + ver->readAllStandardError());
            ver->deleteLater();
            const auto m = QRegularExpression(QStringLiteral("(\\d+\\.\\d+\\.\\d+)")).match(s);
            m_codexVersion = m.hasMatch() ? m.captured(1) : s.section(QLatin1Char('\n'), 0, 0).section(QLatin1Char(' '), 0, 0);
            emit enginesChanged();
        });
        QObject::connect(ver, &QProcess::errorOccurred, ver, &QObject::deleteLater);
        ver->start(m_codexPath, {QStringLiteral("--version")});

        auto *p = new QProcess;
        QTimer::singleShot(8000, p, [p] {
            if (p->state() != QProcess::NotRunning)
                p->kill();
        });
        QObject::connect(p, &QProcess::finished, p, [this, p] {
            QStringList models;
            const QByteArray out = p->readAllStandardOutput();
            const QJsonDocument doc = QJsonDocument::fromJson(out);
            auto take = [&](const QJsonValue &v) {
                QString id;
                if (v.isObject()) {
                    const QJsonObject o = v.toObject();
                    id = o.value(QStringLiteral("model")).toString();
                    if (id.isEmpty())
                        id = o.value(QStringLiteral("id")).toString();
                    if (id.isEmpty())
                        id = o.value(QStringLiteral("slug")).toString();
                } else if (v.isString()) {
                    id = v.toString().trimmed();
                }
                if (!id.isEmpty() && !id.contains(QLatin1Char(' ')) && !models.contains(id))
                    models << id;
            };
            if (doc.isArray()) {
                for (const QJsonValue &v : doc.array())
                    take(v);
            } else if (doc.isObject()) {
                const QJsonArray arr = doc.object().value(QStringLiteral("models")).toArray();
                if (!arr.isEmpty()) {
                    for (const QJsonValue &v : arr)
                        take(v);
                } else {
                    const QJsonObject obj = doc.object();
                    for (auto it = obj.begin(); it != obj.end(); ++it)
                        take(it.value());
                }
            }
            if (models.isEmpty()) {
                static const QRegularExpression idRe(QStringLiteral("^(?:gpt|o\\d|codex)[\\w./:+-]*$"));
                for (const QString &line : QString::fromUtf8(out).split(QLatin1Char('\n'))) {
                    const QString id = line.trimmed().section(QLatin1Char(' '), 0, 0);
                    if (idRe.match(id).hasMatch() && !models.contains(id))
                        models << id;
                }
            }
            p->deleteLater();
            if (!models.isEmpty()) {
                m_codexModels = models;
                emit enginesChanged();
            }
        });
        QObject::connect(p, &QProcess::errorOccurred, p, &QObject::deleteLater);
        p->setProcessEnvironment(AgentUtil::agentEnvironment());
        p->start(m_codexPath, {QStringLiteral("debug"), QStringLiteral("models")});
    }
    m_opencodePath = QStandardPaths::findExecutable(QStringLiteral("opencode"));
    if (m_opencodePath.isEmpty()) {
        const QString local = QDir::homePath() + QStringLiteral("/.local/bin/opencode");
        if (QFileInfo(local).isExecutable())
            m_opencodePath = local;
    }
    if (!m_opencodePath.isEmpty()) {
        versionOf(m_opencodePath, &m_opencodeVersion);
        // `opencode models` prints one provider/model per line.
        auto *p = new QProcess;
        QTimer::singleShot(8000, p, [p] {
            if (p->state() != QProcess::NotRunning)
                p->kill();
        });
        QObject::connect(p, &QProcess::finished, p, [this, p] {
            QStringList models;
            for (const QString &line : QString::fromUtf8(p->readAllStandardOutput()).split(QLatin1Char('\n'))) {
                const QString id = line.trimmed();
                if (id.contains(QLatin1Char('/')) && !id.contains(QLatin1Char(' ')) && !models.contains(id))
                    models << id;
            }
            p->deleteLater();
            if (!models.isEmpty()) {
                m_opencodeModels = models;
                emit enginesChanged();
            }
        });
        QObject::connect(p, &QProcess::errorOccurred, p, &QObject::deleteLater);
        p->setProcessEnvironment(AgentUtil::agentEnvironment());
        p->start(m_opencodePath, {QStringLiteral("models")});
    }
    emit enginesChanged();
}

bool AppController::engineAvailable(const QString &engine) const
{
    // With basebox, agents run in boxes, where for now only Claude Code and Cursor Agent do (the box's own, not ours: Boxes).
    if (m_boxes && m_boxes->enabled())
        return engine == QLatin1String("claude") || engine == QLatin1String("cursor") || engine == QLatin1String("codex");
    if (engine == QLatin1String("cmd"))
        return cmdAvailable();
    if (engine == QLatin1String("cursor"))
        return cursorAvailable();
    if (engine == QLatin1String("codex"))
        return codexAvailable();
    if (engine == QLatin1String("opencode"))
        return opencodeAvailable();
    if (engine == QLatin1String("ollama"))
        return ollamaAvailable();
    return claudeAvailable();
}

QString AppController::nextAgentId(const QString &engine)
{
    Q_UNUSED(engine)
    return QStringLiteral("a%1").arg(++m_idSeq);
}

Agent *AppController::createAgent(const QVariantMap &opts)
{
    Agent::Options o;
    o.cwd = opts.value(QStringLiteral("cwd"), m_defaultCwd).toString();
    o.role = opts.value(QStringLiteral("role"), QStringLiteral("standalone")).toString();
    // Per-project defaults fill in whatever the caller left open (then the app-wide defaults).
    const QVariantMap pd = m_workspace->projectDefaults(o.cwd);
    o.engine = opts.value(QStringLiteral("engine"), pd.value(QStringLiteral("engine"), QStringLiteral("claude"))).toString();
    if (o.engine.isEmpty())
        o.engine = QStringLiteral("claude");
    const bool pdEngine = pd.value(QStringLiteral("engine")).toString() == o.engine;
    o.name = opts.value(QStringLiteral("name")).toString();
    o.model = opts.contains(QStringLiteral("model")) ? opts.value(QStringLiteral("model")).toString()
                                                     : (pdEngine ? pd.value(QStringLiteral("model")).toString() : QString());
    o.effort = opts.contains(QStringLiteral("effort")) ? opts.value(QStringLiteral("effort")).toString()
                                                       : (pdEngine ? pd.value(QStringLiteral("effort")).toString() : QString());
    o.permissionMode = opts.value(QStringLiteral("permissionMode")).toString();
    if (o.permissionMode.isEmpty() && pdEngine && o.role != QLatin1String("worker")
        && permissionModesFor(o.engine).contains(pd.value(QStringLiteral("permissionMode")).toString()))
        o.permissionMode = pd.value(QStringLiteral("permissionMode")).toString();
    o.parentId = opts.value(QStringLiteral("parentId")).toString();
    o.task = opts.value(QStringLiteral("prompt")).toString();
    o.workflowId = opts.value(QStringLiteral("workflowId")).toString();
    QString isolation = opts.value(QStringLiteral("isolation")).toString();
    o.expertId = opts.value(QStringLiteral("expertId")).toString();
    o.allowedTools = opts.value(QStringLiteral("allowedTools")).toStringList();
    o.capabilities = Capabilities::sanitize(opts.value(QStringLiteral("capabilities")).toMap());
    if (o.engine == QLatin1String("claude")) // not ollama: no Claude account
        o.claudeAccountPin = m_claudeAccounts->resolve(opts.value(QStringLiteral("claudeAccount")).toString()); // "" = automatic
    o.startAfter = opts.value(QStringLiteral("startAfter")).toString();
    // Queued after an agent that already has a queue: at the end of that line.
    for (bool moved = true; moved && !o.startAfter.isEmpty();) {
        moved = false;
        for (Agent *q : m_agents->agents())
            if (q->startAfter() == o.startAfter && q->status() == QLatin1String("queued")) {
                o.startAfter = q->id();
                moved = true;
                break;
            }
    }
    if (!o.expertId.isEmpty()) {
        // An expert supplies defaults for anything the caller left open.
        const QVariantMap e = m_workspace->expert(o.expertId);
        if (o.name.isEmpty())
            o.name = e.value(QStringLiteral("name")).toString();
        if (!opts.contains(QStringLiteral("isolation")) && e.value(QStringLiteral("isolation")).toString() == QLatin1String("worktree"))
            isolation = QStringLiteral("worktree");
    }
    o.workerPolicy = opts.value(QStringLiteral("workerPolicy")).toMap();
    o.confirmSpawns = opts.value(QStringLiteral("confirmSpawns"), m_settings.value(QStringLiteral("orchestrator/confirmSpawns"), true)).toBool();
    o.maxWorkers = opts.value(QStringLiteral("maxWorkers"), -1).toInt();
    placeAgent(o); // its basebox box, before a worktree moves its cwd
    if (o.permissionMode.isEmpty()) {
        // A box the user lets its agents work in without asking (Settings → Boxes): the box is what contains them.
        const QString bypass = QStringLiteral("bypassPermissions");
        o.permissionMode = !o.box.isEmpty() && m_boxes->bypassInBox(o.box) && permissionModesFor(o.engine).contains(bypass)
                               ? bypass
                               : defaultPermissionMode(o.engine, o.role);
    }
    if (isolation == QLatin1String("worktree")) {
        // The agent appears at once; it starts when git has created its worktree (off the GUI thread).
        const QVariantMap plan = m_workspace->planWorktree(o.cwd, o.name.isEmpty() ? o.role : o.name);
        if (!plan.value(QStringLiteral("ok")).toBool()) {
            emit notify(QStringLiteral("Couldn't create a worktree"), plan.value(QStringLiteral("error")).toString(), {}, QStringLiteral("error"));
            return nullptr;
        }
        o.cwd = plan.value(QStringLiteral("path")).toString();
        o.worktreePath = plan.value(QStringLiteral("worktree")).toString();
        o.worktreeBranch = plan.value(QStringLiteral("branch")).toString();
        Agent *a = spawn(o, /*start=*/false);
        if (!a)
            return nullptr;
        a->setStatus(QStringLiteral("starting"), QStringLiteral("Creating its git worktree…"));
        QPointer<Agent> guard(a);
        m_workspace->createWorktree(plan, [this, guard](const QVariantMap &wt) {
            if (!guard)
                return;
            if (!wt.value(QStringLiteral("ok")).toBool()) {
                guard->setError(QStringLiteral("Couldn't create a git worktree: %1").arg(wt.value(QStringLiteral("error")).toString()));
                emit notify(QStringLiteral("Couldn't create a worktree"), wt.value(QStringLiteral("error")).toString(), guard->id(), QStringLiteral("error"));
                return;
            }
            startOrQueue(guard);
        });
        if (o.startAfter.isEmpty())
            setCurrentAgent(a);
        return a;
    }
    Agent *a = spawn(o);
    if (a && o.startAfter.isEmpty())
        setCurrentAgent(a);
    return a;
}

void AppController::placeAgent(Agent::Options &o) const
{
    if (!m_boxes->enabled())
        return; // a boxed agent restored without basebox keeps its box: it won't start rather than run on the host
    // A worker stays in its parent's box, wherever it says it works.
    if (const Agent *parent = agentById(o.parentId); parent && !parent->box().isEmpty()) {
        o.box = parent->box();
        return;
    }
    if (o.box.isEmpty())
        o.box = m_boxes->boxFor(m_workspace->projectFor(o.cwd.isEmpty() ? m_defaultCwd : o.cwd));
    // Agents that work on the app, not a project (outside any project box): the app's own box.
    static const QStringList appRoles{QStringLiteral("helper"), QStringLiteral("workflow-builder"), QStringLiteral("expert-builder")};
    if (o.box.isEmpty() && appRoles.contains(o.role))
        o.box = m_boxes->appBox();
}

int AppController::placeAgentsInBox(const QString &projectPath)
{
    const QString box = m_boxes->boxFor(projectPath);
    if (box.isEmpty())
        return 0;
    int n = 0;
    for (Agent *a : m_agents->agents())
        if (a->box().isEmpty() && a->parentId().isEmpty() && m_boxes->boxFor(a->projectPath()) == box && a->placeInBox(box)) {
            ++n;
            // its workers go with it
            for (Agent *w : m_agents->agents())
                if (w->parentId() == a->id())
                    w->placeInBox(box);
        }
    if (n)
        scheduleSave();
    return n;
}

Agent *AppController::spawn(const Agent::Options &opts, bool start)
{
    Agent::Options o = opts;
    if (o.cwd.isEmpty())
        o.cwd = m_defaultCwd;
    // basebox: the box it runs in, fixed now (Boxes.h). Nothing it says or a box writes moves it later.
    placeAgent(o);
    const bool generatedName = o.name.isEmpty();
    if (generatedName) {
        const QString base = o.role == QLatin1String("orchestrator") ? QStringLiteral("orchestrator")
                                                                      : QFileInfo(o.cwd).fileName();
        const int n = ++m_nameCounters[base];
        o.name = n == 1 ? base : QStringLiteral("%1-%2").arg(base).arg(n);
    }
    // Only pass an effort the model supports (e.g. no xhigh/max on older models, none on Haiku 4.5).
    const QString requestedEffort = o.effort;
    o.effort = ModelCaps::clampEffort(o.engine, o.model, o.effort);
    Agent *a = makeAgent(nextAgentId(o.engine), o);
    a->setAutoNamed(generatedName);
    if (!requestedEffort.isEmpty() && requestedEffort != o.effort) {
        TranscriptItem note;
        note.kind = QStringLiteral("system");
        note.text = o.effort.isEmpty()
                        ? QStringLiteral("Effort \"%1\" ignored: %2 doesn't take an effort setting").arg(requestedEffort, o.model.isEmpty() ? QStringLiteral("the default model") : o.model)
                        : QStringLiteral("Effort \"%1\" isn't supported by %2 — using \"%3\"").arg(requestedEffort, o.model.isEmpty() ? QStringLiteral("the default model") : o.model, o.effort);
        a->transcript()->append(note);
    }
    wireAgent(a);
    rememberDirectory(o.cwd);
    if (start)
        startOrQueue(a);
    return a;
}

void AppController::startOrQueue(Agent *a)
{
    Agent *after = agentById(a->startAfter());
    if (a->startAfter().isEmpty())
        a->start();
    else if (after && (after->isBusy() || after->status() == QLatin1String("queued")))
        armQueue(a, after->id());
    else
        a->startQueued(); // nothing to wait for
}

void AppController::armQueue(Agent *a, const QString &afterId)
{
    Agent *after = agentById(afterId);
    auto describe = [](Agent *after) { return QStringLiteral("Starts when %1 finishes").arg(after->name()); };
    if (!after) {
        a->enterQueue(afterId, QStringLiteral("Queued — start it when you're ready"));
        return;
    }
    a->enterQueue(afterId, describe(after));
    connect(after, &Agent::nameChanged, a, [a, after, describe] {
        if (a->status() == QLatin1String("queued") && a->startAfter() == after->id())
            a->enterQueue(after->id(), describe(after));
    });
    connect(after, &Agent::turnFinished, a, [a, after = QPointer<Agent>(after)] {
        // Next tick: a message waiting for the end of this turn (a goal's next step, …) keeps it working,
        // and then this waits for the turn after that.
        QTimer::singleShot(0, a, [a, after] {
            if (after && a->status() == QLatin1String("queued") && a->startAfter() == after->id() && !after->isBusy())
                a->startQueued();
        });
    });
}

Agent *AppController::makeAgent(const QString &id, const Agent::Options &o)
{
    if (o.engine == QLatin1String("cmd"))
        return new CmdAgent(id, o, this);
    if (o.engine == QLatin1String("cursor"))
        return new CursorAgent(id, o, this);
    if (o.engine == QLatin1String("codex"))
        return new CodexAgent(id, o, this);
    if (o.engine == QLatin1String("opencode"))
        return new OpenCodeAgent(id, o, this);
    return new ClaudeAgent(id, o, this);
}

void AppController::wireAgent(Agent *a)
{
    for (auto sig : {&Agent::nameChanged, &Agent::sessionIdChanged, &Agent::modelChanged, &Agent::permissionModeChanged, &Agent::roleChanged,
                     &Agent::titleChanged, &Agent::workerPolicyChanged, &Agent::confirmSpawnsChanged, &Agent::maxWorkersChanged,
                     &Agent::statusChanged, &Agent::boxChanged, &Agent::modelFallbackChanged}) // status too: who was working survives a crash
        connect(a, sig, this, &AppController::scheduleSave);
    a->setHub(m_hub);
    // The conversation's prompt and tools follow it to a new session id, and are dropped when it is cleared.
    connect(a, &Agent::sessionIdChanged, this, [this, a] {
        if (m_hub)
            m_hub->agentSessionIdChanged(a);
    });
    // Its workers follow its permission mode.
    connect(a, &Agent::permissionModeChanged, this, [this, a, previous = a->permissionMode()]() mutable {
        const QString was = std::exchange(previous, a->permissionMode());
        if (m_hub)
            m_hub->parentPermissionModeChanged(a, was);
    });
    QQmlEngine::setObjectOwnership(a, QQmlEngine::CppOwnership);
    connect(a, &Agent::statusChanged, this, &AppController::countsChanged);
    connect(a, &Agent::statusChanged, this, [this, a] {
        if (m_lastSession.isEmpty())
            return;
        // Resumed by hand (its Resume button, a message, a goal, …): it gets what "Resume all" would have given it.
        for (qsizetype i = 0; a->isAlive() && i < m_lastSession.size(); ++i) {
            const QVariantMap e = m_lastSession.at(i).toMap();
            if (e.value(QStringLiteral("id")).toString() != a->id())
                continue;
            m_lastSession.removeAt(i);
            // After the call that resumed it: if that already gave it work (your message, a goal's next step), no nudge.
            QTimer::singleShot(0, a, [this, a, e] {
                if (!a->isAlive()) {
                    m_lastSession << e; // failed to start: try again on the next resume
                    emit lastSessionChanged();
                    return;
                }
                carryOverLastSession(a, e, a->status() != QLatin1String("busy"));
            });
            break;
        }
        emit lastSessionChanged(); // the "last session" banner shrinks
    });
    connect(a, &Agent::usageChanged, this, &AppController::countsChanged);
    connect(a, &Agent::turnFinished, this, [this, a](const QString &) { requestTitle(a); });
    if (!a->task().isEmpty())
        QTimer::singleShot(0, a, [this, a] { requestTitle(a); });
    connect(a, &Agent::turnFinished, this, [this, a](const QString &finalText) {
        if (m_hub)
            m_hub->agentTurnFinished(a, finalText);
        if (m_current != a && a->role() != QLatin1String("worker"))
            emit notify(QStringLiteral("%1 finished").arg(a->name()), finalText.left(200), a->id(), QStringLiteral("success"));
    });
    connect(a, &Agent::permissionRequested, this, [this, a](const QString &requestId) {
        if (requestId.startsWith(QLatin1String("app-")))
            return; // approval cards notify with their own title
        emit notify(QStringLiteral("%1 needs permission").arg(a->name()), a->statusText(), a->id(), QStringLiteral("attention"));
    });
    connect(a, &Agent::statusChanged, this, [this, a] {
        if (a->status() == QLatin1String("error"))
            emit notify(QStringLiteral("%1 hit an error").arg(a->name()), a->lastError().left(200), a->id(), QStringLiteral("error"));
        m_codeIndex->agentStatusChanged(a); // after a turn: files it changed a lot get new summaries
    });
    m_codeIndex->agentStatusChanged(a);
    m_agents->add(a);
    emit countsChanged();
    scheduleSave();
}

void AppController::scheduleSave()
{
    if (m_persist && !m_restoring && !m_shuttingDown)
        m_saveTimer->start();
}

QVariantMap AppController::rosterEntry(const Agent *a) const
{
    const auto &o = a->options();
    return {{QStringLiteral("id"), a->id()},
            {QStringLiteral("engine"), o.engine},
            {QStringLiteral("role"), a->role()},
            {QStringLiteral("name"), a->name()},
            {QStringLiteral("cwd"), a->cwd()},
            {QStringLiteral("model"), a->model()},
            {QStringLiteral("effort"), a->effort()},
            {QStringLiteral("permissionMode"), a->permissionMode()},
            {QStringLiteral("parentId"), a->parentId()},
            {QStringLiteral("sessionId"), a->sessionId()},
            {QStringLiteral("task"), a->task()},
            {QStringLiteral("workflowId"), a->workflowId()},
            {QStringLiteral("workerPolicy"), a->workerPolicy()},
            {QStringLiteral("confirmSpawns"), a->confirmSpawns()},
            {QStringLiteral("maxWorkers"), a->maxWorkers()},
            {QStringLiteral("expertId"), a->expertId()},
            {QStringLiteral("backlogId"), a->backlogId()},
            {QStringLiteral("allowedTools"), o.allowedTools},
            {QStringLiteral("capabilities"), o.capabilities},
            {QStringLiteral("worktreePath"), a->worktreePath()},
            {QStringLiteral("worktreeBranch"), a->worktreeBranch()},
            {QStringLiteral("title"), a->title()},
            {QStringLiteral("autoNamed"), a->autoNamed()},
            {QStringLiteral("startAfter"), a->startAfter()},
            {QStringLiteral("box"), a->box()},
            {QStringLiteral("clientId"), o.clientId},
            {QStringLiteral("clientName"), o.clientName},
            {QStringLiteral("clientTools"), o.clientTools},
            {QStringLiteral("clientPrompt"), o.clientPrompt},
            {QStringLiteral("watcherId"), o.watcherId},
            {QStringLiteral("claudeAccount"), a->claudeAccountInUse()},
            {QStringLiteral("claudeAccountPin"), a->claudeAccountPin()},
            {QStringLiteral("modelAnsweredAt"), a->modelAnsweredAt()},
            {QStringLiteral("modelFallback"), a->modelFallbackFrom().isEmpty() ? QVariantMap()
                                              : QVariantMap{{QStringLiteral("from"), a->modelFallbackFrom()},
                                                            {QStringLiteral("to"), a->modelFallbackTo()},
                                                            {QStringLiteral("reason"), a->modelFallbackReason()}}}};
}

void AppController::restoreModelFallback(Agent *a, const QVariantMap &entry)
{
    const QVariantMap f = entry.value(QStringLiteral("modelFallback")).toMap();
    a->setModelFallback(f.value(QStringLiteral("from")).toString(), f.value(QStringLiteral("to")).toString(),
                        f.value(QStringLiteral("reason")).toString());
}

Agent::Options AppController::optionsFromEntry(const QVariantMap &m)
{
    Agent::Options o;
    o.engine = m.value(QStringLiteral("engine")).toString();
    o.role = m.value(QStringLiteral("role")).toString();
    o.name = m.value(QStringLiteral("name")).toString();
    o.cwd = m.value(QStringLiteral("cwd")).toString();
    o.model = m.value(QStringLiteral("model")).toString();
    o.effort = m.value(QStringLiteral("effort")).toString();
    o.permissionMode = m.value(QStringLiteral("permissionMode")).toString();
    o.parentId = m.value(QStringLiteral("parentId")).toString();
    o.task = m.value(QStringLiteral("task")).toString();
    o.resumeSessionId = m.value(QStringLiteral("sessionId")).toString();
    o.claudeAccount = m.value(QStringLiteral("claudeAccount")).toString();
    o.claudeAccountPin = m.value(QStringLiteral("claudeAccountPin")).toString();
    o.workflowId = m.value(QStringLiteral("workflowId")).toString();
    o.workerPolicy = m.value(QStringLiteral("workerPolicy")).toMap();
    o.confirmSpawns = m.value(QStringLiteral("confirmSpawns"), true).toBool();
    o.maxWorkers = m.value(QStringLiteral("maxWorkers"), -1).toInt();
    o.expertId = m.value(QStringLiteral("expertId")).toString();
    o.backlogId = m.value(QStringLiteral("backlogId")).toString();
    o.allowedTools = m.value(QStringLiteral("allowedTools")).toStringList();
    o.capabilities = Capabilities::sanitize(m.value(QStringLiteral("capabilities")).toMap());
    o.worktreePath =m.value(QStringLiteral("worktreePath")).toString();
    o.worktreeBranch = m.value(QStringLiteral("worktreeBranch")).toString();
    o.startAfter = m.value(QStringLiteral("startAfter")).toString();
    o.box = m.value(QStringLiteral("box")).toString();
    o.clientId = m.value(QStringLiteral("clientId")).toString();
    o.clientName = m.value(QStringLiteral("clientName")).toString();
    o.clientTools = m.value(QStringLiteral("clientTools")).toList();
    o.clientPrompt = m.value(QStringLiteral("clientPrompt")).toString();
    o.watcherId = m.value(QStringLiteral("watcherId")).toString();
    return o;
}

void AppController::saveState()
{
    if (!m_persist)
        return;
    // Agents not resumed since the last restart keep what they were doing then ("Resume all" after another restart).
    QHash<QString, QVariantMap> notResumed;
    for (const QVariant &v : std::as_const(m_lastSession))
        notResumed.insert(v.toMap().value(QStringLiteral("id")).toString(), v.toMap());
    QVariantList list;
    for (Agent *a : m_agents->agents()) {
        // queued agents have no session yet, nor do a client's sessions before their first message
        if (a->sessionId().isEmpty() && a->startAfter().isEmpty() && a->options().clientId.isEmpty())
            continue;
        const QVariantMap last = notResumed.value(a->id());
        QVariantMap entry = rosterEntry(a);
        // runtime state, for "Resume all" after a restart
        entry[QStringLiteral("working")] = last.isEmpty() ? a->isBusy() || a->status() == QLatin1String("waiting")
                                                          : last.value(QStringLiteral("working")).toBool();
        entry[QStringLiteral("pendingUser")] = last.value(QStringLiteral("pendingUser")).toStringList() + a->pendingUserMessages();
        entry[QStringLiteral("pendingDeliveries")] = last.value(QStringLiteral("pendingDeliveries")).toStringList() + a->pendingDeliveries();
        list << entry;
    }
    m_settings.setValue(QStringLiteral("session/agents"), list);
    m_settings.setValue(QStringLiteral("session/idSeq"), m_idSeq);
}

void AppController::saveComms()
{
    if (!m_persist)
        return;
    AgentUtil::writeFileAtomic(QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("comms.json")),
                               QJsonDocument(QJsonArray::fromVariantList(m_comms->toVariantList())).toJson(QJsonDocument::Compact));
}

void AppController::restoreComms()
{
    // The side-dialogue feed comes back with the roster (agent ids are stable across restarts).
    m_comms->restore(AgentUtil::readJsonFile(QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("comms.json")))
                         .array()
                         .toVariantList());
}

void AppController::restoreState()
{
    const Handover::Incoming *in = m_persist ? Handover::incoming() : nullptr;
    if (in && in->live && m_agents->agents().isEmpty()) {
        adoptHandover(*in);
        AgentProcess::reapOrphans(); // after adopting: what was handed over is ours now
        pruneComposerState();
        closeOrphanedQuestions();
        return;
    }
    // Before anything is resumed: agents a killed / crashed server left running on their own.
    if (m_persist) {
        AgentProcess::reapOrphans();
        // And whatever still runs one of the roster's sessions that the registry didn't know of: resuming it would run
        // it twice, in the same folder.
        QStringList sessions;
        for (const QVariant &v : m_settings.value(QStringLiteral("session/agents")).toList())
            sessions << v.toMap().value(QStringLiteral("sessionId")).toString();
        AgentProcess::endStrays(sessions);
    }
    if (!m_persist || !m_agents->agents().isEmpty() || !m_settings.value(QStringLiteral("restoreAgents"), true).toBool())
        return;
    m_restoring = true;
    restoreComms();
    m_idSeq = qMax(m_idSeq, m_settings.value(QStringLiteral("session/idSeq")).toInt());
    m_lastClosedAt = m_settings.value(QStringLiteral("session/closedAt")).toDateTime();
    m_lastSession.clear();
    const QVariantList list = m_settings.value(QStringLiteral("session/agents")).toList();
    QList<Agent *> queued;
    for (const QVariant &v : list) {
        const QVariantMap m = v.toMap();
        const Agent::Options o = optionsFromEntry(m);
        const QString id = m.value(QStringLiteral("id")).toString();
        if ((o.resumeSessionId.isEmpty() && o.startAfter.isEmpty() && o.clientId.isEmpty()) || id.isEmpty() || agentById(id)) {
            qWarning("restore: skipped roster entry %s (%s): %s", qPrintable(id), qPrintable(o.name),
                     id.isEmpty() ? "no id" : agentById(id) ? "already there" : "no session");
            continue;
        }
        m_idSeq = qMax(m_idSeq, id.mid(1).toInt());
        Agent *a = makeAgent(id, o);
        a->setTitle(m.value(QStringLiteral("title")).toString());
        restoreModelFallback(a, m);
        if (const QDateTime at = m.value(QStringLiteral("modelAnsweredAt")).toDateTime(); at.isValid())
            a->noteModelAnswered(at);
        // Rosters saved before auto-naming: a name that is still the cwd's folder name (or orchestrator-N) counts as generated.
        static const QRegularExpression genericSuffix(QStringLiteral("-\\d+$"));
        QString base = o.name;
        base.remove(genericSuffix);
        a->setAutoNamed(m.contains(QStringLiteral("autoNamed")) ? m.value(QStringLiteral("autoNamed")).toBool()
                                                                : (base == QFileInfo(o.cwd).fileName() || base == QLatin1String("orchestrator")));
        a->applyTitleAsName();
        wireAgent(a);
        if (!o.startAfter.isEmpty()) {
            queued << a; // still waits for its turn (armed below, when everyone is back)
            continue;
        }
        a->restore();
        // Kept even when its folder is missing now (a removed worktree, a box folder not there yet): its conversation can
        // still be read, by you and by its orchestrator. It isn't resumed until the folder is back.
        if (!QFileInfo(o.cwd).isDir())
            a->setStatus(QStringLiteral("stopped"), QStringLiteral("Restored — its folder %1 is missing").arg(shortenPath(o.cwd)));
        m_lastSession << QVariantMap{{QStringLiteral("id"), id},
                                     {QStringLiteral("working"), m.value(QStringLiteral("working")).toBool()},
                                     {QStringLiteral("pendingUser"), m.value(QStringLiteral("pendingUser")).toStringList()},
                                     {QStringLiteral("pendingDeliveries"), m.value(QStringLiteral("pendingDeliveries")).toStringList()}};
    }
    for (Agent *a : std::as_const(queued))
        armQueue(a, a->startAfter());
    m_restoring = false;
    pruneComposerState(); // composer drafts/history of agents this roster doesn't hold
    closeOrphanedQuestions();
    emit lastSessionChanged();
    // The instance this one replaced quit instead of handing over (different build): carry on with everything.
    if (!m_lastSession.isEmpty() && ((in && in->resumeAll) || m_settings.value(QStringLiteral("session/autoResume"), false).toBool()))
        QTimer::singleShot(300, this, &AppController::resumeAll);
}

void AppController::adoptHandover(const Handover::Incoming &in)
{
    m_restoring = true;
    m_ledger->reload(); // the old instance appends per entry: its file is the truth, adopting it twice adds nothing
    restoreComms(); // saved by the old instance just before it handed over
    const QJsonObject st = in.state;
    m_idSeq = qMax(m_idSeq, st.value(QStringLiteral("idSeq")).toInt());
    m_lastClosedAt = m_settings.value(QStringLiteral("session/closedAt")).toDateTime();
    for (const auto &v : st.value(QStringLiteral("agents")).toArray()) {
        const QJsonObject s = v.toObject();
        const QVariantMap m = s.value(QStringLiteral("entry")).toObject().toVariantMap();
        const QString id = m.value(QStringLiteral("id")).toString();
        if (id.isEmpty() || agentById(id))
            continue;
        m_idSeq = qMax(m_idSeq, id.mid(1).toInt());
        Agent *a = makeAgent(id, optionsFromEntry(m));
        a->setAutoNamed(m.value(QStringLiteral("autoNamed")).toBool());
        restoreModelFallback(a, m);
        a->adoptState(s, in.fds);
        wireAgent(a);
    }
    for (Agent *a : m_agents->agents())
        if (a->status() == QLatin1String("queued"))
            armQueue(a, a->startAfter());
    m_lastSession.clear();
    for (const QVariant &v : st.value(QStringLiteral("lastSession")).toArray().toVariantList())
        if (agentById(v.toMap().value(QStringLiteral("id")).toString()))
            m_lastSession << v;
    m_hub->adoptConnections(st.value(QStringLiteral("hub")).toObject(), in.fds);
    m_claudeProxy->adoptIdentity(st.value(QStringLiteral("proxy")).toObject());
    // The boxes of the agents that kept running: their hub and gateway sockets are ours now (their relays connect anew
    // for every request; the old instance's ones are gone).
    QStringList boxes;
    for (Agent *a : m_agents->agents())
        if (!a->box().isEmpty() && a->isAlive() && !boxes.contains(a->box()))
            boxes << a->box();
    for (const QString &box : std::as_const(boxes)) {
        QString err;
        if (!m_boxes->prepare(box, &err))
            qWarning("box %s after the handover: %s", qPrintable(box), qPrintable(err));
    }
    m_backlogs->reattachRunning();
    m_goals->continueAfterHandover();
    m_spawnQueue->restore(st.value(QStringLiteral("spawnBatches")).toArray(),
                          [this](const QString &orchestratorId) { return m_hub->reportingResolver(orchestratorId); });
    if (Agent *current = agentById(st.value(QStringLiteral("current")).toString()))
        setCurrentAgent(current);
    m_restoring = false;
    emit lastSessionChanged();
    scheduleSave();
    int running = 0;
    for (Agent *a : m_agents->agents())
        running += a->isAlive();
    if (running > 0)
        emit notify(QStringLiteral("Took over from the previous instance"),
                    QStringLiteral("%1 agent%2 carried on without a restart").arg(running).arg(running == 1 ? QString() : QStringLiteral("s")),
                    {}, QStringLiteral("success"));
}

QJsonObject AppController::buildHandover(QList<int> *fds)
{
    m_hub->prepareHandover();
    const QList<Agent *> agents = m_agents->agents();
    for (Agent *a : agents)
        a->handleReadOutput(); // first for all: handling it may still reach other agents
    QJsonArray states;
    for (Agent *a : agents) {
        QJsonObject s = a->handoverState(fds);
        s.insert(QStringLiteral("entry"), QJsonObject::fromVariantMap(rosterEntry(a)));
        states << s;
    }
    const QJsonObject hub = m_hub->handoverState(fds);
    // Everything else the new instance reads from disk, as on any start.
    saveState();
    saveComms();
    m_settings.sync();
    return {{QStringLiteral("agents"), states},
            {QStringLiteral("hub"), hub},
            {QStringLiteral("proxy"), m_claudeProxy->handoverState()},
            {QStringLiteral("spawnBatches"), m_spawnQueue->toJson()},
            {QStringLiteral("lastSession"), QJsonArray::fromVariantList(m_lastSession)},
            {QStringLiteral("idSeq"), m_idSeq},
            {QStringLiteral("current"), m_current ? m_current->id() : QString()}};
}

bool AppController::resumableOnRestart(const Agent *a, const QVariantMap &entry) const
{
    if (!QFileInfo(a->cwd()).isDir())
        return false; // restored without its folder (restoreState)
    // Had a turn in flight, or something to deliver: always worth picking up.
    if (entry.value(QStringLiteral("working")).toBool()
        || !entry.value(QStringLiteral("pendingUser")).toStringList().isEmpty()
        || !entry.value(QStringLiteral("pendingDeliveries")).toStringList().isEmpty())
        return true;
    // A backlog agent with nothing in flight is out of the sidebar: its backlog starts it again
    // when there is work, so don't offer to resume it.
    for (const Agent *p = a; p; p = agentById(p->parentId()))
        if (!p->backlogId().isEmpty())
            return false;
    return true;
}

QVariantMap AppController::lastSession() const
{
    QStringList names;
    int count = 0, working = 0;
    for (const QVariant &v : m_lastSession) {
        const QVariantMap e = v.toMap();
        Agent *a = agentById(e.value(QStringLiteral("id")).toString());
        if (!a || a->isAlive() || !resumableOnRestart(a, e))
            continue; // removed, already resumed by hand, or a finished backlog agent
        ++count;
        working += e.value(QStringLiteral("working")).toBool();
        names << a->name();
    }
    if (count == 0)
        return {};
    return {{QStringLiteral("count"), count},
            {QStringLiteral("working"), working},
            {QStringLiteral("goals"), m_goals->interruptedCount()},
            {QStringLiteral("backlogItems"), m_backlogs->interruptedCount()},
            {QStringLiteral("names"), names},
            {QStringLiteral("closedAt"), m_lastClosedAt},
            {QStringLiteral("dismissed"), m_lastSessionDismissed}};
}

void AppController::dismissLastSession()
{
    m_lastSessionDismissed = true;
    emit lastSessionChanged();
}

void AppController::resumeAll()
{
    // Taken up front, so the agents coming alive below aren't also handled as resumed by hand.
    const QVariantList last = std::exchange(m_lastSession, {});
    m_lastSessionDismissed = false;

    // Goals and backlog items continue through their own logic (next todo / same item).
    QSet<QString> handled;
    for (const QString &id : m_goals->resumeInterrupted())
        handled.insert(id);
    for (const QString &id : m_backlogs->resumeInterrupted())
        handled.insert(id);

    // Workers before orchestrators, so a resumed orchestrator finds its team running.
    QList<QVariantMap> entries;
    for (const QVariant &v : last)
        entries << v.toMap();
    std::stable_sort(entries.begin(), entries.end(), [this](const QVariantMap &x, const QVariantMap &y) {
        auto rank = [this](const QVariantMap &e) {
            Agent *a = agentById(e.value(QStringLiteral("id")).toString());
            return a && a->role() == QLatin1String("orchestrator") ? 1 : 0;
        };
        return rank(x) < rank(y);
    });
    for (const QVariantMap &e : std::as_const(entries)) {
        Agent *a = agentById(e.value(QStringLiteral("id")).toString());
        if (!a || !resumableOnRestart(a, e))
            continue;
        const bool viaGoalOrBacklog = handled.contains(a->id());
        const bool wasStopped = !a->isAlive();
        if (!viaGoalOrBacklog && wasStopped)
            a->resume(); // claude --resume <session> / cmd --resume <session>: the saved conversation, nothing re-sent
        carryOverLastSession(a, e, !viaGoalOrBacklog && wasStopped);
    }
    emit lastSessionChanged();
}

void AppController::carryOverLastSession(Agent *a, const QVariantMap &e, bool mayNudge)
{
    // Undelivered side-channel messages first (e.g. a worker's report), then your own unread messages.
    const QStringList delivered = e.value(QStringLiteral("pendingDeliveries")).toStringList();
    for (const QString &t : delivered)
        a->pushMessage(t);
    const QStringList mine = e.value(QStringLiteral("pendingUser")).toStringList();
    for (const QString &t : mine)
        a->send(t);
    // Was mid-task: one short nudge (skipped if it already has something to work on).
    if (mayNudge && e.value(QStringLiteral("working")).toBool() && mine.isEmpty() && delivered.isEmpty())
        a->send(restartContinueNote());
}

Agent *AppController::agentById(const QString &id) const
{
    for (Agent *a : m_agents->agents())
        if (a->id() == id)
            return a;
    return nullptr;
}

void AppController::removeAgent(const QString &id, bool withChildren)
{
    Agent *a = agentById(id);
    if (!a)
        return;
    if (withChildren)
        for (Agent *c : m_agents->agents())
            if (c->parentId() == id)
                removeAgent(c->id(), true);
    a->stop();
    // Agents queued behind it move up to what it waited for; behind a started one, they wait for you.
    for (Agent *q : m_agents->agents())
        if (q != a && q->startAfter() == id && q->status() == QLatin1String("queued")) {
            if (a->startAfter().isEmpty())
                q->enterQueue(id, QStringLiteral("%1 was removed — start it when you're ready").arg(a->name()));
            else
                armQueue(q, a->startAfter());
        }
    if (m_hub)
        m_hub->agentRemoved(a);
    m_codeIndex->agentRemoved(a->id());
    // Its open questions can never be answered now: take them out of "waiting on you".
    m_comms->closeQuestionsInvolving(a->id());
    m_approvals->cancelForAgent(a->id(), QStringLiteral("The agent was removed"));
    m_spawnQueue->dropOrchestrator(a->id());
    if (m_current == a)
        setCurrentAgent(nullptr);
    m_agents->remove(a);
    a->releaseProcess();
    a->deleteLater();
    const QString gone = id;
    // drafts/<id>, draftFiles/<id> and history/<id>: nothing left to compose for or recall.
    removeSetting(QStringLiteral("drafts/") + gone);
    removeSetting(QStringLiteral("draftFiles/") + gone);
    removeSetting(QStringLiteral("history/") + gone);
    emit countsChanged();
    scheduleSave();
}

void AppController::pruneComposerState()
{
    // Whatever the roster no longer holds (removed in an earlier run, never restored) has no composer.
    const QStringList keys = m_settings.allKeys();
    for (const QString &key : keys) {
        if (!key.startsWith(QStringLiteral("drafts/")) && !key.startsWith(QStringLiteral("draftFiles/"))
            && !key.startsWith(QStringLiteral("history/")))
            continue;
        if (!agentById(key.mid(key.indexOf(QLatin1Char('/')) + 1)))
            m_settings.remove(key);
    }
}

void AppController::closeOrphanedQuestions()
{
    // Questions saved from agents removed in an earlier run (before removal closed them) would
    // otherwise stay "waiting on you" forever — and hold off a power-off.
    QStringList gone;
    for (int i = 0; i < m_comms->count(); ++i) {
        const QVariantMap m = m_comms->get(i);
        if (m.value(QStringLiteral("kind")).toString() != QLatin1String("question")
            || m.value(QStringLiteral("state")).toString() != QLatin1String("pending"))
            continue;
        for (const char *role : {"fromId", "toId"}) {
            const QString id = m.value(QString::fromLatin1(role)).toString();
            if (!id.isEmpty() && id != QLatin1String("user") && !agentById(id) && !gone.contains(id))
                gone << id;
        }
    }
    for (const QString &id : std::as_const(gone))
        m_comms->closeQuestionsInvolving(id);
}

void AppController::sendDirect(const QString &toAgentId, const QString &text)
{
    if (m_hub)
        m_hub->post(QStringLiteral("user"), toAgentId, text);
}

void AppController::answerQuestion(const QString &msgId, const QString &text)
{
    CommsMessage *q = m_comms->find(msgId);
    if (!q || !m_hub)
        return;
    const QString asker = q->fromId; // copy: post() appends to the comms model
    m_hub->post(QStringLiteral("user"), asker, text, QStringLiteral("reply"), msgId);
}

QStringList AppController::recentDirectories() const
{
    return m_settings.value(QStringLiteral("recentDirs")).toStringList();
}

void AppController::rememberDirectory(const QString &dir)
{
    if (dir.isEmpty())
        return;
    QStringList dirs = recentDirectories();
    dirs.removeAll(dir);
    dirs.prepend(dir);
    while (dirs.size() > 12)
        dirs.removeLast();
    m_settings.setValue(QStringLiteral("recentDirs"), dirs);
}

QStringList AppController::modelsFor(const QString &engine) const
{
    if (engine == QLatin1String("cmd")) {
        if (!m_cmdModels.isEmpty())
            return QStringList{QString()} + m_cmdModels;
        return {QString(), QStringLiteral("deepseek/deepseek-v4-pro"), QStringLiteral("deepseek/deepseek-v4-flash"),
                QStringLiteral("moonshotai/kimi-k3"), QStringLiteral("zai-org/glm-5.3"), QStringLiteral("qwen/qwen3.8-max"),
                QStringLiteral("minimaxai/minimax-m3"), QStringLiteral("xiaomi/mimo-v2.6-pro")};
    }
    if (engine == QLatin1String("cursor")) {
        if (!m_cursorModels.isEmpty())
            return QStringList{QString()} + m_cursorModels;
        return {QString(), QStringLiteral("auto"), QStringLiteral("composer-2.5"), QStringLiteral("claude-opus-5-5-high"),
                QStringLiteral("claude-sonnet-5-5-medium"), QStringLiteral("gpt-5.6-sol-high"), QStringLiteral("gemini-3.8-flash-medium")};
    }
    if (engine == QLatin1String("opencode")) {
        if (!m_opencodeModels.isEmpty())
            return QStringList{QString()} + m_opencodeModels;
        return {QString(), QStringLiteral("opencode/big-pickle"), QStringLiteral("opencode/deepseek-v4.1-flash-free"),
                QStringLiteral("opencode/flint-40b-free"), QStringLiteral("opencode/hy4-flash-free"), QStringLiteral("opencode/iceman-free"),
                QStringLiteral("opencode/longcat-2.5-free"), QStringLiteral("opencode/mimo-v2.6-flash-free"),
                QStringLiteral("opencode/nemotron-3.5-lightning-free"), QStringLiteral("opencode/tidepool-alpha-free"),
                QStringLiteral("opencode/claude-sonnet-5-5"), QStringLiteral("opencode/gpt-5.5"), QStringLiteral("opencode/gemini-4-neon")};
    }
    if (engine == QLatin1String("ollama")) // "" = the first pulled model; read again, as models get pulled while the app runs
        return EngineCatalog::models(engine);
    if (engine == QLatin1String("codex")) {
        if (!m_codexModels.isEmpty())
            return QStringList{QString()} + m_codexModels;
        return {QString(), QStringLiteral("gpt-5.5"), QStringLiteral("gpt-5.4"), QStringLiteral("gpt-5.4-mini"),
                QStringLiteral("gpt-5.3-codex"), QStringLiteral("gpt-5.2-codex")};
    }
    return {QString(), QStringLiteral("opus"), QStringLiteral("sonnet"), QStringLiteral("haiku"), QStringLiteral("fable")};
}

bool AppController::isFreeModel(const QString &engine, const QString &model) const
{
    if (engine != QLatin1String("opencode"))
        return false;
    const QString id = model.trimmed().toLower();
    if (id.isEmpty())
        return false;
    const QString name = id.section(QLatin1Char('/'), -1);
    return name.endsWith(QLatin1String("-free")) || name == QLatin1String("big-pickle") || name.contains(QLatin1String("contributor-free"));
}

QStringList AppController::effortLevels(const QString &engine, const QString &model) const
{
    return ModelCaps::effortLevels(engine, model);
}

QString AppController::defaultEffort(const QString &engine, const QString &model) const
{
    return ModelCaps::defaultEffort(engine, model);
}

QStringList AppController::permissionModesFor(const QString &engine) const
{
    if (engine == QLatin1String("cmd"))
        return {QStringLiteral("ask"), QStringLiteral("accept-edits"), QStringLiteral("plan"), QStringLiteral("yolo")};
    if (engine == QLatin1String("cursor"))
        return {QStringLiteral("allowlist"), QStringLiteral("auto-review"), QStringLiteral("plan"), QStringLiteral("force")};
    if (engine == QLatin1String("codex"))
        return {QStringLiteral("untrusted"), QStringLiteral("on-failure"), QStringLiteral("on-request"), QStringLiteral("plan"), QStringLiteral("bypass")};
    if (engine == QLatin1String("opencode"))
        return {QStringLiteral("allow"), QStringLiteral("plan")};
    return {QStringLiteral("default"), QStringLiteral("acceptEdits"), QStringLiteral("auto"), QStringLiteral("plan"), QStringLiteral("bypassPermissions")};
}

QString AppController::defaultPermissionMode(const QString &engine, const QString &role) const
{
    const QString key = QStringLiteral("permissionMode/%1/%2").arg(engine, role);
    const QString saved = m_settings.value(key).toString();
    if (!saved.isEmpty())
        return saved;
    if (engine == QLatin1String("cmd"))
        return role == QLatin1String("worker") ? QStringLiteral("accept-edits") : QStringLiteral("ask");
    if (engine == QLatin1String("cursor"))
        return QStringLiteral("allowlist");
    if (engine == QLatin1String("codex"))
        return role == QLatin1String("worker") ? QStringLiteral("on-failure") : QStringLiteral("untrusted");
    if (engine == QLatin1String("opencode"))
        return QStringLiteral("allow");
    if (engine == QLatin1String("ollama"))
        return QStringLiteral("acceptEdits"); // auto mode is for Claude models
    return QStringLiteral("auto");
}

void AppController::recordUsage(Agent *a, double costUsd, qint64 in, qint64 out, qint64 cached, int turns)
{
    if (!m_ledger)
        return;
    UsageLedger::Entry e;
    e.timestampMs = QDateTime::currentMSecsSinceEpoch();
    e.agentId = a->id();
    e.agentName = a->name();
    const QString role = a->role();
    e.role = !a->backlogId().isEmpty() ? QStringLiteral("backlog")
           : role.startsWith(QLatin1String("goal")) ? QStringLiteral("goal")
           : (role == QLatin1String("orchestrator") || role == QLatin1String("worker")) ? role
           : QStringLiteral("standalone");
    e.project = a->projectPath();
    e.engine = a->engine();
    e.model = a->model();
    e.costUsd = costUsd;
    e.inTokens = in;
    e.outTokens = out;
    e.cachedTokens = cached;
    e.turns = turns;
    if (m_ledger->record(e)) {
        emit dailySpendChanged();
        checkSpendAlert(QDate::currentDate());
    }
}

QVariantMap AppController::usageSummary(const QString &range, const QString &projectPath) const
{
    const QDate today = QDate::currentDate();
    qint64 from = 0;
    if (range == QLatin1String("today"))
        from = UsageLedger::midnightMs(today);
    else if (range == QLatin1String("7d"))
        from = UsageLedger::midnightMs(today.addDays(-6));
    else if (range == QLatin1String("30d"))
        from = UsageLedger::midnightMs(today.addDays(-29));
    QVariantMap s = m_ledger->summary(from, 0, projectPath);
    s.insert(QStringLiteral("range"), range);
    s.insert(QStringLiteral("project"), projectPath);
    return s;
}

QVariantMap AppController::spendForAgents(const QStringList &agentIds) const
{
    return m_ledger->spendForAgents(agentIds);
}

QVariantMap AppController::goalSpend(const QString &goalId) const
{
    return m_ledger->spendForAgents(m_goals->agentIds(goalId));
}

QVariantMap AppController::backlogSpend(const QString &backlogId) const
{
    return m_ledger->spendForAgents(m_backlogs->agentIds(backlogId));
}

QVariantMap AppController::dailySpend() const
{
    const QVariantMap day = m_ledger->totalsForDay(QDate::currentDate());
    const double limit = m_settings.value(QStringLiteral("budget/dailyAlertUsd")).toDouble();
    const double usd = day.value(QStringLiteral("costUsd")).toDouble();
    return {{QStringLiteral("todayUsd"), usd},
            {QStringLiteral("todayTokens"), day.value(QStringLiteral("inTokens")).toLongLong() + day.value(QStringLiteral("outTokens")).toLongLong()},
            {QStringLiteral("limitUsd"), limit},
            {QStringLiteral("over"), limit > 0 && usd >= limit}};
}

void AppController::checkSpendAlert(const QDate &today)
{
    const double limit = m_settings.value(QStringLiteral("budget/dailyAlertUsd")).toDouble();
    if (limit <= 0)
        return;
    const double usd = m_ledger->totalsForDay(today).value(QStringLiteral("costUsd")).toDouble();
    const QString day = today.toString(Qt::ISODate);
    if (usd < limit || m_settings.value(QStringLiteral("budget/alertedDay")).toString() == day)
        return;
    m_settings.setValue(QStringLiteral("budget/alertedDay"), day);
    emit notify(QStringLiteral("Daily spend alert"),
                QStringLiteral("Today's spend is $%1, over your $%2 limit. Agents keep running.").arg(usd, 0, 'f', 2).arg(limit, 0, 'f', 2),
                {}, QStringLiteral("warning"));
}

QVariantMap AppController::searchChats(const QString &query, const QString &projectPath, int limit) const
{
    QVariantList groups;
    int count = 0;
    bool capped = false;
    if (!query.isEmpty() && limit > 0) {
        for (Agent *a : m_agents->agents()) {
            if (!projectPath.isEmpty() && a->projectPath() != projectPath)
                continue;
            // one more than fits tells us whether the cap cut something off
            QVariantList hits = a->transcript()->searchHits(query, limit - count + 1);
            if (hits.isEmpty())
                continue;
            if (count + hits.size() > limit) {
                capped = true;
                hits = hits.mid(0, limit - count);
            }
            count += hits.size();
            groups << QVariantMap{{QStringLiteral("agentId"), a->id()},
                                  {QStringLiteral("name"), a->name()},
                                  {QStringLiteral("engine"), a->engine()},
                                  {QStringLiteral("engineLabel"), a->engineLabel()},
                                  {QStringLiteral("role"), a->role()},
                                  {QStringLiteral("project"), a->projectPath()},
                                  {QStringLiteral("hits"), hits}};
            if (capped)
                break;
        }
    }
    return {{QStringLiteral("groups"), groups}, {QStringLiteral("count"), count}, {QStringLiteral("capped"), capped}};
}

QVariantMap AppController::capabilityCatalog(const QString &cwd) const
{
    const QString root = m_workspace->projectFor(cwd);
    return Capabilities::catalog(cwd, root.isEmpty() ? cwd : root);
}

QVariantMap AppController::defaultCapabilities() const
{
    return Capabilities::sanitize(m_settings.value(QStringLiteral("capabilities/default")).toMap());
}

void AppController::setDefaultCapabilities(const QVariantMap &caps)
{
    setSetting(QStringLiteral("capabilities/default"), Capabilities::sanitize(caps));
}

QVariantMap AppController::resolveCapabilities(const Agent::Options &o) const
{
    QList<QVariantMap> layers{o.capabilities};
    if (!o.expertId.isEmpty())
        layers << Capabilities::sanitize(m_workspace->expert(o.expertId).value(QStringLiteral("capabilities")).toMap());
    layers << Capabilities::sanitize(m_workspace->projectDefaults(o.cwd).value(QStringLiteral("capabilities")).toMap());
    layers << defaultCapabilities();
    return Capabilities::resolve(layers);
}

static QString claudeApiKeyFile()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.config/Orchestrator");
    return dir + QStringLiteral("/claude-api-key");
}

QByteArray AppController::savedClaudeApiKey() const
{
    QFile f(claudeApiKeyFile());
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.read(4096).trimmed();
}

QByteArray AppController::claudeApiKeyForAgents() const
{
    if (setting(QStringLiteral("claude/auth"), QStringLiteral("account")).toString() != QLatin1String("apikey"))
        return {};
    const QByteArray saved = savedClaudeApiKey();
    return saved.isEmpty() ? qgetenv("ANTHROPIC_API_KEY").trimmed() : saved;
}

QString AppController::setClaudeApiKey(const QString &keyIn)
{
    const QString key = keyIn.trimmed();
    if (key.isEmpty()) {
        QFile::remove(claudeApiKeyFile());
        emit claudeApiKeyChanged();
        return {};
    }
    static const QRegularExpression shape(QStringLiteral("^sk-ant-[A-Za-z0-9_\\-]{16,400}$"));
    if (!shape.match(key).hasMatch())
        return QStringLiteral("That doesn't look like an Anthropic API key (sk-ant-api03-…, one line).");
    const QString path = claudeApiKeyFile();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QString err;
    if (!AgentUtil::writeFileAtomic(path, key.toLatin1(), &err))
        return err;
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    emit claudeApiKeyChanged();
    return {};
}

QVariant AppController::setting(const QString &key, const QVariant &def) const
{
    const QVariant v = m_settings.value(key, def);
    // Saved values come back as strings after a restart (and "false" is true in QML): as the default's type.
    if (def.isValid() && v.metaType() != def.metaType()) {
        QVariant typed = v;
        if (typed.convert(def.metaType()))
            return typed;
    }
    return v;
}

void AppController::setSetting(const QString &key, const QVariant &value)
{
    if (m_settings.contains(key) && m_settings.value(key) == value)
        return;
    m_settings.setValue(key, value);
    m_settings.sync(); // reach disk now, so a crash or kill doesn't lose the choice
    if (key.startsWith(QLatin1String("ui/")))
        qInfo().noquote() << "[settings] set" << key << "=" << value.toString() << "->" << m_settings.fileName()
                          << "status" << m_settings.status();
    ++m_settingsRev;
    emit settingsChanged();
    if (key == QLatin1String("budget/dailyAlertUsd")) {
        emit dailySpendChanged();
        checkSpendAlert(QDate::currentDate());
    }
}

void AppController::removeSetting(const QString &key)
{
    if (!m_settings.contains(key))
        return;
    m_settings.remove(key);
    ++m_settingsRev;
    emit settingsChanged();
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

QString AppController::saveAttachment(const QString &name, const QByteArray &data)
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/.local/share/Orchestrator");
    return AgentUtil::saveAttachment(base + QStringLiteral("/attachments"), name, data);
}

QString AppController::saveTextFile(const QString &pathOrUrl, const QString &text)
{
    // The UI hands over what the file dialog gave it, a file:// URL.
    QString path = pathOrUrl.startsWith(QLatin1String("file:")) ? QUrl(pathOrUrl).toLocalFile() : pathOrUrl;
    if (path.isEmpty())
        return {};
    QString err;
    if (!AgentUtil::writeFileAtomic(path, text.toUtf8(), &err)) {
        notify(QStringLiteral("Could not save"), err, QString(), QStringLiteral("error"));
        return {};
    }
    return path;
}

int AppController::exportAllChats(const QString &folderPathOrUrl)
{
    const QString dir = folderPathOrUrl.startsWith(QLatin1String("file:")) ? QUrl(folderPathOrUrl).toLocalFile() : folderPathOrUrl;
    if (dir.isEmpty() || !QDir().mkpath(dir + QStringLiteral("/markdown"))) {
        notify(QStringLiteral("Could not export chats"), QStringLiteral("Can't write to %1").arg(shortenPath(dir)), QString(), QStringLiteral("error"));
        return -1;
    }
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9._-]+"));
    QByteArray jsonl;
    int n = 0;
    QStringList failed;
    for (Agent *a : m_agents->agents()) {
        const QJsonArray messages = a->transcript()->toTrainingJson();
        if (messages.isEmpty())
            continue;
        const QJsonObject chat{{QStringLiteral("id"), a->id()},
                               {QStringLiteral("name"), a->name()},
                               {QStringLiteral("title"), a->title()},
                               {QStringLiteral("engine"), a->engine()},
                               {QStringLiteral("model"), a->model()},
                               {QStringLiteral("role"), a->role()},
                               {QStringLiteral("parentId"), a->parentId()},
                               {QStringLiteral("project"), a->projectPath()},
                               {QStringLiteral("cwd"), a->cwd()},
                               {QStringLiteral("sessionId"), a->sessionId()},
                               {QStringLiteral("startedAt"), a->startedAt().toUTC().toString(Qt::ISODate)},
                               {QStringLiteral("messages"), messages}};
        jsonl += QJsonDocument(chat).toJson(QJsonDocument::Compact) + '\n';
        const QString file = QStringLiteral("%1/markdown/%2-%3.md").arg(dir, a->id(), QString(a->name()).replace(unsafe, QStringLiteral("_")));
        if (!AgentUtil::writeFileAtomic(file, a->transcript()->toMarkdown().toUtf8()))
            failed << QFileInfo(file).fileName();
        ++n;
    }
    QString err;
    if (!AgentUtil::writeFileAtomic(dir + QStringLiteral("/chats.jsonl"), jsonl, &err)) {
        notify(QStringLiteral("Could not export chats"), err, QString(), QStringLiteral("error"));
        return -1;
    }
    if (!failed.isEmpty())
        notify(QStringLiteral("Some chats weren't saved as markdown"), failed.join(QStringLiteral(", ")), QString(), QStringLiteral("warning"));
    return n;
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

QStringList AppController::terminalEnvironment() const
{
    QProcessEnvironment env = AgentUtil::agentEnvironment();
    env.insert(QStringLiteral("TERM"), QStringLiteral("xterm-256color"));
    env.insert(QStringLiteral("COLORTERM"), QStringLiteral("truecolor"));
    return env.toStringList();
}

bool AppController::directoryExists(const QString &path) const
{
    QString p = path;
    if (p.startsWith(QLatin1Char('~')))
        p = QDir::homePath() + p.mid(1);
    return QFileInfo(p).isDir();
}

bool AppController::fileExists(const QString &path) const
{
    QString p = path;
    if (p.startsWith(QLatin1Char('~')))
        p = QDir::homePath() + p.mid(1);
    return QFileInfo(p).isFile();
}

// ---------------------------------------------------------------------------
// Usage, favourites, AI titles
// ---------------------------------------------------------------------------

void AppController::updateClaudeUsage(const QJsonObject &info, const QString &accountIn)
{
    const QString account = accountIn.isEmpty() ? m_claudeAccounts->active() : accountIn;
    QVariantMap m;
    m[QStringLiteral("status")] = info.value(QStringLiteral("status")).toString();
    const QJsonObject windows = info.value(QStringLiteral("unifiedWindows")).toObject();
    auto window = [&](const char *key, const char *prefix) {
        const QJsonObject w = windows.value(QLatin1String(key)).toObject();
        if (w.isEmpty())
            return;
        m[QLatin1String(prefix)] = w.value(QStringLiteral("utilization")).toDouble();
        m[QLatin1String(prefix) + QStringLiteral("ResetsAt")] = QDateTime::fromSecsSinceEpoch(w.value(QStringLiteral("resetsAt")).toInteger());
    };
    window("five_hour", "fiveHour");
    window("seven_day", "sevenDay");
    const QDateTime now = QDateTime::currentDateTime();
    m[QStringLiteral("updatedAt")] = now;
    const QString status = m.value(QStringLiteral("status")).toString();
    const QString limitType = info.value(QStringLiteral("rateLimitType")).toString();
    const QDateTime resetsAt = info.contains(QStringLiteral("resetsAt")) ? QDateTime::fromSecsSinceEpoch(info.value(QStringLiteral("resetsAt")).toInteger())
                                                                         : QDateTime();
    m[QStringLiteral("limitType")] = limitType;
    m[QStringLiteral("limitResetsAt")] = resetsAt;
    const bool sessionLimited = status == QLatin1String("rejected") && limitType == QLatin1String("five_hour") && resetsAt > now;
    m[QStringLiteral("sessionLimited")] = sessionLimited;
    m[QStringLiteral("account")] = account;
    m[QStringLiteral("lowPriority")] = claudeLowPriority();
    // Each account has limits of its own: another one may take over (ClaudeAccounts::switched), and a report about one
    // not in use (an agent still running on it) changes nothing here.
    m_claudeAccounts->report(account, m);
    if (account != m_claudeAccounts->active())
        return;
    m_claudeUsage = m;
    emit claudeUsageChanged();
    if (sessionLimited)
        armClaudeLimitReset(resetsAt); // the agents it stops carry on then
    if (status == QLatin1String("rejected") && limitType.startsWith(QLatin1String("seven_day")) && claudeLowPriority())
        applyClaudeLowPriority({}, QStringLiteral("Lower priority stopped: your weekly limit is reached"));
    else if (sessionLimited && !claudeLowPriority() && m_sessionLimitNotified != resetsAt) {
        // Once per window: if you turn lower priority off, it stays off until the next limit.
        m_sessionLimitNotified = resetsAt;
        const QString at = QLocale().toString(resetsAt.time(), QLocale::ShortFormat);
        if (claudeAutoLowPriority()) {
            setClaudeLowPriority(true);
            emit notify(QStringLiteral("Claude's 5-hour limit is reached"),
                        QStringLiteral("Carrying on at lower priority until it resets at %1 (uses your weekly limit). Without spare capacity, "
                                       "agents try again every 10 minutes, and carry on at %1 in any case.").arg(at),
                        {}, QStringLiteral("attention"));
        } else {
            emit notify(QStringLiteral("Claude's 5-hour limit is reached"),
                        QStringLiteral("The agents it stopped carry on when it resets at %1. If your plan offers it, /low-priority (or the usage "
                                       "panel) continues now at lower priority.").arg(at),
                        {}, QStringLiteral("attention"));
        }
    }
    if (m_usageForecast)
        m_usageForecast->addSample(m, m_persist); // demo data is never saved
}

void AppController::updateCodexUsage(const QJsonObject &limits)
{
    if (limits.isEmpty())
        return;
    auto pick = [](const QJsonObject &o, std::initializer_list<const char *> keys) {
        for (const char *k : keys) {
            if (o.contains(QLatin1String(k)) && !o.value(QLatin1String(k)).isNull())
                return o.value(QLatin1String(k));
        }
        return QJsonValue();
    };
    QVariantMap m;
    const QString plan = pick(limits, {"planType", "plan_type"}).toString();
    if (!plan.isEmpty())
        m[QStringLiteral("plan")] = plan;
    bool limited = false;
    auto window = [&](const char *key, const char *prefix) {
        const QJsonObject w = limits.value(QLatin1String(key)).toObject();
        if (w.isEmpty())
            return;
        const double used = pick(w, {"usedPercent", "used_percent"}).toDouble();
        m[QLatin1String(prefix)] = used;
        const QJsonValue mins = pick(w, {"windowDurationMins", "window_minutes", "windowMinutes"});
        if (!mins.isUndefined())
            m[QLatin1String(prefix) + QStringLiteral("Mins")] = mins.toInteger();
        const QJsonValue at = pick(w, {"resetsAt", "resets_at"});
        if (!at.isUndefined())
            m[QLatin1String(prefix) + QStringLiteral("ResetsAt")] = QDateTime::fromSecsSinceEpoch(at.toInteger());
        limited = limited || used >= 100;
    };
    window("primary", "primary");
    window("secondary", "secondary");
    if (!m.contains(QStringLiteral("primary")) && !m.contains(QStringLiteral("secondary")))
        return;
    m[QStringLiteral("limited")] = limited;
    m[QStringLiteral("updatedAt")] = QDateTime::currentDateTime();
    m_codexUsage = m;
    emit codexUsageChanged();
}

bool AppController::claudeSessionLimited() const
{
    return m_claudeUsage.value(QStringLiteral("sessionLimited")).toBool()
           && m_claudeUsage.value(QStringLiteral("limitResetsAt")).toDateTime() > QDateTime::currentDateTime();
}

void AppController::setClaudeLowPriority(bool on)
{
    if (on == claudeLowPriority())
        return;
    if (!on) {
        applyClaudeLowPriority({}, QStringLiteral("Lower priority is off — new messages wait for your limit to reset"));
        return;
    }
    // Until the 5-hour window resets (as known from the last rate-limit report).
    const QDateTime now = QDateTime::currentDateTime();
    QDateTime until = m_claudeUsage.value(QStringLiteral("limitResetsAt")).toDateTime();
    if (!until.isValid() || until <= now)
        until = m_claudeUsage.value(QStringLiteral("fiveHourResetsAt")).toDateTime();
    if (!until.isValid() || until <= now)
        until = now.addSecs(5 * 3600);
    applyClaudeLowPriority(until, QStringLiteral("Lower priority until %1 — uses your weekly limit; replies may wait for spare capacity")
                                      .arg(QLocale().toString(until.time(), QLocale::ShortFormat)));
}

bool AppController::claudeAutoLowPriority() const
{
    return m_settings.value(QStringLiteral("claude/autoLowPriority"), true).toBool();
}

void AppController::armClaudeLimitReset(const QDateTime &resetsAt)
{
    if (!resetsAt.isValid() || resetsAt == m_claudeLimitResetAt)
        return;
    m_claudeLimitResetAt = resetsAt;
    m_limitResetTimer->start(limitResetTimerMs(resetsAt.addMSecs(limitResetGraceMs())));
}

QHash<QString, int> AppController::claudeAccountsWorking() const
{
    QHash<QString, int> working;
    for (Agent *a : m_agents->agents())
        if (auto *c = qobject_cast<ClaudeAgent *>(a); c && !c->launchedAccount().isEmpty() && c->turnInFlight())
            ++working[c->launchedAccount()];
    return working;
}

void AppController::claudeAccountSwitched(const QString &from, const QString &to, const QString &why)
{
    // What the usage panel shows is the account in use: the last report about it (if any).
    m_claudeUsage = m_claudeAccounts->usageOf(to);
    emit claudeUsageChanged();
    const QString name = m_claudeAccounts->nameOf(to);
    if (why == QLatin1String("limit")) {
        const QDateTime until = m_claudeAccounts->limitedUntil(from);
        emit notify(QStringLiteral("Switched to Claude account %1").arg(name),
                    QStringLiteral("%1 reached its usage limit%2. New agents use %3, and the ones it stopped carry on with it "
                                   "(an orchestrator's workers: it starts new ones, with no prompt cache to lose).")
                        .arg(m_claudeAccounts->nameOf(from),
                             until.isValid() ? QStringLiteral(" (resets %1)").arg(QLocale().toString(until, QLocale::ShortFormat)) : QString(), name),
                    {}, QStringLiteral("attention"));
    }
    if (m_claudeAccounts->isLimited(to))
        return;
    m_claudeLimitResetAt = {};
    m_limitResetTimer->stop();
    if (claudeLowPriority())
        applyClaudeLowPriority({}, QStringLiteral("Claude account %1 is in use — back to normal priority").arg(name));
    // Whatever a limit holds up carries on with this account (those of other accounts too: limited, they wait for it).
    int resumed = 0;
    for (Agent *a : m_agents->agents())
        if (auto *c = qobject_cast<ClaudeAgent *>(a))
            resumed += c->continueAfterLimitReset(QStringLiteral("Carrying on with Claude account %1").arg(name));
    if (resumed > 0 && why != QLatin1String("limit"))
        emit notify(QStringLiteral("Claude account %1 is in use").arg(name),
                    resumed == 1 ? QStringLiteral("The agent the usage limit stopped is carrying on.")
                                 : QStringLiteral("The %1 agents the usage limit stopped are carrying on.").arg(resumed),
                    {}, QStringLiteral("success"));
}

void AppController::claudeLimitReset()
{
    m_claudeLimitResetAt = {};
    if (claudeLowPriority())
        applyClaudeLowPriority({}, QStringLiteral("Your 5-hour limit has reset — back to normal priority"));
    // Whatever the limit still holds up carries on now. (Goals carry on theirs too, at about the same time: whichever
    // comes first, the other finds the agent busy or no longer blocked and leaves it.)
    int resumed = 0;
    for (Agent *a : m_agents->agents())
        if (auto *c = qobject_cast<ClaudeAgent *>(a))
            resumed += c->continueAfterLimitReset();
    if (resumed > 0)
        emit notify(QStringLiteral("Claude's 5-hour limit has reset"),
                    resumed == 1 ? QStringLiteral("The agent it stopped is carrying on.")
                                 : QStringLiteral("The %1 agents it stopped are carrying on.").arg(resumed),
                    {}, QStringLiteral("success"));
}

void AppController::applyClaudeLowPriority(const QDateTime &until, const QString &why)
{
    m_claudeLowPriorityUntil = until;
    if (m_persist)
        m_settings.setValue(QStringLiteral("claude/lowPriorityUntil"), until);
    armClaudeLimitReset(until); // (turned off: the reset still lets the agents the limit stopped carry on)
    emit claudeLowPriorityChanged();
    for (Agent *a : m_agents->agents())
        if (auto *c = qobject_cast<ClaudeAgent *>(a))
            c->lowPriorityChanged(until.isValid(), why);
}

bool AppController::aiTitles() const
{
    return m_settings.value(QStringLiteral("titles/enabled"), true).toBool();
}

void AppController::setAiTitles(bool on)
{
    if (on == aiTitles())
        return;
    m_settings.setValue(QStringLiteral("titles/enabled"), on);
    emit aiTitlesChanged();
    if (on)
        for (Agent *a : m_agents->agents())
            requestTitle(a);
}

QStringList AppController::favouriteModels(const QString &engine) const
{
    const QString key = QStringLiteral("favouriteModels/%1").arg(engine);
    if (m_settings.contains(key))
        return m_settings.value(key).toStringList();
    if (engine == QLatin1String("cmd"))
        return {QStringLiteral("stealth/space-bunny-alpha"), QStringLiteral("deepseek/deepseek-v4-pro"), QStringLiteral("moonshotai/kimi-k3"),
                QStringLiteral("zai-org/glm-5.3")};
    if (engine == QLatin1String("cursor"))
        return {QStringLiteral("auto"), QStringLiteral("composer-2.5"), QStringLiteral("claude-sonnet-5-5-medium")};
    if (engine == QLatin1String("codex"))
        return {QStringLiteral("gpt-5.4"), QStringLiteral("gpt-5.4-mini"), QStringLiteral("gpt-5.3-codex")};
    if (engine == QLatin1String("opencode"))
        return {QStringLiteral("opencode/deepseek-v4.1-flash-free"), QStringLiteral("opencode/big-pickle"),
                QStringLiteral("opencode/flint-40b-free"), QStringLiteral("opencode/claude-sonnet-5-5")};
    if (engine == QLatin1String("ollama"))
        return EngineCatalog::ollamaModels();
    return {QStringLiteral("opus"), QStringLiteral("sonnet"), QStringLiteral("haiku")};
}

void AppController::setFavouriteModels(const QString &engine, const QStringList &models)
{
    m_settings.setValue(QStringLiteral("favouriteModels/%1").arg(engine), models);
    emit favouriteModelsChanged();
}

void AppController::refreshTitle(const QString &agentId)
{
    if (Agent *a = agentById(agentId)) {
        m_titleAt.remove(agentId);
        requestTitle(a);
    }
}

void AppController::requestTitle(Agent *a)
{
    // m_persist is off in --demo mode: never spawn title generators for sample agents.
    if (!a || !aiTitles() || !m_persist || m_titleQueue.contains(a->id()))
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - m_titleAt.value(a->id(), 0) < 45000)
        return;
    m_titleAt.insert(a->id(), now);
    m_titleQueue << a->id();
    pumpTitles();
}

void AppController::pumpTitles()
{
    while (m_titleRunning < 2 && !m_titleQueue.isEmpty()) {
        Agent *a = agentById(m_titleQueue.takeFirst());
        if (!a)
            continue;

        QString task = a->task();
        QString lastUser;
        for (const auto &it : a->transcript()->items()) {
            if (it.kind == QLatin1String("user") || (it.kind == QLatin1String("bus") && it.meta.value(QStringLiteral("msgKind")).toString() == QLatin1String("task"))) {
                if (task.isEmpty())
                    task = it.text;
                lastUser = it.text;
            }
        }
        if (task.isEmpty() && a->summary().isEmpty())
            continue;
        const QString prompt = QStringLiteral(
                                   "Write a short title (2-6 words, Title Case, no quotes, no trailing period) saying what this coding agent "
                                   "is working on. Reply with the title only.\n\nRole: %1\nOriginal task: %2\nMost recent request: %3\nLatest update: %4\n\nTitle:")
                                   .arg(a->role(), AgentUtil::truncate(task.simplified(), 600), AgentUtil::truncate(lastUser.simplified(), 400),
                                        AgentUtil::truncate(a->summary(), 400));

        // Prefer Command Code's free model; fall back to Claude Haiku.
        QString engine = m_settings.value(QStringLiteral("titles/engine")).toString();
        if (engine.isEmpty())
            engine = cmdAvailable() ? QStringLiteral("cmd") : QStringLiteral("claude");
        // With basebox nothing runs on the host: an agent's title is made in its box, by its Claude Code.
        const bool inBox = m_boxes->enabled();
        if (inBox) {
            if (a->box().isEmpty())
                continue;
            engine = QStringLiteral("claude");
        }
        if ((engine == QLatin1String("cmd") && !cmdAvailable()) || (engine == QLatin1String("claude") && !inBox && !claudeAvailable()))
            return;
        QString model = m_settings.value(QStringLiteral("titles/model")).toString();
        auto *p = new QProcess(this);
        p->setProcessEnvironment(AgentUtil::agentEnvironment());
        p->setWorkingDirectory(AgentUtil::runtimeDir());
        if (inBox) {
            Boxes::Launch l;
            if (!m_boxes->claudeOneShot(a->box(),
                                        {QStringLiteral("-p"), QStringLiteral("--model"), model.isEmpty() ? QStringLiteral("haiku") : model,
                                         QStringLiteral("--no-session-persistence"), QStringLiteral("--output-format"), QStringLiteral("json"),
                                         QStringLiteral("--tools"), QString(), QStringLiteral("--max-turns"), QStringLiteral("1")},
                                        &l, nullptr)) {
                delete p;
                continue;
            }
            p->setProgram(l.program);
            p->setArguments(l.arguments);
            p->setProcessEnvironment(l.environment);
            p->setWorkingDirectory(QDir::homePath());
        } else if (engine == QLatin1String("cmd")) {
            p->setProgram(m_cmdPath);
            p->setArguments({QStringLiteral("-p"), QStringLiteral("--no-session"), QStringLiteral("--model"),
                             model.isEmpty() ? QStringLiteral("stealth/space-bunny-alpha") : model, QStringLiteral("--output-format"),
                             QStringLiteral("json"), QStringLiteral("--skip-onboarding"), QStringLiteral("--no-auto-update"),
                             QStringLiteral("--max-turns"), QStringLiteral("1")});
        } else {
            p->setProgram(m_claudePath);
            QProcessEnvironment env = AgentUtil::agentEnvironment();
            m_claudeAccounts->applyActive(env); // the Claude account in use
            p->setProcessEnvironment(env);
            p->setArguments({QStringLiteral("-p"), QStringLiteral("--model"), model.isEmpty() ? QStringLiteral("haiku") : model,
                             QStringLiteral("--no-session-persistence"), QStringLiteral("--output-format"), QStringLiteral("json"),
                             QStringLiteral("--tools"), QString(), QStringLiteral("--max-turns"), QStringLiteral("1")});
        }
        ++m_titleRunning;
        QPointer<Agent> guard(a);
        const bool isCmd = engine == QLatin1String("cmd");
        connect(p, &QProcess::finished, this, [this, p, guard, isCmd] {
            --m_titleRunning;
            const QByteArray out = p->readAllStandardOutput();
            p->deleteLater();
            QString title;
            for (const QByteArray &line : out.split('\n')) {
                const QJsonObject o = QJsonDocument::fromJson(line.trimmed()).object();
                if (o.value(QStringLiteral("type")).toString() != QLatin1String("result"))
                    continue;
                title = o.value(isCmd ? QStringLiteral("finalText") : QStringLiteral("result")).toString();
            }
            title = title.trimmed().section(QLatin1Char('\n'), 0, 0);
            if (guard && !title.isEmpty() && title.size() < 90) {
                guard->setTitle(title);
                guard->applyTitleAsName();
            }
            pumpTitles();
        });
        connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
            if (e != QProcess::FailedToStart)
                return;
            --m_titleRunning;
            p->deleteLater();
            pumpTitles();
        });
        p->start();
        p->write(prompt.toUtf8());
        p->closeWriteChannel();
    }
}

Agent *AppController::startImprovementSearch(const QString &projectPath, const QString &engine, const QString &model)
{
    const QString root = m_workspace->projectFor(projectPath.isEmpty() ? m_defaultCwd : projectPath);
    const QString prompt = QStringLiteral(
        "Do an improvement search of this project (%1). Explore the codebase (structure, key modules, build/test setup, recent git "
        "history) and find the most valuable concrete improvements: bugs and likely bugs, security issues, performance problems, "
        "UX/API rough edges, missing or weak tests, risky complexity, and outdated dependencies or patterns.\n\n"
        "Do not modify anything — this is a read-only investigation.\n\n"
        "Report a ranked list (most valuable first). For each item give: a short title, severity/impact, effort (S/M/L), the evidence "
        "with file:line references, and a concrete suggested fix. Finish with the 3 items you would do first and why.")
        .arg(QFileInfo(root).fileName());
    // Read-only investigation: pre-approve read-only shell commands so Claude Code doesn't prompt for each look-around.
    static const QStringList readOnlyBash = {
        QStringLiteral("Bash(git log:*)"), QStringLiteral("Bash(git show:*)"), QStringLiteral("Bash(git diff:*)"), QStringLiteral("Bash(git status:*)"),
        QStringLiteral("Bash(git blame:*)"), QStringLiteral("Bash(ls:*)"), QStringLiteral("Bash(find:*)"), QStringLiteral("Bash(wc:*)"),
        QStringLiteral("Bash(cat:*)"), QStringLiteral("Bash(head:*)"), QStringLiteral("Bash(tail:*)"), QStringLiteral("Bash(tree:*)"),
        QStringLiteral("Bash(rg:*)"), QStringLiteral("Bash(grep:*)")};
    return createAgent({{QStringLiteral("engine"), engine.isEmpty() ? QStringLiteral("claude") : engine},
                        {QStringLiteral("role"), QStringLiteral("standalone")},
                        {QStringLiteral("allowedTools"), readOnlyBash},
                        {QStringLiteral("name"), QStringLiteral("improve · %1").arg(QFileInfo(root).fileName())},
                        {QStringLiteral("cwd"), root},
                        {QStringLiteral("model"), model},
                        {QStringLiteral("permissionMode"), engine == QLatin1String("cmd") || engine == QLatin1String("cursor") || engine == QLatin1String("codex") || engine == QLatin1String("opencode") ? QStringLiteral("plan") : QStringLiteral("default")},
                        {QStringLiteral("prompt"), prompt}});
}

// ---------------------------------------------------------------------------
// Model tiers
// ---------------------------------------------------------------------------

static const struct { const char *id; const char *label; } kTiers[] = {
    {"god", "God"}, {"great", "Great"}, {"medium", "Medium"}, {"ok", "OK"}, {"bad", "Bad"}};

static int tierRank(const QString &tier)
{
    for (int i = 0; i < 5; ++i)
        if (tier == QLatin1String(kTiers[i].id))
            return i;
    return 5; // unrated
}

static QVariantMap defaultTiers(const QString &engine)
{
    if (engine == QLatin1String("cmd"))
        return {{QStringLiteral("deepseek/deepseek-v4-pro"), QStringLiteral("ok")},
                {QStringLiteral("deepseek/deepseek-v4-flash"), QStringLiteral("ok")},
                {QStringLiteral("stealth/space-bunny-alpha"), QStringLiteral("ok")},
                {QStringLiteral("moonshotai/kimi-k3"), QStringLiteral("ok")},
                {QStringLiteral("zai-org/glm-5.3"), QStringLiteral("ok")},
                {QStringLiteral("qwen/qwen3.8-max"), QStringLiteral("ok")},
                {QStringLiteral("minimaxai/minimax-m3"), QStringLiteral("ok")}};
    if (engine == QLatin1String("cursor"))
        return {{QStringLiteral("claude-opus-5-5-high"), QStringLiteral("great")},
                {QStringLiteral("gpt-5.6-sol-high"), QStringLiteral("great")},
                {QStringLiteral("claude-sonnet-5-5-medium"), QStringLiteral("medium")},
                {QStringLiteral("composer-2.5"), QStringLiteral("medium")},
                {QStringLiteral("auto"), QStringLiteral("ok")},
                {QStringLiteral("gemini-3.8-flash-medium"), QStringLiteral("ok")}};
    if (engine == QLatin1String("codex"))
        return {{QStringLiteral("gpt-5.5"), QStringLiteral("great")},
                {QStringLiteral("gpt-5.4"), QStringLiteral("medium")},
                {QStringLiteral("gpt-5.3-codex"), QStringLiteral("medium")},
                {QStringLiteral("gpt-5.4-mini"), QStringLiteral("ok")},
                {QStringLiteral("gpt-5.2-codex"), QStringLiteral("ok")}};
    if (engine == QLatin1String("opencode"))
        return {{QStringLiteral("opencode/claude-sonnet-5-5"), QStringLiteral("great")},
                {QStringLiteral("opencode/gpt-5.5"), QStringLiteral("great")},
                {QStringLiteral("opencode/big-pickle"), QStringLiteral("medium")},
                {QStringLiteral("opencode/deepseek-v4.1-flash-free"), QStringLiteral("ok")},
                {QStringLiteral("opencode/flint-40b-free"), QStringLiteral("ok")},
                {QStringLiteral("opencode/longcat-2.5-free"), QStringLiteral("ok")}};
    if (engine == QLatin1String("ollama"))
        return {}; // whatever is pulled: the user rates them
    return {{QStringLiteral("fable"), QStringLiteral("god")},
            {QStringLiteral("opus"), QStringLiteral("great")},
            {QStringLiteral("sonnet"), QStringLiteral("medium")},
            {QStringLiteral("haiku"), QStringLiteral("bad")}};
}

QVariantList AppController::tiers() const
{
    QVariantList out;
    for (int i = 0; i < 5; ++i)
        out << QVariantMap{{QStringLiteral("id"), QString::fromLatin1(kTiers[i].id)},
                           {QStringLiteral("label"), QString::fromLatin1(kTiers[i].label)},
                           {QStringLiteral("rank"), i}};
    return out;
}

QString AppController::modelTier(const QString &engine, const QString &model) const
{
    const QVariantMap map = m_settings.value(QStringLiteral("modelTiers/%1").arg(engine), defaultTiers(engine)).toMap();
    if (map.contains(model))
        return map.value(model).toString();
    // Full model ids ("claude-opus-5-5") map onto their alias ("opus").
    for (auto it = map.begin(); it != map.end(); ++it)
        if (!it.key().isEmpty() && model.contains(it.key(), Qt::CaseInsensitive))
            return it.value().toString();
    return {};
}

void AppController::setModelTier(const QString &engine, const QString &model, const QString &tier)
{
    QVariantMap map = m_settings.value(QStringLiteral("modelTiers/%1").arg(engine), defaultTiers(engine)).toMap();
    if (tier.isEmpty())
        map.remove(model);
    else
        map.insert(model, tier);
    m_settings.setValue(QStringLiteral("modelTiers/%1").arg(engine), map);
    emit modelTiersChanged();
}

QVariantList AppController::tieredModels(const QString &engine) const
{
    QStringList models = favouriteModels(engine);
    const QVariantMap map = m_settings.value(QStringLiteral("modelTiers/%1").arg(engine), defaultTiers(engine)).toMap();
    for (auto it = map.begin(); it != map.end(); ++it)
        if (!models.contains(it.key()))
            models << it.key();
    QVariantList out;
    for (const QString &m : models) {
        const QString t = modelTier(engine, m);
        out << QVariantMap{{QStringLiteral("engine"), engine}, {QStringLiteral("model"), m}, {QStringLiteral("tier"), t}, {QStringLiteral("rank"), tierRank(t)},
                           {QStringLiteral("efforts"), ModelCaps::effortLevels(engine, m)}};
    }
    std::stable_sort(out.begin(), out.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value(QStringLiteral("rank")).toInt() < b.toMap().value(QStringLiteral("rank")).toInt();
    });
    return out;
}

QVariantList AppController::workerModelMenu(Agent *orchestrator, bool includeOutsideWhitelist) const
{
    const QVariantMap policy = orchestrator ? orchestrator->workerPolicy() : QVariantMap();
    const bool restricted = !policy.isEmpty();
    QVariantList out;
    for (const QString &engine : {QStringLiteral("claude"), QStringLiteral("cmd"), QStringLiteral("cursor"), QStringLiteral("codex"), QStringLiteral("opencode"), QStringLiteral("ollama")}) {
        if (!engineAvailable(engine))
            continue;
        const bool engineAllowed = !restricted || policy.contains(engine);
        if (!engineAllowed && !includeOutsideWhitelist)
            continue;
        const QStringList allowedModels = engineAllowed ? policy.value(engine).toStringList() : QStringList();
        QStringList models = restricted && !allowedModels.isEmpty() ? allowedModels : favouriteModels(engine);
        if (includeOutsideWhitelist && restricted) {
            // The whitelist binds the orchestrator, not the user: offer every other known model too.
            for (const QString &m : favouriteModels(engine))
                if (!models.contains(m))
                    models << m;
            for (const QString &m : modelsFor(engine))
                if (!m.isEmpty() && !models.contains(m))
                    models << m;
        }
        for (const QString &m : models) {
            const bool allowed = !restricted || (engineAllowed && (allowedModels.isEmpty() || allowedModels.contains(m)));
            const QString t = modelTier(engine, m);
            out << QVariantMap{{QStringLiteral("engine"), engine}, {QStringLiteral("model"), m}, {QStringLiteral("tier"), t}, {QStringLiteral("rank"), tierRank(t)},
                               {QStringLiteral("efforts"), ModelCaps::effortLevels(engine, m)}, {QStringLiteral("allowed"), allowed}};
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value(QStringLiteral("rank")).toInt() < b.toMap().value(QStringLiteral("rank")).toInt();
    });
    return out;
}

Agent *AppController::openHelper(const QString &engineIn, const QString &modelIn)
{
    for (Agent *a : m_agents->agents())
        if (a->role() == QLatin1String("helper") && (engineIn.isEmpty() || a->engine() == engineIn)) {
            if (!a->isAlive())
                a->resume();
            setCurrentAgent(a);
            return a;
        }
    QString engine = engineIn.isEmpty() ? m_settings.value(QStringLiteral("helper/engine"), QStringLiteral("claude")).toString() : engineIn;
    if (m_boxes->enabled())
        engine = QStringLiteral("claude"); // in the app's box: Claude Code is what boxes run
    else if (engine == QLatin1String("claude") && !claudeAvailable())
        engine = QStringLiteral("cmd");
    QString model = modelIn.isEmpty() ? m_settings.value(QStringLiteral("helper/model"), engine == QLatin1String("claude") ? QStringLiteral("sonnet") : QString()).toString()
                                      : modelIn;
    return createAgent({{QStringLiteral("engine"), engine},
                        {QStringLiteral("role"), QStringLiteral("helper")},
                        {QStringLiteral("name"), QStringLiteral("Ask Orchestrator")},
                        {QStringLiteral("cwd"), m_defaultCwd},
                        {QStringLiteral("model"), model},
                        {QStringLiteral("permissionMode"), engine == QLatin1String("cmd") ? QStringLiteral("plan") : QStringLiteral("default")}});
}

bool AppController::supportsAutoMode(const QString &engine, const QString &model) const
{
    return engine == QLatin1String("claude") && ModelCaps::claudeSupportsAutoMode(model);
}
