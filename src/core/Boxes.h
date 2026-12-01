#pragma once

#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QProcessEnvironment>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class AppController;
class BoxGateway;
class QProcess;

// basebox project boxes (basebox/doc/projects.md). With basebox installed, every agent runs in the box of its
// project, never on the host: the box is the project's trust domain (its private home, the project folder, what
// the user allowed it). The server stays on the host and controls the boxes:
//   • placement: an agent's box is fixed when it is created (Agent::Options::box) and inherited by everything it
//     causes (workers, side questions, titles, git) — never taken from a path an agent gives or a file a box wrote;
//   • exec: everything that runs for a box runs through `basebox project run <id> --net none ...` (wrap): sealed,
//     with no network but its gateway (BoxGateway), whatever the box allows the user's own terminal in it;
//   • the service directory: basebox binds <host dir> read-only into the box (`project set --add-service
//     orchestrator`); in it the server puts the bridge binary, the hub socket for the box (OrchestrationHub knows the
//     box by the socket), the gateway socket and the agents' launch files (MCP config, prompt, skills);
//   • files: the box's home and folders are box-controlled; the server reads them only through BoxFs.
// QML: `App.boxes`.
class Boxes : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Owned by App")
    // basebox is installed: agents run in project boxes only.
    Q_PROPERTY(bool enabled READ enabled CONSTANT)
    // The user's project boxes: [{id, name, path (its project folder on the host, "" = none), inBox (where the box shows it),
    //   files (attached | private | none), running, root, color, mapped: [project folders]}]
    Q_PROPERTY(QVariantList boxes READ boxes NOTIFY boxesChanged)
    // Claude for the gateway (boxes never see it): an account token (`claude setup-token`) and/or an Anthropic API key
    // (saved for boxes, else the one saved for local agents, else ANTHROPIC_API_KEY on the host). hasClaudeToken: either.
    // claudeAuth is the one in use ("account" | "apikey" | "" = none): the user's choice (setting "boxes/claudeAuth"),
    // else whichever there is. The gateway reads it per request, so a switch applies to running agents too.
    // These are the default Claude account's. With several accounts (ClaudeAccounts) each Claude Code in a box keeps the
    // one it started on: its placeholder names it (claudeSealEnv), and the gateway sends that account's credential.
    // With no default credential for boxes, the first account added stands in for the default one.
    Q_PROPERTY(bool hasClaudeToken READ hasClaudeToken NOTIFY claudeTokenChanged)
    Q_PROPERTY(bool hasClaudeAccount READ hasClaudeAccount NOTIFY claudeTokenChanged)
    Q_PROPERTY(bool hasClaudeKey READ hasClaudeKey NOTIFY claudeTokenChanged)
    Q_PROPERTY(bool hasSavedClaudeKey READ hasSavedClaudeKey NOTIFY claudeTokenChanged)
    Q_PROPERTY(QString claudeAuth READ claudeAuth NOTIFY claudeTokenChanged)
    Q_PROPERTY(bool hasCursorKey READ hasCursorKey NOTIFY cursorKeyChanged)
    Q_PROPERTY(bool hasOpenaiKey READ hasOpenaiKey NOTIFY openaiKeyChanged)
    // Signed in on the host with `codex login` / `cursor-agent login`: every box uses that login (CliLogin.h).
    Q_PROPERTY(bool codexSignedIn READ codexSignedIn NOTIFY loginsChanged)
    Q_PROPERTY(bool cursorSignedIn READ cursorSignedIn NOTIFY loginsChanged)
    // The sign-in under way ("codex" | "cursor" | ""), its page (if the browser didn't open), and why the last one failed.
    Q_PROPERTY(QString signingIn READ signingIn NOTIFY signInChanged)
    Q_PROPERTY(QString signInUrl READ signInUrl NOTIFY signInChanged)
    Q_PROPERTY(QString signInError READ signInError NOTIFY signInChanged)
    // Claude Code is installed as basebox software (what runs in the boxes): yes | no | installing | unknown
    Q_PROPERTY(QString claudeCode READ claudeCode NOTIFY claudeCodeChanged)
    // Recently refused destinations: [{box, host, port, reason, count, last}]
    Q_PROPERTY(QVariantList deniedHosts READ deniedHosts NOTIFY deniedHostsChanged)

