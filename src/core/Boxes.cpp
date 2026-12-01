#include "Boxes.h"

#include "AgentUtil.h"
#include "AppController.h"
#include "BoxFs.h"
#include "BoxGateway.h"
#include "CliLogin.h"
#include "OrchestrationHub.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QReadWriteLock>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <memory>

#include <cstdio>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr auto kService = "orchestrator";

// basebox --porcelain: one record per line, TAB-separated, \\ \t \n escaped.
QStringList porcelainFields(const QByteArray &line)
{
    QStringList out;
    QString cur;
    const QString s = QString::fromUtf8(line);
    for (qsizetype i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('\t')) {
            out << cur;
            cur.clear();
        } else if (c == QLatin1Char('\\') && i + 1 < s.size()) {
            const QChar n = s.at(++i);
            cur += n == QLatin1Char('t') ? QLatin1Char('\t') : n == QLatin1Char('n') ? QLatin1Char('\n') : n;
        } else {
            cur += c;
        }
    }
    out << cur;
    return out;
}

bool under(const QString &path, const QString &dir)
{
    return !dir.isEmpty() && (path == dir || path.startsWith(dir.endsWith(QLatin1Char('/')) ? dir : dir + QLatin1Char('/')));
}

QString canonicalOr(const QString &p)
{
    const QString c = QFileInfo(p).canonicalFilePath();
    return c.isEmpty() ? QDir::cleanPath(p) : c;
}

// A box's folder: where the host has it, where the box sees it (the same unless the box shows it elsewhere, `path=`).
struct Folder {
    QString host, inBox, box;
};

// What git and index jobs (worker threads) need: published by the GUI thread.
struct Snapshot {
    QString basebox;
    QProcessEnvironment env;
    QList<Folder> dirs; // deepest first
};

QString mapUnder(const QString &path, const QString &from, const QString &to)
{
    return path == from ? to : to + path.mid(from.size());
}

QReadWriteLock &snapLock()
{
    static QReadWriteLock l;
    return l;
}

Snapshot &snap()
{
    static Snapshot s;
    return s;
}

// basebox's own environment: ours, without what would only confuse it or a box (credentials, a parent session).
QProcessEnvironment baseboxEnvironment()
{
    QProcessEnvironment env = AgentUtil::agentEnvironment();
    for (const char *k : {"ANTHROPIC_API_KEY", "ANTHROPIC_AUTH_TOKEN", "CLAUDE_CODE_OAUTH_TOKEN", "ANTHROPIC_BASE_URL", "OPENAI_API_KEY",
                          "CURSOR_API_KEY", "GITHUB_TOKEN", "GH_TOKEN"})
        env.remove(QLatin1String(k));
    return env;
}

} // namespace

Boxes::Boxes(AppController *app)
    : QObject(app)
    , m_app(app)
{
    // ORCH_BASEBOX: a basebox to use instead of the one on PATH (tests); set but empty = none (boxes off).
    if (qEnvironmentVariableIsSet("ORCH_BASEBOX"))
        m_basebox = qEnvironmentVariable("ORCH_BASEBOX");
    else
        m_basebox = QStandardPaths::findExecutable(QStringLiteral("basebox"));
    QString data = qEnvironmentVariable("XDG_DATA_HOME");
    if (data.isEmpty())
        data = QDir::homePath() + QStringLiteral("/.local/share");
    m_dataRoot = m_dataRootFallback = data + QStringLiteral("/basebox/projects"); // until basebox says (load)
    // Claude's credential for boxes follows the local agents' saved key and the choice between the two (claudeAuth).
    connect(app, &AppController::claudeApiKeyChanged, this, &Boxes::claudeTokenChanged);
    connect(app, &AppController::settingsChanged, this, &Boxes::claudeTokenChanged);
    connect(app->claudeAccounts(), &ClaudeAccounts::accountsChanged, this, &Boxes::claudeTokenChanged);
    if (enabled())
        refresh();
}

Boxes::~Boxes() = default;

QString Boxes::runBasebox(const QStringList &args, int *exitCode, QString *err, int timeoutMs) const
{
    QProcess p;
    p.setProcessEnvironment(baseboxEnvironment());
    p.setStandardInputFile(QProcess::nullDevice()); // no prompts: nobody to answer them
    p.start(m_basebox, args);
    if (!p.waitForFinished(timeoutMs) || p.exitStatus() != QProcess::NormalExit) {
        p.kill();
        p.waitForFinished(1000);
        if (exitCode)
            *exitCode = -1;
        if (err)
            *err = p.error() == QProcess::FailedToStart ? QStringLiteral("basebox could not be started (%1)").arg(m_basebox)
                                                         : QStringLiteral("basebox %1 did not finish").arg(args.value(0) + QLatin1Char(' ') + args.value(1));
        return {};
    }
    if (exitCode)
        *exitCode = p.exitCode();
    const QString stderrText = QString::fromUtf8(p.readAllStandardError()).trimmed();
    if (err) {
        // "error - ..." lines are what basebox has to say; notes are noise here.
        QStringList errors;
        for (const QString &l : stderrText.split(QLatin1Char('\n')))
            if (l.startsWith(QLatin1String("error - ")))
                errors << l.mid(8);
        *err = errors.isEmpty() ? stderrText : errors.join(QStringLiteral("; "));
    }
    return QString::fromUtf8(p.readAllStandardOutput());
}

void Boxes::refresh()
{
    if (!enabled())
        return;
    int code = 0;
    QString err;
    const QString out = runBasebox({QStringLiteral("project"), QStringLiteral("list"), QStringLiteral("--porcelain")}, &code, &err);
    if (code != 0) {
        qWarning("boxes: `basebox project list` failed: %s", qPrintable(err));
        return;
    }
    load(out.toUtf8());
}

