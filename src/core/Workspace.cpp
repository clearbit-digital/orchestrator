#include "Workspace.h"
#include "EngineCatalog.h"
#include "BoxFs.h"
#include "Boxes.h"
#include "AgentUtil.h"
#include "AppController.h"
#include "Capabilities.h"
#include "OrchestrationHub.h"

#include "Hashing.h"
#include <QDir>
#include <QDirIterator>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QFileSystemWatcher>
#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJSEngine>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>
#include <QUuid>

#include <memory>

namespace {

struct BuiltinWorkflow {
    const char *id;
    const char *name;
    const char *description;
    const char *body;
};

const BuiltinWorkflow kBuiltins[] = {
    {"builtin-worktrees",
     "Worktree per worker, orchestrator merges",
     "Each worker gets its own git worktree and branch; the orchestrator reviews and merges.",
     "## Where to work\n"
     "- Spawn every worker with `isolation: \"worktree\"` so it gets its own git worktree and branch (`orch/<name>-<id>`).\n"
     "- Workers commit their work on their branch with clear messages; they never push and never touch other branches.\n\n"
     "## Splitting work\n"
     "- One worker per independent feature/area. Give each worker the exact files/directories it owns.\n"
     "- Shared interfaces (types, APIs, schemas) are decided by the orchestrator first and written into the task.\n\n"
     "## Verification\n"
     "- Workers run the project's build and the relevant tests before reporting, and include the commands + results in their report.\n\n"
     "## Merging\n"
     "- When a worker reports done, the orchestrator reviews its diff (`git diff main...orch/<branch>`), then merges it into the main "
     "working tree (`git merge --no-ff`), resolving conflicts itself.\n"
     "- After merging all workers, build and run the full test suite once more, then summarize for the user.\n"},
    {"builtin-ownership",
     "Same checkout, strict file ownership",
     "Workers share the main checkout but each owns a disjoint set of files.",
     "## Where to work\n"
     "- All workers work directly in the main checkout. Before spawning, assign each worker a disjoint set of files/directories.\n"
     "- A worker must not edit files outside its set; if it needs a change elsewhere it asks the owner (send_message) or the orchestrator.\n\n"
     "## Coordination\n"
     "- Interface changes are announced to affected siblings with send_message before they are made.\n"
     "- No git commits by workers; the orchestrator commits once everything builds.\n\n"
     "## Verification\n"
     "- Each worker builds/tests its area; the orchestrator runs the full build + tests at the end.\n"},
    {"builtin-review",
     "Implement → independent review",
     "Workers implement; a separate reviewer agent checks each change before it is accepted.",
     "## Flow\n"
     "1. Spawn implementation workers (worktree isolation) for each task.\n"
     "2. When a worker reports done, spawn a reviewer (prefer a different engine/model than the implementer) whose task is to review "
     "that worker's branch for bugs, missing tests and style issues and to report findings with file:line references. Reviewers do not edit code.\n"
     "3. Send the findings to the implementer with send_message; repeat until the reviewer has no blocking findings.\n"
     "4. Merge the branch, run the full test suite, report to the user.\n"},
};

QString slug(const QString &s)
{
    QString out = s.toLower();
    out.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    out = out.mid(0, 40);
    while (out.startsWith(QLatin1Char('-')))
        out.remove(0, 1);
    while (out.endsWith(QLatin1Char('-')))
        out.chop(1);
    return out.isEmpty() ? QStringLiteral("agent") : out;
}

// Blocking: only call from worker threads (Workspace::runGitJob / QtConcurrent).
QString runGit(const QString &dir, const QStringList &args, int *exitCode = nullptr, QString *err = nullptr, int timeoutMs = 120000)
{
    QProcess p;
    QString program;
    QStringList boxArgs;
    QProcessEnvironment env;
    // A repository a basebox box can write runs its git in the box: its config could make git run anything (Boxes.h).
    if (Boxes::wrapGit(dir, args, &program, &boxArgs, &env)) {
        p.setProcessEnvironment(env);
        p.setWorkingDirectory(QDir::homePath());
        p.setStandardInputFile(QProcess::nullDevice());
        p.start(program, boxArgs);
    } else if (BoxFs::boxControlled(dir)) {
        // A box's folder we can't run its git in (a box basebox no longer lists): never the host's git there.
        if (exitCode)
            *exitCode = -1;
        if (err)
            *err = QStringLiteral("%1 belongs to a basebox box that isn't available").arg(dir);
        return {};
    } else {
        p.setWorkingDirectory(dir);
        p.start(QStringLiteral("git"), args);
    }
    const bool finished = p.waitForFinished(timeoutMs);
    if (!finished || p.exitStatus() != QProcess::NormalExit) {
        // A timeout is a failure, never success (Qt reports exit code 0 for an unfinished process).
        if (p.state() != QProcess::NotRunning) {
            p.terminate();
            if (!p.waitForFinished(3000))
                p.kill();
        }
        if (exitCode)
            *exitCode = -1;
        if (err)
            *err = finished ? QStringLiteral("git crashed") : QStringLiteral("git timed out after %1 s").arg(timeoutMs / 1000);
        return {};
    }
    if (exitCode)
        *exitCode = p.exitCode();
    if (err)
        *err = QString::fromUtf8(p.readAllStandardError()).trimmed();
    return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
}

// `child` is inside `dir` (after resolving `..` and symlinks).
bool isInsideDir(const QString &child, const QString &dir)
{
    const QString c = QFileInfo(child).canonicalFilePath().isEmpty() ? QDir::cleanPath(child) : QFileInfo(child).canonicalFilePath();
    const QString d = QFileInfo(dir).canonicalFilePath().isEmpty() ? QDir::cleanPath(dir) : QFileInfo(dir).canonicalFilePath();
    return c.startsWith(d + QLatin1Char('/'));
}

// Ids we generate for experts/workflows: lowercase slug with dashes.
bool validId(const QString &id)
{
    static const QRegularExpression re(QStringLiteral("^[a-z0-9][a-z0-9-]{0,80}$"));
    return re.match(id).hasMatch();
}

// The git directory of a checkout: `.git` itself, or where a `.git` file (linked worktree, submodule) points.
QString gitDirOf(const QString &root)
{
    const QString dotGit = root + QStringLiteral("/.git");
    // BoxFs: in a box's folder, a .git (or what it names) that leads out of the box is no git directory of ours.
    if (BoxFs::isDir(dotGit))
        return dotGit;
    const QString line = QString::fromUtf8(BoxFs::readAll(dotGit, 4096)).section(QLatin1Char('\n'), 0, 0).trimmed();
    if (!line.startsWith(QLatin1String("gitdir: ")))
        return {};
    const QString dir = QDir::cleanPath(QDir(root).absoluteFilePath(line.mid(8)));
    const QString boxDir = Boxes::boxFolderFor(root);
    return boxDir.isEmpty() || dir == boxDir || dir.startsWith(boxDir + QLatin1Char('/')) ? dir : QString();
}

// Worktree paths by branch name, from `git worktree list --porcelain`.
QHash<QString, QString> worktreesByBranch(const QString &root)
{
    QHash<QString, QString> worktrees;
    QString current;
    for (const QString &line : runGit(root, {QStringLiteral("worktree"), QStringLiteral("list"), QStringLiteral("--porcelain")}).split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1String("worktree ")))
            current = line.mid(9);
        else if (line.startsWith(QLatin1String("branch refs/heads/")))
            worktrees.insert(line.mid(18), current);
    }
    return worktrees;
}

// App-managed worktrees get a "<worktree>.repo" file next to them naming their repository, so the
// repository is still known (to prune its metadata) after the worktree directory was deleted.
QString repoMarker(const QString &worktree)
{
    return QDir::cleanPath(worktree) + QStringLiteral(".repo");
}

