#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <functional>
#include <memory>

#include "CodeParse.h"

class AppController;
class Agent;
class QTimer;

namespace CodeIx {
struct Snapshot;
// What a structure build is doing, read by the UI while it runs on its worker thread.
struct BuildProgress {
    std::atomic<int> phase{0}; // 1 listing, 2 reading, 3 linking, 4 text index
    std::atomic<int> done{0};
    std::atomic<int> total{0};
};
}

// The code index.   QML: `App.codeIndex`.
//
// A per-project code graph agents query through team tools instead of grep + reading whole files:
//   code_search      ranked definitions for a task (BM25 over names / paths / bodies / summaries, re-ranked by a
//                    personalised PageRank over the reference graph), the key lines of the top hits inlined
//   file_outline     every definition of a file with its span, signature and one-line description
//   find_references  who uses a symbol (every line, grouped by the enclosing definition), what it uses, blast radius
//   code_map         directories, their main files, the most-referenced definitions; a file's neighbours (what it
//                    depends on, what depends on it); a feature's files and how they connect
//   ask_files        a cheap model reads files the agent hasn't loaded and answers its question
//
// Structure (CodeParse: definitions, spans, references, imports) is free: built off the main thread from git's
// view of each work tree (tracked + untracked, not ignored; in a folder of repositories, each one's), kept current by a size/mtime check before queries and
// after agents' turns, and cached on disk (only changed files are re-parsed). Nothing is written into the project.
//
// Summaries (a few sentences per file, one line per definition, plus its "crux" lines) come from a cheap model the
// user picks (Settings → Code index: Claude Code or Command Code + model). The user starts them per project; after
// that they are regenerated automatically only when an agent changes a file a lot (≥ codeIndex/bigChangePercent of
// its lines since its summary, default 50%) or creates one. Smaller edits keep the summary (outputs say when one is
// older than the code it describes).
//
// The answers carry no savings note, but each call is tallied: an estimate of the tokens it saved: the whole size of the files it covers (chars / 4)
// minus its own size, and — once the agent's engine reported prices — what that is worth at the rate the agent pays
// for input. Totals per agent and project; the cheap model's own spend is counted separately.
class CodeIndex : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    // [{path, name, indexed, building, files, definitions, summarizable, summarized, stale, missing, queued,
    //   summarizing, auto, paused, error, savedTokens, savedUsd, calls, spentTokens, spentUsd, summaryCalls, askCalls,
    //   buildPhase, buildDone, buildTotal, buildStarted (while building), buildError (the last build gave nothing),
    //   state ("idle" | "running" | "waiting" (backing off) | "paused" | "done"), runningFiles: [{path, started}],
    //   retryAt, failed, failedFiles: [{path, why}], doneThisRun, failedCalls, secondsLeft, recent: [{path, at}]}]
    Q_PROPERTY(QVariantList projects READ projects NOTIFY projectsChanged)
    // {agentId: {tokens, usd, calls, spentTokens, spentUsd}}
    Q_PROPERTY(QVariantMap agentSavings READ agentSavings NOTIFY savingsChanged)
    // {tokens, usd, calls, spentTokens, spentUsd}
    Q_PROPERTY(QVariantMap totals READ totals NOTIFY savingsChanged)

