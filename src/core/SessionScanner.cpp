#include "SessionScanner.h"
#include "AgentUtil.h"
#include "AppController.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>

#include <csignal>
#ifdef __APPLE__
#include <libproc.h>
#include <sys/proc.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#endif
#include <memory>
#include <poll.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {

QByteArray readHead(const QString &path, qint64 bytes)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.read(bytes);
}

QByteArray readTail(const QString &path, qint64 bytes)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    if (f.size() > bytes)
        f.seek(f.size() - bytes);
    QByteArray d = f.readAll();
    const qsizetype nl = d.indexOf('\n');
    return f.size() > bytes && nl >= 0 ? d.mid(nl + 1) : d;
}

QList<QJsonObject> jsonLines(const QByteArray &data)
{
    QList<QJsonObject> out;
    for (const QByteArray &line : data.split('\n')) {
        if (line.trimmed().isEmpty())
            continue;
        const QJsonDocument d = QJsonDocument::fromJson(line);
        if (d.isObject())
            out << d.object();
    }
    return out;
}

QString firstUserPrompt(const QList<QJsonObject> &lines, bool cmdFormat)
{
    for (const QJsonObject &o : lines) {
        const QString type = o.value(QStringLiteral("type")).toString();
        if (cmdFormat ? type != QLatin1String("message") : type != QLatin1String("user"))
            continue;
        if (o.value(QStringLiteral("isMeta")).toBool() || o.value(QStringLiteral("isSidechain")).toBool())
            continue;
        const QJsonObject msg = o.value(QStringLiteral("message")).toObject();
        if (msg.value(QStringLiteral("role")).toString() != QLatin1String("user"))
            continue;
        const QString text = AgentUtil::contentText(msg.value(QStringLiteral("content"))).trimmed();
        if (text.isEmpty() || text.startsWith(QLatin1Char('<')) || text.startsWith(QLatin1String("Caveat:")))
            continue;
        return text.simplified().left(200);
    }
    return {};
}

#ifdef __APPLE__
// macOS has no /proc: the same facts come from libproc / sysctl.
bool bsdInfo(int pid, proc_bsdinfo *bi)
{
    return pid > 0 && ::proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, bi, sizeof *bi) == int(sizeof *bi);
}

bool pidAlive(int pid)
{
    return pid > 0 && (::kill(pid, 0) == 0 || errno == EPERM);
}

QString procTty(int pid)
{
    proc_bsdinfo bi{};
    if (!bsdInfo(pid, &bi) || bi.e_tdev == dev_t(-1) || bi.e_tdev == 0)
        return {};
    char name[128];
    if (!::devname_r(dev_t(bi.e_tdev), S_IFCHR, name, sizeof name))
        return {};
    return QStringLiteral("/dev/") + QString::fromLocal8Bit(name); // /dev/ttysNNN
}

QString procComm(int pid)
{
    proc_bsdinfo bi{};
    return bsdInfo(pid, &bi) ? QString::fromLocal8Bit(bi.pbi_comm) : QString();
}

int procParent(int pid)
{
    proc_bsdinfo bi{};
    return bsdInfo(pid, &bi) ? int(bi.pbi_ppid) : 0;
}

// Process start time in microseconds since the epoch, -1 if gone. Together with the pid it identifies a process.
qint64 procStartTicks(int pid)
{
    proc_bsdinfo bi{};
    if (!bsdInfo(pid, &bi) || bi.pbi_status == SZOMB)
        return -1;
    return qint64(bi.pbi_start_tvsec) * 1000000 + qint64(bi.pbi_start_tvusec);
}

QString procCwd(int pid)
{
    proc_vnodepathinfo vi{};
    if (::proc_pidinfo(pid, PROC_PIDVNODEPATHINFO, 0, &vi, sizeof vi) != int(sizeof vi))
        return {};
    return QString::fromLocal8Bit(vi.pvi_cdir.vip_path);
}

// The process's argument block (executable path and arguments), enough to look for a program's name in.
QByteArray procCmdline(int pid)
{
    int mib[3] = {CTL_KERN, KERN_PROCARGS2, pid};
    size_t len = 0;
    if (::sysctl(mib, 3, nullptr, &len, nullptr, 0) != 0 || len == 0)
        return {};
    QByteArray buf(qsizetype(len), 0);
    if (::sysctl(mib, 3, buf.data(), &len, nullptr, 0) != 0)
        return {};
    buf.resize(qsizetype(len));
    return buf;
}

