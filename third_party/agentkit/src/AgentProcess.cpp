#include "AgentProcess.h"
#include "AgentRuntime.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QThread>
#include <QSocketNotifier>
#include <QTimer>

#include <cerrno>
#include <csignal>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cstring>
#include <utility>

#ifdef __APPLE__
#include <libproc.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#endif

namespace {

// ---- registry of the agent processes this server owns (see reapOrphans) ----

// Start time of a process (Linux: clock ticks since boot, /proc/<pid>/stat field 22; macOS: microseconds since the
// epoch), -1 if it doesn't exist: with the pid, it tells a process apart from a later one that got the same pid.
// Without it everything goes wrong at once: every other server looks dead and every pid it listed looks like the same
// process still, so a starting server SIGTERMs (then SIGKILLs) a live server's agents, or whatever got their pids.
qint64 procStart(qint64 pid, qint64 *ppid = nullptr, char *state = nullptr)
{
#ifdef __APPLE__
    if (pid <= 0)
        return -1;
    proc_bsdinfo info{};
    if (::proc_pidinfo(int(pid), PROC_PIDTBSDINFO, 0, &info, int(PROC_PIDTBSDINFO_SIZE)) != int(PROC_PIDTBSDINFO_SIZE))
        return -1;
    if (ppid)
        *ppid = qint64(info.pbi_ppid);
    if (state)
        *state = info.pbi_status == SZOMB ? 'Z' : 'S';
    return qint64(info.pbi_start_tvsec) * 1000000 + qint64(info.pbi_start_tvusec);
#endif
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly))
        return -1;
    const QByteArray stat = f.readAll();
    const qsizetype close = stat.lastIndexOf(')'); // the command name may contain spaces and ')'
    if (close < 0)
        return -1;
    const QList<QByteArray> fields = stat.mid(close + 2).split(' '); // from field 3 (state) on
    if (fields.size() < 20)
        return -1;
    if (ppid)
        *ppid = fields.at(1).toLongLong();
    if (state)
        *state = fields.at(0).isEmpty() ? '?' : fields.at(0).at(0);
    return fields.at(19).toLongLong();
}

// Every process id on the system (as far as we may see them).
QList<qint64> allPids()
{
    QList<qint64> out;
#ifdef __APPLE__
    const int guess = ::proc_listallpids(nullptr, 0);
    if (guess <= 0)
        return out;
    QList<pid_t> buf(guess + 256);
    const int n = ::proc_listallpids(buf.data(), int(buf.size() * sizeof(pid_t)));
    for (int i = 0; i < n && i < buf.size(); ++i)
        if (buf.at(i) > 0)
            out << qint64(buf.at(i));
#else
    for (const QString &entry : QDir(QStringLiteral("/proc")).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool ok = false;
        const qint64 pid = entry.toLongLong(&ok);
        if (ok)
            out << pid;
    }
#endif
    return out;
}

// A process's argv (empty if it can't be read).
QList<QByteArray> procArgv(qint64 pid)
{
#ifdef __APPLE__
    // KERN_PROCARGS2: int argc, the executable path, NUL padding, then argc NUL-terminated arguments (then the environment).
    int mib[3] = {CTL_KERN, KERN_PROCARGS2, int(pid)};
    size_t size = 0;
    if (::sysctl(mib, 3, nullptr, &size, nullptr, 0) != 0 || size < sizeof(int))
        return {};
    QByteArray buf(qsizetype(size), Qt::Uninitialized);
    if (::sysctl(mib, 3, buf.data(), &size, nullptr, 0) != 0 || size < sizeof(int))
        return {};
    int argc = 0;
    std::memcpy(&argc, buf.constData(), sizeof argc);
    qsizetype at = buf.indexOf('\0', qsizetype(sizeof argc)); // end of the executable path
    while (at >= 0 && at < qsizetype(size) && buf.at(at) == '\0')
        ++at;
    QList<QByteArray> argv;
    while (at >= 0 && at < qsizetype(size) && argv.size() < argc) {
        const qsizetype end = buf.indexOf('\0', at);
        argv << buf.mid(at, (end < 0 ? qsizetype(size) : end) - at);
        at = end < 0 ? -1 : end + 1;
    }
    return argv;
#else
    QFile f(QStringLiteral("/proc/%1/cmdline").arg(pid));
    return f.open(QIODevice::ReadOnly) ? f.readAll().split('\0') : QList<QByteArray>();
#endif
}