// `git worktree remove` for the worktree at `path`; when its directory is gone, prune the stale
// metadata of its repository instead (from the marker, else `knownRepos`). Thread-safe.
// Returns an error, empty on success.
QString removeWorktreeAt(const QString &path, QStringList knownRepos, bool force)
{
    int code = 0;
    QString err;
    const QString box = Boxes::boxForPath(path);
    if (!box.isEmpty() && !BoxFs::isDir(path)) {
        // A box's worktree that is gone: prune its repository (in the box), no marker files there.
        for (const QString &repo : std::as_const(knownRepos))
            if (!repo.isEmpty() && Boxes::boxForPath(repo) == box)
                runGit(repo, {QStringLiteral("worktree"), QStringLiteral("prune")});
        return {};
    }
    if (box.isEmpty() && !QFileInfo(path).isDir()) {
        QFile marker(repoMarker(path));
        if (marker.open(QIODevice::ReadOnly))
            knownRepos.prepend(QString::fromUtf8(marker.readAll()).trimmed());
        for (const QString &repo : std::as_const(knownRepos))
            if (!repo.isEmpty() && QFileInfo::exists(repo + QStringLiteral("/.git")))
                runGit(repo, {QStringLiteral("worktree"), QStringLiteral("prune")});
        QFile::remove(repoMarker(path));
        return {};
    }
    const QString top = runGit(path, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel")}, &code, &err);
    if (code != 0 || top.isEmpty())
        return err.isEmpty() ? QStringLiteral("%1 is not a git worktree").arg(path) : err;
    // The main repository owns the worktree list: run `worktree remove` from there.
    QString common = runGit(path, {QStringLiteral("rev-parse"), QStringLiteral("--git-common-dir")}, &code, &err);
    if (code != 0 || common.isEmpty())
        return err.isEmpty() ? QStringLiteral("git rev-parse --git-common-dir failed") : err;
    common = QDir::cleanPath(QDir(path).absoluteFilePath(common));
    const QString repo = QFileInfo(common).fileName() == QLatin1String(".git") ? QFileInfo(common).path() : common;
    // git in a box answers for the box: the repository it names must be the box's too, never one of the host's.
    if (!box.isEmpty() && (Boxes::boxForPath(repo) != box || Boxes::boxForPath(top) != box))
        return QStringLiteral("%1 doesn't belong to box %2's repositories").arg(path, box);
    QStringList args{QStringLiteral("worktree"), QStringLiteral("remove")};
    if (force)
        args << QStringLiteral("--force");
    args << top;
    runGit(repo, args, &code, &err);
    if (code != 0)
        return err.isEmpty() ? QStringLiteral("git worktree remove failed") : err;
    QFile::remove(repoMarker(path));
    QFile::remove(repoMarker(top));
    return {};
}

struct DeleteResult {
    QString error;
    QString removedWorktree;
};

// Delete an orch/* branch and its worktree. Thread-safe.
DeleteResult deleteBranchIn(const QString &root, const QString &branch, bool force)
{
    DeleteResult r;
    const QString wt = worktreesByBranch(root).value(branch);
    if (!wt.isEmpty()) {
        r.error = removeWorktreeAt(wt, {root}, force);
        if (!r.error.isEmpty())
            return r;
        r.removedWorktree = wt;
    }
    int code = 0;
    runGit(root, {QStringLiteral("branch"), force ? QStringLiteral("-D") : QStringLiteral("-d"), branch}, &code, &r.error);
    if (code == 0)
        r.error.clear();
    else if (r.error.isEmpty())
        r.error = QStringLiteral("git branch -d failed");
    return r;
}

// Carry out a planWorktree() plan: `git worktree add -b <branch>`. Thread-safe.
QVariantMap runWorktreePlan(QVariantMap plan)
{
    const QString worktree = plan.value(QStringLiteral("worktree")).toString();
    int code = 0;
    QString err;
    if (plan.value(QStringLiteral("boxed")).toBool()) {
        // In the box's repository (the host creates nothing in a box's folder): .orchestrator/ ignores itself.
        QString program;
        QStringList args;
        QProcessEnvironment env;
        if (Boxes::wrapIn(plan.value(QStringLiteral("top")).toString(),
                          {QStringLiteral("sh"), QStringLiteral("-c"),
                           QStringLiteral("mkdir -p .orchestrator/worktrees && { [ -e .orchestrator/.gitignore ] || printf '*\\n' > .orchestrator/.gitignore; }")},
                          &program, &args, &env)) {
            QProcess p;
            p.setProcessEnvironment(env);
            p.setStandardInputFile(QProcess::nullDevice());
            p.start(program, args);
            p.waitForFinished(60000);
        }
    } else {
        QDir().mkpath(QFileInfo(worktree).path());
    }
    runGit(plan.value(QStringLiteral("top")).toString(),
           {QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-b"), plan.value(QStringLiteral("branch")).toString(), worktree,
            QStringLiteral("HEAD")},
           &code, &err);
    if (code != 0) {
        QFile::remove(repoMarker(worktree));
        plan[QStringLiteral("ok")] = false;
        plan[QStringLiteral("error")] = err.isEmpty() ? QStringLiteral("git worktree add failed") : err;
    }
    return plan;
}

// Call a QML callback (if any) with the given arguments, logging exceptions it throws.
void callBack(const QJSValue &callback, const QJSValueList &args)
{
    if (!callback.isCallable())
        return;
    const QJSValue r = callback.call(args);
    if (r.isError())
        qWarning("Workspace callback failed: %s", qPrintable(r.toString()));
}

} // namespace

