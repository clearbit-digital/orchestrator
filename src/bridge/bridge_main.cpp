// orch-bridge — tiny relay launched by agent CLIs on behalf of the Orchestrator app.
//
//   orch-bridge mcp     stdio MCP server for Claude Code: sends a hello line to the
//                       app's hub socket ($ORCH_SOCKET), then relays newline-delimited
//                       JSON-RPC between stdin/stdout and the socket. The hub
//                       implements the actual MCP server.
//
//   orch-bridge run --proxy SOCKET [--url-env NAME].. -- PROGRAM [ARGS..]
//                       inside a sealed basebox box (no network but loopback): listens on a
//                       free 127.0.0.1 port, relays every connection to it to SOCKET (the app's
//                       gateway, BoxGateway), sets each NAME to http://127.0.0.1:<port> and runs
//                       PROGRAM. Signals go to PROGRAM; its exit status is ours.
//
// Plain POSIX on purpose: it starts in a few milliseconds and links nothing heavy (and is
// built static, so it runs in boxes of any distro).
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#ifndef __linux__
// macOS/BSD lack these Linux extensions: emulate them with socket()/pipe()/accept() + fcntl().
#define SOCK_CLOEXEC 0
#define SOCK_NONBLOCK 0
static void setFlags(int fd, bool nonblock)
{
    if (fd < 0)
        return;
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (nonblock)
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
}
static int compatSocket(int d, int t, int p, bool nonblock)
{
    const int fd = ::socket(d, t, p);
    setFlags(fd, nonblock);
    return fd;
}
static int pipe2(int fds[2], int)
{
    if (::pipe(fds) != 0)
        return -1;
    for (int i = 0; i < 2; ++i)
        setFlags(fds[i], true);
    return 0;
}
static int accept4(int fd, struct sockaddr *a, socklen_t *l, int)
{
    const int c = ::accept(fd, a, l);
    setFlags(c, true);
    return c;
}
#endif

static bool writeAll(int fd, const char *data, size_t len)
{
    while (len > 0) {
        const ssize_t n = ::write(fd, data, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        data += n;
        len -= size_t(n);
    }
    return true;
}

static std::string jsonEscape(const char *s)
{
    std::string out;
    for (; s && *s; ++s) {
        const unsigned char c = static_cast<unsigned char>(*s);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += char(c);
        } else if (c < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\u%04x", c);
            out += buf;
        } else {
            out += char(c);
        }
    }
    return out;
}

// A connected AF_UNIX socket to `path`, -1 (errno set) on failure; a path too long for sun_path is an error, never truncated.
static int connectUnix(const char *path)
{
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (std::strlen(path) >= sizeof addr.sun_path) {
        errno = ENAMETOOLONG;
        return -1;
    }
    std::memcpy(addr.sun_path, path, std::strlen(path) + 1);
    const int sock = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sock < 0)
        return -1;
    if (::connect(sock, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0) {
        const int err = errno;
        ::close(sock);
        errno = err;
        return -1;
    }
    return sock;
}

// ---- run: the relay of a sealed box -----------------------------------------------------------

namespace {

int g_signalPipe[2] = {-1, -1};

void onSignal(int sig)
{
    const int saved = errno;
    const unsigned char b = static_cast<unsigned char>(sig);
    (void)!::write(g_signalPipe[1], &b, 1);
    errno = saved;
}

void setNonBlocking(int fd)
{
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
}

// One relayed connection: the box side (TCP) and the app side (the gateway socket).
struct Pair {
    int fd[2] = {-1, -1};
    std::string out[2]; // pending writes to fd[i]
    bool eof[2] = {false, false}; // fd[i] has nothing more to read
    bool gone[2] = {false, false}; // a write to fd[i] failed (its reader left): what is meant for it is dropped
};

constexpr size_t kPairBuffer = 1 << 20; // per direction, before we stop reading the sender
constexpr size_t kMaxPairs = 512;

int usageRun()
{
    std::fprintf(stderr, "usage: orch-bridge run --proxy SOCKET [--url-env NAME].. -- PROGRAM [ARGS..]\n");
    return 2;
}

int run(int argc, char **argv)
{
    const char *proxy = nullptr;
    std::vector<const char *> urlEnv;
    int i = 2;
    for (; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--") {
            ++i;
            break;
        }
        if (a == "--proxy" && i + 1 < argc)
            proxy = argv[++i];
        else if (a == "--url-env" && i + 1 < argc)
            urlEnv.push_back(argv[++i]);
        else
            return usageRun();
    }
    if (!proxy || i >= argc)
        return usageRun();
    if (std::strlen(proxy) >= sizeof(sockaddr_un{}.sun_path)) {
        std::fprintf(stderr, "orch-bridge: socket path too long: %s\n", proxy);
        return 2;
    }