void Boxes::load(const QByteArray &listing)
{
    QMap<QString, Box> boxes;
    for (const QByteArray &line : listing.split('\n')) {
        if (line.trimmed().isEmpty())
            continue;
        // id name root running files path real perms share color apps own dev terminal
        const QStringList f = porcelainFields(line);
        if (f.size() < 7 || f.at(0) == QLatin1String("home"))
            continue; // the built-in home box is the user's own home, not a project
        Box b = m_boxes.value(f.at(0)); // keeps what prepare() learnt
        b.id = f.at(0);
        b.name = f.at(1);
        b.root = f.at(2);
        b.running = f.at(3) == QLatin1String("1");
        // attached: a folder of yours; private: basebox keeps it (<data>/files, shown at ~/Projects/<id>); none: no folder
        b.files = f.at(4);
        const bool hasFolder = b.files != QLatin1String("none") && !f.at(5).isEmpty();
        b.path = hasFolder ? QDir::cleanPath(f.at(5)) : QString();
        b.realDir = hasFolder ? QDir::cleanPath(f.at(6).isEmpty() ? f.at(5) : f.at(6)) : QString();
        b.color = f.value(9);
        if (b.data.isEmpty())
            b.data = m_dataRoot + QLatin1Char('/') + b.id;
        b.home = b.data + QStringLiteral("/home");
        boxes.insert(b.id, b);
    }
    // Where basebox keeps the boxes' homes, as basebox says (ours may be another sandbox's view: a controller with the
    // `boxes` permission sees it at the host's path, which needn't be under our own XDG_DATA_HOME).
    if (!boxes.isEmpty() && !m_dataRootKnown) {
        int code = 0;
        const QString show = runBasebox({QStringLiteral("project"), QStringLiteral("show"), boxes.firstKey(), QStringLiteral("--porcelain")}, &code, nullptr);
        for (const QString &line : show.split(QLatin1Char('\n'))) {
            const QStringList f = porcelainFields(line.toUtf8());
            if (code == 0 && f.value(0) == QLatin1String("data") && !f.value(1).isEmpty()) {
                m_dataRoot = QFileInfo(QDir::cleanPath(f.at(1))).path();
                m_dataRootKnown = true;
            }
        }
        for (Box &b : boxes)
            if (b.data == m_dataRootFallback + QLatin1Char('/') + b.id) {
                b.data = m_dataRoot + QLatin1Char('/') + b.id;
                b.home = b.data + QStringLiteral("/home");
            }
    }
    m_boxes = boxes;
    publishPaths();
    emit boxesChanged();
}

void Boxes::publishPaths()
{
    // Every box's home and private files are box-controlled, whether or not agents use it (paths may point there),
    // and so are the project folders and shared folders boxes write.
    for (const QString &id : QDir(m_dataRoot).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        BoxFs::addRoot(m_dataRoot + QLatin1Char('/') + id + QStringLiteral("/home"));
        BoxFs::addRoot(m_dataRoot + QLatin1Char('/') + id + QStringLiteral("/files"));
    }
    QList<Folder> dirs;
    for (const Box &b : std::as_const(m_boxes)) {
        BoxFs::addRoot(b.home);
        dirs << Folder{b.home, QDir::homePath(), b.id}; // its home is where ours is, inside
        if (!b.realDir.isEmpty()) {
            BoxFs::addRoot(b.realDir);
            dirs << Folder{b.realDir, b.path.isEmpty() ? b.realDir : b.path, b.id};
        }
        for (const QString &d : b.rwFolders) {
            BoxFs::addRoot(d);
            dirs << Folder{d, d, b.id};
        }
    }
    std::sort(dirs.begin(), dirs.end(), [](const Folder &a, const Folder &b) { return a.host.size() > b.host.size(); });
    QWriteLocker lock(&snapLock());
    snap().basebox = m_basebox;
    snap().env = baseboxEnvironment();
    snap().dirs = dirs;
}

QVariantList Boxes::boxes() const
{
    const QVariantMap map = m_app->setting(QStringLiteral("boxes/map")).toMap();
    QVariantList out;
    for (const Box &b : m_boxes) {
        QStringList mapped;
        for (auto it = map.cbegin(); it != map.cend(); ++it)
            if (it.value().toString() == b.id)
                mapped << it.key();
        out << QVariantMap{{QStringLiteral("id"), b.id}, {QStringLiteral("name"), b.name}, {QStringLiteral("path"), b.realDir},
                           {QStringLiteral("inBox"), b.path}, {QStringLiteral("files"), b.files},
                           {QStringLiteral("running"), b.running}, {QStringLiteral("root"), b.root}, {QStringLiteral("color"), b.color},
                           {QStringLiteral("mapped"), mapped}};
    }
    return out;
}

QString Boxes::nameFor(const QString &projectPath) const
{
    const QString path = QDir::cleanPath(projectPath);
    for (const Box &b : m_boxes)
        if (!b.realDir.isEmpty() && b.realDir == path)
            return b.name.isEmpty() ? b.id : b.name;
    return {};
}

const Boxes::Box *Boxes::box(const QString &id) const
{
    auto it = m_boxes.constFind(id);
    return it == m_boxes.cend() ? nullptr : &it.value();
}

QString Boxes::boxFor(const QString &projectPathIn) const
{
    if (!enabled() || projectPathIn.isEmpty())
        return {};
    const QString path = QDir::cleanPath(projectPathIn);
    const QString chosen = m_app->setting(QStringLiteral("boxes/map")).toMap().value(path).toString();
    if (!chosen.isEmpty() && m_boxes.contains(chosen))
        return chosen;
    // The box whose project folder contains it (the deepest such folder).
    const QString canon = canonicalOr(path);
    QString best;
    qsizetype bestLen = -1;
    for (const Box &b : m_boxes)
        if (!b.realDir.isEmpty() && (under(path, b.realDir) || under(canon, canonicalOr(b.realDir))) && b.realDir.size() > bestLen) {
            best = b.id;
            bestLen = b.realDir.size();
        }
    return best;
}

QString Boxes::suggestId(const QString &projectPath) const
{
    QString base = QFileInfo(QDir::cleanPath(projectPath)).fileName().toLower();
    base.replace(QRegularExpression(QStringLiteral("[^a-z0-9_-]+")), QStringLiteral("-"));
    while (base.startsWith(QLatin1Char('-')) || base.startsWith(QLatin1Char('_')))
        base.remove(0, 1);
    base = base.left(40);
    if (base.isEmpty() || base == QLatin1String("home"))
        base = QStringLiteral("project");
    QString id = base;
    for (int n = 2; m_boxes.contains(id); ++n)
        id = QStringLiteral("%1-%2").arg(base).arg(n);
    return id;
}