template<typename Work, typename Done>
void Workspace::runGitJob(Work work, Done done)
{
    using R = std::invoke_result_t<Work>;
    // The watcher is our child: if we are destroyed first, the job still finishes but `done` never runs.
    auto *watcher = new QFutureWatcher<R>(this);
    connect(watcher, &QFutureWatcher<R>::finished, this, [watcher, done = std::move(done)]() mutable {
        done(watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run(m_gitPool, std::move(work)));
}

Workspace::Workspace(AppController *app)
    : QObject(app)
    , m_app(app)
    , m_gitPool(new QThreadPool(this))
{
    // Mutating git commands run one at a time, so concurrent jobs never race on a repo's locks.
    m_gitPool->setMaxThreadCount(1);
    m_refresh = new QTimer(this);
    m_refresh->setSingleShot(true);
    m_refresh->setInterval(300);
    connect(m_refresh, &QTimer::timeout, this, &Workspace::refreshProjects);
    loadWorkflows();
    loadExperts();
    loadProducts();
    watchScreenshots();
    scheduleRefresh();
}

QString Workspace::dataDir(const QString &sub) const
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/.local/share/Orchestrator");
    const QString dir = base + QLatin1Char('/') + sub;
    QDir().mkpath(dir);
    return dir;
}

// ---------------------------------------------------------------------------
// Projects
// ---------------------------------------------------------------------------

QString Workspace::projectFor(const QString &dirIn) const
{
    if (dirIn.isEmpty())
        return {};
    const QString dir = QDir::cleanPath(dirIn);
    if (m_rootCache.contains(dir))
        return m_rootCache.value(dir);
    // In a basebox box's folder the project stays in that folder, whatever the box wrote there (a .git file naming
    // another repository can't make its agents another project's); worktrees of the app are in the repository.
    if (const QString boxDir = Boxes::boxFolderFor(dir); !boxDir.isEmpty()) {
        QString root = dir;
        const qsizetype wt = dir.indexOf(QStringLiteral("/.orchestrator/worktrees/"));
        if (wt > 0 && (dir.left(wt) == boxDir || dir.left(wt).startsWith(boxDir + QLatin1Char('/')))) {
            root = dir.left(wt);
        } else {
            for (QString d = dir;; d = QFileInfo(d).path()) {
                if (BoxFs::exists(d + QStringLiteral("/.git"))) {
                    root = d;
                    break;
                }
                if (d == boxDir || !d.startsWith(boxDir))
                    break;
            }
        }
        m_rootCache.insert(dir, root);
        return root;
    }
    // App-managed worktree (<worktrees>/<repo>/<tag>/…): its marker names the repository, even
    // before git has created the directory or after it was deleted.
    const QString wtBase = dataDir(QStringLiteral("worktrees"));
    if (dir.startsWith(wtBase + QLatin1Char('/'))) {
        const QStringList parts = dir.mid(wtBase.size() + 1).split(QLatin1Char('/'));
        QFile marker(parts.size() >= 2 ? repoMarker(wtBase + QLatin1Char('/') + parts.at(0) + QLatin1Char('/') + parts.at(1)) : QString());
        const QString repo = marker.open(QIODevice::ReadOnly) ? QString::fromUtf8(marker.readAll()).trimmed() : QString();
        if (!repo.isEmpty()) {
            m_rootCache.insert(dir, repo);
            return repo;
        }
    }
    QString root = dir;
    for (QDir d(dir);; ) {
        if (QFileInfo::exists(d.filePath(QStringLiteral(".git")))) {
            root = d.absolutePath();
            break;
        }
        if (!d.cdUp())
            break;
    }
    // Agents working in an app-managed worktree belong to the original repo.
    if (root.startsWith(wtBase)) {
        QFile gitFile(root + QStringLiteral("/.git"));
        if (gitFile.open(QIODevice::ReadOnly)) {
            const QString line = QString::fromUtf8(gitFile.readAll()).trimmed(); // gitdir: <repo>/.git/worktrees/<n>
            const int i = line.indexOf(QStringLiteral("/.git/worktrees/"));
            if (line.startsWith(QLatin1String("gitdir: ")) && i > 0)
                root = line.mid(8, i - 8);
        }
    }
    m_rootCache.insert(dir, root);
    return root;
}

QString Workspace::gitBranch(const QString &dir) const
{
    const QString gitDir = gitDirOf(projectFor(dir));
    if (gitDir.isEmpty())
        return {};
    const QString h = QString::fromUtf8(BoxFs::readAll(gitDir + QStringLiteral("/HEAD"), 4096)).trimmed().section(QLatin1Char('\n'), 0, 0);
    return h.startsWith(QLatin1String("ref: refs/heads/")) ? h.mid(16) : h.left(8);
}

void Workspace::scheduleRefresh()
{
    m_refresh->start();
}

void Workspace::refreshProjects()
{
    struct P { int agents = 0, busy = 0, waiting = 0; };
    QHash<QString, P> counts;
    QStringList order;
    for (Agent *a : m_app->agents()->agents()) {
        const QString root = a->projectPath();
        if (!counts.contains(root))
            order << root;
        P &p = counts[root];
        ++p.agents;
        if (a->status() == QLatin1String("busy") || a->status() == QLatin1String("starting"))
            ++p.busy;
        if (a->status() == QLatin1String("waiting"))
            ++p.waiting;
    }
    const QStringList pinned = m_app->setting(QStringLiteral("projects/pinned")).toStringList();
    for (const QString &p : pinned)
        if (!counts.contains(p)) {
            counts.insert(p, {});
            order << p;
        }

    QVariantList out;
    for (const QString &path : std::as_const(order)) {
        if (path.isEmpty())
            continue;
        const P &p = counts.value(path);
        const bool isGit = QFileInfo::exists(path + QStringLiteral("/.git"));
        out << QVariantMap{{QStringLiteral("path"), path},
                           {QStringLiteral("name"), m_app->boxes()->nameFor(path).isEmpty() ? QFileInfo(path).fileName() : m_app->boxes()->nameFor(path)},
                           {QStringLiteral("isGit"), isGit},
                           {QStringLiteral("branch"), isGit ? gitBranch(path) : QString()},
                           {QStringLiteral("agentCount"), p.agents},
                           {QStringLiteral("busyCount"), p.busy},
                           {QStringLiteral("waitingCount"), p.waiting},
                           {QStringLiteral("hasContext"), QFileInfo(contextFile(path)).size() > 0},
                           {QStringLiteral("hasDefaults"), !projectDefaults(path).isEmpty()},
                           {QStringLiteral("pinned"), pinned.contains(path)}};
    }
    if (out != m_projects) {
        m_projects = out;
        emit projectsChanged();
    }
}

void Workspace::pinProject(const QString &pathIn)
{
    QString path = pathIn.startsWith(QLatin1Char('~')) ? QDir::homePath() + pathIn.mid(1) : pathIn;
    path = projectFor(path);
    QStringList pinned = m_app->setting(QStringLiteral("projects/pinned")).toStringList();
    if (!pinned.contains(path)) {
        pinned << path;
        m_app->setSetting(QStringLiteral("projects/pinned"), pinned);
    }
    refreshProjects();
}

void Workspace::unpinProject(const QString &path)
{
    QStringList pinned = m_app->setting(QStringLiteral("projects/pinned")).toStringList();
    pinned.removeAll(path);
    m_app->setSetting(QStringLiteral("projects/pinned"), pinned);
    refreshProjects();
}

QString Workspace::contextFile(const QString &projectPath) const
{
    const QString hash = QString::fromLatin1(hashing::sha1(projectPath.toUtf8()).toHex().left(16));
    return dataDir(QStringLiteral("projects")) + QStringLiteral("/%1-%2.md").arg(slug(QFileInfo(projectPath).fileName()), hash);
}

QString Workspace::projectContext(const QString &path) const
{
    QFile f(contextFile(projectFor(path)));
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

void Workspace::setProjectContext(const QString &path, const QString &markdown)
{
    QString err;
    if (!AgentUtil::writeFileAtomic(contextFile(projectFor(path)), markdown.toUtf8(), &err))
        emit m_app->notify(QStringLiteral("Couldn't save the project context"), err, {}, QStringLiteral("error"));
    refreshProjects();
}

QString Workspace::contextPromptFor(const QString &cwd) const
{
    const QString root = projectFor(cwd);
    const QString ctx = projectContext(root).trimmed();
    if (ctx.isEmpty())
        return {};
    return QStringLiteral("# Project context (%1)\nShared notes from the user for every agent working in this project:\n\n%2")
        .arg(QFileInfo(root).fileName(), ctx);
}

// ---------------------------------------------------------------------------
// Workflows
// ---------------------------------------------------------------------------

void Workspace::loadWorkflows()
{
    QVariantList list;
    QDirIterator it(dataDir(QStringLiteral("workflows")), {QStringLiteral("*.md")}, QDir::Files);
    QList<QVariantMap> user;
    while (it.hasNext()) {
        const QString path = it.next();
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QString text = QString::fromUtf8(f.readAll());
        // front matter: ---\nname: …\ndescription: …\n---\nbody
        QVariantMap w;
        w[QStringLiteral("id")] = QFileInfo(path).completeBaseName();
        QString body = text;
        if (text.startsWith(QLatin1String("---\n"))) {
            const int end = text.indexOf(QLatin1String("\n---\n"), 4);
            if (end > 0) {
                for (const QString &line : text.mid(4, end - 4).split(QLatin1Char('\n'))) {
                    const int c = line.indexOf(QLatin1Char(':'));
                    if (c > 0)
                        w[line.left(c).trimmed()] = line.mid(c + 1).trimmed();
                }
                body = text.mid(end + 5);
            }
        }
        w[QStringLiteral("body")] = body.trimmed();
        w[QStringLiteral("builtin")] = false;
        w[QStringLiteral("updatedAt")] = QFileInfo(path).lastModified();
        if (w.value(QStringLiteral("name")).toString().isEmpty())
            w[QStringLiteral("name")] = w.value(QStringLiteral("id"));
        user << w;
    }
    std::sort(user.begin(), user.end(), [](const QVariantMap &a, const QVariantMap &b) {
        return a.value(QStringLiteral("updatedAt")).toDateTime() > b.value(QStringLiteral("updatedAt")).toDateTime();
    });
    for (const auto &w : user)
        list << w;
    for (const auto &b : kBuiltins)
        list << QVariantMap{{QStringLiteral("id"), QString::fromLatin1(b.id)},
                            {QStringLiteral("name"), QString::fromUtf8(b.name)},
                            {QStringLiteral("description"), QString::fromUtf8(b.description)},
                            {QStringLiteral("body"), QString::fromUtf8(b.body)},
                            {QStringLiteral("builtin"), true},
                            {QStringLiteral("updatedAt"), QDateTime()}};
    m_workflows = list;
    emit workflowsChanged();
}

QVariantMap Workspace::workflow(const QString &id) const
{
    for (const QVariant &v : m_workflows)
        if (v.toMap().value(QStringLiteral("id")).toString() == id)
            return v.toMap();
    return {};
}

QString Workspace::saveWorkflow(const QVariantMap &w)
{
    QString id = w.value(QStringLiteral("id")).toString();
    const QString name = w.value(QStringLiteral("name")).toString().trimmed();
    if (id.isEmpty() || id.startsWith(QLatin1String("builtin-")) || !validId(id))
        id = slug(name.isEmpty() ? QStringLiteral("workflow") : name) + QLatin1Char('-') + QUuid::createUuid().toString(QUuid::Id128).left(6);
    QString desc = w.value(QStringLiteral("description")).toString().simplified();
    QString err;
    if (!AgentUtil::writeFileAtomic(dataDir(QStringLiteral("workflows")) + QLatin1Char('/') + id + QStringLiteral(".md"),
                                    QStringLiteral("---\nname: %1\ndescription: %2\n---\n%3\n")
                                        .arg(name.simplified(), desc, w.value(QStringLiteral("body")).toString().trimmed())
                                        .toUtf8(),
                                    &err)) {
        emit m_app->notify(QStringLiteral("Couldn't save the workflow"), err, {}, QStringLiteral("error"));
        return {};
    }
    loadWorkflows();
    return id;
}

void Workspace::deleteWorkflow(const QString &id)
{
    if (id.startsWith(QLatin1String("builtin-")) || !validId(id))
        return;
    QFile::remove(dataDir(QStringLiteral("workflows")) + QLatin1Char('/') + id + QStringLiteral(".md"));
    loadWorkflows();
}

QString Workspace::workflowPrompt(const QString &workflowId, const QString &role) const
{
    if (workflowId.isEmpty())
        return {};
    const QVariantMap w = workflow(workflowId);
    if (w.isEmpty())
        return {};
    const QString who = role == QLatin1String("orchestrator")
                            ? QStringLiteral("You are responsible for running the team according to it, and for passing the relevant parts on to workers in their tasks.")
                            : QStringLiteral("Follow the parts that apply to you as a worker.");
    return QStringLiteral("# Team workflow: %1\nThe user defined how this team works. %2\n\n%3")
        .arg(w.value(QStringLiteral("name")).toString(), who, w.value(QStringLiteral("body")).toString());
}

QObject *Workspace::startWorkflowBuilder(const QString &engine, const QString &model, const QString &projectPath,
                                         const QString &goal, const QString &workflowId)
{
    QVariantMap opts{{QStringLiteral("engine"), engine.isEmpty() ? QStringLiteral("claude") : engine},
                     {QStringLiteral("role"), QStringLiteral("workflow-builder")},
                     {QStringLiteral("name"), QStringLiteral("workflow builder")},
                     {QStringLiteral("cwd"), projectPath.isEmpty() ? m_app->defaultCwd() : projectPath},
                     {QStringLiteral("model"), model},
                     // CC's plan mode drives the model towards writing a plan + ExitPlanMode; default mode
                     // allows reading and asks before any write, which is what we want here.
                     {QStringLiteral("permissionMode"), EngineCatalog::isClaudeCode(engine) || engine.isEmpty() ? QStringLiteral("default") : QStringLiteral("plan")}};
    QString prompt = QStringLiteral("Help me build a workflow for my agent team.");
    if (!workflowId.isEmpty()) {
        const QVariantMap w = workflow(workflowId);
        prompt = QStringLiteral("Help me refine my workflow \"%1\" (id %2). Current text:\n\n%3")
                     .arg(w.value(QStringLiteral("name")).toString(), workflowId, w.value(QStringLiteral("body")).toString());
    }
    if (!goal.trimmed().isEmpty())
        prompt += QStringLiteral("\n\nWhat I want: ") + goal.trimmed();
    opts[QStringLiteral("prompt")] = prompt;
    return m_app->createAgent(opts);
}

// ---------------------------------------------------------------------------
// Worktrees
// ---------------------------------------------------------------------------

QVariantMap Workspace::planWorktree(const QString &cwdIn, const QString &name)
{
    const QString cwd = QDir::cleanPath(cwdIn);
    // The checkout's top level: the nearest directory with a .git (a directory, or a file in linked worktrees).
    QString top;
    for (QDir d(cwd);;) {
        if (QFileInfo::exists(d.filePath(QStringLiteral(".git")))) {
            top = d.absolutePath();
            break;
        }
        if (!d.cdUp())
            break;
    }
    if (top.isEmpty())
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("%1 is not inside a git repository").arg(cwd)}};
    // Resolve symlinks on both sides before taking the relative path.
    const QString canonicalCwd = QFileInfo(cwd).canonicalFilePath().isEmpty() ? cwd : QFileInfo(cwd).canonicalFilePath();
    const QString rel = QDir(QFileInfo(top).canonicalFilePath().isEmpty() ? top : QFileInfo(top).canonicalFilePath()).relativeFilePath(canonicalCwd);
    const QString tag = slug(name) + QLatin1Char('-') + QUuid::createUuid().toString(QUuid::Id128).left(5);
    const QString repo = projectFor(cwd);
    // A basebox box's repository keeps its worktrees inside (the box sees them at the same path), in .orchestrator/.
    const bool boxed = !Boxes::boxForPath(top).isEmpty();
    const QString worktree = boxed ? repo + QStringLiteral("/.orchestrator/worktrees/") + tag
                                   : dataDir(QStringLiteral("worktrees/") + slug(QFileInfo(top).fileName())) + QLatin1Char('/') + tag;
    // The repository the worktree belongs to (the main one, if cwd is itself in a linked worktree), recorded
    // next to the worktree at once: the agent's project is known before git has created the directory.
    if (!boxed)
        AgentUtil::writeFileAtomic(repoMarker(worktree), repo.toUtf8());
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("boxed"), boxed},
            {QStringLiteral("top"), top},
            {QStringLiteral("repo"), repo},
            {QStringLiteral("branch"), QStringLiteral("orch/") + tag},
            {QStringLiteral("worktree"), worktree},
            {QStringLiteral("path"), rel.isEmpty() || rel == QLatin1String(".") || rel.startsWith(QLatin1String("..")) ? worktree : QDir(worktree).filePath(rel)}};
}

