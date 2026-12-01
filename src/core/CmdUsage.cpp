#include "CmdUsage.h"
#include "AgentUtil.h"
#include "AppController.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QSocketNotifier>
#include <QTimer>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#ifdef __APPLE__
#include <util.h>
#else
#include <pty.h>
#endif
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

CmdUsage::CmdUsage(AppController *app)
    : QObject(app)
    , m_app(app)
{
    m_stepTimer = new QTimer(this);
    m_stepTimer->setInterval(300);
    connect(m_stepTimer, &QTimer::timeout, this, &CmdUsage::step);
    m_usage = m_app->setting(QStringLiteral("cmdUsage/last")).toMap();

    // Keep it reasonably fresh without being chatty: shortly after start, then every 30 min.
    m_autoTimer = new QTimer(this);
    m_autoTimer->setInterval(30 * 60 * 1000);
    auto autoRefresh = [this] {
        if (m_app->setting(QStringLiteral("cmdUsage/autoRefresh"), true).toBool())
            refresh();
    };
    connect(m_autoTimer, &QTimer::timeout, this, autoRefresh);
    if (!QCoreApplication::arguments().contains(QStringLiteral("--demo"))) {
        QTimer::singleShot(20000, this, autoRefresh);
        m_autoTimer->start();
    }
}

CmdUsage::~CmdUsage()
{
    if (m_pid > 0) {
        ::kill(m_pid, SIGKILL);
        ::waitpid(m_pid, nullptr, 0);
    }
    if (m_fd >= 0)
        ::close(m_fd);
}

void CmdUsage::refresh()
{
    if (m_pid > 0 || !m_app->cmdAvailable() || m_app->boxes()->enabled()) // with basebox no agent CLI runs on the host
        return;
    const QString program = m_app->cmdPath();
    const QString cwd = AgentUtil::runtimeDir();
    QProcessEnvironment penv = AgentUtil::agentEnvironment();
    penv.insert(QStringLiteral("TERM"), QStringLiteral("xterm-256color"));
    const QStringList envList = penv.toStringList();

    // Build argv/envp before fork (no allocation in the child).
    QList<QByteArray> argStore = {program.toLocal8Bit(), QByteArrayLiteral("--trust"), QByteArrayLiteral("--no-auto-update"),
                                  QByteArrayLiteral("--skip-onboarding")};
    QList<QByteArray> envStore;
    for (const QString &e : envList)
        envStore << e.toLocal8Bit();
    std::vector<char *> argv, envp;
    for (QByteArray &a : argStore)
        argv.push_back(a.data());
    argv.push_back(nullptr);
    for (QByteArray &e : envStore)
        envp.push_back(e.data());
    envp.push_back(nullptr);
    const QByteArray cwdBytes = cwd.toLocal8Bit();

    struct winsize ws{};
    ws.ws_row = 50;
    ws.ws_col = 140;
    int fd = -1;
    const pid_t pid = ::forkpty(&fd, nullptr, nullptr, &ws);
    if (pid < 0) {
        finish(QStringLiteral("Could not open a terminal for Command Code (%1)").arg(QString::fromLocal8Bit(strerror(errno))));
        return;
    }
    if (pid == 0) {
        if (::chdir(cwdBytes.constData()) != 0)
            _exit(127);
        ::execve(argv[0], argv.data(), envp.data());
        _exit(127);
    }
    m_pid = pid;
    m_fd = fd;
    ::fcntl(m_fd, F_SETFL, ::fcntl(m_fd, F_GETFL) | O_NONBLOCK);
    m_raw.clear();
    m_phase = 0;
    m_startedMs = QDateTime::currentMSecsSinceEpoch();
    m_notifier = new QSocketNotifier(m_fd, QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &CmdUsage::onReadable);
    m_stepTimer->start();
    emit refreshingChanged();
}

void CmdUsage::onReadable()
{
    char buf[16384];
    for (;;) {
        const ssize_t n = ::read(m_fd, buf, sizeof buf);
        if (n > 0) {
            m_raw.append(buf, n);
            if (m_raw.size() > 4 * 1024 * 1024)
                m_raw = m_raw.right(1024 * 1024);
            continue;
        }
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
            if (m_phase < 3)
                finish(QStringLiteral("Command Code exited before showing usage"));
            else
                step();
        }
        return;
    }
}

QString CmdUsage::plainText() const
{
    QByteArray t = m_raw;
    static const QRegularExpression csi(QStringLiteral("\x1b\\[[0-9;?]*[ -/]*[@-~]"));
    static const QRegularExpression osc(QStringLiteral("\x1b\\][^\x07]*\x07"));
    QString s = QString::fromUtf8(t);
    s.replace(osc, QString());
    s.replace(csi, QStringLiteral(" "));
    static const QRegularExpression spaces(QStringLiteral("[ \\t]+"));
    s.replace(spaces, QStringLiteral(" "));
    return s;
}