QString Boxes::useBox(const QString &projectPathIn, const QString &id)
{
    const QString path = QDir::cleanPath(projectPathIn);
    const Box *b = box(id);
    if (!b)
        return QStringLiteral("There is no box \"%1\".").arg(id);
    if (b->realDir.isEmpty() || !(under(path, b->realDir) || under(canonicalOr(path), canonicalOr(b->realDir))))
        return QStringLiteral("Box %1 doesn't have %2 in it: its project folder is %3.")
            .arg(id, m_app->shortenPath(path), b->realDir.isEmpty() ? QStringLiteral("none") : m_app->shortenPath(b->realDir));
    QVariantMap map = m_app->setting(QStringLiteral("boxes/map")).toMap();
    map.insert(path, id);
    m_app->setSetting(QStringLiteral("boxes/map"), map);
    emit boxesChanged();
    return {};
}

QString Boxes::createBox(const QString &projectPathIn, const QString &id)
{
    if (!enabled())
        return QStringLiteral("basebox is not installed");
    const QString path = QDir::cleanPath(projectPathIn);
    if (!QFileInfo(path).isDir())
        return QStringLiteral("%1 is not a folder").arg(path);
    if (path == QDir::homePath() || path == QDir::rootPath())
        return QStringLiteral("Your whole home can't be a project folder: choose the project's own folder.");
    static const QRegularExpression valid(QStringLiteral("^[a-z0-9][a-z0-9_-]{0,47}$"));
    if (!valid.match(id).hasMatch() || id == QLatin1String("home"))
        return QStringLiteral("A box name is lowercase letters, digits, - and _ (up to 48).");
    int code = 0;
    QString err;
    runBasebox({QStringLiteral("project"), QStringLiteral("new"), id, QStringLiteral("--files"), path, QStringLiteral("--no-share"),
                QStringLiteral("--porcelain")},
               &code, &err, 60000);
    if (code != 0)
        return err.isEmpty() ? QStringLiteral("basebox could not create the box") : err;
    refresh();
    return useBox(path, id);
}

QString Boxes::appBox(QString *error)
{
    if (!enabled())
        return {};
    const QString id = QLatin1String(kAppBox);
    if (!m_boxes.contains(id))
        refresh();
    if (!m_boxes.contains(id)) {
        int code = 0;
        QString err;
        runBasebox({QStringLiteral("project"), QStringLiteral("new"), id, QStringLiteral("--name"), QStringLiteral("Orchestrator"),
                    QStringLiteral("--files"), QStringLiteral("private"), QStringLiteral("--no-share"), QStringLiteral("--porcelain")},
                   &code, &err, 60000);
        if (code != 0) {
            if (error)
                *error = err.isEmpty() ? QStringLiteral("basebox could not create the box %1").arg(id) : err;
            return {};
        }
        refresh();
    }
    return m_boxes.contains(id) ? id : QString();
}

// ---------------------------------------------------------------------------
// Preparing a box for agents
// ---------------------------------------------------------------------------

void Boxes::checkClaudeCode()
{
    if (m_claudeCode == QLatin1String("installing"))
        return;
    int code = 0;
    QString err;
    const QString out = runBasebox({QStringLiteral("software"), QStringLiteral("list"), QStringLiteral("--porcelain")}, &code, &err);
    QString state = code == 0 ? QStringLiteral("no") : QStringLiteral("unknown");
    for (const QString &line : out.split(QLatin1Char('\n')))
        if (porcelainFields(line.toUtf8()).value(0) == QLatin1String("claude-code"))
            state = QStringLiteral("yes");
    if (state != m_claudeCode) {
        m_claudeCode = state;
        emit claudeCodeChanged();
    }
}

void Boxes::installClaudeCode()
{
    if (!enabled() || m_claudeCode == QLatin1String("installing"))
        return;
    m_claudeCode = QStringLiteral("installing");
    emit claudeCodeChanged();
    auto *p = new QProcess(this);
    p->setProcessEnvironment(baseboxEnvironment());
    p->setStandardInputFile(QProcess::nullDevice());
    p->setProcessChannelMode(QProcess::MergedChannels);
    connect(p, &QProcess::finished, this, [this, p](int code, QProcess::ExitStatus how) {
        const QString output = QString::fromUtf8(p->readAll()).trimmed();
        p->deleteLater();
        m_claudeCode = QStringLiteral("unknown");
        checkClaudeCode();
        emit claudeCodeInstallFinished(how == QProcess::NormalExit && code == 0 && m_claudeCode == QLatin1String("yes"), output.right(2000));
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        p->deleteLater();
        m_claudeCode = QStringLiteral("unknown");
        emit claudeCodeChanged();
        emit claudeCodeInstallFinished(false, p->errorString());
    });
    p->start(m_basebox, {QStringLiteral("software"), QStringLiteral("install"), QStringLiteral("claude-code"), QStringLiteral("--yes")});
}