void Workspace::createWorktree(const QVariantMap &plan, std::function<void(const QVariantMap &)> done)
{
    if (!plan.value(QStringLiteral("ok")).toBool()) {
        done(plan);
        return;
    }
    runGitJob([plan] { return runWorktreePlan(plan); }, [this, done](const QVariantMap &r) {
        m_rootCache.clear();
        done(r);
    });
}

void Workspace::createWorktree(const QString &cwd, const QString &name, std::function<void(const QVariantMap &)> done)
{
    createWorktree(planWorktree(cwd, name), std::move(done));
}

void Workspace::forgetWorktrees(const QStringList &paths)
{
    for (Agent *a : m_app->agents()->agents())
        if (!a->worktreePath().isEmpty() && paths.contains(a->worktreePath()))
            a->clearWorktree();
    m_rootCache.clear();
}

void Workspace::removeWorktree(const QString &worktreePath, bool force, ErrorCallback done)
{
    // Repos whose stale metadata to prune if the directory is already gone.
    QStringList repos{projectFor(worktreePath)};
    for (Agent *a : m_app->agents()->agents())
        if (a->worktreePath() == worktreePath)
            repos << a->projectPath();
    for (const QVariant &p : std::as_const(m_projects))
        repos << p.toMap().value(QStringLiteral("path")).toString();
    repos.removeDuplicates();
    runGitJob([worktreePath, repos, force] { return removeWorktreeAt(worktreePath, repos, force); },
              [this, worktreePath, done](const QString &err) {
                  if (err.isEmpty())
                      forgetWorktrees({worktreePath});
                  done(err);
              });
}

QVariantList Workspace::gitBranches(const QString &root)
{
    QVariantList out;
    int code = 0;
    // One for-each-ref with ahead-behind (git >= 2.41) instead of a rev-list per branch.
    QString refs = runGit(root, {QStringLiteral("for-each-ref"), QStringLiteral("--sort=-committerdate"),
                                 QStringLiteral("--format=%(refname:short)%09%(committerdate:unix)%09%(ahead-behind:HEAD)%09%(subject)"),
                                 QStringLiteral("refs/heads/orch/")}, &code);
    const bool aheadBehind = code == 0;
    if (!aheadBehind)
        refs = runGit(root, {QStringLiteral("for-each-ref"), QStringLiteral("--sort=-committerdate"),
                             QStringLiteral("--format=%(refname:short)%09%(committerdate:unix)%09-%09%(subject)"),
                             QStringLiteral("refs/heads/orch/")}, &code);
    if (code != 0 || refs.isEmpty())
        return out;
    const QHash<QString, QString> worktrees = worktreesByBranch(root);
    for (const QString &line : refs.split(QLatin1Char('\n'))) {
        const QStringList f = line.split(QLatin1Char('\t'));
        if (f.size() < 4)
            continue;
        const QString branch = f.at(0);
        int ahead = 0;  // commits on branch not on HEAD
        int behind = 0; // commits on HEAD not on branch
        if (aheadBehind) {
            const QStringList ab = f.at(2).split(QLatin1Char(' '));
            ahead = ab.value(0).toInt();
            behind = ab.value(1).toInt();
        } else {
            const QStringList counts = runGit(root, {QStringLiteral("rev-list"), QStringLiteral("--left-right"), QStringLiteral("--count"),
                                                     QStringLiteral("HEAD...") + branch}).split(QLatin1Char('\t'));
            behind = counts.value(0).toInt();
            ahead = counts.value(1).toInt();
        }
        out << QVariantMap{{QStringLiteral("branch"), branch},
                           {QStringLiteral("ahead"), ahead},
                           {QStringLiteral("behind"), behind},
                           {QStringLiteral("merged"), ahead == 0},
                           {QStringLiteral("lastCommit"), QDateTime::fromSecsSinceEpoch(f.at(1).toLongLong())},
                           {QStringLiteral("subject"), f.mid(3).join(QLatin1Char('\t'))},
                           {QStringLiteral("worktreePath"), worktrees.value(branch)}};
    }
    return out;
}

QVariantList Workspace::attachAgents(QVariantList list) const
{
    for (QVariant &v : list) {
        QVariantMap m = v.toMap();
        for (Agent *a : m_app->agents()->agents())
            if (a->worktreeBranch() == m.value(QStringLiteral("branch")).toString()) {
                m[QStringLiteral("agentId")] = a->id();
                m[QStringLiteral("agentName")] = a->name();
            }
        v = m;
    }
    return list;
}

QVariantList Workspace::branches(const QString &projectPath) const
{
    return attachAgents(gitBranches(projectFor(projectPath)));
}