    const int listener = 
#ifdef __linux__
        ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)
#else
        compatSocket(AF_INET, SOCK_STREAM, 0, true)
#endif
;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    socklen_t len = sizeof addr;
    if (listener < 0 || ::bind(listener, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0 || ::listen(listener, 64) != 0
        || ::getsockname(listener, reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
        std::fprintf(stderr, "orch-bridge: cannot listen on 127.0.0.1: %s\n", std::strerror(errno));
        return 1;
    }
    const std::string url = "http://127.0.0.1:" + std::to_string(ntohs(addr.sin_port));
    for (const char *name : urlEnv)
        ::setenv(name, url.c_str(), 1);

    if (pipe2(g_signalPipe, O_CLOEXEC | O_NONBLOCK) != 0)
        return 1;
    struct sigaction sa {};
    sa.sa_handler = onSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    for (int sig : {SIGTERM, SIGINT, SIGHUP, SIGQUIT, SIGUSR1, SIGUSR2, SIGCHLD})
        ::sigaction(sig, &sa, nullptr);

    // basebox kills us with SIGKILL when it goes (PDEATHSIG): make it SIGTERM, so what PROGRAM started goes with us.
#ifdef __linux__
    ::prctl(PR_SET_PDEATHSIG, SIGTERM);
#endif
    const pid_t child = ::fork();
    if (child < 0)
        return 1;
    if (child == 0) {
        struct sigaction dfl {};
        dfl.sa_handler = SIG_DFL;
        for (int sig : {SIGTERM, SIGINT, SIGHUP, SIGQUIT, SIGUSR1, SIGUSR2, SIGCHLD, SIGPIPE})
            ::sigaction(sig, &dfl, nullptr);
#ifdef __linux__
        ::prctl(PR_SET_PDEATHSIG, SIGKILL); // the relay is its network: it doesn't outlive it
#endif
        ::execvp(argv[i], argv + i);
        std::fprintf(stderr, "orch-bridge: cannot run %s: %s\n", argv[i], std::strerror(errno));
        _exit(127);
    }

    // When PROGRAM is done, so is everything it left in our process group (MCP servers, shells, builds): basebox
    // makes us the group leader when it runs us without a terminal; with one, the group is the terminal's.
    const auto endGroup = [](int sig) {
        if (::getpgrp() == ::getpid()) {
            std::signal(SIGTERM, SIG_IGN);
            ::kill(0, sig);
        }
    };
    long long killAt = -1; // ms (monotonic) when a SIGTERM that PROGRAM ignored becomes SIGKILL
    const auto nowMs = [] {
        timespec ts{};
        ::clock_gettime(CLOCK_MONOTONIC, &ts);
        return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    };
    std::vector<Pair> pairs;
    char buf[65536];
    for (;;) {
        std::vector<pollfd> fds;
        fds.push_back({g_signalPipe[0], POLLIN, 0});
        fds.push_back({listener, short(pairs.size() < kMaxPairs ? POLLIN : 0), 0});
        for (const Pair &p : pairs)
            for (int k = 0; k < 2; ++k) {
                short ev = 0;
                if (!p.eof[k] && p.out[1 - k].size() < kPairBuffer)
                    ev |= POLLIN;
                if (!p.out[k].empty())
                    ev |= POLLOUT;
                // An ended side with nothing to write isn't polled: it would report POLLHUP every time.
                fds.push_back({p.eof[k] && !ev ? -1 : p.fd[k], ev, 0});
            }
        const int timeout = killAt < 0 ? -1 : int(std::max(0LL, killAt - nowMs()));
        const int ready = ::poll(fds.data(), nfds_t(fds.size()), timeout);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            return 1;
        }
        if (killAt >= 0 && nowMs() >= killAt) {
            ::kill(child, SIGKILL);
            endGroup(SIGKILL);
            killAt = -1;
        }
        if (fds[0].revents & POLLIN) {
            unsigned char sig = 0;
            while (::read(g_signalPipe[0], &sig, 1) == 1) {
                if (sig != SIGCHLD) {
                    ::kill(child, sig);
                    if (sig == SIGTERM && killAt < 0)
                        killAt = nowMs() + 5000;
                    continue;
                }
                int status = 0;
                if (::waitpid(child, &status, WNOHANG) == child) {
                    for (Pair &p : pairs)
                        ::close(p.fd[0]), ::close(p.fd[1]);
                    endGroup(SIGTERM);
                    if (WIFSIGNALED(status)) {
                        std::signal(WTERMSIG(status), SIG_DFL);
                        ::raise(WTERMSIG(status));
                        return 128 + WTERMSIG(status);
                    }
                    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
                }
            }
        }
        if (fds[1].revents & POLLIN) {
            for (;;) {
                const int box = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
                if (box < 0)
                    break;
                const int app = connectUnix(proxy);
                if (app < 0) {
                    ::close(box); // the app is gone or not listening: the client sees a closed connection
                    continue;
                }
                setNonBlocking(app);
                Pair p;
                p.fd[0] = box;
                p.fd[1] = app;
                pairs.push_back(std::move(p));
            }
        }
        size_t at = 2;
        for (Pair &p : pairs) {
            for (int k = 0; k < 2; ++k, ++at) {
                const short rev = at < fds.size() ? fds[at].revents : 0;
                if (rev & (POLLIN | POLLHUP | POLLERR)) {
                    const ssize_t n = ::read(p.fd[k], buf, sizeof buf);
                    if (n > 0) {
                        if (!p.gone[1 - k]) // else read all the same: the sender isn't held up
                            p.out[1 - k].append(buf, size_t(n));
                    } else if (n == 0 || (errno != EAGAIN && errno != EINTR))
                        p.eof[k] = true;
                }
                if ((rev & POLLOUT) && !p.out[k].empty()) {
                    const ssize_t n = ::write(p.fd[k], p.out[k].data(), p.out[k].size());
                    if (n > 0)
                        p.out[k].erase(0, size_t(n));
                    else if (n < 0 && errno != EAGAIN && errno != EINTR) {
                        // Its reader left: drop only what was meant for it. The gateway answers an error and closes
                        // while the request is still coming; that answer still goes to the box, which otherwise only
                        // sees the connection reset.
                        p.gone[k] = true;
                        p.out[k].clear();
                    }
                }
            }
        }
        // Done when either side ended and what it sent has been passed on (HTTP: the response, then close), or when
        // the box can't be written to any more.
        for (size_t k = 0; k < pairs.size();) {
            Pair &p = pairs[k];
            const bool drained = p.gone[0] || (p.eof[0] && p.out[1].empty()) || (p.eof[1] && p.out[0].empty());
            if (drained) {
                ::close(p.fd[0]);
                ::close(p.fd[1]);
                pairs.erase(pairs.begin() + long(k));
            } else {
                ++k;
            }
        }
    }
}

} // namespace