QHash<qint64, qint64> &owned() // pid -> start time
{
    static QHash<qint64, qint64> h;
    return h;
}

QString registryPath(qint64 owner)
{
    return AgentUtil::runtimeDir() + QStringLiteral("/procs-%1.json").arg(owner);
}

void saveRegistry()
{
    QJsonArray procs;
    for (auto it = owned().cbegin(); it != owned().cend(); ++it)
        procs.append(QJsonObject{{QStringLiteral("pid"), double(it.key())}, {QStringLiteral("start"), double(it.value())}});
    const qint64 self = ::getpid();
    AgentUtil::writeFileAtomic(registryPath(self), QJsonDocument(QJsonObject{{QStringLiteral("owner"), double(self)},
                                                                           {QStringLiteral("ownerStart"), double(procStart(self))},
                                                                           {QStringLiteral("procs"), procs}})
                                                       .toJson(QJsonDocument::Compact));
}

void own(qint64 pid)
{
    if (pid <= 0)
        return;
    owned().insert(pid, procStart(pid));
    saveRegistry();
}

void disown(qint64 pid)
{
    if (owned().remove(pid))
        saveRegistry();
}

// Our end of the pipe connected to `childFd` of our child `pid` (Linux: both ends share the pipe's
// inode), duplicated; -1 if we don't hold one (e.g. stdin already closed).
QByteArray linkTarget(const QByteArray &path)
{
    char buf[256];
    const ssize_t n = ::readlink(path.constData(), buf, sizeof buf - 1);
    return n > 0 ? QByteArray(buf, n) : QByteArray();
}

int dupParentEnd(qint64 pid, int childFd)
{
    const QByteArray pipe = linkTarget(QByteArray("/proc/") + QByteArray::number(pid) + "/fd/" + QByteArray::number(childFd));
    if (!pipe.startsWith("pipe:"))
        return -1;
    DIR *d = ::opendir("/proc/self/fd");
    if (!d)
        return -1;
    int found = -1;
    while (dirent *e = ::readdir(d)) {
        bool ok = false;
        const int fd = QByteArray(e->d_name).toInt(&ok);
        if (ok && fd != ::dirfd(d) && linkTarget(QByteArray("/proc/self/fd/") + e->d_name) == pipe) {
            found = fd;
            break;
        }
    }
    ::closedir(d);
    return found >= 0 ? ::fcntl(found, F_DUPFD_CLOEXEC, 3) : -1;
}

// Exit status of a process that isn't our child, while it is a zombie (best effort: whoever
// adopted it may reap it first). -1 = unknown.
int zombieExitStatus(qint64 pid)
{
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly))
        return -1;
    const QByteArray stat = f.readAll();
    const qsizetype paren = stat.lastIndexOf(')');
    if (paren < 0)
        return -1;
    const QList<QByteArray> fields = stat.mid(paren + 2).split(' '); // fields[0] = state (field 3)
    if (fields.value(0) != "Z" || fields.size() < 50)
        return -1;
    bool ok = false;
    const int status = fields.at(49).trimmed().toInt(&ok); // field 52: exit_code
    return ok ? status : -1;
}

void setNonBlocking(int fd)
{
    if (fd >= 0)
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
}