public:
    explicit Boxes(AppController *app);
    ~Boxes() override;

    bool enabled() const { return !m_basebox.isEmpty(); }
    QString baseboxPath() const { return m_basebox; }
    QVariantList boxes() const;
    QVariantList deniedHosts() const { return m_denied; }

    // ---- which box a project's agents run in ----
    // The box for a project folder: the user's choice, else the box whose project folder contains it. "" = none.
    Q_INVOKABLE QString boxFor(const QString &projectPath) const;
    // The box's name when `projectPath` is a box's project folder ("" otherwise): a private one is just ".../files".
    Q_INVOKABLE QString nameFor(const QString &projectPath) const;
    // A free box id made from the folder's name.
    Q_INVOKABLE QString suggestId(const QString &projectPath) const;
    // Agents of `projectPath` run in box `id` from now on (an existing box). "" = done, else why not.
    Q_INVOKABLE QString useBox(const QString &projectPath, const QString &id);
    // A new box with `projectPath` attached as its project folder (no shared folders). "" = done, else the error.
    Q_INVOKABLE QString createBox(const QString &projectPath, const QString &id);
    // The app's own box, for agents that work on the app rather than a project (the helper, the builders): private
    // files, no project folder, no shared folders. Created the first time. "" (and *error) if it can't be.
    QString appBox(QString *error = nullptr);
    static constexpr const char *kAppBox = "orchestrator";
    Q_INVOKABLE void refresh();
    QString claudeCode() const { return m_claudeCode; }
    // `basebox software install claude-code` (it downloads Claude Code's installer, outside any box).
    Q_INVOKABLE void installClaudeCode();

    // ---- the gateway ----
    bool hasClaudeToken() const;
    bool hasClaudeAccount() const { return !savedAccountToken().isEmpty(); }
    bool hasClaudeKey() const { return !availableApiKey().isEmpty(); }
    bool hasSavedClaudeKey() const { return !savedApiKey().isEmpty(); }
    QString claudeAuth() const;
    // What the gateway sends for the account in use: the account token / the API key (the other one empty).
    QByteArray claudeToken() const;
    QByteArray claudeApiKey() const;
    // The same for Claude account `account` ("default": as claudeAuth says), and for a placeholder a box presented.
    void claudeCredential(const QString &account, QByteArray *token, QByteArray *apiKey) const;
    void claudeCredentialFor(const QByteArray &placeholder, QByteArray *token, QByteArray *apiKey) const;
    // Stored on the host (0600), never in a box: an API key (sk-ant-api…) or an account token, each in its own file,
    // and the one saved is used from now on. "" = saved, else why not. An empty token removes both.
    Q_INVOKABLE QString setClaudeToken(const QString &token);
    // Removes one saved credential: "account" | "apikey".
    Q_INVOKABLE void removeClaudeCredential(const QString &kind);
    // The Cursor API key boxes' Cursor Agents sign in with (given to the agent's process as CURSOR_API_KEY: Cursor's
    // traffic is a TLS tunnel the gateway can't add a credential to, so unlike Claude's token the box does see it).
    bool hasCursorKey() const;
    QByteArray cursorKey() const;
    Q_INVOKABLE QString setCursorKey(const QString &key);
    // The OpenAI API key boxes' Codex agents sign in with (OPENAI_API_KEY / CODEX_API_KEY in the agent's process; like
    // Cursor's, its traffic is a TLS tunnel the gateway can't add a credential to).
    bool hasOpenaiKey() const;
    QByteArray openaiKey() const;
    Q_INVOKABLE QString setOpenaiKey(const QString &key);

    // ---- Codex and Cursor sign-in (on the host, shared by every box) ----
    bool codexSignedIn() const;
    bool cursorSignedIn() const;
    QString signingIn() const { return m_signingIn; }
    QString signInUrl() const { return m_signInUrl; }
    QString signInError() const { return m_signInError; }
    // Runs the host CLI's login ("codex" | "cursor"): it opens the browser; signInUrl has the page meanwhile.
    Q_INVOKABLE void signIn(const QString &engine);
    Q_INVOKABLE void cancelSignIn();
    // The host CLI's logout, and the copies of that login in boxes.
    Q_INVOKABLE void signOut(const QString &engine);
    Q_INVOKABLE void refreshLogins() { emit loginsChanged(); }
    // Before (and after) a boxed agent of `engine` runs: the box gets the host login, or gives back a fresher one.
    // True when the host is signed in (the agent needs no API key).
    bool syncLogin(const QString &id, const QString &engine);

    Q_INVOKABLE void clearDenied(const QString &id = {});
    // Agents of the box start in Claude Code's bypassPermissions mode (the box is what contains them).
    Q_INVOKABLE bool bypassInBox(const QString &id) const;
    Q_INVOKABLE void setBypassInBox(const QString &id, bool on);

    // ---- for the core ----
    struct Box {
        QString id, name, root, color;
        QString path;          // its project folder as the box sees it ("" = private files)
        QString realDir;       // the same folder on the host (private files: in basebox's data, <data>/files)
        QString files;         // attached | private | none
        bool running = false;
        QString data;          // host: basebox's directory of the box (home/, files/)
        QString home;          // host path of its private home (in the box it is the user's home path)
        QString serviceHost;   // host side of the service directory
        QString serviceInBox;  // the same directory inside the box
        QStringList rwFolders; // other folders it may write (shared folders)
    };
    const Box *box(const QString &id) const;
    // Make the box ready for agents: the service directory, its hub and gateway sockets, the bridge binary. Runs
    // basebox (blocking, a few ms) the first time per box; afterwards it just answers. False + *error if it can't.
    bool prepare(const QString &id, QString *error);
    bool prepared(const QString &id) const { return m_ready.contains(id); }

    struct Launch {
        QString program;
        QStringList arguments;
        QProcessEnvironment environment; // of basebox itself, on the host
    };
    struct Command {
        QString cwd;
        QStringList argv;                 // the program inside the box and its arguments
        QMap<QString, QString> env;       // set inside the box (visible on basebox's command line: no secrets)
        QMap<QString, QString> secretEnv; // set inside the box, passed through basebox's environment (--pass-env)
        QString app;                      // a basebox app whose software runs it (claude-code), else the box's own programs
        bool gateway = false;             // runs under `orch-bridge run`: the API and outbound traffic through BoxGateway
    };
    // The basebox command line that runs `cmd` sealed in box `id` (prepare() first when it uses the gateway).
    Launch wrap(const QString &id, const Command &cmd) const;
    // What every Claude Code in a box gets: the gateway's placeholder token for Claude account `account` ("" = the one in
    // use; the real credential never enters the box) and no traffic of its own past the gateway.
    QMap<QString, QString> claudeSealEnv(const QString &account = {}) const;
    // A one-shot `claude <args>` sealed in box `id` (titles, file summaries), from its home. False + *error if the box
    // can't be prepared.
    bool claudeOneShot(const QString &id, const QStringList &args, Launch *launch, QString *error);
    // A file of the user's for a boxed agent (an attachment): where the box sees it. Already in the box: that path. Else a
    // copy in the box's service directory (read-only for it; files up to 64 MB), else `basebox grant --ro` (folders,
    // larger files; a running box). "" + *error if it can't.
    QString attach(const QString &id, const QString &agentId, const QString &hostPath, QString *error);
    // The in-box path of a file in the box's service directory, and its host path.
    QString serviceFile(const QString &id, const QString &name, bool inBox) const;
    // A host path under the box's home or folders, as the box sees it ("" if the box can't see it).
    QString inBoxPath(const QString &id, const QString &hostPath) const;
    // An in-box path as the host sees it ("" when the host can't reach it: the box's own /tmp, its root, ...).
    QString hostPath(const QString &id, const QString &inBoxPath) const;
    // The folder of the box that contains `path` (its project folder, a shared folder, its home), "" if none.
    QString boxDirFor(const QString &id, const QString &path) const;

    // Thread-safe, for git and index jobs: the box whose folders contain `dir` ("" = none), that folder, and how to run
    // a command there (sealed, `argv` in `dir`) or git.
    static QString boxForPath(const QString &dir);
    static QString boxFolderFor(const QString &dir);
    static bool wrapIn(const QString &dir, const QStringList &argv, QString *program, QStringList *arguments, QProcessEnvironment *env);
    static bool wrapGit(const QString &dir, const QStringList &args, QString *program, QStringList *arguments, QProcessEnvironment *env);

