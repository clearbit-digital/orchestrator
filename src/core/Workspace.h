#pragma once

#include <QHash>
#include <QJSValue>
#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <functional>

class AppController;
class QThreadPool;
class QTimer;

// Projects, project-level context, workflows and git worktrees.  QML: `App.workspace`.
//
// projects (QVariantList of maps), one per git root (or plain directory) that has agents or is pinned:
//   {path, name, isGit, branch, agentCount, busyCount, waitingCount, hasContext, pinned}
// workflows (QVariantList of maps):
//   {id, name, description, body (markdown), builtin (bool), updatedAt (QDateTime)}
class Workspace : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    Q_PROPERTY(QVariantList projects READ projects NOTIFY projectsChanged)
    Q_PROPERTY(QVariantList workflows READ workflows NOTIFY workflowsChanged)
    // Experts: reusable agent presets = preprompt + skills (no engine or model of their own).
    // [{id, name, description, engine, tier (god|great|medium|ok|bad|""), permissionMode, effort, isolation, skills: [names], capabilities, updatedAt}]
    // (`skills` = the ones the expert carries; `capabilities` = which installed MCP servers / skills it is given, Capabilities.h)
    Q_PROPERTY(QVariantList experts READ experts NOTIFY expertsChanged)
    // Products = groups of related subprojects (e.g. website, backend, iOS, Android), possibly separate repos.
    // [{id, name, description, dispatchEngine, dispatchModel,
    //   subprojects: [{name, path, platform (web|backend|ios|android|desktop|library|other), description}]}]
    Q_PROPERTY(QVariantList products READ products NOTIFY productsChanged)