QList<int> allPids()
{
    const int n = ::proc_listallpids(nullptr, 0);
    if (n <= 0)
        return {};
    QList<int> pids(n + 32);
    const int got = ::proc_listallpids(pids.data(), int(pids.size() * sizeof(int)));
    pids.resize(qMax(0, got));
    return pids;
}

QDateTime procStartTime(int pid)
{
    const qint64 us = procStartTicks(pid);
    return us < 0 ? QDateTime() : QDateTime::fromMSecsSinceEpoch(us / 1000);
}

#else
bool pidAlive(int pid)
{
    return pid > 0 && QFileInfo::exists(QStringLiteral("/proc/%1").arg(pid));
}

QString procTty(int pid)
{
    const QString t = QFile::symLinkTarget(QStringLiteral("/proc/%1/fd/0").arg(pid));
    return t.startsWith(QLatin1String("/dev/pts/")) || t.startsWith(QLatin1String("/dev/tty")) ? t : QString();
}

QString procComm(int pid)
{
    QFile f(QStringLiteral("/proc/%1/comm").arg(pid));
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
}

int procParent(int pid)
{
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    const QByteArray s = f.readAll();
    const qsizetype close = s.lastIndexOf(')');
    const QList<QByteArray> fields = s.mid(close + 2).split(' ');
    return fields.size() > 1 ? fields.at(1).toInt() : 0;
}

// Process start time in clock ticks since boot (field 22 of /proc/<pid>/stat), -1 if gone.
// Together with the pid it identifies a process: a recycled pid has a different start time.
qint64 procStartTicks(int pid)
{
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly))
        return -1;
    const QByteArray s = f.readAll();
    const QList<QByteArray> fields = s.mid(s.lastIndexOf(')') + 2).split(' ');
    if (fields.size() < 20)
        return -1;
    if (fields.at(0) == "Z" || fields.at(0) == "X")
        return -1; // exited, only waiting to be reaped by its parent
    return fields.at(19).toLongLong();
}

QString procCwd(int pid)
{
    return QFile::symLinkTarget(QStringLiteral("/proc/%1/cwd").arg(pid));
}

QByteArray procCmdline(int pid)
{
    QFile f(QStringLiteral("/proc/%1/cmdline").arg(pid));
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QList<int> allPids()
{
    QList<int> pids;
    QDirIterator it(QStringLiteral("/proc"), QDir::Dirs | QDir::NoDotAndDotDot);
    while (it.hasNext()) {
        it.next();
        bool ok = false;
        const int pid = it.fileName().toInt(&ok);
        if (ok)
            pids << pid;
    }
    return pids;
}

#endif

// The process is a Claude Code / Command Code CLI (comm, or node running it).
bool isSessionProcess(int pid, const QString &engine)
{
    const QString comm = procComm(pid);
    QString expected = QStringLiteral("claude");
    if (engine == QLatin1String("cmd"))
        expected = QStringLiteral("command-code");
    else if (engine == QLatin1String("codex"))
        expected = QStringLiteral("codex");
    if (comm == expected)
        return true;
    if (comm != QLatin1String("node"))
        return false;
    return QString::fromUtf8(procCmdline(pid)).contains(expected);
}

// A pidfd keeps referring to the same process even if its pid is reused; -1 if unsupported.
int openPidFd(int pid)
{
#if defined(__linux__) && defined(SYS_pidfd_open)
    return int(::syscall(SYS_pidfd_open, pid, 0));
#else
    Q_UNUSED(pid);
    return -1;
#endif
}

#ifdef __linux__
QDateTime procStartTime(int pid)
{
    const qint64 ticks = procStartTicks(pid);
    if (ticks < 0)
        return {};
    QFile st(QStringLiteral("/proc/stat"));
    qint64 btime = 0;
    if (st.open(QIODevice::ReadOnly))
        for (const QByteArray &line : st.readAll().split('\n'))
            if (line.startsWith("btime "))
                btime = line.mid(6).trimmed().toLongLong();
    const long hz = sysconf(_SC_CLK_TCK);
    return QDateTime::fromSecsSinceEpoch(btime + ticks / (hz > 0 ? hz : 100));
}

#endif

QString terminalOf(int pid)
{
    static const QStringList known = {
        QStringLiteral("kitty"), QStringLiteral("alacritty"), QStringLiteral("foot"), QStringLiteral("wezterm-gui"),
        QStringLiteral("konsole"), QStringLiteral("gnome-terminal-"), QStringLiteral("xterm"), QStringLiteral("ghostty"),
        QStringLiteral("tmux: server"), QStringLiteral("tmux"), QStringLiteral("zellij"), QStringLiteral("warp"),
        QStringLiteral("code"), QStringLiteral("cursor"), QStringLiteral("zed"), QStringLiteral("tilix"),
        QStringLiteral("terminator"), QStringLiteral("xfce4-terminal"), QStringLiteral("st"), QStringLiteral("urxvt"),
        QStringLiteral("ptyxis"), QStringLiteral("rio"), QStringLiteral("contour"), QStringLiteral("sshd")};
    int p = procParent(pid);
    for (int depth = 0; p > 1 && depth < 12; ++depth) {
        const QString comm = procComm(p);
        for (const QString &k : known)
            if (comm == k || comm.startsWith(k))
                return comm.startsWith(QLatin1String("gnome-terminal")) ? QStringLiteral("gnome-terminal") : comm.section(QLatin1Char(':'), 0, 0);
        p = procParent(p);
    }
    return {};
}

QSet<int> descendantsOf(int root)
{
    // All processes started by this app (our own agent sessions must not be offered).
    QHash<int, int> parent;
    for (int pid : allPids())
        parent.insert(pid, procParent(pid));
    QSet<int> out;
    for (auto i = parent.begin(); i != parent.end(); ++i) {
        int p = i.value();
        for (int depth = 0; p > 1 && depth < 16; ++depth) {
            if (p == root) {
                out.insert(i.key());
                break;
            }
            p = parent.value(p);
        }
    }
    return out;
}

} // namespace

