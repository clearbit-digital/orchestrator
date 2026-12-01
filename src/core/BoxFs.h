#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

class QFile;

// Host access to files a basebox box can write: its private home and its project folders (Boxes.h).
// A box controls everything below those directories, so a path there may lead anywhere: a symlink
// to ~/.ssh or to another box, a FIFO that never answers, a file that grows forever. Everything the
// server reads or writes there goes through here: paths are resolved beneath the box's directory by
// the kernel (openat2 RESOLVE_BENEATH: no `..` or symlink out of it, no /proc magic links), only
// regular files are opened (O_NONBLOCK, so a FIFO can't hang us), and reads are capped.
// Paths outside every box directory are the host's own and are opened as usual.
namespace BoxFs {

// ---- the directories boxes control (thread-safe: git and index jobs run off the GUI thread) ----
void addRoot(const QString &dir);
void removeRoot(const QString &dir);
void clearRoots(); // tests
// The box directory `path` lies in (the deepest one), "" when it is the host's.
QString rootFor(const QString &path);
inline bool boxControlled(const QString &path) { return !rootFor(path).isEmpty(); }

// ---- opening and reading ----
// Opens a regular file for reading (QIODevice::ReadOnly; the descriptor is owned by `file`). False, with
// *error, when it is missing, escapes its box directory, or isn't a regular file.
bool openRead(const QString &path, QFile *file, QString *error = nullptr);
// The whole file, at most `maxBytes` (a larger file fails: nothing is read). `ok` (optional) tells a
// failure apart from an empty file.
QByteArray readAll(const QString &path, qint64 maxBytes, bool *ok = nullptr, QString *error = nullptr);

// For a path that came from a box (a tool argument, a file it wrote): it must lie inside `boxDir`, a box
// directory or a folder in one, after `..` is resolved; never a host open. False (with *error) otherwise.
bool openReadIn(const QString &boxDir, const QString &path, QFile *file, QString *error = nullptr);
QByteArray readAllIn(const QString &boxDir, const QString &path, qint64 maxBytes, bool *ok = nullptr, QString *error = nullptr);
// `path` (made absolute against `base`, `..` resolved) when it lies inside `boxDir`, else "".
QString pathIn(const QString &boxDir, const QString &path, const QString &base = {});

// ---- writing ----
// Replaces a file inside a box directory atomically (a new file renamed over it, never a write through what is
// there: a symlink is replaced, not followed). Missing parent directories are made (0700); none may be a symlink.
// Only for box paths: false (with *error) for a host path, or one that escapes its box directory.
bool writeFile(const QString &path, const QByteArray &data, int mode, QString *error = nullptr);
// Removes a file inside a box directory (a symlink itself, not what it points to). True when it is gone.
bool removeFile(const QString &path, QString *error = nullptr);

struct Entry {
    QString name;
    bool isDir = false;
    bool isFile = false;    // regular file
    bool isSymlink = false; // never followed by list(); open it by path to resolve it (inside the box only)
    qint64 size = 0;
    QDateTime modified;
};
// The entries of a directory (no "." / ".."), not following symlinks. Empty when it can't be opened.
QList<Entry> list(const QString &dir);
// What `path` is, resolved like openRead resolves it (symlinks followed only inside the box).
bool isFile(const QString &path);
bool isDir(const QString &path);
bool exists(const QString &path);
// Size of a regular file (-1: missing or not a regular file).
qint64 fileSize(const QString &path);

} // namespace BoxFs
