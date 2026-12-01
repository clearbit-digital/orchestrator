#include "Handover.h"
#include "AgentUtil.h"
#include "PlatformCompat.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSocketNotifier>

#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace Handover {

namespace {

constexpr int kFdsPerMessage = 250; // below SCM_MAX_FD

Incoming g_incoming;
bool g_hasIncoming = false;

bool waitFor(int fd, short events, QElapsedTimer &clock, int timeoutMs)
{
    for (;;) {
        const int left = timeoutMs - int(clock.elapsed());
        if (left <= 0)
            return false;
        pollfd p{fd, events, 0};
        const int r = ::poll(&p, 1, left);
        if (r > 0)
            return true;
        if (r < 0 && errno != EINTR)
            return false;
    }
}

bool writeAll(int fd, const QByteArray &data)
{
    const char *p = data.constData();
    size_t left = size_t(data.size());
    while (left > 0) {
        const ssize_t n = ::send(fd, p, left, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        p += n;
        left -= size_t(n);
    }
    return true;
}

bool writeLine(int fd, const QJsonObject &obj)
{
    return writeAll(fd, QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n');
}

bool readLine(int fd, QByteArray *line, int timeoutMs)
{
    QElapsedTimer clock;
    clock.start();
    line->clear();
    for (;;) {
        if (!waitFor(fd, POLLIN, clock, timeoutMs))
            return false;
        char c;
        const ssize_t n = ::read(fd, &c, 1);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        if (c == '\n')
            return true;
        line->append(c);
    }
}

bool readExact(int fd, QByteArray *out, qsizetype size, int timeoutMs)
{
    QElapsedTimer clock;
    clock.start();
    out->resize(size);
    qsizetype got = 0;
    while (got < size) {
        if (!waitFor(fd, POLLIN, clock, timeoutMs))
            return false;
        const ssize_t n = ::read(fd, out->data() + got, size_t(size - got));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        got += n;
    }
    return true;
}

bool sendFds(int sock, const QList<int> &fds)
{
    for (qsizetype at = 0; at < fds.size(); at += kFdsPerMessage) {
        const int n = int(qMin<qsizetype>(kFdsPerMessage, fds.size() - at));
        char byte = 0;
        iovec iov{&byte, 1};
        QByteArray control(CMSG_SPACE(sizeof(int) * n), 0);
        msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control.data();
        msg.msg_controllen = control.size();
        cmsghdr *c = CMSG_FIRSTHDR(&msg);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * n);
        std::memcpy(CMSG_DATA(c), fds.constData() + at, sizeof(int) * n);
        ssize_t r;
        do
            r = ::sendmsg(sock, &msg, MSG_NOSIGNAL);
        while (r < 0 && errno == EINTR);
        if (r != 1)
            return false;
    }
    return true;
}

bool recvFds(int sock, int count, QList<int> *out, int timeoutMs)
{
    QElapsedTimer clock;
    clock.start();
    while (out->size() < count) {
        if (!waitFor(sock, POLLIN, clock, timeoutMs))
            return false;
        const int n = int(qMin(kFdsPerMessage, count - int(out->size())));
        char byte;
        iovec iov{&byte, 1};
        QByteArray control(CMSG_SPACE(sizeof(int) * n), 0);
        msghdr msg{};
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        msg.msg_control = control.data();
        msg.msg_controllen = control.size();
        ssize_t r;
        do
            r = ::recvmsg(sock, &msg, MSG_CMSG_CLOEXEC);
        while (r < 0 && errno == EINTR);
        if (r != 1 || (msg.msg_flags & MSG_CTRUNC))
            return false;
        int got = 0;
        for (cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
            if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS)
                continue;
            const int k = int((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            const int *data = reinterpret_cast<const int *>(CMSG_DATA(c));
            for (int i = 0; i < k; ++i)
                *out << platform::prepareFd(data[i]); // no MSG_CMSG_CLOEXEC on macOS
            got += k;
        }
        if (got != n)
            return false;
    }
    return true;
}

// Until the peer closes the connection (= its process exited).
void waitForClose(int fd, int timeoutMs)
{
    QByteArray ignored;
    QElapsedTimer clock;
    clock.start();
    while (waitFor(fd, POLLIN, clock, timeoutMs)) {
        char buf[64];
        const ssize_t n = ::read(fd, buf, sizeof buf);
        if (n == 0 || (n < 0 && errno != EINTR))
            return;
    }
}

int connectTo(const QString &path)
{
    const int s = platform::socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    const QByteArray p = path.toLocal8Bit();
    std::strncpy(addr.sun_path, p.constData(), sizeof(addr.sun_path) - 1);
    if (s < 0 || ::connect(s, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0) {
        if (s >= 0)
            ::close(s);
        return -1;
    }
    return s;
}

void closeAll(const QList<int> &fds)
{
    for (int fd : fds)
        if (fd >= 0)
            ::close(fd);
}

} // namespace

QString controlPath()
{
    return AgentUtil::runtimeDir() + QStringLiteral("/control.sock");
}

Incoming takeOver(const QString &path)
{
    Incoming in;
    const int s = connectTo(path);
    if (s < 0)
        return in; // nothing running (or a stale socket)
    QByteArray line;
    if (!writeLine(s, {{QStringLiteral("type"), QStringLiteral("takeover")}, {QStringLiteral("protocol"), kProtocol}})
        || !readLine(s, &line, 20000)) {
        ::close(s);
        qWarning("handover: the running instance didn't answer");
        return in;
    }
    const QJsonObject header = QJsonDocument::fromJson(line).object();
    auto quitInstead = [&] {
        // Different builds can't hand live processes over: the old one quits (saving everything)
        // and we resume every session.
        writeAll(s, "quit\n");
        waitForClose(s, 30000);
        ::close(s);
        in = {};
        in.resumeAll = true;
        return in;
    };
    if (header.value(QStringLiteral("mismatch")).toBool() || header.value(QStringLiteral("protocol")).toInt() != kProtocol) {
        qWarning("handover: the running instance speaks protocol %d (this one %d): it quits, sessions are resumed",
                 header.value(QStringLiteral("protocol")).toInt(), kProtocol);
        return quitInstead();
    }
    const int count = header.value(QStringLiteral("fds")).toInt();
    const qsizetype bytes = qsizetype(header.value(QStringLiteral("bytes")).toDouble());
    QByteArray json;
    if (!recvFds(s, count, &in.fds, 30000) || !readExact(s, &json, bytes, 30000)) {
        qWarning("handover: transfer failed: the running instance quits, sessions are resumed");
        closeAll(in.fds);
        return quitInstead();
    }
    in.state = QJsonDocument::fromJson(json).object();
    qInfo("handover: taking over %d agents and %d open pipes / connections from the running instance",
          int(in.state.value(QStringLiteral("agents")).toArray().size()), int(in.fds.size()));
    writeAll(s, "ready\n");
    waitForClose(s, 5000); // it exits right away; only then may we read from the pipes
    ::close(s);
    in.live = true;
    return in;
}

void setIncoming(const Incoming &in)
{
    g_incoming = in;
    g_hasIncoming = in.live || in.resumeAll;
}

const Incoming *incoming()
{
    return g_hasIncoming ? &g_incoming : nullptr;
}

Server::Server(std::function<QJsonObject(QList<int> *)> build, std::function<void()> quit, QObject *parent)
    : QObject(parent)
    , m_build(std::move(build))
    , m_quit(std::move(quit))
{
}

Server::~Server()
{
    if (m_fd >= 0) {
        ::close(m_fd);
        ::unlink(m_path.toLocal8Bit().constData());
    }
}

bool Server::listen(const QString &path)
{
    const int probe = connectTo(path);
    if (probe >= 0) {
        ::close(probe);
        qWarning("handover: another instance is listening on %s", qPrintable(path));
        return false;
    }
    m_path = path;
    const QByteArray p = path.toLocal8Bit();
    ::unlink(p.constData()); // stale
    m_fd = platform::socket(AF_UNIX, SOCK_STREAM, 0, true);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, p.constData(), sizeof(addr.sun_path) - 1);
    if (m_fd < 0 || ::bind(m_fd, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0 || ::listen(m_fd, 4) != 0) {
        qWarning("handover: cannot listen on %s: %s", qPrintable(path), std::strerror(errno));
        if (m_fd >= 0)
            ::close(m_fd);
        m_fd = -1;
        return false;
    }
    m_notifier = new QSocketNotifier(qintptr(m_fd), QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &Server::onConnection);
    return true;
}

void Server::onConnection()
{
    for (;;) {
        const int conn = platform::accept(m_fd);
        if (conn < 0)
            return;
        uid_t peer = 0;
        if (!platform::peerUid(conn, &peer) || peer != ::getuid()) {
            ::close(conn);
            continue;
        }
        serve(conn);
    }
}

void Server::serve(int conn)
{
    QByteArray line;
    if (!readLine(conn, &line, 5000)) {
        ::close(conn);
        return;
    }
    const QJsonObject req = QJsonDocument::fromJson(line).object();
    if (req.value(QStringLiteral("type")).toString() != QLatin1String("takeover")) {
        ::close(conn);
        return;
    }
    auto finish = [&](const QList<int> &sent) {
        QByteArray answer;
        const bool got = readLine(conn, &answer, 30000);
        if (got && answer == "ready") {
            qInfo("handover: a new instance took over; exiting without stopping anything");
            ::_exit(0); // the new instance owns the processes now: no shutdown, nothing stopped
        }
        closeAll(sent);
        if (got && answer == "quit") {
            // Kept open until this process exits: that's how the new instance knows we're gone.
            m_quit();
            return;
        }
        ::close(conn); // it gave up: carry on
    };
    if (req.value(QStringLiteral("protocol")).toInt() != kProtocol) {
        writeLine(conn, {{QStringLiteral("protocol"), kProtocol}, {QStringLiteral("mismatch"), true}});
        finish({});
        return;
    }
    QList<int> fds;
    const QByteArray json = QJsonDocument(m_build(&fds)).toJson(QJsonDocument::Compact);
    const bool sent = writeLine(conn, {{QStringLiteral("protocol"), kProtocol},
                                       {QStringLiteral("fds"), int(fds.size())},
                                       {QStringLiteral("bytes"), double(json.size())}})
                      && sendFds(conn, fds) && writeAll(conn, json);
    if (!sent) {
        closeAll(fds);
        ::close(conn);
        return;
    }
    finish(fds);
}

} // namespace Handover