SessionScanner::SessionScanner(AppController *app, QObject *parent)
    : QObject(parent)
    , m_app(app)
{
}

void SessionScanner::refresh()
{
    m_scanning = true;
    emit scanningChanged();
    // Let the UI paint the spinner first.
    QTimer::singleShot(0, this, [this] {
        scanLive();
        scanRecent();
        m_scanning = false;
        emit scanningChanged();
        emit changed();
    });
}

void SessionScanner::scanLive()
{
    m_live.clear();
    const QSet<int> ours = descendantsOf(int(getpid()));

    // ---- Claude Code: ~/.claude/sessions/<pid>.json --------------------------
    QDirIterator it(QDir::homePath() + QStringLiteral("/.claude/sessions"), {QStringLiteral("*.json")}, QDir::Files);
    while (it.hasNext()) {
        QFile f(it.next());
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        const int pid = o.value(QStringLiteral("pid")).toInt();
        if (!pidAlive(pid) || ours.contains(pid))
            continue;
        if (o.value(QStringLiteral("kind")).toString() != QLatin1String("interactive"))
            continue;
        const QString sid = o.value(QStringLiteral("sessionId")).toString();
        const QString transcript = AgentUtil::findClaudeTranscript(sid);
        QVariantMap m;
        m[QStringLiteral("engine")] = QStringLiteral("claude");
        m[QStringLiteral("pid")] = pid;
        m[QStringLiteral("procStart")] = procStartTicks(pid);
        m[QStringLiteral("sessionId")] = sid;
        m[QStringLiteral("cwd")] = o.value(QStringLiteral("cwd")).toString();
        m[QStringLiteral("name")] = o.value(QStringLiteral("name")).toString();
        const QString prompt = transcript.isEmpty() ? QString() : firstUserPrompt(jsonLines(readHead(transcript, 256 * 1024)), false);
        m[QStringLiteral("title")] = prompt.isEmpty() ? o.value(QStringLiteral("name")).toString() : prompt;
        m[QStringLiteral("status")] = o.value(QStringLiteral("status")).toString(QStringLiteral("unknown"));
        m[QStringLiteral("tty")] = procTty(pid);
        m[QStringLiteral("startedAt")] = QDateTime::fromMSecsSinceEpoch(o.value(QStringLiteral("startedAt")).toInteger());
        m[QStringLiteral("transcriptPath")] = transcript;
        m[QStringLiteral("terminal")] = terminalOf(pid);
        m[QStringLiteral("version")] = o.value(QStringLiteral("version")).toString();
        m_live << m;
    }

    // ---- Command Code: interactive `command-code` processes -------------------
    const QString cmdRoot = QDir::homePath() + QStringLiteral("/.commandcode/projects");
    QSet<QString> claimed;
    struct CmdProc { int pid; QString cwd; QDateTime started; QString tty; };
    QList<CmdProc> procs;
    for (int pid : allPids()) {
        if (ours.contains(pid) || procComm(pid) != QLatin1String("command-code"))
            continue;
        const QString tty = procTty(pid);
        if (tty.isEmpty())
            continue; // headless run, not a terminal session
        procs << CmdProc{pid, procCwd(pid), procStartTime(pid), tty};
    }
    std::sort(procs.begin(), procs.end(), [](const CmdProc &a, const CmdProc &b) { return a.started > b.started; });
    if (!procs.isEmpty()) {
        // Candidate transcripts by cwd, newest first.
        struct Tx { QString path; QString sid; QString cwd; QDateTime mtime; QString title; };
        QList<Tx> txs;
        QDirIterator dit(cmdRoot, {QStringLiteral("*.jsonl")}, QDir::Files, QDirIterator::Subdirectories);
        const QDateTime cutoff = QDateTime::currentDateTime().addDays(-14);
        while (dit.hasNext()) {
            const QString p = dit.next();
            if (p.endsWith(QLatin1String(".checkpoints.jsonl")))
                continue;
            const QFileInfo fi(p);
            if (fi.lastModified() < cutoff)
                continue;
            const QString meta = p.left(p.size() - 6) + QStringLiteral(".meta.json");
            QFile mf(meta);
            if (mf.open(QIODevice::ReadOnly)
                && QJsonDocument::fromJson(mf.readAll()).object().value(QStringLiteral("entrypoint")).toString() == QLatin1String("print"))
                continue;
            const auto head = jsonLines(readHead(p, 128 * 1024));
            if (head.isEmpty() || head.first().value(QStringLiteral("type")).toString() != QLatin1String("session"))
                continue;
            txs << Tx{p, head.first().value(QStringLiteral("id")).toString(), head.first().value(QStringLiteral("cwd")).toString(),
                      fi.lastModified(), firstUserPrompt(head, true)};
        }
        std::sort(txs.begin(), txs.end(), [](const Tx &a, const Tx &b) { return a.mtime > b.mtime; });
        for (const CmdProc &p : std::as_const(procs)) {
            const Tx *match = nullptr;
            for (const Tx &t : std::as_const(txs))
                if (t.cwd == p.cwd && !claimed.contains(t.sid) && t.mtime >= p.started.addSecs(-5)) {
                    match = &t;
                    break;
                }
            QVariantMap m;
            m[QStringLiteral("engine")] = QStringLiteral("cmd");
            m[QStringLiteral("pid")] = p.pid;
            m[QStringLiteral("procStart")] = procStartTicks(p.pid);
            m[QStringLiteral("cwd")] = p.cwd;
            m[QStringLiteral("name")] = QFileInfo(p.cwd).fileName();
            m[QStringLiteral("tty")] = p.tty;
            m[QStringLiteral("startedAt")] = p.started;
            m[QStringLiteral("terminal")] = terminalOf(p.pid);
            if (match) {
                claimed.insert(match->sid);
                m[QStringLiteral("sessionId")] = match->sid;
                m[QStringLiteral("transcriptPath")] = match->path;
                m[QStringLiteral("title")] = match->title.isEmpty() ? QFileInfo(p.cwd).fileName() : match->title;
                m[QStringLiteral("status")] = match->mtime.secsTo(QDateTime::currentDateTime()) < 8 ? QStringLiteral("busy") : QStringLiteral("idle");
            } else {
                m[QStringLiteral("sessionId")] = QString();
                m[QStringLiteral("title")] = QStringLiteral("(new session — nothing sent yet)");
                m[QStringLiteral("status")] = QStringLiteral("idle");
            }
            m_live << m;
        }
    }
    std::sort(m_live.begin(), m_live.end(), [](const QVariant &a, const QVariant &b) {
        return a.toMap().value(QStringLiteral("startedAt")).toDateTime() > b.toMap().value(QStringLiteral("startedAt")).toDateTime();
    });
}