// Ends these processes and everything they started (tool commands, builds, MCP bridges): TERM, a moment to exit
// cleanly (sessions written out), then KILL. Returns how many processes that was.
int endTrees(const QList<QPair<qint64, qint64>> &roots) // pid, start time
{
    QHash<qint64, QList<QPair<qint64, qint64>>> children; // ppid -> (pid, start)
    for (const qint64 pid : allPids()) {
        qint64 ppid = 0;
        const qint64 start = procStart(pid, &ppid);
        if (start >= 0)
            children[ppid].append({pid, start});
    }
    QList<QPair<qint64, qint64>> victims = roots;
    for (qsizetype i = 0; i < victims.size(); ++i)
        victims += children.value(victims.at(i).first);
    for (const auto &v : std::as_const(victims))
        ::kill(pid_t(v.first), SIGTERM);
    QElapsedTimer t;
    t.start();
    auto running = [](const QPair<qint64, qint64> &v) {
        char state = '?';
        return procStart(v.first, nullptr, &state) == v.second && state != 'Z';
    };
    while (std::any_of(victims.cbegin(), victims.cend(), running) && t.elapsed() < 3000)
        QThread::msleep(50);
    for (const auto &v : std::as_const(victims))
        if (running(v))
            ::kill(pid_t(v.first), SIGKILL);
    return int(victims.size());
}

} // namespace

AgentProcess::AgentProcess(QObject *parent)
    : QObject(parent)
{
}

AgentProcess::~AgentProcess()
{
    // Adopted: just let go of the pipes (the agents decide whether to stop the process first).
    closeFd(m_in, m_inN);
    closeFd(m_out, m_outN);
    closeFd(m_err, m_errN);
    closeFd(m_pidfd, m_exitN);
}

static QProcess *ensureProcess(AgentProcess *self, QProcess *&qproc)
{
    if (!qproc) {
        qproc = new QProcess(self);
        QObject::connect(qproc, &QProcess::readyReadStandardOutput, self, &AgentProcess::readyReadStandardOutput);
        QObject::connect(qproc, &QProcess::readyReadStandardError, self, &AgentProcess::readyReadStandardError);
        QObject::connect(qproc, &QProcess::errorOccurred, self, &AgentProcess::errorOccurred);
        QObject::connect(qproc, &QProcess::finished, self, &AgentProcess::finished);
        QObject::connect(qproc, &QProcess::started, self, [qproc] {
            qproc->setProperty("orchPid", qproc->processId()); // processId() is 0 again once it finished
            own(qproc->processId());
        });
        QObject::connect(qproc, &QProcess::finished, self, [qproc] { disown(qproc->property("orchPid").toLongLong()); });
    }
    return qproc;
}

void AgentProcess::setProgram(const QString &program) { ensureProcess(this, m_qproc)->setProgram(program); }
void AgentProcess::setArguments(const QStringList &args) { ensureProcess(this, m_qproc)->setArguments(args); }
void AgentProcess::setWorkingDirectory(const QString &dir) { ensureProcess(this, m_qproc)->setWorkingDirectory(dir); }
void AgentProcess::setProcessEnvironment(const QProcessEnvironment &env) { ensureProcess(this, m_qproc)->setProcessEnvironment(env); }
void AgentProcess::start() { ensureProcess(this, m_qproc)->start(); }