void Workspace::refreshBranches(const QString &projectPath)
{
    const QString root = projectFor(projectPath);
    auto *watcher = new QFutureWatcher<QVariantList>(this);
    connect(watcher, &QFutureWatcher<QVariantList>::finished, this, [this, watcher, projectPath] {
        emit branchesReady(projectPath, attachAgents(watcher->result()));
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([root] { return gitBranches(root); }));
}

void Workspace::mergeBranch(const QString &projectPath, const QString &branch, std::function<void(const QString &, bool)> done)
{
    if (!branch.startsWith(QLatin1String("orch/"))) {
        done(QStringLiteral("Only agent branches (orch/*) can be merged from here."), false);
        return;
    }
    const QString root = projectFor(projectPath);
    runGitJob(
        [root, branch]() -> QString {
            int code = 0;
            QString err;
            // `.git` may be a file (linked worktree, submodule): ask git where MERGE_HEAD lives.
            const QString mergeHead = QDir(root).absoluteFilePath(
                runGit(root, {QStringLiteral("rev-parse"), QStringLiteral("--git-path"), QStringLiteral("MERGE_HEAD")}));
            if (QFileInfo::exists(mergeHead))
                return QStringLiteral("A merge is already in progress in %1 — finish or abort it first.").arg(root);
            const QString out = runGit(root, {QStringLiteral("merge"), QStringLiteral("--no-edit"), branch}, &code, &err);
            if (code == 0)
                return {};
            // Only undo the merge we just started (it stopped on conflicts).
            if (QFileInfo::exists(mergeHead))
                runGit(root, {QStringLiteral("merge"), QStringLiteral("--abort")});
            const QString msg = (err + QLatin1Char('\n') + out).trimmed();
            return msg.isEmpty() ? QStringLiteral("git merge failed") : msg;
        },
        [this, root, branch, done](const QString &err) {
            if (!err.isEmpty()) {
                done(err, false);
                return;
            }
            // Tidy up: the merged branch and its worktree are no longer needed (unless an agent still works there).
            bool busy = false;
            for (Agent *a : m_app->agents()->agents())
                if (a->worktreeBranch() == branch && a->isBusy())
                    busy = true;
            if (busy || !m_app->setting(QStringLiteral("worktrees/autoCleanup"), true).toBool()) {
                done({}, false);
                return;
            }
            deleteBranch(root, branch, false, [done](const QString &deleteErr) { done({}, deleteErr.isEmpty()); });
        });
}

void Workspace::deleteBranch(const QString &projectPath, const QString &branch, bool force, ErrorCallback done)
{
    if (!branch.startsWith(QLatin1String("orch/"))) {
        done(QStringLiteral("Only agent branches (orch/*) can be deleted from here."));
        return;
    }
    const QString root = projectFor(projectPath);
    runGitJob([root, branch, force] { return deleteBranchIn(root, branch, force); }, [this, done](const DeleteResult &r) {
        if (!r.removedWorktree.isEmpty())
            forgetWorktrees({r.removedWorktree});
        done(r.error);
    });
}

void Workspace::cleanupMerged(const QString &projectPath, std::function<void(const QVariantMap &)> done)
{
    const QString root = projectFor(projectPath);
    runGitJob([root] { return gitBranches(root); }, [this, root, done](const QVariantList &list) {
        QStringList toDelete;
        QVariantList skipped;
        for (const QVariant &v : attachAgents(list)) {
            const QVariantMap b = v.toMap();
            if (!b.value(QStringLiteral("merged")).toBool())
                continue;
            const QString branch = b.value(QStringLiteral("branch")).toString();
            Agent *owner = m_app->agentById(b.value(QStringLiteral("agentId")).toString());
            if (owner && owner->isBusy())
                skipped << QVariantMap{{QStringLiteral("branch"), branch}, {QStringLiteral("reason"), QStringLiteral("%1 is still working in it").arg(owner->name())}};
            else
                toDelete << branch;
        }
        runGitJob(
            [root, toDelete] {
                QList<std::pair<QString, DeleteResult>> results;
                for (const QString &branch : toDelete)
                    results.append({branch, deleteBranchIn(root, branch, false)});
                return results;
            },
            [this, skipped, done](const QList<std::pair<QString, DeleteResult>> &results) {
                QVariantList removed, skip = skipped;
                QStringList worktrees;
                for (const auto &[branch, r] : results) {
                    if (!r.removedWorktree.isEmpty())
                        worktrees << r.removedWorktree;
                    if (r.error.isEmpty())
                        removed << branch;
                    else
                        skip << QVariantMap{{QStringLiteral("branch"), branch}, {QStringLiteral("reason"), r.error}};
                }
                forgetWorktrees(worktrees);
                done({{QStringLiteral("removed"), removed}, {QStringLiteral("skipped"), skip}});
            });
    });
}

void Workspace::mergeBranch(const QString &projectPath, const QString &branch, const QJSValue &callback)
{
    mergeBranch(projectPath, branch, [callback](const QString &err, bool cleanedUp) { callBack(callback, {err, cleanedUp}); });
}

void Workspace::cleanupMerged(const QString &projectPath, const QJSValue &callback)
{
    cleanupMerged(projectPath, [this, callback](const QVariantMap &r) {
        // QML reached us through App.workspace, so we have a JS wrapper (and with it the engine).
        if (QJSEngine *engine = qjsEngine(this) ? qjsEngine(this) : qjsEngine(m_app))
            callBack(callback, {engine->toScriptValue(r)});
    });
}

void Workspace::deleteBranch(const QString &projectPath, const QString &branch, bool force, const QJSValue &callback)
{
    deleteBranch(projectPath, branch, force, [callback](const QString &err) { callBack(callback, {err}); });
}

void Workspace::removeWorktree(const QString &worktreePath, bool force, const QJSValue &callback)
{
    removeWorktree(worktreePath, force, [callback](const QString &err) { callBack(callback, {err}); });
}

// ---------------------------------------------------------------------------
// Experts
// ---------------------------------------------------------------------------

QString Workspace::expertDir(const QString &idIn) const
{
    const QString id = validId(idIn) ? idIn : QStringLiteral("invalid-id");
    return dataDir(QStringLiteral("experts")) + QLatin1Char('/') + id;
}

static QString readText(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

static bool writeText(const QString &path, const QString &text, QString *err = nullptr)
{
    return AgentUtil::writeFileAtomic(path, text.toUtf8(), err);
}

// AgentUtil::readJsonFile, telling the user when a file was damaged.
static QJsonDocument readJsonFile(const QString &path, AppController *app)
{
    QString problem;
    const QJsonDocument doc = AgentUtil::readJsonFile(path, &problem);
    if (!problem.isEmpty())
        emit app->notify(QStringLiteral("A data file was damaged"), problem, {}, QStringLiteral("error"));
    return doc;
}

// SKILL.md -> {name, description, body}
static QVariantMap parseSkill(const QString &text, const QString &fallbackName)
{
    QVariantMap m{{QStringLiteral("name"), fallbackName}, {QStringLiteral("description"), QString()}, {QStringLiteral("body"), text.trimmed()}};
    if (!text.startsWith(QLatin1String("---")))
        return m;
    const int end = text.indexOf(QLatin1String("\n---"), 3);
    if (end < 0)
        return m;
    QString key;
    QString desc;
    for (const QString &line : text.mid(3, end - 3).split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1String("name:")))
            m[QStringLiteral("name")] = line.mid(5).trimmed();
        else if (line.startsWith(QLatin1String("description:"))) {
            key = QStringLiteral("description");
            desc = line.mid(12).trimmed();
        } else if (key == QLatin1String("description") && line.startsWith(QLatin1Char(' ')))
            desc += QLatin1Char(' ') + line.trimmed();
        else
            key.clear();
    }
    desc = desc.trimmed();
    if (desc.size() >= 2 && ((desc.startsWith(QLatin1Char('"')) && desc.endsWith(QLatin1Char('"'))) || (desc.startsWith(QLatin1Char('\'')) && desc.endsWith(QLatin1Char('\'')))))
        desc = desc.mid(1, desc.size() - 2);
    m[QStringLiteral("description")] = desc;
    m[QStringLiteral("body")] = text.mid(text.indexOf(QLatin1Char('\n'), end + 1) + 1).trimmed();
    return m;
}

void Workspace::loadExperts()
{
    QList<QVariantMap> list;
    QDirIterator it(dataDir(QStringLiteral("experts")), QDir::Dirs | QDir::NoDotAndDotDot);
    while (it.hasNext()) {
        const QString dir = it.next();
        // saveExpert swaps skills/ in with two renames; finish an interrupted swap.
        if (!QFileInfo::exists(dir + QStringLiteral("/skills")) && QFileInfo::exists(dir + QStringLiteral("/.skills-old")))
            QDir().rename(dir + QStringLiteral("/.skills-old"), dir + QStringLiteral("/skills"));
        QJsonObject meta = readJsonFile(dir + QStringLiteral("/expert.json"), m_app).object();
        if (meta.isEmpty())
            continue;
        QVariantMap e = meta.toVariantMap();
        // Experts used to pin an engine, model and its settings; they work with any model now.
        for (const char *k : {"engine", "model", "tier", "permissionMode", "effort"})
            e.remove(QLatin1String(k));
        e[QStringLiteral("id")] = QFileInfo(dir).fileName();
        QStringList skills;
        QDirIterator sk(dir + QStringLiteral("/skills"), QDir::Dirs | QDir::NoDotAndDotDot);
        while (sk.hasNext())
            skills << QFileInfo(sk.next()).fileName();
        skills.sort();
        e[QStringLiteral("skills")] = skills;
        e[QStringLiteral("updatedAt")] = QFileInfo(dir + QStringLiteral("/expert.json")).lastModified();
        list << e;
    }
    std::sort(list.begin(), list.end(), [](const QVariantMap &a, const QVariantMap &b) {
        return a.value(QStringLiteral("name")).toString().compare(b.value(QStringLiteral("name")).toString(), Qt::CaseInsensitive) < 0;
    });
    m_experts.clear();
    for (const auto &e : list)
        m_experts << e;
    emit expertsChanged();
}

QVariantMap Workspace::expert(const QString &id) const
{
    QVariantMap e;
    for (const QVariant &v : m_experts)
        if (v.toMap().value(QStringLiteral("id")).toString() == id)
            e = v.toMap();
    if (e.isEmpty())
        return e;
    const QString dir = expertDir(id);
    e[QStringLiteral("prompt")] = readText(dir + QStringLiteral("/PROMPT.md")).trimmed();
    QVariantList skills;
    for (const QString &name : e.value(QStringLiteral("skills")).toStringList())
        skills << parseSkill(readText(dir + QStringLiteral("/skills/%1/SKILL.md").arg(name)), name);
    e[QStringLiteral("skillDetails")] = skills;
    return e;
}

QString Workspace::expertPrompt(const QString &id) const
{
    return id.isEmpty() ? QString() : readText(expertDir(id) + QStringLiteral("/PROMPT.md")).trimmed();
}

bool Workspace::expertHasSkills(const QString &id) const
{
    return !id.isEmpty() && !QDir(expertDir(id) + QStringLiteral("/skills")).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty();
}