bool Boxes::prepare(const QString &id, QString *error)
{
    if (m_ready.contains(id))
        return true;
    auto fail = [error](const QString &e) {
        if (error)
            *error = e;
        return false;
    };
    if (!enabled())
        return fail(QStringLiteral("basebox is not installed"));
    if (m_claudeCode != QLatin1String("yes"))
        checkClaudeCode();
    if (m_claudeCode != QLatin1String("yes"))
        return fail(m_claudeCode == QLatin1String("installing")
                        ? QStringLiteral("Claude Code is being installed for boxes; try again in a moment")
                        : QStringLiteral("Claude Code isn't installed for basebox boxes yet: install it in Settings → Logins "
                                         "(or run `basebox software install claude-code`)"));
    if (!m_boxes.contains(id))
        refresh();
    if (!m_boxes.contains(id))
        return fail(QStringLiteral("there is no basebox box \"%1\"").arg(id));
    Box &b = m_boxes[id];

    // What the box is: its data directory, its shared folders (rw: box-controlled).
    int code = 0;
    QString err;
    const QString show = runBasebox({QStringLiteral("project"), QStringLiteral("show"), id, QStringLiteral("--porcelain")}, &code, &err);
    if (code != 0)
        return fail(QStringLiteral("basebox project show %1: %2").arg(id, err));
    b.rwFolders.clear();
    for (const QString &line : show.split(QLatin1Char('\n'))) {
        const QStringList f = porcelainFields(line.toUtf8());
        if (f.value(0) == QLatin1String("data") && !f.value(1).isEmpty()) {
            b.data = QDir::cleanPath(f.at(1));
            b.home = b.data + QStringLiteral("/home");
        } else if (f.value(0) == QLatin1String("folder")) {
            // m:PATH[:DEST]; ro and cow folders can't be changed from the box
            const QString spec = f.value(1);
            if (spec.startsWith(QLatin1String("rw:"))) {
                QString dir = spec.mid(3).section(QLatin1Char(':'), 0, 0);
                if (dir == QLatin1String("~") || dir.startsWith(QLatin1String("~/")))
                    dir = QDir::homePath() + dir.mid(1); // basebox writes them as configured
                b.rwFolders << QDir::cleanPath(dir);
            }
        }
    }

    // The service directory (basebox binds it read-only into the box).
    auto services = [&]() {
        QString host, inBox;
        const QString out = runBasebox({QStringLiteral("project"), QStringLiteral("services"), id, QStringLiteral("--porcelain")}, &code, &err);
        for (const QString &line : out.split(QLatin1Char('\n'))) {
            const QStringList f = porcelainFields(line.toUtf8());
            if (f.value(0) == QLatin1String(kService) && f.size() >= 3) {
                host = f.at(1);
                inBox = f.at(2);
            }
        }
        return qMakePair(host, inBox);
    };
    auto dirs = services();
    if (dirs.first.isEmpty()) {
        runBasebox({QStringLiteral("project"), QStringLiteral("set"), id, QStringLiteral("--add-service"), QLatin1String(kService)}, &code, &err);
        if (code != 0)
            return fail(QStringLiteral("basebox could not give box %1 the orchestrator service: %2").arg(id, err));
        dirs = services();
    }
    if (dirs.first.isEmpty() || dirs.second.isEmpty())
        return fail(QStringLiteral("basebox has no service directory for box %1 (is basebox too old? `basebox project services` is needed)").arg(id));
    b.serviceHost = QDir::cleanPath(dirs.first);
    b.serviceInBox = QDir::cleanPath(dirs.second);
    // It must be ours alone on the host: the box sees it read-only, nobody else at all.
    QDir().mkpath(b.serviceHost);
    struct stat st {};
    const QByteArray hostDir = QFile::encodeName(b.serviceHost);
    if (::lstat(hostDir.constData(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != ::getuid())
        return fail(QStringLiteral("the service directory %1 is not a directory of yours").arg(b.serviceHost));
    ::chmod(hostDir.constData(), 0700);
    QDir().mkpath(b.serviceHost + QStringLiteral("/agents"));

    // The bridge: a copy in the service directory (the box can't see the app's own directory).
    const QString bridge = m_app->bridgePath(), copy = b.serviceHost + QStringLiteral("/orch-bridge");
    const QFileInfo src(bridge), dst(copy);
    if (!src.isFile())
        return fail(QStringLiteral("orch-bridge is missing next to the server (%1)").arg(bridge));
    if (!dst.isFile() || dst.size() != src.size() || dst.lastModified() < src.lastModified()) {
        const QString tmp = copy + QStringLiteral(".new");
        QFile::remove(tmp);
        if (!QFile::copy(bridge, tmp) || !QFile::setPermissions(tmp, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner)
            || ::rename(QFile::encodeName(tmp).constData(), QFile::encodeName(copy).constData()) != 0)
            return fail(QStringLiteral("could not copy orch-bridge into %1").arg(b.serviceHost));
    }

    // The hub for this box (its agents' team tools) and its gateway.
    OrchestrationHub *hub = m_app->hub();
    if (!hub || !hub->listenForBox(id, b.serviceHost + QStringLiteral("/hub.sock"), &err))
        return fail(QStringLiteral("the hub can't listen for box %1: %2").arg(id, err));
    if (!m_gateways.value(id)) {
        BoxGateway::Settings s;
        s.token = [this] { return claudeToken(); };
        s.apiKey = [this] { return claudeApiKey(); };
        s.credentials = [this](const QByteArray &presented, QByteArray *token, QByteArray *apiKey) {
            claudeCredentialFor(presented, token, apiKey);
        };
        // Tests: a plain local stand-in for the API (host:port).
        if (const QString up = qEnvironmentVariable("ORCH_GATEWAY_UPSTREAM"); !up.isEmpty()) {
            s.upstreamHost = up.section(QLatin1Char(':'), 0, 0);
            s.upstreamPort = quint16(up.section(QLatin1Char(':'), 1).toUInt());
            s.upstreamTls = false;
        }
        auto *gw = new BoxGateway(id, b.serviceHost + QStringLiteral("/proxy.sock"), s, this);
        if (!gw->listen(&err)) {
            delete gw;
            return fail(QStringLiteral("the gateway for box %1 can't listen: %2").arg(id, err));
        }
        connect(gw, &BoxGateway::hostDenied, this, &Boxes::hostDenied);
        m_gateways.insert(id, gw);
    }
    publishPaths();
    m_ready.insert(id, true);
    return true;
}

Boxes::Launch Boxes::wrap(const QString &id, const Command &cmd) const
{
    Launch l;
    l.program = m_basebox;
    l.environment = baseboxEnvironment();
    QStringList &a = l.arguments;
    a << QStringLiteral("project") << QStringLiteral("run") << id << QStringLiteral("--net") << QStringLiteral("none");
    if (!cmd.cwd.isEmpty())
        a << QStringLiteral("--cwd") << cmd.cwd;
    QMap<QString, QString> env = cmd.env;
    if (cmd.gateway) {
        // The relay sets ANTHROPIC_BASE_URL and the proxies to its port; the port itself is no proxy's business.
        env.insert(QStringLiteral("NO_PROXY"), QStringLiteral("127.0.0.1,localhost,::1"));
        env.insert(QStringLiteral("no_proxy"), QStringLiteral("127.0.0.1,localhost,::1"));
    }
    for (auto it = env.cbegin(); it != env.cend(); ++it)
        a << QStringLiteral("--env") << it.key() + QLatin1Char('=') + it.value();
    for (auto it = cmd.secretEnv.cbegin(); it != cmd.secretEnv.cend(); ++it) {
        a << QStringLiteral("--pass-env") << it.key();
        l.environment.insert(it.key(), it.value());
    }
    const QString bridge = serviceFile(id, QStringLiteral("orch-bridge"), true);
    const QStringList relay{QStringLiteral("run"), QStringLiteral("--proxy"), serviceFile(id, QStringLiteral("proxy.sock"), true),
                            QStringLiteral("--url-env"), QStringLiteral("ANTHROPIC_BASE_URL"),
                            QStringLiteral("--url-env"), QStringLiteral("HTTPS_PROXY"), QStringLiteral("--url-env"), QStringLiteral("https_proxy"),
                            QStringLiteral("--url-env"), QStringLiteral("HTTP_PROXY"), QStringLiteral("--url-env"), QStringLiteral("http_proxy"),
                            QStringLiteral("--")};
    if (!cmd.app.isEmpty()) {
        // The app's software (PATH, its environment) runs it; --exec names the program (the relay, or the app's own).
        a << QStringLiteral("--app") << cmd.app << QStringLiteral("--mode") << QStringLiteral("isolated");
        if (cmd.gateway)
            a << QStringLiteral("--exec") << bridge << QStringLiteral("--") << relay << cmd.argv;
        else
            a << QStringLiteral("--exec") << cmd.argv.value(0) << QStringLiteral("--") << cmd.argv.mid(1);
    } else {
        a << QStringLiteral("--");
        if (cmd.gateway)
            a << bridge << relay;
        a << cmd.argv;
    }
    return l;
}

static const char kOAuthPlaceholder[] = "sk-ant-oat01-orchestrator-gateway-placeholder";
static const char kApiKeyPlaceholder[] = "sk-ant-api03-orchestrator-gateway-placeholder";
static const char kAccountTag[] = "-acct-"; // + the account's id: a Claude account other than the default one

QMap<QString, QString> Boxes::claudeSealEnv(const QString &accountIn) const
{
    QMap<QString, QString> env{{QStringLiteral("CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC"), QStringLiteral("1")},
                               {QStringLiteral("DISABLE_AUTOUPDATER"), QStringLiteral("1")}};
    const QString account = accountIn.isEmpty() ? m_app->claudeAccounts()->active() : accountIn;
    QByteArray token, key;
    claudeCredential(account, &token, &key);
    // Match Claude Code's authentication mode without exposing the host credential; the placeholder names the account
    // (not the default one), so the gateway keeps this Claude Code on it.
    const QString tag = m_app->claudeAccounts()->credential(account, nullptr, nullptr) ? QLatin1String(kAccountTag) + account : QString();
    if (!key.isEmpty())
        env.insert(QStringLiteral("ANTHROPIC_API_KEY"), QLatin1String(kApiKeyPlaceholder) + tag);
    else
        env.insert(QStringLiteral("CLAUDE_CODE_OAUTH_TOKEN"), QLatin1String(kOAuthPlaceholder) + tag);
    return env;
}

bool Boxes::claudeOneShot(const QString &id, const QStringList &args, Launch *launch, QString *error)
{
    if (!prepare(id, error))
        return false;
    Command cmd;
    cmd.cwd = QDir::homePath(); // the box's home: no project instructions to load
    cmd.argv = QStringList{QStringLiteral("claude")} + args;
    cmd.env = claudeSealEnv();
    cmd.app = QStringLiteral("claude-code");
    cmd.gateway = true;
    *launch = wrap(id, cmd);
    return true;
}

QString Boxes::attach(const QString &id, const QString &agentId, const QString &hostPathIn, QString *error)
{
    const QString hostPath = QDir::cleanPath(hostPathIn);
    if (const QString seen = inBoxPath(id, hostPath); !seen.isEmpty())
        return seen;
    if (!prepare(id, error))
        return {};
    const QFileInfo fi(hostPath);
    constexpr qint64 maxCopy = 64 * 1024 * 1024;
    if (fi.isFile() && fi.size() <= maxCopy) {
        // The service directory is ours: nothing in the box can point a write there at one of our files.
        const QString dir = serviceFile(id, QStringLiteral("attachments/") + agentId, false);
        QDir().mkpath(dir);
        const QDateTime old = QDateTime::currentDateTime().addDays(-2); // the runtime directory is memory
        for (const QFileInfo &f : QDir(dir).entryInfoList(QDir::Files))
            if (f.lastModified() < old)
                QFile::remove(f.filePath());
        QString name = fi.fileName();
        for (int n = 2; QFileInfo::exists(dir + QLatin1Char('/') + name); ++n)
            name = QStringLiteral("%1-%2%3").arg(fi.completeBaseName()).arg(n).arg(fi.suffix().isEmpty() ? QString() : QLatin1Char('.') + fi.suffix());
        if (!QFile::copy(hostPath, dir + QLatin1Char('/') + name)) {
            if (error)
                *error = QStringLiteral("could not copy it into the box");
            return {};
        }
        return serviceFile(id, QStringLiteral("attachments/%1/%2").arg(agentId, name), true);
    }
    int code = 0;
    QString err;
    const QString out = runBasebox({QStringLiteral("grant"), QStringLiteral("project:") + id, QStringLiteral("--ro"), hostPath,
                                    QStringLiteral("--porcelain")},
                                   &code, &err);
    const QString inBox = porcelainFields(out.section(QLatin1Char('\n'), 0, 0).toUtf8()).value(0);
    if (code != 0 || inBox.isEmpty()) {
        if (error)
            *error = err.isEmpty() ? QStringLiteral("basebox could not grant it to box %1").arg(id) : err;
        return {};
    }
    return inBox;
}

QString Boxes::serviceFile(const QString &id, const QString &name, bool inBox) const
{
    const Box *b = box(id);
    if (!b)
        return {};
    const QString dir = inBox ? b->serviceInBox : b->serviceHost;
    return dir.isEmpty() ? QString() : dir + QLatin1Char('/') + name;
}

QString Boxes::inBoxPath(const QString &id, const QString &hostPathIn) const
{
    const Box *b = box(id);
    if (!b)
        return {};
    const QString p = QDir::cleanPath(hostPathIn);
    if (under(p, b->realDir))
        return mapUnder(p, b->realDir, b->path.isEmpty() ? b->realDir : b->path); // the project folder, where the box shows it
    for (const QString &d : b->rwFolders)
        if (under(p, d))
            return p; // shared folders appear at their own path
    if (under(p, b->home))
        return QDir::homePath() + p.mid(b->home.size()); // its home is where the user's is
    if (under(p, b->serviceHost))
        return b->serviceInBox + p.mid(b->serviceHost.size());
    return {};
}

QString Boxes::hostPath(const QString &id, const QString &inBoxIn) const
{
    const Box *b = box(id);
    if (!b)
        return {};
    const QString p = QDir::cleanPath(inBoxIn);
    if (!b->path.isEmpty() && under(p, b->path))
        return mapUnder(p, b->path, b->realDir);
    for (const QString &d : b->rwFolders)
        if (under(p, d))
            return p;
    if (under(p, QDir::homePath()))
        return b->home + p.mid(QDir::homePath().size());
    return {};
}

QString Boxes::boxDirFor(const QString &id, const QString &pathIn) const
{
    const Box *b = box(id);
    if (!b)
        return {};
    const QString p = QDir::cleanPath(pathIn);
    QString best;
    for (const QString &d : QStringList{b->realDir, b->home} + b->rwFolders) // host paths
        if (under(p, d) && d.size() > best.size())
            best = d;
    return best;
}

QString Boxes::boxForPath(const QString &dirIn)
{
    const QString dir = QDir::cleanPath(dirIn);
    QReadLocker lock(&snapLock());
    for (const Folder &d : std::as_const(snap().dirs))
        if (under(dir, d.host))
            return d.box;
    return {};
}

QString Boxes::boxFolderFor(const QString &dirIn)
{
    const QString dir = QDir::cleanPath(dirIn);
    QReadLocker lock(&snapLock());
    for (const Folder &d : std::as_const(snap().dirs))
        if (under(dir, d.host))
            return d.host;
    return {};
}

bool Boxes::wrapIn(const QString &dirIn, const QStringList &argv, QString *program, QStringList *arguments, QProcessEnvironment *env)
{
    const QString dir = QDir::cleanPath(dirIn);
    QReadLocker lock(&snapLock());
    for (const Folder &d : std::as_const(snap().dirs)) {
        if (!under(dir, d.host))
            continue;
        *program = snap().basebox;
        *arguments = QStringList{QStringLiteral("project"), QStringLiteral("run"), d.box, QStringLiteral("--net"), QStringLiteral("none"),
                                 QStringLiteral("--cwd"), mapUnder(dir, d.host, d.inBox), QStringLiteral("--env"),
                                 QStringLiteral("GIT_TERMINAL_PROMPT=0"), QStringLiteral("--")}
                     + argv;
        *env = snap().env;
        return true;
    }
    return false;
}

bool Boxes::wrapGit(const QString &dir, const QStringList &args, QString *program, QStringList *arguments, QProcessEnvironment *env)
{
    // In the box: a repository the box can write may make git run anything (core.fsmonitor, hooks, filters).
    return wrapIn(dir, QStringList{QStringLiteral("git")} + args, program, arguments, env);
}

// ---------------------------------------------------------------------------
// Token, bypass
// ---------------------------------------------------------------------------

QString Boxes::tokenFile() const
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.config/Orchestrator");
    return dir + QStringLiteral("/claude-box-token");
}

QString Boxes::apiKeyFile() const
{
    return QFileInfo(tokenFile()).absolutePath() + QStringLiteral("/claude-box-api-key");
}

static QByteArray readSecret(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.read(4096).trimmed();
}

static bool isApiKey(const QByteArray &credential)
{
    return credential.startsWith("sk-ant-api");
}

QByteArray Boxes::savedAccountToken() const
{
    const QByteArray saved = readSecret(tokenFile());
    return isApiKey(saved) ? QByteArray() : saved;
}

QByteArray Boxes::savedApiKey() const
{
    const QByteArray key = readSecret(apiKeyFile());
    if (!key.isEmpty())
        return key;
    const QByteArray legacy = readSecret(tokenFile()); // before the two had files of their own
    return isApiKey(legacy) ? legacy : QByteArray();
}

QByteArray Boxes::availableApiKey() const
{
    if (const QByteArray saved = savedApiKey(); !saved.isEmpty())
        return saved;
    if (const QByteArray local = m_app->savedClaudeApiKey(); !local.isEmpty())
        return local;
    return qgetenv("ANTHROPIC_API_KEY").trimmed();
}

QString Boxes::claudeAuth() const
{
    const bool account = hasClaudeAccount(), key = hasClaudeKey();
    const QString chosen = m_app->setting(QStringLiteral("boxes/claudeAuth"), QStringLiteral("account")).toString();
    if (chosen == QLatin1String("apikey") ? key : !account && key)
        return QStringLiteral("apikey");
    return account ? QStringLiteral("account") : QString();
}

bool Boxes::hasClaudeToken() const
{
    return hasClaudeAccount() || hasClaudeKey() || m_app->claudeAccounts()->hasExtra();
}

void Boxes::claudeCredential(const QString &account, QByteArray *token, QByteArray *apiKey) const
{
    token->clear();
    apiKey->clear();
    const ClaudeAccounts *accounts = m_app->claudeAccounts();
    QString kind;
    QByteArray secret;
    bool other = accounts->credential(account, &kind, &secret);
    if (!other && !hasClaudeAccount() && !hasClaudeKey()) {
        // No credential of the default account's for boxes: the first account added.
        const QVariantList all = accounts->accounts();
        other = all.size() > 1 && accounts->credential(all.at(1).toMap().value(QStringLiteral("id")).toString(), &kind, &secret);
    }
    if (other) {
        (kind == QLatin1String("apikey") ? *apiKey : *token) = secret;
        return;
    }
    const QString auth = claudeAuth();
    if (auth == QLatin1String("account"))
        *token = savedAccountToken();
    else if (auth == QLatin1String("apikey"))
        *apiKey = availableApiKey();
}

void Boxes::claudeCredentialFor(const QByteArray &placeholder, QByteArray *token, QByteArray *apiKey) const
{
    const int tag = placeholder.indexOf(kAccountTag);
    QString account = QString::fromLatin1(ClaudeAccounts::kDefault);
    if (tag > 0 && (placeholder.startsWith(kOAuthPlaceholder) || placeholder.startsWith(kApiKeyPlaceholder))) {
        account = QString::fromLatin1(placeholder.mid(tag + int(qstrlen(kAccountTag))));
        if (!m_app->claudeAccounts()->credential(account, nullptr, nullptr))
            account = m_app->claudeAccounts()->active(); // removed since: the one in use
    }
    claudeCredential(account, token, apiKey);
}

QByteArray Boxes::claudeToken() const
{
    QByteArray token, key;
    claudeCredential(m_app->claudeAccounts()->active(), &token, &key);
    return token;
}

QByteArray Boxes::claudeApiKey() const
{
    QByteArray token, key;
    claudeCredential(m_app->claudeAccounts()->active(), &token, &key);
    return key;
}

QString Boxes::setClaudeToken(const QString &tokenIn)
{
    const QString token = tokenIn.trimmed();
    if (token.isEmpty()) {
        QFile::remove(tokenFile());
        QFile::remove(apiKeyFile());
        emit claudeTokenChanged();
        return {};
    }
    static const QRegularExpression shape(QStringLiteral("^[A-Za-z0-9_\\-]{20,400}$"));
    if (!shape.match(token).hasMatch())
        return QStringLiteral("Enter an Anthropic API key or a token from `claude setup-token` (one line).");
    const bool key = isApiKey(token.toLatin1());
    if (!key && isApiKey(readSecret(tokenFile()))) {
        // A key saved before the two had files of their own: keep it, in its own file.
        if (readSecret(apiKeyFile()).isEmpty())
            QFile::rename(tokenFile(), apiKeyFile());
        else
            QFile::remove(tokenFile());
    }
    const QString path = key ? apiKeyFile() : tokenFile();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QString err;
    if (!AgentUtil::writeFileAtomic(path, token.toLatin1(), &err))
        return err;
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    m_app->setSetting(QStringLiteral("boxes/claudeAuth"), key ? QStringLiteral("apikey") : QStringLiteral("account"));
    emit claudeTokenChanged();
    return {};
}

void Boxes::removeClaudeCredential(const QString &kind)
{
    if (kind == QLatin1String("account")) {
        if (!isApiKey(readSecret(tokenFile())))
            QFile::remove(tokenFile());
    } else if (kind == QLatin1String("apikey")) {
        QFile::remove(apiKeyFile());
        if (isApiKey(readSecret(tokenFile())))
            QFile::remove(tokenFile());
    }
    emit claudeTokenChanged();
}

static QString cursorKeyFile()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.config/Orchestrator");
    return dir + QStringLiteral("/cursor-box-key");
}