void SessionScanner::scanRecent()
{
    m_recent.clear();
    QSet<QString> liveIds;
    for (const QVariant &v : std::as_const(m_live))
        liveIds.insert(v.toMap().value(QStringLiteral("sessionId")).toString());
    QSet<QString> ownIds;
    for (Agent *a : m_app->agents()->agents())
        ownIds.insert(a->sessionId());

    struct F { QString path; QString engine; QDateTime mtime; qint64 size; };
    QList<F> files;
    auto collect = [&](const QString &root, const QString &engine) {
        QDirIterator it(root, {QStringLiteral("*.jsonl")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString p = it.next();
            if (p.endsWith(QLatin1String(".checkpoints.jsonl")) || p.contains(QLatin1String("/subagents/")))
                continue;
            // only direct children of a project dir
            if (QFileInfo(p).dir().dirName().isEmpty() || QFileInfo(QFileInfo(p).path()).path() != root)
                continue;
            const QFileInfo fi(p);
            if (fi.size() < 200)
                continue;
            files << F{p, engine, fi.lastModified(), fi.size()};
        }
    };
    collect(QDir::homePath() + QStringLiteral("/.claude/projects"), QStringLiteral("claude"));
    collect(QDir::homePath() + QStringLiteral("/.commandcode/projects"), QStringLiteral("cmd"));
    {
        QDirIterator cit(QDir::homePath() + QStringLiteral("/.codex/sessions"), {QStringLiteral("*.jsonl")}, QDir::Files, QDirIterator::Subdirectories);
        while (cit.hasNext()) {
            const QString p = cit.next();
            const QFileInfo fi(p);
            if (fi.size() < 80)
                continue;
            files << F{p, QStringLiteral("codex"), fi.lastModified(), fi.size()};
        }
    }
    std::sort(files.begin(), files.end(), [](const F &a, const F &b) { return a.mtime > b.mtime; });

    for (const F &f : std::as_const(files)) {
        if (m_recent.size() >= 80)
            break;
        const bool cmd = f.engine == QLatin1String("cmd");
        const bool codex = f.engine == QLatin1String("codex");
        const auto head = jsonLines(readHead(f.path, 192 * 1024));
        if (head.isEmpty())
            continue;
        QString sid = QFileInfo(f.path).completeBaseName();
        QString cwd, title, entrypoint, prompt;
        if (cmd) {
            if (head.first().value(QStringLiteral("type")).toString() != QLatin1String("session"))
                continue;
            cwd = head.first().value(QStringLiteral("cwd")).toString();
            sid = head.first().value(QStringLiteral("id")).toString(sid);
            QFile mf(f.path.left(f.path.size() - 6) + QStringLiteral(".meta.json"));
            if (mf.open(QIODevice::ReadOnly))
                entrypoint = QJsonDocument::fromJson(mf.readAll()).object().value(QStringLiteral("entrypoint")).toString();
        } else if (codex) {
            static const QRegularExpression uuidRe(QStringLiteral("([0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12})"));
            const auto um = uuidRe.match(QFileInfo(f.path).fileName());
            if (um.hasMatch())
                sid = um.captured(1);
            for (const QJsonObject &o : head) {
                const QString type = o.value(QStringLiteral("type")).toString();
                const QJsonObject payload = o.value(QStringLiteral("payload")).toObject();
                if (type == QLatin1String("session_meta")) {
                    const QString id = payload.value(QStringLiteral("id")).toString(o.value(QStringLiteral("id")).toString());
                    if (!id.isEmpty())
                        sid = id;
                    const QString c = payload.value(QStringLiteral("cwd")).toString(o.value(QStringLiteral("cwd")).toString());
                    if (!c.isEmpty())
                        cwd = c;
                }
                QString text;
                if (type == QLatin1String("event_msg") && payload.value(QStringLiteral("type")).toString() == QLatin1String("user_message"))
                    text = payload.value(QStringLiteral("message")).toString(payload.value(QStringLiteral("text")).toString());
                else if (type == QLatin1String("response_item") && payload.value(QStringLiteral("type")).toString() == QLatin1String("message")
                         && payload.value(QStringLiteral("role")).toString() == QLatin1String("user"))
                    text = AgentUtil::contentText(payload.value(QStringLiteral("content")));
                if (prompt.isEmpty() && !text.trimmed().isEmpty() && !text.trimmed().startsWith(QLatin1Char('<')))
                    prompt = text.simplified().left(200);
            }
            if (cwd.isEmpty())
                continue;
        } else {
            for (const QJsonObject &o : head)
                if (o.contains(QStringLiteral("cwd"))) {
                    cwd = o.value(QStringLiteral("cwd")).toString();
                    entrypoint = o.value(QStringLiteral("entrypoint")).toString();
                    break;
                }
            for (const QJsonObject &o : jsonLines(readTail(f.path, 64 * 1024))) {
                const QString t = o.value(QStringLiteral("type")).toString();
                if (t == QLatin1String("custom-title"))
                    title = o.value(QStringLiteral("customTitle")).toString();
                else if (t == QLatin1String("ai-title") && title.isEmpty())
                    title = o.value(QStringLiteral("aiTitle")).toString(o.value(QStringLiteral("title")).toString());
                else if (t == QLatin1String("summary") && title.isEmpty())
                    title = o.value(QStringLiteral("summary")).toString();
            }
        }
        if (!codex)
            prompt = firstUserPrompt(head, cmd);
        if (prompt.isEmpty() && title.isEmpty())
            continue;
        QVariantMap m;
        m[QStringLiteral("engine")] = f.engine;
        m[QStringLiteral("sessionId")] = sid;
        m[QStringLiteral("cwd")] = cwd;
        m[QStringLiteral("title")] = title.isEmpty() ? prompt : title;
        m[QStringLiteral("firstPrompt")] = prompt;
        m[QStringLiteral("updatedAt")] = f.mtime;
        m[QStringLiteral("sizeBytes")] = f.size;
        m[QStringLiteral("transcriptPath")] = f.path;
        m[QStringLiteral("entrypoint")] = entrypoint;
        m[QStringLiteral("live")] = liveIds.contains(sid);
        m[QStringLiteral("inApp")] = ownIds.contains(sid);
        m_recent << m;
    }
}

QObject *SessionScanner::grab(const QVariantMap &session, const QString &mode)
{
    const QString engine = session.value(QStringLiteral("engine")).toString();
    const QString sid = session.value(QStringLiteral("sessionId")).toString();
    const QString cwd = session.value(QStringLiteral("cwd")).toString();
    const int pid = session.value(QStringLiteral("pid")).toInt();
    if (sid.isEmpty()) {
        emit error(QStringLiteral("This session has no saved conversation yet — send it a message in its terminal first."));
        return nullptr;
    }
    if (!QFileInfo(cwd).isDir()) {
        emit error(QStringLiteral("The session's directory no longer exists: %1").arg(cwd));
        return nullptr;
    }
    for (Agent *a : m_app->agents()->agents())
        if (a->sessionId() == sid && mode != QLatin1String("fork")) {
            m_app->setCurrentAgent(a);
            emit error(QStringLiteral("That session is already open here."));
            return a;
        }

    Agent::Options o;
    o.engine = engine == QLatin1String("cmd") || engine == QLatin1String("cursor") || engine == QLatin1String("codex") ? engine : QStringLiteral("claude");
    o.role = QStringLiteral("standalone");
    QString name = session.value(QStringLiteral("name")).toString();
    if (name.isEmpty())
        name = QFileInfo(cwd).fileName();
    o.name = name;
    o.cwd = cwd;
    o.resumeSessionId = sid;
    o.forkSession = mode == QLatin1String("fork");
    o.transcriptPath = session.value(QStringLiteral("transcriptPath")).toString();
    o.permissionMode = m_app->defaultPermissionMode(o.engine, o.role);

    // Still the process the scan found (a recycled pid has another start time)?
    const bool live = pid > 0 && procStartTicks(pid) == session.value(QStringLiteral("procStart"), -1).toLongLong()
                      && isSessionProcess(pid, engine) && (mode == QLatin1String("takeover") || mode == QLatin1String("whenIdle"));
    Agent *a = m_app->spawn(o, /*start=*/!live);
    if (!a)
        return nullptr;
    m_app->setCurrentAgent(a);
    if (!live) {
        emit grabbed(a);
        return a;
    }

    // Take over a running terminal session: wait (optionally) for it to go idle,
    // end the terminal process, then resume the session here.
    a->setStatus(QStringLiteral("starting"), mode == QLatin1String("whenIdle") ? QStringLiteral("Waiting for the terminal session to go idle…")
                                                                               : QStringLiteral("Closing the terminal session…"));
    QPointer<Agent> guard(a);
    auto *timer = new QTimer(this);
    timer->setInterval(250);
    const qint64 started = QDateTime::currentMSecsSinceEpoch();
    // Identity of the process the user picked (pid + start time from the scan): pids get reused.
    const qint64 procStart = session.value(QStringLiteral("procStart"), -1).toLongLong();
    const QString transcript = o.transcriptPath;
    auto state = std::make_shared<int>(mode == QLatin1String("whenIdle") ? 0 : 1); // 0 wait idle, 1 signal, 2 wait exit
    auto signalledAt = std::make_shared<qint64>(0);
    auto hupSent = std::make_shared<bool>(false);
    auto killedAt = std::make_shared<qint64>(0);
    auto pidFd = std::shared_ptr<int>(new int(-1), [](int *fd) {
        if (*fd >= 0)
            ::close(*fd);
        delete fd;
    });
    const auto sameProcess = [pid, procStart, engine] {
        return procStart >= 0 && procStartTicks(pid) == procStart && isSessionProcess(pid, engine);
    };
    const auto exited = [pid, procStart, pidFd] {
        if (*pidFd >= 0) {
            pollfd p{*pidFd, POLLIN, 0};
            return ::poll(&p, 1, 0) > 0; // a pidfd turns readable when its process exits
        }
        return procStartTicks(pid) != procStart;
    };
    // Signal only the process we identified: through the pidfd, else after re-checking its identity.
    const auto sendSignal = [pid, pidFd, sameProcess](int sig) {
#ifdef SYS_pidfd_send_signal
        if (*pidFd >= 0) {
            ::syscall(SYS_pidfd_send_signal, *pidFd, sig, nullptr, 0);
            return;
        }
#endif
        if (sameProcess())
            ::kill(pid, sig);
    };
    connect(timer, &QTimer::timeout, this, [=, this] {
        if (!guard) {
            timer->deleteLater();
            return;
        }
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (*state == 0) {
            bool idle = false;
            if (engine == QLatin1String("claude")) {
                QFile f(QDir::homePath() + QStringLiteral("/.claude/sessions/%1.json").arg(pid));
                idle = !f.open(QIODevice::ReadOnly)
                       || QJsonDocument::fromJson(f.readAll()).object().value(QStringLiteral("status")).toString() == QLatin1String("idle");
            } else {
                idle = transcript.isEmpty() || QFileInfo(transcript).lastModified().msecsTo(QDateTime::currentDateTime()) > 8000;
            }
            if (idle)
                *state = 1;
            else if (!sameProcess())
                *state = 2; // it exited by itself: resume right away
            else if (now - started > 6 * 3600 * 1000LL) {
                timer->deleteLater();
                guard->setError(QStringLiteral("The terminal session didn't go idle within 6 hours"));
            }
            return;
        }
        if (*state == 1) {
            // Pin the process with a pidfd, checking its identity after opening so the fd can't
            // name a process that merely inherited the pid. If it's gone, there is nothing to stop.
            *pidFd = openPidFd(pid);
            *signalledAt = now;
            *state = 2;
            if (sameProcess()) {
                guard->setStatus(QStringLiteral("starting"), QStringLiteral("Closing the terminal session…"));
                sendSignal(SIGTERM);
            } else if (*pidFd >= 0) {
                ::close(*pidFd);
                *pidFd = -1;
            }
            return;
        }
        if (!exited()) {
            const qint64 waited = now - *signalledAt;
            // One SIGHUP after 2.5 s, then SIGKILL after 6 s (repeated each second while it lingers).
            if (waited > 2500 && !*hupSent) {
                sendSignal(SIGHUP);
                *hupSent = true;
            }
            if (waited > 6000 && now - *killedAt >= 1000) {
                sendSignal(SIGKILL);
                *killedAt = now;
            }
            if (waited > 60000) {
                timer->deleteLater();
                guard->setError(QStringLiteral("The terminal session (pid %1) did not exit — close it yourself and try again").arg(pid));
            }
            return;
        }
        timer->deleteLater();
        TranscriptItem s;
        s.kind = QStringLiteral("system");
        s.text = QStringLiteral("Taken over from %1 (pid %2)").arg(session.value(QStringLiteral("tty"), QStringLiteral("terminal")).toString()).arg(pid);
        guard->start();
        guard->transcript()->append(s);
        emit grabbed(guard);
        refresh();
    });
    timer->start();
    return a;
}