QString Workspace::saveExpert(const QVariantMap &e)
{
    const QString name = e.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty())
        return {};
    QString id = e.value(QStringLiteral("id")).toString();
    if (!validId(id))
        id = slug(name) + QLatin1Char('-') + QUuid::createUuid().toString(QUuid::Id128).left(5);
    const QString dir = expertDir(id);
    QJsonObject meta;
    for (const char *k : {"name", "description", "isolation"})
        meta.insert(QLatin1String(k), e.value(QLatin1String(k)).toString().trimmed());
    // The MCP servers / skills it is given; a save that doesn't mention them (the AI builder) keeps what the expert had.
    const QVariantMap caps = Capabilities::sanitize(e.contains(QStringLiteral("capabilities")) ? e.value(QStringLiteral("capabilities")).toMap()
                                                                                              : expert(id).value(QStringLiteral("capabilities")).toMap());
    if (!caps.isEmpty())
        meta.insert(QStringLiteral("capabilities"), QJsonObject::fromVariantMap(caps));
    QString err;
    bool ok = writeText(dir + QStringLiteral("/expert.json"), QString::fromUtf8(QJsonDocument(meta).toJson()), &err)
              && writeText(dir + QStringLiteral("/PROMPT.md"), e.value(QStringLiteral("prompt")).toString().trimmed() + QLatin1Char('\n'), &err)
              // The expert directory is also a Claude Code plugin, so its skills load with --plugin-dir.
              && writeText(dir + QStringLiteral("/.claude-plugin/plugin.json"),
                           QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("expert-") + slug(name)},
                                                                       {QStringLiteral("description"), meta.value(QStringLiteral("description")).toString()},
                                                                       {QStringLiteral("version"), QStringLiteral("1.0.0")}})
                                                 .toJson()),
                           &err);
    if (ok && e.contains(QStringLiteral("skills"))) {
        // Write the new skills/ next to the old one and swap it in only once every file is written,
        // so a failed write never loses the existing skills.
        const QString skillsDir = dir + QStringLiteral("/skills");
        const QString staging = dir + QStringLiteral("/.skills-new");
        const QString old = dir + QStringLiteral("/.skills-old");
        QDir(staging).removeRecursively();
        QSet<QString> used;
        for (const QVariant &v : e.value(QStringLiteral("skills")).toList()) {
            const QVariantMap sk = v.toMap();
            // slug() truncates, so distinct names can collide: number the duplicates.
            const QString base = slug(sk.value(QStringLiteral("name")).toString());
            QString sname = base;
            for (int n = 2; used.contains(sname); ++n)
                sname = QStringLiteral("%1-%2").arg(base).arg(n);
            used.insert(sname);
            QString desc = sk.value(QStringLiteral("description")).toString().simplified();
            desc.replace(QLatin1Char('"'), QLatin1Char('\''));
            ok = writeText(staging + QStringLiteral("/%1/SKILL.md").arg(sname),
                           QStringLiteral("---\nname: %1\ndescription: \"%2\"\n---\n\n%3\n").arg(sname, desc, sk.value(QStringLiteral("body")).toString().trimmed()),
                           &err);
            if (!ok)
                break;
        }
        QDir().mkpath(staging); // an expert without skills still gets an (empty) skills/
        QDir(old).removeRecursively();
        if (ok && QFileInfo::exists(skillsDir) && !QDir().rename(skillsDir, old)) {
            ok = false;
            err = QStringLiteral("Could not replace %1").arg(skillsDir);
        }
        if (ok && !QDir().rename(staging, skillsDir)) {
            QDir().rename(old, skillsDir);
            ok = false;
            err = QStringLiteral("Could not replace %1").arg(skillsDir);
        }
        QDir(staging).removeRecursively();
        QDir(old).removeRecursively();
    }
    loadExperts();
    if (!ok) {
        emit m_app->notify(QStringLiteral("Couldn't save the expert"), err, {}, QStringLiteral("error"));
        return {};
    }
    return id;
}

void Workspace::deleteExpert(const QString &id)
{
    if (!validId(id))
        return;
    QDir(expertDir(id)).removeRecursively();
    loadExperts();
}

QObject *Workspace::startExpertBuilder(const QString &engine, const QString &model, const QString &projectPath,
                                       const QString &goal, const QString &expertId)
{
    QString prompt = QStringLiteral("Help me create an expert for my agent team.");
    if (!expertId.isEmpty()) {
        const QVariantMap e = expert(expertId);
        QStringList skills;
        for (const QVariant &v : e.value(QStringLiteral("skillDetails")).toList()) {
            const QVariantMap sk = v.toMap();
            skills << QStringLiteral("### Skill `%1` — %2\n%3").arg(sk.value(QStringLiteral("name")).toString(),
                                                                    sk.value(QStringLiteral("description")).toString(),
                                                                    sk.value(QStringLiteral("body")).toString());
        }
        prompt = QStringLiteral("Help me refine my expert \"%1\" (id %2).\n\n## Current preprompt\n%3\n\n## Current skills\n%4")
                     .arg(e.value(QStringLiteral("name")).toString(), expertId, e.value(QStringLiteral("prompt")).toString(),
                          skills.isEmpty() ? QStringLiteral("(none)") : skills.join(QStringLiteral("\n\n")));
    }
    if (!goal.trimmed().isEmpty())
        prompt += QStringLiteral("\n\nWhat I want: ") + goal.trimmed();
    return m_app->createAgent({{QStringLiteral("engine"), engine.isEmpty() ? QStringLiteral("claude") : engine},
                               {QStringLiteral("role"), QStringLiteral("expert-builder")},
                               {QStringLiteral("name"), QStringLiteral("expert builder")},
                               {QStringLiteral("cwd"), projectPath.isEmpty() ? m_app->defaultCwd() : projectPath},
                               {QStringLiteral("model"), model},
                               {QStringLiteral("permissionMode"), EngineCatalog::isClaudeCode(engine) || engine.isEmpty() ? QStringLiteral("default") : QStringLiteral("plan")},
                               {QStringLiteral("prompt"), prompt}});
}

// ---------------------------------------------------------------------------
// Products / subprojects
// ---------------------------------------------------------------------------

static QString expandHome(const QString &p)
{
    return QDir::cleanPath(p.startsWith(QLatin1Char('~')) ? QDir::homePath() + p.mid(1) : p);
}

void Workspace::loadProducts()
{
    m_products = readJsonFile(dataDir(QString()) + QStringLiteral("/products.json"), m_app).array().toVariantList();
    emit productsChanged();
}

QString Workspace::saveProduct(const QVariantMap &in)
{
    const QString name = in.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty())
        return {};
    QString id = in.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        id = slug(name) + QLatin1Char('-') + QUuid::createUuid().toString(QUuid::Id128).left(5);
    QVariantList subs;
    for (const QVariant &v : in.value(QStringLiteral("subprojects")).toList()) {
        QVariantMap sp = v.toMap();
        sp[QStringLiteral("path")] = expandHome(sp.value(QStringLiteral("path")).toString());
        if (sp.value(QStringLiteral("name")).toString().trimmed().isEmpty())
            sp[QStringLiteral("name")] = QFileInfo(sp.value(QStringLiteral("path")).toString()).fileName();
        if (sp.value(QStringLiteral("platform")).toString().isEmpty())
            sp[QStringLiteral("platform")] = QStringLiteral("other");
        subs << sp;
    }
    QVariantMap p{{QStringLiteral("id"), id},
                  {QStringLiteral("name"), name},
                  {QStringLiteral("description"), in.value(QStringLiteral("description")).toString()},
                  {QStringLiteral("dispatchEngine"), in.value(QStringLiteral("dispatchEngine")).toString()},
                  {QStringLiteral("dispatchModel"), in.value(QStringLiteral("dispatchModel")).toString()},
                  {QStringLiteral("subprojects"), subs}};
    QVariantList list;
    bool replaced = false;
    for (const QVariant &v : std::as_const(m_products)) {
        if (v.toMap().value(QStringLiteral("id")).toString() == id) {
            list << p;
            replaced = true;
        } else {
            list << v;
        }
    }
    if (!replaced)
        list << p;
    QString err;
    if (!writeText(dataDir(QString()) + QStringLiteral("/products.json"), QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(list)).toJson()), &err)) {
        emit m_app->notify(QStringLiteral("Couldn't save the product"), err, {}, QStringLiteral("error"));
        return {};
    }
    loadProducts();
    return id;
}

void Workspace::deleteProduct(const QString &id)
{
    QVariantList list;
    for (const QVariant &v : std::as_const(m_products))
        if (v.toMap().value(QStringLiteral("id")).toString() != id)
            list << v;
    QString err;
    if (!writeText(dataDir(QString()) + QStringLiteral("/products.json"), QString::fromUtf8(QJsonDocument(QJsonArray::fromVariantList(list)).toJson()), &err))
        emit m_app->notify(QStringLiteral("Couldn't delete the product"), err, {}, QStringLiteral("error"));
    loadProducts();
}