public:
    explicit Workspace(AppController *app);

    QVariantList projects() const { return m_projects; }
    QVariantList workflows() const { return m_workflows; }
    QVariantList experts() const { return m_experts; }
    QVariantList products() const { return m_products; }

    // ---- projects -----------------------------------------------------------
    Q_INVOKABLE void pinProject(const QString &path);
    Q_INVOKABLE void unpinProject(const QString &path);
    // Shared context injected into the system prompt of every agent working inside the project.
    Q_INVOKABLE QString projectContext(const QString &path) const;
    Q_INVOKABLE void setProjectContext(const QString &path, const QString &markdown);
    // Project (git root, else the directory itself) that contains `dir`.
    Q_INVOKABLE QString projectFor(const QString &dir) const;
    // Per-project defaults for new agents: {engine, model, effort, permissionMode, capabilities} (any may be empty;
    // capabilities = the MCP servers / skills selection, see Capabilities.h).
    Q_INVOKABLE QVariantMap projectDefaults(const QString &path) const;
    Q_INVOKABLE void setProjectDefaults(const QString &path, const QVariantMap &defaults);
    Q_INVOKABLE QString gitBranch(const QString &dir) const;

    // ---- workflows ----------------------------------------------------------
    Q_INVOKABLE QVariantMap workflow(const QString &id) const;
    // map: {id? (update when present), name, description, body}. Returns the id.
    Q_INVOKABLE QString saveWorkflow(const QVariantMap &workflow);
    Q_INVOKABLE void deleteWorkflow(const QString &id);
    // Start an agent in "workflow building" mode: it interviews you and saves a workflow.
    // engine "claude"|"cmd"|"cursor"|"codex"|"opencode"; model optional; projectPath optional (tailor to that repo); goal optional.
    Q_INVOKABLE QObject *startWorkflowBuilder(const QString &engine, const QString &model,
                                              const QString &projectPath, const QString &goal, const QString &workflowId = {});

    // ---- experts ------------------------------------------------------------
    // Full expert: list fields + prompt (markdown preprompt) + skills [{name, description, body}].
    Q_INVOKABLE QVariantMap expert(const QString &id) const;
    // map: {id?, name, description, engine, model, permissionMode, effort, isolation, prompt, skills: [{name, description, body}]}
    Q_INVOKABLE QString saveExpert(const QVariantMap &expert);
    Q_INVOKABLE void deleteExpert(const QString &id);
    // AI-assisted creation/refinement of an expert (writes the preprompt and SKILL.md files via save_expert).
    Q_INVOKABLE QObject *startExpertBuilder(const QString &engine, const QString &model, const QString &projectPath,
                                            const QString &goal, const QString &expertId = {});
    // Directory of an expert; it doubles as a Claude Code plugin (.claude-plugin/plugin.json + skills/).
    QString expertDir(const QString &id) const;
    QString expertPrompt(const QString &id) const;
    bool expertHasSkills(const QString &id) const;

    // ---- products / subprojects --------------------------------------------
    // map: {id?, name, description, dispatchEngine, dispatchModel, subprojects: [...]}. Returns the id.
    Q_INVOKABLE QString saveProduct(const QVariantMap &product);
    Q_INVOKABLE void deleteProduct(const QString &id);
    // Product + subproject containing `dir`: {product: {...}, subproject: {...}} or {} if none.
    Q_INVOKABLE QVariantMap productFor(const QString &dir) const;
    // User-initiated smart dispatch: propose porting a change made by `agentId` to sibling subprojects.
    // targets: subproject names (empty = all siblings). Proposals go through App.spawnQueue for approval.
    // Returns "" when proposals were queued (they then appear in App.spawnQueue), else an error message.
    Q_INVOKABLE QString dispatchChange(const QString &agentId, const QStringList &targets, const QString &summary, const QString &details = {});

    // ---- screenshots ----------------------------------------------------------
    // App-managed per-project screenshots folder (agents get it as $ORCH_SCREENSHOT_DIR).
    Q_INVOKABLE QString screenshotDir(const QString &projectPath) const;
    // Newest first: [{path, fileName, caption, agentId, agentName, projectPath, createdAt, sizeBytes}]
    // projectPath "" = all projects.
    Q_INVOKABLE QVariantList screenshots(const QString &projectPath = {}) const;
    // A screenshot as a "data:image/…;base64,…" URL no larger than maxEdge px on its longer side (0 = as is),
    // for clients that can't read the file (the phone). Made off the GUI thread; callback(url) gets "" when
    // the path isn't an image in the gallery.
    Q_INVOKABLE void screenshotPreview(const QString &path, int maxEdge, const QJSValue &callback);
    // An image an agent read (a tool call's path, as the agent named it: a boxed agent's is where its box sees it), as a
    // data URL like screenshotPreview's: the UI can't open a box's files itself. callback(url), "" when it can't be read.
    Q_INVOKABLE void agentImage(const QString &agentId, const QString &path, int maxEdge, const QJSValue &callback);
    Q_INVOKABLE void deleteScreenshot(const QString &path);
    Q_INVOKABLE void setScreenshotCaption(const QString &path, const QString &caption);
    // Ask an agent to take screenshots of something (it saves them into the gallery).
    Q_INVOKABLE void requestScreenshots(const QString &agentId, const QString &what);
    // Integration: copy an image into the project's gallery with metadata. Returns the stored path (or error text via *err).
    QString addScreenshot(const QString &projectPath, const QString &sourcePath, const QString &caption,
                          const QString &agentId, const QString &agentName, QString *err = nullptr);
    // Integration: capture the screen (Wayland grim / X11 import). region "x,y wxh" optional.
    // The capture tool runs off the GUI thread; done(storedPath, error) is called on it afterwards.
    void captureScreen(const QString &projectPath, const QString &caption, const QString &region, const QString &agentId,
                       const QString &agentName, std::function<void(const QString &stored, const QString &error)> done);

    // ---- worktrees ----------------------------------------------------------
    // git runs on a worker thread (mutations one at a time); callbacks are invoked on the GUI thread,
    // and not at all if the Workspace is destroyed first. An empty error string means success.
    using ErrorCallback = std::function<void(const QString &error)>;
    // Name a new worktree for an agent at once, without running git: {ok, error, top, repo, branch,
    // worktree (its directory), path (cwd inside it)}. An agent can be set up with these right away;
    // createWorktree(plan) then makes them exist (git worktree add -b <branch>).
    QVariantMap planWorktree(const QString &cwd, const QString &name);
    void createWorktree(const QVariantMap &plan, std::function<void(const QVariantMap &)> done);
    // planWorktree + createWorktree. Result: the plan, with ok/error from git.
    void createWorktree(const QString &cwd, const QString &name, std::function<void(const QVariantMap &)> done);
    // Agent branches (orch/*) of a project with integration status:
    // [{branch, ahead, behind, merged, lastCommit (QDateTime), subject, worktreePath, agentId, agentName}]
    // Blocking; QML uses refreshBranches.
    QVariantList branches(const QString &projectPath) const;
    // Same, computed on a worker thread; result arrives via branchesReady(projectPath, branches).
    Q_INVOKABLE void refreshBranches(const QString &projectPath);
    // Merge an agent branch into the project's current branch (git merge --no-edit), then delete it and its
    // worktree when worktrees/autoCleanup is on and no busy agent uses it. done(error, cleanedUp).
    void mergeBranch(const QString &projectPath, const QString &branch, std::function<void(const QString &error, bool cleanedUp)> done);
    // Remove every merged orch/* branch and its worktree (skips branches an agent is still busy in).
    // done({removed: [branch], skipped: [{branch, reason}]}).
    void cleanupMerged(const QString &projectPath, std::function<void(const QVariantMap &)> done);
    // Delete an agent branch (and its worktree, if any). force: also when unmerged / dirty.
    void deleteBranch(const QString &projectPath, const QString &branch, bool force, ErrorCallback done);
    // `git worktree remove` (keeps the branch); prunes the metadata when the directory is already gone.
    void removeWorktree(const QString &worktreePath, bool force, ErrorCallback done);
    // QML versions of the above; the optional callback gets the same arguments as `done`.
    Q_INVOKABLE void mergeBranch(const QString &projectPath, const QString &branch, const QJSValue &callback = {});
    Q_INVOKABLE void cleanupMerged(const QString &projectPath, const QJSValue &callback = {});
    Q_INVOKABLE void deleteBranch(const QString &projectPath, const QString &branch, bool force, const QJSValue &callback = {});
    Q_INVOKABLE void removeWorktree(const QString &worktreePath, bool force, const QJSValue &callback = {});

    // ---- prompt assembly (integration) --------------------------------------
    QString contextPromptFor(const QString &cwd) const;
    QString workflowPrompt(const QString &workflowId, const QString &role) const;

    void scheduleRefresh();

signals:
    void projectsChanged();
    void workflowsChanged();
    void expertsChanged();
    void productsChanged();
    void screenshotsChanged(const QString &projectPath);
    void branchesReady(const QString &projectPath, const QVariantList &branches);

private:
    void refreshProjects();
    void loadWorkflows();
    void loadExperts();
    void loadProducts();
    static QVariantList gitBranches(const QString &root); // thread-safe: git only
    QVariantList attachAgents(QVariantList branches) const;
    void watchScreenshots();
    QString dataDir(const QString &sub) const;
    QString contextFile(const QString &projectPath) const;
    void forgetWorktrees(const QStringList &paths);
    // Runs `work` on m_gitPool, then `done(result)` on the GUI thread while this object is alive.
    template<typename Work, typename Done>
    void runGitJob(Work work, Done done);

    AppController *m_app;
    QTimer *m_refresh;
    QThreadPool *m_gitPool;
    QVariantList m_projects;
    QVariantList m_workflows;
    QVariantList m_experts;
    QVariantList m_products;
    class QFileSystemWatcher *m_shotWatcher = nullptr;
    mutable QHash<QString, QString> m_rootCache;
};