void AgentProcess::adopt(qint64 pid, int stdinFd, int stdoutFd, int stderrFd)
{
    ::signal(SIGPIPE, SIG_IGN); // a dead reader must give EPIPE, not kill the app
    m_pid = pid;
    own(pid);
    m_in = stdinFd;
    m_out = stdoutFd;
    m_err = stderrFd;
    m_running = true;
    m_stdinClosedByUs = m_in < 0;
    for (int fd : {m_in, m_out, m_err})
        setNonBlocking(fd);
    if (m_out >= 0) {
        m_outN = new QSocketNotifier(qintptr(m_out), QSocketNotifier::Read, this);
        connect(m_outN, &QSocketNotifier::activated, this, [this] { readFd(m_out, m_outN, m_outBuf, true); });
    }
    if (m_err >= 0) {
        m_errN = new QSocketNotifier(qintptr(m_err), QSocketNotifier::Read, this);
        connect(m_errN, &QSocketNotifier::activated, this, [this] { readFd(m_err, m_errN, m_errBuf, false); });
    }
    if (m_in >= 0) {
        m_inN = new QSocketNotifier(qintptr(m_in), QSocketNotifier::Write, this);
        m_inN->setEnabled(false);
        connect(m_inN, &QSocketNotifier::activated, this, &AgentProcess::flushStdin);
    }
#ifdef SYS_pidfd_open
    m_pidfd = int(::syscall(SYS_pidfd_open, pid_t(pid), 0));
#endif
    if (m_pidfd >= 0) {
        m_exitN = new QSocketNotifier(qintptr(m_pidfd), QSocketNotifier::Read, this);
        connect(m_exitN, &QSocketNotifier::activated, this, &AgentProcess::onExited);
    } else if (errno == ESRCH) {
        QTimer::singleShot(0, this, &AgentProcess::onExited);
    } else {
        m_pollTimer = new QTimer(this);
        m_pollTimer->setInterval(500);
        connect(m_pollTimer, &QTimer::timeout, this, [this] {
            if (::kill(pid_t(m_pid), 0) != 0 && errno == ESRCH)
                onExited();
        });
        m_pollTimer->start();
    }
}