bool Boxes::hasCursorKey() const
{
    return !cursorKey().isEmpty();
}

QByteArray Boxes::cursorKey() const
{
    QFile f(cursorKeyFile());
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.read(4096).trimmed();
}

QString Boxes::setCursorKey(const QString &keyIn)
{
    const QString key = keyIn.trimmed();
    const QString path = cursorKeyFile();
    if (key.isEmpty()) {
        QFile::remove(path);
        emit cursorKeyChanged();
        return {};
    }
    static const QRegularExpression shape(QStringLiteral("^[A-Za-z0-9_\\-]{16,400}$"));
    if (!shape.match(key).hasMatch())
        return QStringLiteral("That doesn't look like a Cursor API key (one line, from cursor.com/dashboard → Integrations).");
    QDir().mkpath(QFileInfo(path).absolutePath());
    QString err;
    if (!AgentUtil::writeFileAtomic(path, key.toLatin1(), &err))
        return err;
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    emit cursorKeyChanged();
    return {};
}

static QString openaiKeyFile()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/.config/Orchestrator");
    return dir + QStringLiteral("/openai-box-key");
}

bool Boxes::hasOpenaiKey() const
{
    return !openaiKey().isEmpty();
}

QByteArray Boxes::openaiKey() const
{
    QFile f(openaiKeyFile());
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.read(4096).trimmed();
}