public:
    explicit CodeIndex(AppController *app);
    ~CodeIndex() override;

    QVariantList projects() const;
    QVariantMap agentSavings() const;
    QVariantMap totals() const;

    // Settings (App.setting): codeIndex/enabled (true), codeIndex/engine ("" = Claude Code if installed, else
    // Command Code), codeIndex/model ("" = the engine's cheap default), codeIndex/bigChangePercent (50),
    // codeIndex/parallel (2 summary calls at once).
    bool enabled() const;
    Q_INVOKABLE QString engine() const;
    Q_INVOKABLE QString model() const;
    int bigChangePercent() const;

    // Whether an agent is offered the code tools: on, not the help agent, has the hub's tools (Cursor Agent: orchestrators
    // only), working in a git work tree or a folder of repositories.
    bool enabledFor(const Agent *agent) const;
    // The tree a directory belongs to: its git work tree, else the directory itself when git repositories are in it (a
    // folder of repositories, indexed as one tree whose code tools can be limited to some of them). "" = none, or the
    // home directory itself.
    QString treeRootFor(const QString &dir) const;

    static const QStringList &toolNames();
    static bool isTool(const QString &name);
    // "# Project map": the main directories and their most-used files, for the head of a new conversation's system
    // prompt ("" when the agent's tree was never indexed; that starts indexing it).
    QString orientation(const QString &cwd);
    // Run one of the tools for `caller` (asynchronous: the index may refresh, ask_files waits for the model).
    void callTool(Agent *caller, const QString &tool, const QJsonObject &args, std::function<void(bool, const QString &)> done);

    // Build (or refresh) a project's index now, e.g. when the settings page shows it.
    Q_INVOKABLE void indexProject(const QString &path);
    // Summarize the files without a summary and those changed a lot since theirs (all = every file again).
    // Turns automatic re-summaries on for the project.
    Q_INVOKABLE void summarize(const QString &project, bool all = false);
    // Stop: clear the queue and turn automatic re-summaries off.
    Q_INVOKABLE void stopSummaries(const QString &project);
    // Carry on after a pause (usage limit, failures): the queue as it is.
    Q_INVOKABLE void resumeSummaries(const QString &project);
    // Queue the files the model couldn't summarize again.
    Q_INVOKABLE void retryFailed(const QString &project);
    Q_INVOKABLE void clearSummaries(const QString &project);
    // Throw away the structure cache and parse every file again.
    Q_INVOKABLE void rebuild(const QString &project);
    // Unstick everything for a project: abandon a build, layout or summary call that has hung (their late results are
    // ignored), put the files of calls in flight back in the queue, clear the pause / backoff, and start again.
    Q_INVOKABLE void restartIndexing(const QString &project);
    Q_INVOKABLE void resetSavings(const QString &project);
    // {files, chars, tokens} that summarize(project, all) would send to the model.
    Q_INVOKABLE QVariantMap estimate(const QString &project, bool all = false);

    // ---- the Code map page -------------------------------------------------------------------------------
    // The project's file graph (its main work tree), laid out once per version of the index:
    // {indexed, building, root, name, files, shown, definitions, summarized, summarizable, stale,
    //  nodes: [{path, name, group, lang, lines, defs, in, out, summary, stale, x, y}] (x, y in 0..1000),
    //  edges: [[from, to, weight]] (node indexes; references + imports between files),
    //  groups: [{name, count, x, y, r}] (directories: the circle their files are laid out in)}
    // Starts indexing the project when it isn't yet (graphChanged follows).
    Q_INVOKABLE QVariantMap graph(const QString &project);
    // One file, for the page's side panel: {path, lang, lines, size, summary, model, at, changed (share of lines
    //  changed since the summary), definitions: [{name, qualified, kind, line, endLine, signature, about, depth, refsIn}],
    //  imports: [path], importedBy: [path], uses: [{path, count}], usedBy: [{path, count}]}
    Q_INVOKABLE QVariantMap fileDetails(const QString &project, const QString &path);
    // The page's search box, ranked like code_search: [{path, line, endLine, name, kind}]
    Q_INVOKABLE QVariantList search(const QString &project, const QString &query, int limit = 40);
    // Summarize (again) one file now, whatever its state (doesn't turn automatic re-summaries on).
    Q_INVOKABLE void summarizeFile(const QString &project, const QString &path);
    // The most-referenced definitions: [{path, line, name, kind, refsIn}]
    Q_INVOKABLE QVariantList hotspots(const QString &project, int limit = 15);

    // From the AppController: an agent finished working (busy → not busy) / was removed.
    void agentStatusChanged(Agent *agent);
    void agentRemoved(const QString &agentId);

    // Tests and orch-itest: whether anything is still building or summarizing.
    bool busy() const;
    // Text a tool answers for a project tree, synchronously (tests; refreshes the tree first).
    QString runToolSync(const QString &cwd, const QString &tool, const QJsonObject &args, bool *ok = nullptr, int timeoutMs = 30000);