void AgentProcess::closeFd(int &fd, QSocketNotifier *&notifier)
{
    if (notifier) {
        notifier->setEnabled(false);
        notifier->deleteLater();
        notifier = nullptr;
    }
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

void AgentProcess::readFd(int &fd, QSocketNotifier *&notifier, QByteArray &buf, bool standardOutput)
{
    const qsizetype before = buf.size();
    char chunk[65536];
    while (fd >= 0) {
        const ssize_t n = ::read(fd, chunk, sizeof chunk);
        if (n > 0) {
            buf.append(chunk, n);
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
            closeFd(fd, notifier); // EOF / error
        break;
    }
    if (buf.size() > before) {
        if (standardOutput)
            emit readyReadStandardOutput();
        else
            emit readyReadStandardError();
    }
}

qint64 AgentProcess::write(const QByteArray &data)
{
    if (m_qproc)
        return m_qproc->write(data);
    if (m_in < 0 || m_closeInAfterFlush)
        return -1;
    m_inBuf += data;
    flushStdin();
    return data.size();
}

void AgentProcess::flushStdin()
{
    while (m_in >= 0 && !m_inBuf.isEmpty()) {
        const ssize_t n = ::write(m_in, m_inBuf.constData(), size_t(m_inBuf.size()));
        if (n > 0) {
            m_inBuf.remove(0, n);
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            m_inN->setEnabled(true);
            return;
        }
        m_inBuf.clear(); // EPIPE: the process is gone
        closeFd(m_in, m_inN);
        return;
    }
    if (m_inN)
        m_inN->setEnabled(false);
    if (m_closeInAfterFlush)
        closeFd(m_in, m_inN);
}

QByteArray AgentProcess::readAllStandardOutput()
{
    return m_qproc ? m_qproc->readAllStandardOutput() : std::exchange(m_outBuf, {});
}

QByteArray AgentProcess::readAllStandardError()
{
    return m_qproc ? m_qproc->readAllStandardError() : std::exchange(m_errBuf, {});
}

void AgentProcess::closeWriteChannel()
{
    if (m_qproc) {
        m_qproc->closeWriteChannel();
        return;
    }
    m_stdinClosedByUs = true;
    m_closeInAfterFlush = true;
    flushStdin();
}

void AgentProcess::terminate()
{
    if (m_qproc)
        m_qproc->terminate();
    else if (m_running)
        ::kill(pid_t(m_pid), SIGTERM);
}

void AgentProcess::kill()
{
    if (m_qproc)
        m_qproc->kill();
    else if (m_running)
        ::kill(pid_t(m_pid), SIGKILL);
}

void AgentProcess::reapAsync(AgentProcess *p)
{
    if (!p)
        return;
    p->disconnect();
    p->setParent(nullptr);
    if (p->state() == QProcess::NotRunning) {
        p->deleteLater();
        return;
    }
    connect(p, &AgentProcess::finished, p, &QObject::deleteLater);
    QTimer::singleShot(1500, p, [p] { if (p->state() != QProcess::NotRunning) p->terminate(); });
    QTimer::singleShot(2200, p, [p] { if (p->state() != QProcess::NotRunning) p->kill(); });
}

QProcess::ProcessState AgentProcess::state() const
{
    if (m_qproc)
        return m_qproc->state();
    return m_running ? QProcess::Running : QProcess::NotRunning;
}

qint64 AgentProcess::processId() const
{
    return m_qproc ? m_qproc->processId() : m_pid;
}

QString AgentProcess::errorString() const
{
    return m_qproc ? m_qproc->errorString() : QString();
}

bool AgentProcess::waitForFinished(int msecs)
{
    if (m_qproc)
        return m_qproc->waitForFinished(msecs);
    if (!m_running)
        return true;
    if (m_pidfd >= 0) {
        pollfd p{m_pidfd, POLLIN, 0};
        if (::poll(&p, 1, msecs) <= 0)
            return false;
    } else {
        for (int waited = 0; ::kill(pid_t(m_pid), 0) == 0; waited += 50) {
            if (waited >= msecs)
                return false;
            ::usleep(50000);
        }
    }
    onExited();
    return true;
}

void AgentProcess::onExited()
{
    if (!m_running)
        return;
    m_running = false;
    disown(m_pid);
    const int status = zombieExitStatus(m_pid);
    if (m_exitN)
        m_exitN->setEnabled(false);
    if (m_pollTimer)
        m_pollTimer->stop();
    // Whatever it wrote last (background children may keep the pipes open: don't wait for EOF).
    readFd(m_out, m_outN, m_outBuf, true);
    readFd(m_err, m_errN, m_errBuf, false);
    closeFd(m_in, m_inN);
    closeFd(m_out, m_outN);
    closeFd(m_err, m_errN);
    closeFd(m_pidfd, m_exitN);
    int code = m_stdinClosedByUs ? 0 : 1; // unknown: an exit we didn't ask for counts as a failure
    QProcess::ExitStatus how = QProcess::NormalExit;
    if (status >= 0) {
        if (WIFEXITED(status)) {
            code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            code = WTERMSIG(status);
            how = QProcess::CrashExit;
        }
    }
    emit finished(code, how);
}

bool AgentProcess::handoverFds(int *stdinFd, int *stdoutFd, int *stderrFd, QByteArray *stdoutData, QByteArray *stderrData)
{
    *stdinFd = *stdoutFd = *stderrFd = -1;
    if (state() != QProcess::Running)
        return false;
    if (m_qproc) {
        while (m_qproc->bytesToWrite() > 0 && m_qproc->waitForBytesWritten(2000)) {
        }
        *stdoutData = m_qproc->readAllStandardOutput();
        *stderrData = m_qproc->readAllStandardError();
        const qint64 pid = m_qproc->processId();
        *stdinFd = dupParentEnd(pid, 0);
        *stdoutFd = dupParentEnd(pid, 1);
        *stderrFd = dupParentEnd(pid, 2);
    } else {
        if (m_in >= 0 && !m_inBuf.isEmpty()) {
            ::fcntl(m_in, F_SETFL, ::fcntl(m_in, F_GETFL) & ~O_NONBLOCK);
            flushStdin();
            setNonBlocking(m_in);
        }
        *stdoutData = std::exchange(m_outBuf, {});
        *stderrData = std::exchange(m_errBuf, {});
        auto dup = [](int fd) { return fd >= 0 ? ::fcntl(fd, F_DUPFD_CLOEXEC, 3) : -1; };
        *stdinFd = m_closeInAfterFlush ? -1 : dup(m_in);
        *stdoutFd = dup(m_out);
        *stderrFd = dup(m_err);
    }
    return *stdoutFd >= 0;
}

int AgentProcess::reapOrphans()
{
    const qint64 self = ::getpid();
    QList<QPair<qint64, qint64>> roots; // pid, start time
    const QDir dir(AgentUtil::runtimeDir());
    for (const QString &name : dir.entryList({QStringLiteral("procs-*.json")}, QDir::Files)) {
        const QJsonObject o = AgentUtil::readJsonFile(dir.filePath(name)).object();
        const qint64 owner = qint64(o.value(QStringLiteral("owner")).toDouble());
        const qint64 ownerStart = qint64(o.value(QStringLiteral("ownerStart")).toDouble());
        if (owner == self)
            continue;
        if (owner > 0 && ownerStart > 0 && procStart(owner) == ownerStart)
            continue; // that server still runs: its agents are its business
        for (const auto &v : o.value(QStringLiteral("procs")).toArray()) {
            const qint64 pid = qint64(v.toObject().value(QStringLiteral("pid")).toDouble());
            const qint64 start = qint64(v.toObject().value(QStringLiteral("start")).toDouble());
            if (pid > 0 && !owned().contains(pid) && procStart(pid) == start) // not one we adopted (live handover)
                roots.append({pid, start});
        }
        QFile::remove(dir.filePath(name));
    }
    if (roots.isEmpty())
        return 0;
    const int ended = endTrees(roots);
    qWarning("Ended %d agent process(es) left running by a server that didn't quit (%d with their children)",
             int(roots.size()), ended);
    return int(roots.size());
}

int AgentProcess::endStrays(const QStringList &sessionIds)
{
    if (sessionIds.isEmpty())
        return 0;
    const QSet<QByteArray> ids = [&] {
        QSet<QByteArray> s;
        for (const QString &id : sessionIds)
            if (!id.isEmpty())
                s.insert(id.toUtf8());
        return s;
    }();
    struct Proc {
        qint64 ppid = 0, start = -1;
        bool names = false; // a print-mode CLI (or what wraps it) naming one of the sessions
    };
    QHash<qint64, Proc> procs;
    for (const qint64 pid : allPids()) {
        Proc p;
        char state = '?';
        p.start = procStart(pid, &p.ppid, &state);
        if (p.start < 0 || state == 'Z')
            continue;
        const QList<QByteArray> argv = procArgv(pid);
        // -p: started by an app, not someone's interactive `claude --resume` in a terminal.
        p.names = argv.contains("-p") && std::any_of(argv.cbegin(), argv.cend(), [&](const QByteArray &a) { return ids.contains(a); });
        procs.insert(pid, p);
    }
    const qint64 self = ::getpid();
    auto ours = [&](qint64 pid) {
        for (int depth = 0; pid > 1 && depth < 64; ++depth, pid = procs.value(pid).ppid)
            if (pid == self || owned().contains(pid))
                return true;
        return false;
    };
    QList<QPair<qint64, qint64>> roots; // the outermost of each: basebox, the relay, then the CLI
    for (auto it = procs.cbegin(); it != procs.cend(); ++it)
        if (it->names && !procs.value(it->ppid).names && !ours(it.key()))
            roots.append({it.key(), it->start});
    if (roots.isEmpty())
        return 0;
    const int ended = endTrees(roots);
    qWarning("Ended %d process(es) still running sessions about to be resumed (%d with their children)", int(roots.size()), ended);
    return int(roots.size());
}