QString Boxes::setOpenaiKey(const QString &keyIn)
{
    const QString key = keyIn.trimmed();
    const QString path = openaiKeyFile();
    if (key.isEmpty()) {
        QFile::remove(path);
        emit openaiKeyChanged();
        return {};
    }
    static const QRegularExpression shape(QStringLiteral("^[A-Za-z0-9_\\-]{16,400}$"));
    if (!shape.match(key).hasMatch())
        return QStringLiteral("That doesn't look like an OpenAI API key (one line, starting sk-, from platform.openai.com/api-keys).");
    QDir().mkpath(QFileInfo(path).absolutePath());
    QString err;
    if (!AgentUtil::writeFileAtomic(path, key.toLatin1(), &err))
        return err;
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    emit openaiKeyChanged();
    return {};
}

bool Boxes::codexSignedIn() const
{
    return CliLogin::signedIn(QStringLiteral("codex"));
}

bool Boxes::cursorSignedIn() const
{
    return CliLogin::signedIn(QStringLiteral("cursor"));
}

void Boxes::signIn(const QString &engine)
{
    if (m_login)
        return;
    const bool codex = engine == QLatin1String("codex");
    const QString program = codex ? m_app->codexPath() : m_app->cursorPath();
    m_signInUrl.clear();
    m_signInError.clear();
    if (program.isEmpty()) {
        m_signInError = codex ? QStringLiteral("Codex isn't installed on this computer: install it (npm i -g @openai/codex), then sign in.")
                              : QStringLiteral("Cursor Agent isn't installed on this computer: install it (curl https://cursor.com/install -fsS | bash), then sign in.");
        emit signInChanged();
        return;
    }
    m_signingIn = engine;
    auto *p = new QProcess(this);
    m_login = p;
    p->setProgram(program);
    p->setArguments({QStringLiteral("login")});
    p->setProcessEnvironment(AgentUtil::agentEnvironment());
    p->setWorkingDirectory(QDir::homePath());
    p->setProcessChannelMode(QProcess::MergedChannels);
    connect(p, &QProcess::readyRead, this, [this, p] {
        static const QRegularExpression url(QStringLiteral("https://\\S+"));
        const QString out = QString::fromUtf8(p->readAll());
        p->setProperty("tail", (p->property("tail").toString() + out).right(2000));
        if (m_signInUrl.isEmpty())
            if (const auto m = url.match(out); m.hasMatch()) {
                m_signInUrl = m.captured(0);
                emit signInChanged();
            }
    });
    auto done = [this, p, engine](bool ok, const QString &why) {
        if (m_login != p)
            return;
        m_login = nullptr;
        p->deleteLater();
        m_signingIn.clear();
        m_signInUrl.clear();
        if (!ok)
            m_signInError = why;
        emit signInChanged();
        emit loginsChanged();
        if (ok && !CliLogin::signedIn(engine)) {
            // The CLI can exit before its login file is on disk: look again for a while, so the sign-in shows up.
            auto *t = new QTimer(this);
            auto tries = std::make_shared<int>(0);
            connect(t, &QTimer::timeout, this, [this, t, engine, tries] {
                if (CliLogin::signedIn(engine) || ++*tries >= 60) {
                    t->deleteLater();
                    emit loginsChanged();
                }
            });
            t->start(1000);
        }
    };
    connect(p, &QProcess::finished, this, [p, done, engine](int code, QProcess::ExitStatus st) {
        QString tail = p->property("tail").toString().trimmed();
        static const QRegularExpression ansi(QStringLiteral("\x1b\\[[0-9;?]*[A-Za-z]"));
        tail.remove(ansi);
        qWarning().noquote() << engine << "login exited" << code << st << "- looking for" << CliLogin::hostPath(engine) << ":" << tail.right(300);
        done(st == QProcess::NormalExit && code == 0, tail.isEmpty() ? QStringLiteral("Sign-in failed.") : tail.section(QLatin1Char('\n'), -3));
    });
    connect(p, &QProcess::errorOccurred, this, [p, done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            done(false, p->errorString());
    });
    QTimer::singleShot(10 * 60 * 1000, p, [p] { p->kill(); });
    p->start();
    emit signInChanged();
}