int main(int argc, char **argv)
{
    const std::string mode = argc > 1 ? argv[1] : "mcp";
    std::signal(SIGPIPE, SIG_IGN);
    if (mode == "run")
        return run(argc, argv);
    if (mode != "mcp") {
        std::fprintf(stderr, "usage: orch-bridge mcp | orch-bridge run --proxy SOCKET [--url-env NAME].. -- PROGRAM [ARGS..]\n");
        return 2;
    }

    const char *path = std::getenv("ORCH_SOCKET");
    const char *agent = std::getenv("ORCH_AGENT_ID");
    const char *token = std::getenv("ORCH_TOKEN");
    auto unusable = [](const char *s) { return !s || s[0] == '\0' || s[0] == '$'; };
    if (unusable(path) || unusable(agent) || unusable(token))
        return 0;

    const int sock = connectUnix(path);
    if (sock < 0) {
        std::fprintf(stderr, "orch-bridge: cannot connect to %s: %s\n", path, std::strerror(errno));
        return 1;
    }

    const std::string hello = "{\"type\":\"hello\",\"client\":\"mcp\",\"agentId\":\"" + jsonEscape(agent)
                              + "\",\"token\":\"" + jsonEscape(token) + "\"}\n";
    if (!writeAll(sock, hello.data(), hello.size()))
        return 1;

    pollfd fds[2] = {{STDIN_FILENO, POLLIN, 0}, {sock, POLLIN, 0}};
    char buf[65536];
    for (;;) {
        if (::poll(fds, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            return 1;
        }
        if (fds[0].revents & (POLLIN | POLLHUP)) {
            const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
            if (n <= 0)
                return 0; // client closed stdin: shut down
            if (!writeAll(sock, buf, size_t(n)))
                return 1;
        }
        if (fds[1].revents & (POLLIN | POLLHUP)) {
            const ssize_t n = ::read(sock, buf, sizeof buf);
            if (n <= 0)
                return 0; // app went away
            if (!writeAll(STDOUT_FILENO, buf, size_t(n)))
                return 1;
        }
    }
}