void CmdUsage::step()
{
    if (m_pid <= 0)
        return;
    const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - m_startedMs;
    const QString text = plainText();
    if (m_phase == 0) {
        if (text.contains(QLatin1String("Ask your question")) || elapsed > 10000) {
            if (::write(m_fd, "/usage", 6) < 0) {
            }
            m_phase = 1;
        }
        return;
    }
    if (m_phase == 1) {
        if (::write(m_fd, "\r", 1) < 0) {
        }
        m_sentAtLen = int(text.size());
        m_phase = 3;
        return;
    }
    // Wait for the loaded panel (it first shows "Loading…").
    const QString after = text.mid(qMax(0, m_sentAtLen - 200));
    const int at = int(after.lastIndexOf(QLatin1String("Press Esc to close")));
    const bool loaded = at >= 0 && (after.contains(QLatin1String("% used")) || after.contains(QLatin1String("Usage limits")))
                        && !after.mid(qMax(0, at - 60), 60).contains(QLatin1String("Loading"));
    if (loaded) {
        const QVariantMap parsed = parse(after);
        if (!parsed.isEmpty()) {
            m_usage = parsed;
            m_usage[QStringLiteral("updatedAt")] = QDateTime::currentDateTime();
            m_app->setSetting(QStringLiteral("cmdUsage/last"), m_usage);
            emit usageChanged();
            finish({});
            return;
        }
    }
    if (elapsed > 30000)
        finish(QStringLiteral("Timed out reading Command Code usage"));
}

void CmdUsage::finish(const QString &error)
{
    m_stepTimer->stop();
    if (m_notifier) {
        m_notifier->setEnabled(false);
        m_notifier->deleteLater();
        m_notifier = nullptr;
    }
    if (m_pid > 0) {
        // Close the panel and quit; then make sure it's gone.
        if (m_fd >= 0) {
            if (::write(m_fd, "\x1b", 1) < 0 || ::write(m_fd, "\x03", 1) < 0 || ::write(m_fd, "\x03", 1) < 0) {
            }
        }
        const pid_t pid = m_pid;
        QTimer::singleShot(1500, [pid] {
            ::kill(pid, SIGKILL);
            ::waitpid(pid, nullptr, 0);
        });
        m_pid = -1;
    }
    if (m_fd >= 0) {
        const int fd = m_fd;
        QTimer::singleShot(1600, [fd] { ::close(fd); });
        m_fd = -1;
    }
    if (!error.isEmpty()) {
        m_usage[QStringLiteral("error")] = error;
        emit usageChanged();
    }
    emit refreshingChanged();
}

static qint64 parseDuration(const QString &s)
{
    static const QRegularExpression re(QStringLiteral("(\\d+)\\s*([dhm])"));
    qint64 secs = 0;
    auto it = re.globalMatch(s);
    while (it.hasNext()) {
        const auto m = it.next();
        const qint64 n = m.captured(1).toLongLong();
        secs += m.captured(2) == QLatin1String("d") ? n * 86400 : m.captured(2) == QLatin1String("h") ? n * 3600 : n * 60;
    }
    return secs;
}

QVariantMap CmdUsage::parse(const QString &panelIn)
{
    QString t = panelIn;
    const int u = int(t.lastIndexOf(QLatin1String("USAGE")));
    if (u >= 0)
        t = t.mid(u);
    QVariantMap out;
    static const QRegularExpression planRe(QStringLiteral("USAGE\\s+(.+?)\\s+Plan\\s*·\\s*([A-Za-z]+)"));
    if (const auto m = planRe.match(t); m.hasMatch()) {
        out[QStringLiteral("plan")] = m.captured(1).trimmed();
        out[QStringLiteral("planStatus")] = m.captured(2);
    }
    static const QRegularExpression usedRe(QStringLiteral("(\\d+(?:\\.\\d+)?)%\\s*used"));
    if (const auto m = usedRe.match(t); m.hasMatch())
        out[QStringLiteral("usedPercent")] = m.captured(1).toDouble();
    static const QRegularExpression reqRe(QStringLiteral("([\\d,]+)\\s+requests this month"));
    if (const auto m = reqRe.match(t); m.hasMatch())
        out[QStringLiteral("requestsThisMonth")] = m.captured(1).remove(QLatin1Char(',')).toLongLong();
    static const QRegularExpression daysRe(QStringLiteral("(\\d+)\\s+days?\\s+to renew"));
    if (const auto m = daysRe.match(t); m.hasMatch())
        out[QStringLiteral("daysToRenew")] = m.captured(1).toInt();
    auto windowFor = [&](const QString &label) {
        const QRegularExpression re(label + QStringLiteral("[^\\d%]*?(\\d+(?:\\.\\d+)?)%\\s*·\\s*resets in\\s+([0-9dhm ]+)"));
        const auto m = re.match(t);
        if (!m.hasMatch())
            return QVariantMap();
        return QVariantMap{{QStringLiteral("percent"), m.captured(1).toDouble()},
                           {QStringLiteral("resetsAt"), QDateTime::currentDateTime().addSecs(parseDuration(m.captured(2)))}};
    };
    const QVariantMap h5 = windowFor(QStringLiteral("5-hour"));
    const QVariantMap wk = windowFor(QStringLiteral("Weekly"));
    if (!h5.isEmpty())
        out[QStringLiteral("fiveHour")] = h5;
    if (!wk.isEmpty())
        out[QStringLiteral("weekly")] = wk;
    return out;
}