void Boxes::cancelSignIn()
{
    if (QProcess *p = m_login) {
        m_login = nullptr;
        p->kill();
        p->deleteLater();
        m_signingIn.clear();
        m_signInUrl.clear();
        emit signInChanged();
    }
}

void Boxes::signOut(const QString &engine)
{
    const QString host = CliLogin::hostPath(engine);
    QFile f(host);
    const QString account = f.open(QIODevice::ReadOnly) ? CliLogin::parse(engine, f.read(1 << 20)).account : QString();
    f.close();
    const QString program = engine == QLatin1String("codex") ? m_app->codexPath() : m_app->cursorPath();
    if (!program.isEmpty()) {
        QProcess p;
        p.setProcessEnvironment(AgentUtil::agentEnvironment());
        p.start(program, {QStringLiteral("logout")});
        if (!p.waitForFinished(15000))
            p.kill();
    }
    QFile::remove(host); // what the CLI left, or all of it when it isn't installed
    for (const Box &b : std::as_const(m_boxes))
        CliLogin::removeFromHome(engine, b.home, account);
    emit loginsChanged();
}

bool Boxes::syncLogin(const QString &id, const QString &engine)
{
    const Box *b = box(id);
    if (!b)
        return false;
    QString err;
    const CliLogin::Sync r = CliLogin::sync(engine, b->home, &err);
    if (r == CliLogin::Sync::Failed)
        qWarning().noquote() << "Box" << id << "-" << engine << "sign-in not shared:" << err;
    if (r == CliLogin::Sync::ToHost)
        emit loginsChanged();
    return CliLogin::signedIn(engine) || CliLogin::signedInAt(engine, b->home);
}

