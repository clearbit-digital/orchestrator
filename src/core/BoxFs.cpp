#include "BoxFs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QReadWriteLock>

#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#ifdef __linux__
#include <linux/openat2.h>
#include <sys/syscall.h>
#endif
#include <unistd.h>

#ifdef __APPLE__
#define MTIME(st) ((st).st_mtimespec)
#else
#define MTIME(st) ((st).st_mtim)
#endif

namespace BoxFs {

namespace {

struct Root {
    QString path;      // as registered (cleaned)
    QString canonical; // symlinks of the host resolved when registered (e.g. /home -> /var/home)
};

QReadWriteLock &rootsLock()
{
    static QReadWriteLock l;
    return l;
}

QList<Root> &roots()
{
    static QList<Root> r;
    return r;
}

bool under(const QString &path, const QString &dir)
{
    return path == dir || (path.startsWith(dir) && path.at(dir.size()) == QLatin1Char('/'));
}

// The root `path` is in and its relative part ("." for the root itself).
bool locate(const QString &pathIn, Root *root, QString *rel)
{
    const QString path = QDir::cleanPath(pathIn);
    QReadLocker lock(&rootsLock());
    int best = -1;
    qsizetype bestLen = -1;
    for (int i = 0; i < roots().size(); ++i)
        for (const QString &form : {roots().at(i).path, roots().at(i).canonical})
            if (!form.isEmpty() && under(path, form) && form.size() > bestLen) {
                best = i;
                bestLen = form.size();
            }
    if (best < 0)
        return false;
    *root = roots().at(best);
    *rel = path.size() == bestLen ? QStringLiteral(".") : path.mid(bestLen + 1);
    return true;
}

#ifdef __linux__
constexpr int kOPath = O_PATH;

int openat2fd(int dirfd, const QByteArray &path, quint64 flags, quint64 resolve)
{
    open_how how{};
    how.flags = flags;
    how.resolve = resolve;
    for (;;) {
        const long fd = ::syscall(SYS_openat2, dirfd, path.constData(), &how, sizeof how);
        if (fd >= 0 || errno != EINTR)
            return int(fd);
    }
}
#else
// macOS has no openat2 and no O_PATH. The path is walked one component at a time from `dirfd` (the filesystem root
// for AT_FDCWD) with O_NOFOLLOW, refusing ".." and absolute paths below a box: any symlink on the way fails with ELOOP.
// That is stricter than Linux's RESOLVE_BENEATH (which lets links that stay inside the box through), never looser.
// O_PATH becomes a plain read-only, non-blocking open (enough for fstat and fdopendir).
constexpr int kOPath = O_RDONLY | O_NONBLOCK;
constexpr quint64 RESOLVE_NO_SYMLINKS = 1, RESOLVE_BENEATH = 2, RESOLVE_NO_MAGICLINKS = 4;

int openat2fd(int dirfd, const QByteArray &path, quint64 flags, quint64 /*resolve: always the strictest*/)
{
    const bool fromRoot = dirfd == AT_FDCWD;
    if (path.startsWith('/') && !fromRoot) {
        errno = EXDEV;
        return -1;
    }
    int cur = fromRoot ? ::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC) : ::dup(dirfd);
    if (cur < 0)
        return -1;
    QList<QByteArray> parts;
    for (const QByteArray &c : path.split('/'))
        if (!c.isEmpty() && c != ".")
            parts << c;
    for (const QByteArray &c : std::as_const(parts))
        if (c == "..") {
            ::close(cur);
            errno = EXDEV;
            return -1;
        }
    const int fileFlags = int(flags) | O_NOFOLLOW | O_CLOEXEC;
    for (int i = 0; i < parts.size(); ++i) {
        const bool last = i == parts.size() - 1;
        const int next = ::openat(cur, parts.at(i).constData(), last ? fileFlags : (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC), 0600);
        const int err = errno;
        ::close(cur);
        if (next < 0) {
            errno = err;
            return -1;
        }
        if (last)
            return next;
        cur = next;
    }
    // The directory itself ("." or an empty path): reopen it with the flags asked for.
    const int fd = ::openat(cur, ".", fileFlags, 0600);
    const int err = errno;
    ::close(cur);
    errno = err;
    return fd;
}
#endif

// The box directory itself: no symlink anywhere on the way (the canonical form was resolved while it was trusted;
// a box that controls a parent of it must not be able to swap it for a link).
int openRootFd(const Root &root)
{
    return openat2fd(AT_FDCWD, QFile::encodeName(root.canonical), kOPath | O_DIRECTORY | O_CLOEXEC, RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS);
}

QString describe(int err)
{
    switch (err) {
    case EXDEV:
    case ELOOP:
        return QStringLiteral("it leads out of the box's folder");
    case ENOENT:
        return QStringLiteral("no such file");
    case ENOSYS:
        return QStringLiteral("this kernel lacks openat2 (Linux 5.6 or newer is needed for boxes)");
    default:
        return QString::fromLocal8Bit(std::strerror(err));
    }
}

// Opens `path` beneath its box directory with `flags`; -1 (and *error) on failure. For host paths: a plain open.
int openPath(const QString &path, int flags, QString *error)
{
    Root root;
    QString rel;
    if (!locate(path, &root, &rel)) {
        const int fd = ::open(QFile::encodeName(path).constData(), flags | O_CLOEXEC);
        if (fd < 0 && error)
            *error = describe(errno);
        return fd;
    }
    const int dir = openRootFd(root);
    if (dir < 0) {
        if (error)
            *error = QStringLiteral("the box folder %1 can't be opened: %2").arg(root.path, describe(errno));
        return -1;
    }
    const int fd = openat2fd(dir, QFile::encodeName(rel), quint64(flags | O_CLOEXEC), RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS);
    const int err = errno;
    ::close(dir);
    if (fd < 0 && error)
        *error = describe(err);
    return fd;
}

bool statPath(const QString &path, struct stat *st)
{
    const int fd = openPath(path, kOPath, nullptr);
    if (fd < 0)
        return false;
    const bool ok = ::fstat(fd, st) == 0;
    ::close(fd);
    return ok;
}

} // namespace