QVariantMap Workspace::productFor(const QString &dirIn) const
{
    if (dirIn.isEmpty())
        return {};
    const QString dir = QDir::cleanPath(dirIn);
    const QString root = projectFor(dir);
    QVariantMap best;
    int bestLen = -1;
    for (const QVariant &pv : m_products) {
        const QVariantMap p = pv.toMap();
        for (const QVariant &sv : p.value(QStringLiteral("subprojects")).toList()) {
            const QVariantMap sp = sv.toMap();
            const QString path = sp.value(QStringLiteral("path")).toString();
            const bool inside = dir == path || dir.startsWith(path + QLatin1Char('/')) || root == path;
            if (inside && path.size() > bestLen) {
                bestLen = int(path.size());
                best = {{QStringLiteral("product"), p}, {QStringLiteral("subproject"), sp}};
            }
        }
    }
    return best;
}

QString Workspace::dispatchChange(const QString &agentId, const QStringList &targets, const QString &summary, const QString &details)
{
    Agent *a = m_app->agentById(agentId);
    if (!a)
        return QStringLiteral("Unknown agent.");
    if (summary.trimmed().isEmpty())
        return QStringLiteral("Describe the change to port.");
    // Errors are reported synchronously; a successful call only queues proposals for approval.
    auto error = std::make_shared<QString>();
    auto sync = std::make_shared<bool>(true);
    m_app->hub()->dispatchChange(a, targets, summary, details, [error, sync](bool ok, const QString &text) {
        if (*sync && !ok)
            *error = text;
    });
    *sync = false;
    return *error;
}

// ---------------------------------------------------------------------------
// Screenshots
// ---------------------------------------------------------------------------

static bool isImage(const QString &name)
{
    const QString n = name.toLower();
    return n.endsWith(QLatin1String(".png")) || n.endsWith(QLatin1String(".jpg")) || n.endsWith(QLatin1String(".jpeg"))
           || n.endsWith(QLatin1String(".webp")) || n.endsWith(QLatin1String(".gif")) || n.endsWith(QLatin1String(".bmp"));
}

QString Workspace::screenshotDir(const QString &projectPathIn) const
{
    const QString projectPath = projectFor(projectPathIn.isEmpty() ? m_app->defaultCwd() : projectPathIn);
    const QString hash = QString::fromLatin1(hashing::sha1(projectPath.toUtf8()).toHex().left(8));
    const QString dir = dataDir(QStringLiteral("screenshots/") + slug(QFileInfo(projectPath).fileName()) + QLatin1Char('-') + hash);
    if (!QFileInfo::exists(dir + QStringLiteral("/.project")))
        writeText(dir + QStringLiteral("/.project"), projectPath);
    return dir;
}

static QJsonObject readIndex(const QString &dir)
{
    return QJsonDocument::fromJson(readText(dir + QStringLiteral("/index.json")).toUtf8()).object();
}

static void writeIndex(const QString &dir, const QJsonObject &index)
{
    writeText(dir + QStringLiteral("/index.json"), QString::fromUtf8(QJsonDocument(index).toJson()));
}

QVariantList Workspace::screenshots(const QString &projectPath) const
{
    QStringList dirs;
    if (!projectPath.isEmpty()) {
        dirs << screenshotDir(projectPath);
    } else {
        QDirIterator it(dataDir(QStringLiteral("screenshots")), QDir::Dirs | QDir::NoDotAndDotDot);
        while (it.hasNext())
            dirs << it.next();
    }
    QList<QVariantMap> out;
    for (const QString &dir : std::as_const(dirs)) {
        const QJsonObject index = readIndex(dir);
        const QString project = readText(dir + QStringLiteral("/.project")).trimmed();
        QDirIterator it(dir, QDir::Files);
        while (it.hasNext()) {
            const QString path = it.next();
            const QFileInfo fi(path);
            if (!isImage(fi.fileName()))
                continue;
            const QJsonObject meta = index.value(fi.fileName()).toObject();
            const QDateTime created = meta.contains(QStringLiteral("createdAt"))
                                          ? QDateTime::fromString(meta.value(QStringLiteral("createdAt")).toString(), Qt::ISODate)
                                          : fi.lastModified();
            out << QVariantMap{{QStringLiteral("path"), path},
                               {QStringLiteral("fileName"), fi.fileName()},
                               {QStringLiteral("caption"), meta.value(QStringLiteral("caption")).toString()},
                               {QStringLiteral("agentId"), meta.value(QStringLiteral("agentId")).toString()},
                               {QStringLiteral("agentName"), meta.value(QStringLiteral("agentName")).toString()},
                               {QStringLiteral("projectPath"), project},
                               {QStringLiteral("createdAt"), created},
                               {QStringLiteral("sizeBytes"), fi.size()}};
        }
    }
    std::sort(out.begin(), out.end(), [](const QVariantMap &a, const QVariantMap &b) {
        return a.value(QStringLiteral("createdAt")).toDateTime() > b.value(QStringLiteral("createdAt")).toDateTime();
    });
    QVariantList list;
    for (const auto &m : out)
        list << m;
    return list;
}

// An image as a "data:image/…;base64,…" URL no larger than maxEdge px on its longer side (0 = as is); "" if it isn't one.
static QString imageDataUrl(QImage img, int maxEdge)
{
    if (img.isNull())
        return {};
    if (maxEdge > 0 && qMax(img.width(), img.height()) > maxEdge)
        img = img.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    // Photos and UI shots both shrink well as JPEG; PNG when that encoder isn't there.
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    QString mime = QStringLiteral("image/jpeg");
    if (!img.convertedTo(QImage::Format_RGB32).save(&buf, "JPEG", 85)) {
        bytes.clear();
        buf.seek(0);
        mime = QStringLiteral("image/png");
        if (!img.save(&buf, "PNG"))
            return {};
    }
    return QStringLiteral("data:%1;base64,").arg(mime) + QString::fromLatin1(bytes.toBase64());
}

void Workspace::screenshotPreview(const QString &path, int maxEdge, const QJSValue &callback)
{
    const bool ok = isImage(QFileInfo(path).fileName()) && isInsideDir(path, dataDir(QStringLiteral("screenshots")));
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [watcher, callback] {
        callBack(callback, {watcher->result()});
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([ok, path, maxEdge]() -> QString { return ok ? imageDataUrl(QImage(path), maxEdge) : QString(); }));
}

void Workspace::agentImage(const QString &agentId, const QString &path, int maxEdge, const QJSValue &callback)
{
    // The file as the host has it, and the box folder it must stay in (a boxed agent names files as its box sees them).
    QString host, boxDir;
    Agent *a = m_app->agentById(agentId);
    if (a && isImage(QFileInfo(path).fileName())) {
        const QString abs = QFileInfo(path).isRelative() ? a->cwd() + QLatin1Char('/') + path : path; // its cwd is a host path
        if (a->box().isEmpty()) {
            host = QDir::cleanPath(abs);
        } else {
            Boxes *boxes = m_app->boxes();
            host = QFileInfo(path).isRelative() ? QDir::cleanPath(abs) : boxes->hostPath(a->box(), path);
            boxDir = host.isEmpty() ? QString() : boxes->boxDirFor(a->box(), host);
            if (boxDir.isEmpty())
                host.clear();
        }
    }
    auto *watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [watcher, callback] {
        callBack(callback, {watcher->result()});
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([host, boxDir, maxEdge]() -> QString {
        if (host.isEmpty())
            return {};
        constexpr qint64 maxBytes = 64 * 1024 * 1024;
        bool ok = false;
        const QByteArray data = boxDir.isEmpty() ? BoxFs::readAll(host, maxBytes, &ok) : BoxFs::readAllIn(boxDir, host, maxBytes, &ok);
        return ok ? imageDataUrl(QImage::fromData(data), maxEdge) : QString();
    }));
}

void Workspace::deleteScreenshot(const QString &path)
{
    if (!isInsideDir(path, dataDir(QStringLiteral("screenshots"))))
        return; // only files inside the managed gallery
    const QFileInfo fi(path);
    QFile::remove(path);
    QJsonObject index = readIndex(fi.path());
    index.remove(fi.fileName());
    writeIndex(fi.path(), index);
    emit screenshotsChanged(readText(fi.path() + QStringLiteral("/.project")).trimmed());
}

void Workspace::setScreenshotCaption(const QString &path, const QString &caption)
{
    const QFileInfo fi(path);
    if (!isInsideDir(path, dataDir(QStringLiteral("screenshots"))))
        return;
    QJsonObject index = readIndex(fi.path());
    QJsonObject meta = index.value(fi.fileName()).toObject();
    meta.insert(QStringLiteral("caption"), caption);
    index.insert(fi.fileName(), meta);
    writeIndex(fi.path(), index);
    emit screenshotsChanged(readText(fi.path() + QStringLiteral("/.project")).trimmed());
}

void Workspace::requestScreenshots(const QString &agentId, const QString &what)
{
    Agent *a = m_app->agentById(agentId);
    if (!a)
        return;
    a->send(QStringLiteral("Screenshots of: %1\nSave each with save_screenshot (or $ORCH_SCREENSHOT_DIR = %2), short caption.")
                .arg(what.trimmed(), screenshotDir(a->projectPath())));
}