signals:
    void projectsChanged();
    void savingsChanged();
    void graphChanged(const QString &project); // its index or its summaries changed (the Code map reloads)

private:
    using SnapPtr = std::shared_ptr<const CodeIx::Snapshot>;
    struct SymNote {
        QString about;
        QString crux; // the key lines' text, copied at summary time (found again by text, not line number)
    };
    struct Summary {
        QString hash;
        QVector<quint32> lines; // line hashes of the version summarized
        QString text;
        QHash<QString, SymNote> symbols;
        QString model;
        QDateTime at;
    };
    struct Tally {
        qint64 tokens = 0;
        double usd = 0;
        int calls = 0;
    };
    struct Job {
        QString tree;
        QString path;
        int attempts = 0;  // replies that didn't cover it
        bool alone = false; // next time in a call of its own
    };
    struct Batch {
        QStringList files;
        QDateTime started;
    };
    struct Project {
        QString root;
        bool loaded = false;
        bool autoOn = false;   // the user started summaries: agents' big changes re-summarize
        bool paused = false;   // stopped (a usage limit, or the user) until the user starts it again
        QString error;         // the last failure, kept until the next run starts
        QHash<QString, Summary> summaries; // by path relative to the project root
        QList<Job> queue;
        QSet<QString> queued;
        int running = 0;       // summary calls in flight
        QSet<QString> inFlight;
        QHash<int, Batch> batches; // the calls in flight, by sequence number
        int batchSeq = 0;
        QHash<QString, QString> failed; // files the model gave no usable summary for (twice): path → why
        int consecutiveFailures = 0;    // calls in a row that failed outright (CLI missing, API down…)
        QDateTime retryAt;              // backing off after those until then
        bool retryScheduled = false;
        QDateTime runStarted;           // this run (summarize()) — for the status line
        int doneThisRun = 0;
        int failedCallsThisRun = 0;
        double msPerFile = 0;           // running average, for the time left
        QList<QPair<QString, QDateTime>> recent; // the latest files summarized, newest first
        Tally saved;
        QHash<QString, Tally> savedByAgent;
        Tally summarySpend, askSpend;
        QHash<QString, Tally> askSpendByAgent;
        QHash<QString, int> toolCalls;
        QHash<QString, QStringList> wordCache; // summary words for ranking, by path
    };
    struct Tree {
        QString root;
        QString project;
        SnapPtr snap;
        bool running = false;
        bool again = false;
        bool force = false;
        bool cacheLoaded = false;
        qint64 checkedMs = 0;
        qint64 usedMs = 0;               // last asked for (tree()): idle trees' snapshots are dropped (evictIdleTrees)
        int gen = 0;                     // bumped to abandon a running build (its result is then ignored)
        QDateTime started;               // this build began
        std::shared_ptr<CodeIx::BuildProgress> progress; // what the running build is doing
        QString error;                   // why the last build gave nothing; cleared by the next good one
        QList<std::function<void()>> waiters;
    };

    Project &project(const QString &root);
    Tree &tree(const QString &root);
    void evictIdleTrees();
    void withFresh(const QString &treeRoot, std::function<void(SnapPtr)> fn, bool force = false);
    void startRefresh(const QString &treeRoot);
    void loadProject(Project &p);
    void saveProject(const Project &p);
    void scheduleSave(const QString &project);
    void notifyProjects();
    QString dataDirFor(const QString &root) const;

    // ranking shared by code_search and the page's search: the best nodes, at most `limit`
    // (scope: directories relative to the root, as code_search's path / repos give them; empty = everywhere)
    QVector<int> rank(const QString &project, const CodeIx::Snapshot &s, const QStringList &terms, const QStringList &scope, int limit, int *matches);
    SnapPtr mainSnapshot(const QString &project, bool startIndexing);
    // tools
    QString toolSearch(const QString &project, const CodeIx::Snapshot &s, const QJsonObject &args, const Agent *caller, QStringList *covered,
                       QString *error);
    QString toolOutline(const QString &project, const CodeIx::Snapshot &s, const QString &path, QStringList *covered, QString *error);
    QString toolReferences(const QString &project, const CodeIx::Snapshot &s, const QJsonObject &args, QStringList *covered, QString *error);
    QString toolMap(const QString &project, const CodeIx::Snapshot &s, const QStringList &scope, QStringList *covered);
    QString toolNeighbours(const QString &project, const CodeIx::Snapshot &s, int file, QStringList *covered);
    QString toolFeature(const QString &project, const CodeIx::Snapshot &s, const QString &query, const QStringList &scope, QStringList *covered);
    QString mapTool(const QString &project, const CodeIx::Snapshot &s, const QString &cwd, const QJsonObject &args, QStringList *covered,
                    QString *error);
    SnapPtr snapshotNow(const QString &treeRoot); // in memory, else loaded from the disk cache now; null if never indexed
    void toolAskFiles(Agent *caller, const QString &treeRoot, const QJsonObject &args, std::function<void(bool, const QString &)> done);
    QString finishAnswer(const QString &project, const CodeIx::Snapshot &s, const QString &tool, const Agent *caller,
                         const QString &body, const QStringList &covered);
    void noteSavings(const QString &project, const QString &tool, const Agent *caller, qint64 baselineChars, int files,
                     qint64 answerChars);
    QString describe(const QString &project, const CodeIx::Snapshot &s, int node, bool withAbout) const;
    QString aboutOf(const QString &project, const QString &path, const QString &name) const;
    QString staleNote(const QString &project, const CodeIx::Snapshot &s, int file) const;
    QString excerpt(const QString &project, const CodeIx::Snapshot &s, int node, const QStringList &fileLines, int maxLines) const;
    QStringList summaryWords(Project &p, const QString &key, const QString &text);
    double inputRate(const Agent *agent) const;

    // summaries
    void enqueue(Project &p, const QString &treeRoot, const QString &path, bool front = false);
    void pump(const QString &project);
    void runBatch(const QString &project, const QList<Job> &batch);
    bool summarizable(const CodeParse::FileParse &f, const QString &path) const;
    void checkBigChanges(const QString &treeRoot, const QStringList &paths, const SnapPtr &before, const SnapPtr &after);
    void countSummaries(const QString &project, const CodeIx::Snapshot *s, int *summarizable, int *summarized, int *stale, int *missing,
                        const QStringList &scope = {}) const;
    QString projectKey(const QString &dir) const;

    AppController *m_app;
    QHash<QString, Tree> m_trees;      // by work tree root
    struct Layout {
        SnapPtr snap;
        QVector<int> files;           // node → file index
        QVector<double> x, y;
        QVariantList edges;
        QStringList groupOf;          // node → group name
        QVariantList groups;
    };
    QHash<QString, Layout> m_layouts;  // the Code map's layout, by project
    QSet<QString> m_layoutRunning;     // projects whose layout is being computed (off the main thread)
    static Layout computeLayout(const SnapPtr &snap);
    QHash<QString, Project> m_projects; // by project root
    mutable QHash<QString, QString> m_rootCache; // dir → work tree root
    QHash<QString, int> m_seenItems;   // agent id → transcript items checked for edits
    QHash<QString, bool> m_wasBusy;
    QSet<QString> m_dirtyProjects;
    QTimer *m_saveTimer = nullptr;
    QTimer *m_notifyTimer = nullptr;
};