void addRoot(const QString &dirIn)
{
    if (dirIn.isEmpty())
        return;
    const QString dir = QDir::cleanPath(dirIn);
    const QString canonical = QFileInfo(dir).canonicalFilePath();
    QWriteLocker lock(&rootsLock());
    for (Root &r : roots())
        if (r.path == dir) {
            if (!canonical.isEmpty())
                r.canonical = canonical;
            return;
        }
    roots().append({dir, canonical.isEmpty() ? dir : canonical});
}

void removeRoot(const QString &dirIn)
{
    const QString dir = QDir::cleanPath(dirIn);
    QWriteLocker lock(&rootsLock());
    roots().removeIf([&dir](const Root &r) { return r.path == dir; });
}

void clearRoots()
{
    QWriteLocker lock(&rootsLock());
    roots().clear();
}

QString rootFor(const QString &path)
{
    Root root;
    QString rel;
    return locate(path, &root, &rel) ? root.path : QString();
}

bool openRead(const QString &path, QFile *file, QString *error)
{
    const int fd = openPath(path, O_RDONLY | O_NONBLOCK | O_NOCTTY, error);
    if (fd < 0)
        return false;
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        if (error)
            *error = S_ISDIR(st.st_mode) ? QStringLiteral("it is a directory") : QStringLiteral("not a regular file");
        return false;
    }
    // Reads of a regular file never block; clear O_NONBLOCK anyway so QFile sees a plain file.
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) & ~O_NONBLOCK);
    if (!file->open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        ::close(fd);
        if (error)
            *error = file->errorString();
        return false;
    }
    return true;
}

QByteArray readAll(const QString &path, qint64 maxBytes, bool *ok, QString *error)
{
    if (ok)
        *ok = false;
    QFile f;
    if (!openRead(path, &f, error))
        return {};
    if (maxBytes >= 0 && f.size() > maxBytes) {
        if (error)
            *error = QStringLiteral("larger than %1 bytes").arg(maxBytes);
        return {};
    }
    QByteArray data = maxBytes >= 0 ? f.read(maxBytes + 1) : f.readAll();
    if (maxBytes >= 0 && data.size() > maxBytes) { // grew while we read
        if (error)
            *error = QStringLiteral("larger than %1 bytes").arg(maxBytes);
        return {};
    }
    if (ok)
        *ok = true;
    return data;
}

QString pathIn(const QString &boxDirIn, const QString &pathIn, const QString &base)
{
    if (boxDirIn.isEmpty() || pathIn.isEmpty())
        return {};
    const QString boxDir = QDir::cleanPath(boxDirIn);
    const QString path = QDir::cleanPath(QDir::isAbsolutePath(pathIn) || base.isEmpty() ? pathIn : base + QLatin1Char('/') + pathIn);
    if (!QDir::isAbsolutePath(path) || !under(path, boxDir) || rootFor(boxDir).isEmpty())
        return {};
    return path;
}

bool openReadIn(const QString &boxDir, const QString &path, QFile *file, QString *error)
{
    const QString inside = pathIn(boxDir, path);
    if (inside.isEmpty()) {
        if (error)
            *error = QStringLiteral("%1 is outside %2").arg(path, boxDir);
        return false;
    }
    return openRead(inside, file, error);
}

QByteArray readAllIn(const QString &boxDir, const QString &path, qint64 maxBytes, bool *ok, QString *error)
{
    if (ok)
        *ok = false;
    const QString inside = pathIn(boxDir, path);
    if (inside.isEmpty()) {
        if (error)
            *error = QStringLiteral("%1 is outside %2").arg(path, boxDir);
        return {};
    }
    return readAll(inside, maxBytes, ok, error);
}