QString Workspace::addScreenshot(const QString &projectPath, const QString &sourcePath, const QString &caption,
                                 const QString &agentId, const QString &agentName, QString *err)
{
    const auto fail = [err](const QString &message) {
        if (err)
            *err = message;
        return QString();
    };
    constexpr qint64 maxBytes = 25 * 1024 * 1024;
    const QString dir = screenshotDir(projectPath);
    if (Agent *a = agentId.isEmpty() ? nullptr : m_app->agentById(agentId); a && !a->box().isEmpty()) {
        // A boxed agent names a file as its box sees it: read through BoxFs from the box's folders or home, never a link
        // out of them, a FIFO or anything of the host's.
        Boxes *boxes = m_app->boxes();
        const QString host = boxes->hostPath(a->box(), sourcePath);
        const QString boxDir = host.isEmpty() ? QString() : boxes->boxDirFor(a->box(), host);
        bool ok = false;
        QString why;
        QByteArray data = boxDir.isEmpty() ? QByteArray() : BoxFs::readAllIn(boxDir, host, maxBytes, &ok, &why);
        if (!ok)
            return fail(boxDir.isEmpty() ? QStringLiteral("%1 isn't in your box's project folder or home; save the image there first.").arg(sourcePath)
                                         : QStringLiteral("%1 can't be read: %2").arg(sourcePath, why));
        QBuffer buffer(&data);
        if (!isImage(QFileInfo(sourcePath).fileName()) || !QImageReader(&buffer).canRead())
            return fail(QStringLiteral("Not an image file: %1").arg(sourcePath));
        const QFileInfo src(sourcePath);
        const QString base = QStringLiteral("%1-%2").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")),
                                                         slug(caption.isEmpty() ? src.completeBaseName() : caption.left(48)));
        QString target = dir + QStringLiteral("/%1.%2").arg(base, src.suffix().toLower());
        for (int n = 2; QFileInfo::exists(target); ++n)
            target = dir + QStringLiteral("/%1-%2.%3").arg(base).arg(n).arg(src.suffix().toLower());
        if (!AgentUtil::writeFileAtomic(target, data))
            return fail(QStringLiteral("Could not save %1").arg(sourcePath));
        QJsonObject index = readIndex(dir);
        index.insert(QFileInfo(target).fileName(), QJsonObject{{QStringLiteral("caption"), caption},
                                                               {QStringLiteral("agentId"), agentId},
                                                               {QStringLiteral("agentName"), agentName},
                                                               {QStringLiteral("createdAt"), QDateTime::currentDateTime().toString(Qt::ISODate)}});
        writeIndex(dir, index);
        emit screenshotsChanged(projectFor(projectPath));
        return target;
    }
    const QFileInfo src(sourcePath);
    if (!src.isFile() || !isImage(src.fileName()) || !QImageReader(sourcePath).canRead())
        return fail(QStringLiteral("Not an image file: %1").arg(sourcePath));
    if (src.size() > maxBytes)
        return fail(QStringLiteral("%1 is larger than %2 MB").arg(sourcePath).arg(maxBytes / (1024 * 1024)));
    // An agent may only add images from its own working area, the gallery or the temp directory,
    // so a prompt-injected agent can't copy arbitrary files of the user's into view.
    if (Agent *a = agentId.isEmpty() ? nullptr : m_app->agentById(agentId)) {
        const QStringList roots{a->cwd(), a->projectPath(), a->worktreePath(), dataDir(QStringLiteral("screenshots")), QDir::tempPath()};
        if (std::none_of(roots.begin(), roots.end(), [&](const QString &r) { return !r.isEmpty() && isInsideDir(sourcePath, r); }))
            return fail(QStringLiteral("%1 is outside your working directory; save the image under %2 or %3 first.")
                            .arg(sourcePath, a->cwd(), QDir::tempPath()));
    }
    QString target;
    if (src.absolutePath() == QDir(dir).absolutePath()) {
        target = src.absoluteFilePath(); // already in the gallery: just record the metadata
    } else {
        const QString base = QStringLiteral("%1-%2").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")),
                                                         slug(caption.isEmpty() ? src.completeBaseName() : caption.left(48)));
        target = dir + QStringLiteral("/%1.%2").arg(base, src.suffix().toLower());
        for (int n = 2; QFileInfo::exists(target); ++n)
            target = dir + QStringLiteral("/%1-%2.%3").arg(base).arg(n).arg(src.suffix().toLower());
        if (!QFile::copy(sourcePath, target)) {
            if (err)
                *err = QStringLiteral("Could not copy %1").arg(sourcePath);
            return {};
        }
    }
    QJsonObject index = readIndex(dir);
    index.insert(QFileInfo(target).fileName(), QJsonObject{{QStringLiteral("caption"), caption},
                                                           {QStringLiteral("agentId"), agentId},
                                                           {QStringLiteral("agentName"), agentName},
                                                           {QStringLiteral("createdAt"), QDateTime::currentDateTime().toString(Qt::ISODate)}});
    writeIndex(dir, index);
    emit screenshotsChanged(projectFor(projectPath));
    return target;
}

// Grab the screen into a temp PNG (blocking, thread-safe). Returns the file, or "" with *err set.
static QString grabScreen(const QString &region, QString *err)
{
    const QString tmp = QDir::tempPath() + QStringLiteral("/orch-capture-%1.png").arg(QUuid::createUuid().toString(QUuid::Id128).left(8));
    QProcess p;
    const bool wayland = !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY");
    if (wayland && !QStandardPaths::findExecutable(QStringLiteral("grim")).isEmpty()) {
        QStringList args;
        if (!region.trimmed().isEmpty())
            args << QStringLiteral("-g") << region.trimmed();
        args << tmp;
        p.start(QStringLiteral("grim"), args);
    } else if (!QStandardPaths::findExecutable(QStringLiteral("import")).isEmpty()) {
        p.start(QStringLiteral("import"), {QStringLiteral("-window"), QStringLiteral("root"), tmp});
    } else {
        *err = QStringLiteral("No screen capture tool found (install grim on Wayland or ImageMagick on X11).");
        return {};
    }
    if (!p.waitForFinished(15000)) {
        p.kill();
        p.waitForFinished(1000);
    }
    if (!QFileInfo::exists(tmp)) {
        *err = QStringLiteral("Screen capture failed: %1").arg(QString::fromUtf8(p.readAllStandardError()).trimmed());
        return {};
    }
    return tmp;
}

void Workspace::captureScreen(const QString &projectPath, const QString &caption, const QString &region, const QString &agentId,
                              const QString &agentName, std::function<void(const QString &, const QString &)> done)
{
    auto *watcher = new QFutureWatcher<std::pair<QString, QString>>(this);
    connect(watcher, &QFutureWatcher<std::pair<QString, QString>>::finished, this,
            [this, watcher, projectPath, caption, agentId, agentName, done] {
                const auto [tmp, grabErr] = watcher->result();
                watcher->deleteLater();
                if (tmp.isEmpty()) {
                    done({}, grabErr);
                    return;
                }
                QString err;
                const QString stored = addScreenshot(projectPath, tmp, caption.isEmpty() ? QStringLiteral("Screen capture") : caption, agentId, agentName, &err);
                QFile::remove(tmp);
                done(stored, err);
            });
    watcher->setFuture(QtConcurrent::run([region] {
        QString err;
        const QString tmp = grabScreen(region, &err);
        return std::pair<QString, QString>{tmp, err};
    }));
}

void Workspace::watchScreenshots()
{
    m_shotWatcher = new QFileSystemWatcher(this);
    const QString root = dataDir(QStringLiteral("screenshots"));
    auto rewatch = [this, root] {
        QStringList dirs{root};
        QDirIterator it(root, QDir::Dirs | QDir::NoDotAndDotDot);
        while (it.hasNext())
            dirs << it.next();
        const QStringList current = m_shotWatcher->directories();
        for (const QString &d : dirs)
            if (!current.contains(d))
                m_shotWatcher->addPath(d);
    };
    rewatch();
    connect(m_shotWatcher, &QFileSystemWatcher::directoryChanged, this, [this, root, rewatch](const QString &dir) {
        if (dir == root) {
            rewatch();
            return;
        }
        emit screenshotsChanged(readText(dir + QStringLiteral("/.project")).trimmed());
    });
}

// ---------------------------------------------------------------------------
// Per-project defaults
// ---------------------------------------------------------------------------

QVariantMap Workspace::projectDefaults(const QString &path) const
{
    const QString root = projectFor(path);
    if (root.isEmpty())
        return {};
    const QString key = QString::fromLatin1(hashing::sha1(root.toUtf8()).toHex().left(16));
    return m_app->setting(QStringLiteral("projectDefaults/%1").arg(key)).toMap();
}

void Workspace::setProjectDefaults(const QString &path, const QVariantMap &defaults)
{
    const QString root = projectFor(path);
    if (root.isEmpty())
        return;
    QVariantMap clean;
    for (const char *k : {"engine", "model", "effort", "permissionMode"})
        if (!defaults.value(QLatin1String(k)).toString().trimmed().isEmpty())
            clean.insert(QLatin1String(k), defaults.value(QLatin1String(k)).toString().trimmed());
    const QVariantMap caps = Capabilities::sanitize(defaults.value(QStringLiteral("capabilities")).toMap());
    if (!caps.isEmpty())
        clean.insert(QStringLiteral("capabilities"), caps);
    const QString key = QString::fromLatin1(hashing::sha1(root.toUtf8()).toHex().left(16));
    m_app->setSetting(QStringLiteral("projectDefaults/%1").arg(key), clean);
    m_projects.clear(); // always notify: bindings that read projectDefaults() depend on `projects`
    refreshProjects();
}