void Boxes::clearDenied(const QString &id)
{
    m_denied.removeIf([&id](const QVariant &v) { return id.isEmpty() || v.toMap().value(QStringLiteral("box")).toString() == id; });
    emit deniedHostsChanged();
}

bool Boxes::bypassInBox(const QString &id) const
{
    return m_app->setting(QStringLiteral("boxes/bypass/") + id, false).toBool();
}

void Boxes::setBypassInBox(const QString &id, bool on)
{
    m_app->setSetting(QStringLiteral("boxes/bypass/") + id, on);
    emit boxesChanged();
}

void Boxes::hostDenied(const QString &box, const QString &host, quint16 port, const QString &reason)
{
    for (QVariant &v : m_denied) {
        QVariantMap d = v.toMap();
        if (d.value(QStringLiteral("box")).toString() == box && d.value(QStringLiteral("host")).toString() == host
            && d.value(QStringLiteral("port")).toInt() == port) {
            d.insert(QStringLiteral("count"), d.value(QStringLiteral("count")).toInt() + 1);
            d.insert(QStringLiteral("last"), QDateTime::currentDateTime());
            v = d;
            emit deniedHostsChanged();
            return;
        }
    }
    m_denied.prepend(QVariantMap{{QStringLiteral("box"), box}, {QStringLiteral("host"), host}, {QStringLiteral("port"), port},
                                 {QStringLiteral("reason"), reason}, {QStringLiteral("count"), 1},
                                 {QStringLiteral("last"), QDateTime::currentDateTime()}});
    while (m_denied.size() > 50)
        m_denied.removeLast();
    emit deniedHostsChanged();
    emit m_app->notify(QStringLiteral("Box %1 was refused %2").arg(box, host),
                       QStringLiteral("Its agents may only reach public hosts; %1.").arg(reason), {}, QStringLiteral("attention"));
}