signals:
    void boxesChanged();
    void claudeTokenChanged();
    void cursorKeyChanged();
    void openaiKeyChanged();
    void loginsChanged();
    void signInChanged();
    void deniedHostsChanged();
    void claudeCodeChanged();
    void claudeCodeInstallFinished(bool ok, const QString &output);

private:
    void load(const QByteArray &listing);
    QString tokenFile() const;
    QString runBasebox(const QStringList &args, int *exitCode, QString *err, int timeoutMs = 15000) const;
    void publishPaths(); // BoxFs roots + the thread-safe snapshot
    void hostDenied(const QString &box, const QString &host, quint16 port, const QString &reason);

    AppController *m_app;
    QString m_basebox;
    QString m_dataRoot; // basebox's projects data directory
    QString m_dataRootFallback;
    bool m_dataRootKnown = false;
    QMap<QString, Box> m_boxes;
    QHash<QString, QPointer<BoxGateway>> m_gateways;
    QHash<QString, bool> m_ready;
    QVariantList m_denied;
    QString m_claudeCode = QStringLiteral("unknown");
    QString apiKeyFile() const;
    QByteArray savedAccountToken() const;
    QByteArray savedApiKey() const;
    QByteArray availableApiKey() const;
    void checkClaudeCode();
    QPointer<QProcess> m_login;
    QString m_signingIn, m_signInUrl, m_signInError;
};
