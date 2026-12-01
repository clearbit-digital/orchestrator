#pragma once
// Small POSIX portability layer: Linux extensions (SOCK_CLOEXEC, accept4, pipe2, SO_PEERCRED, MSG_NOSIGNAL, /proc)
// that macOS lacks. On Linux everything here is a thin wrapper over the native call.

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef __APPLE__
#include <sys/ucred.h>
#ifndef SOCK_CLOEXEC
#define SOCK_CLOEXEC 0
#endif
#ifndef SOCK_NONBLOCK
#define SOCK_NONBLOCK 0
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 // sockets get SO_NOSIGPIPE instead (see platform::prepareFd)
#endif
#ifndef MSG_CMSG_CLOEXEC
#define MSG_CMSG_CLOEXEC 0 // received descriptors get FD_CLOEXEC from platform::prepareFd
#endif
#endif

namespace platform {

// Close-on-exec (and optionally non-blocking, no-SIGPIPE) for a descriptor that could not be created with those flags.
inline int prepareFd(int fd, bool nonblock = false, bool sock = false)
{
#ifdef __APPLE__
    if (fd < 0)
        return fd;
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (nonblock)
        ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
    if (sock) {
        const int one = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
    }
#else
    (void)nonblock;
    (void)sock;
#endif
    return fd;
}

inline int socket(int domain, int type, int protocol, bool nonblock = false)
{
#ifdef __APPLE__
    return prepareFd(::socket(domain, type, protocol), nonblock, true);
#else
    return ::socket(domain, type | SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0), protocol);
#endif
}

inline int accept(int fd, bool nonblock = false)
{
#ifdef __APPLE__
    // BSD accept() hands back a socket that inherits the listener's O_NONBLOCK (Linux's accept4 doesn't):
    // set the mode asked for, or code written for blocking sends gets EAGAIN once the buffer fills.
    const int conn = prepareFd(::accept(fd, nullptr, nullptr), nonblock, true);
    if (conn >= 0 && !nonblock)
        ::fcntl(conn, F_SETFL, ::fcntl(conn, F_GETFL) & ~O_NONBLOCK);
    return conn;
#else
    return ::accept4(fd, nullptr, nullptr, SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0));
#endif
}

// A pipe with both ends close-on-exec and non-blocking.
inline int pipe(int fds[2])
{
#ifdef __APPLE__
    if (::pipe(fds) != 0)
        return -1;
    prepareFd(fds[0], true);
    prepareFd(fds[1], true);
    return 0;
#else
    return ::pipe2(fds, O_CLOEXEC | O_NONBLOCK);
#endif
}

// The uid of the process on the other end of a connected unix socket; false if it can't be told.
inline bool peerUid(int fd, uid_t *uid)
{
#ifdef __APPLE__
    uid_t euid;
    gid_t egid;
    if (::getpeereid(fd, &euid, &egid) != 0)
        return false;
    *uid = euid;
    return true;
#else
    ucred cred{};
    socklen_t len = sizeof cred;
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0)
        return false;
    *uid = cred.uid;
    return true;
#endif
}

} // namespace platform