namespace {

// The directory `path` is in, opened beneath its box directory (each component made when `create`; none may be a
// symlink), and the file's name. -1 (and *error) on failure.
int openParent(const QString &path, bool create, QByteArray *name, QString *error)
{
    auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return -1;
    };
    Root root;
    QString rel;
    if (!locate(path, &root, &rel) || rel == QLatin1String("."))
        return fail(QStringLiteral("%1 isn't in a box's folder").arg(path));
    QStringList parts = rel.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    *name = QFile::encodeName(parts.takeLast());
    if (parts.contains(QStringLiteral("..")) || *name == "..")
        return fail(describe(EXDEV));
    int dir = openRootFd(root);
    if (dir < 0)
        return fail(QStringLiteral("the box folder %1 can't be opened: %2").arg(root.path, describe(errno)));
    for (const QString &p : std::as_const(parts)) {
        const QByteArray c = QFile::encodeName(p);
        if (create && ::mkdirat(dir, c.constData(), 0700) != 0 && errno != EEXIST) {
            const int err = errno;
            ::close(dir);
            return fail(describe(err));
        }
        const int next = openat2fd(dir, c, kOPath | O_DIRECTORY | O_CLOEXEC, RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_MAGICLINKS);
        const int err = errno;
        ::close(dir);
        if (next < 0)
            return fail(describe(err));
        dir = next;
    }
    return dir;
}

} // namespace

bool writeFile(const QString &path, const QByteArray &data, int mode, QString *error)
{
    QByteArray name;
    const int dir = openParent(path, true, &name, error);
    if (dir < 0)
        return false;
    const QByteArray tmp = "." + name + ".orch-" + QByteArray::number(::getpid()) + "-" + QByteArray::number(quintptr(&data), 16);
    const int fd = ::openat(dir, tmp.constData(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
    if (fd < 0) {
        if (error)
            *error = describe(errno);
        ::close(dir);
        return false;
    }
    qsizetype done = 0;
    while (done < data.size()) {
        const ssize_t n = ::write(fd, data.constData() + done, size_t(data.size() - done));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        done += n;
    }
    const bool written = done == data.size() && ::fsync(fd) == 0;
    const int werr = errno;
    ::close(fd);
    if (!written || ::renameat(dir, tmp.constData(), dir, name.constData()) != 0) {
        if (error)
            *error = describe(written ? errno : werr);
        ::unlinkat(dir, tmp.constData(), 0);
        ::close(dir);
        return false;
    }
    ::close(dir);
    return true;
}

bool removeFile(const QString &path, QString *error)
{
    QByteArray name;
    QString err;
    const int dir = openParent(path, false, &name, &err);
    if (dir < 0) {
        if (err == describe(ENOENT))
            return true;
        if (error)
            *error = err;
        return false;
    }
    const bool ok = ::unlinkat(dir, name.constData(), 0) == 0 || errno == ENOENT;
    if (!ok && error)
        *error = describe(errno);
    ::close(dir);
    return ok;
}

QList<Entry> list(const QString &dirPath)
{
    QList<Entry> out;
    const int fd = openPath(dirPath, O_RDONLY | O_DIRECTORY, nullptr);
    if (fd < 0)
        return out;
    DIR *d = ::fdopendir(fd);
    if (!d) {
        ::close(fd);
        return out;
    }
    while (dirent *e = ::readdir(d)) {
        if (!std::strcmp(e->d_name, ".") || !std::strcmp(e->d_name, ".."))
            continue;
        struct stat st {};
        if (::fstatat(::dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0)
            continue;
        Entry entry;
        entry.name = QFile::decodeName(e->d_name);
        entry.isDir = S_ISDIR(st.st_mode);
        entry.isFile = S_ISREG(st.st_mode);
        entry.isSymlink = S_ISLNK(st.st_mode);
        entry.size = entry.isFile ? qint64(st.st_size) : 0;
        entry.modified = QDateTime::fromMSecsSinceEpoch(qint64(MTIME(st).tv_sec) * 1000 + MTIME(st).tv_nsec / 1000000);
        out << entry;
    }
    ::closedir(d); // closes fd
    return out;
}

bool isFile(const QString &path)
{
    struct stat st {};
    return statPath(path, &st) && S_ISREG(st.st_mode);
}

bool isDir(const QString &path)
{
    struct stat st {};
    return statPath(path, &st) && S_ISDIR(st.st_mode);
}

bool exists(const QString &path)
{
    struct stat st {};
    return statPath(path, &st);
}

qint64 fileSize(const QString &path)
{
    struct stat st {};
    return statPath(path, &st) && S_ISREG(st.st_mode) ? qint64(st.st_size) : -1;
}

} // namespace BoxFs
