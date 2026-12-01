#include "CodeIndex.h"
#include "BoxFs.h"
#include "Boxes.h"

#include "Agent.h"
#include "AgentUtil.h"
#include "AppController.h"
#include "CheapModel.h"
#include "TranscriptModel.h"
#include "Workspace.h"

#include <QCoreApplication>
#include "Hashing.h"
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------------------
// The structural snapshot of one work tree (built off the main thread, immutable once published)
// ---------------------------------------------------------------------------

static bool isTestPath(const QString &path);

namespace CodeIx {

struct File {
    QString path; // relative to the tree root
    qint64 size = 0;
    qint64 mtime = 0;
    QString hash;
    CodeParse::FileParse parse;
};
using FilePtr = std::shared_ptr<const File>;

struct Snapshot {
    QString root;
    QStringList repos; // a folder of repositories (not one itself): the repositories in it, relative to the root
    QVector<FilePtr> files;
    QHash<QString, int> fileIndex;
    struct Node {
        int file = -1;
        int sym = -1; // -1: the file itself
    };
    QVector<Node> nodes;
    QVector<int> fileNode, symBase;
    QVector<QVector<int>> adj;      // undirected walk graph: contains, references, imports
    QVector<QVector<int>> out, in;  // references and imports, directed
    QHash<QString, QVector<int>> defs;                // bare name → definition nodes
    QHash<QString, QVector<QPair<int, int>>> postings; // body term → (node, count)
    QHash<QString, QVector<int>> namePostings;        // name word → nodes
    QHash<QString, QVector<int>> pathPostings;        // path word → files
    QVector<int> docLen;
    double avgDocLen = 1;
    qint64 totalChars = 0;
    qint64 builtMs = 0;

    int node(int f, int sym) const { return sym < 0 ? fileNode.at(f) : symBase.at(f) + sym; }
    const File &fileOf(int n) const { return *files.at(nodes.at(n).file); }
    const CodeParse::Symbol *symbol(int n) const
    {
        const Node &x = nodes.at(n);
        return x.sym < 0 ? nullptr : &files.at(x.file)->parse.symbols.at(x.sym);
    }
};

static constexpr quint32 kCacheMagic = 0x4f434958; // "OCIX"
static constexpr qint32 kCacheVersion = 2;
static constexpr qint64 kMaxFileBytes = 768 * 1024;
static constexpr int kMaxFiles = 25000;

static bool skippedDir(const QString &path)
{
    // Build output and dependency folders that slipped past .gitignore (or a tree without git).
    static const QRegularExpression re(QStringLiteral(
        "(^|/)(node_modules|bower_components|vendor/bundle|\\.git|\\.hg|\\.svn|\\.cache|\\.venv|venv|__pycache__|\\.mypy_cache|"
        "\\.pytest_cache|\\.gradle|\\.idea|\\.next|\\.nuxt|\\.turbo|target|dist|out|build|build-[^/]*|cmake-build-[^/]*|"
        "Pods|DerivedData|\\.dart_tool|\\.expo|coverage)/"));
    return re.match(path).hasMatch();
}

static QStringList listFiles(const QString &root, int depth = 0, QStringList *repos = nullptr);

// A tree without git (BoxFs, also for the host's: regular files only, no symlink followed or listed), hidden entries and
// build folders skipped. A repository in it (a folder of repositories) is listed by its own git, so its .gitignore holds.
static void walkTree(const QString &root, const QString &rel, int level, int depth, QStringList &out, QStringList *repos)
{
    QList<BoxFs::Entry> entries = BoxFs::list(rel.isEmpty() ? root : root + QLatin1Char('/') + rel);
    std::sort(entries.begin(), entries.end(), [](const BoxFs::Entry &a, const BoxFs::Entry &b) { return a.name < b.name; });
    for (const BoxFs::Entry &e : std::as_const(entries)) {
        if (out.size() >= kMaxFiles * 2)
            return;
        if (e.name.startsWith(QLatin1Char('.')))
            continue;
        const QString path = rel.isEmpty() ? e.name : rel + QLatin1Char('/') + e.name;
        if (e.isFile) {
            out << path;
            continue;
        }
        if (!e.isDir || skippedDir(path + QLatin1Char('/')))
            continue;
        const QString sub = root + QLatin1Char('/') + path;
        if (depth < 4 && BoxFs::exists(sub + QStringLiteral("/.git"))) {
            for (const QString &f : listFiles(sub, depth + 1))
                out << path + QLatin1Char('/') + f;
            if (repos)
                *repos << path;
        } else if (level < 32) {
            walkTree(root, path, level + 1, depth, out, repos);
        }
    }
}

// Whether a folder outside any work tree has repositories in it: a folder of repositories, indexed as one tree (with
// those further down too).
static bool holdsRepos(const QString &dir)
{
    for (const BoxFs::Entry &e : BoxFs::list(dir))
        if (e.isDir && !e.name.startsWith(QLatin1Char('.')) && !skippedDir(e.name + QLatin1Char('/'))
            && BoxFs::exists(dir + QLatin1Char('/') + e.name + QStringLiteral("/.git")))
            return true;
    return false;
}

static QStringList listFiles(const QString &root, int depth, QStringList *repos)
{
    QStringList out;
    // In a basebox box's folder the box writes the repository, so git runs in the box (its config could make a host
    // git run anything), and what it lists is the box's word: only paths inside the tree count. A box folder no box
    // runs commands in (a box's home) gets no git at all: the walk below.
    const bool boxed = BoxFs::boxControlled(root);
    const QStringList args{QStringLiteral("ls-files"), QStringLiteral("-z"), QStringLiteral("-co"), QStringLiteral("--exclude-standard")};
    QProcess git;
    QString program;
    QStringList boxArgs;
    QProcessEnvironment env;
    if (Boxes::wrapGit(root, args, &program, &boxArgs, &env)) {
        git.setProcessEnvironment(env);
        git.setWorkingDirectory(QDir::homePath());
        git.setStandardInputFile(QProcess::nullDevice());
        git.start(program, boxArgs);
    } else if (!boxed) {
        git.setWorkingDirectory(root);
        git.start(QStringLiteral("git"), args);
    }
    if (git.state() != QProcess::NotRunning && git.waitForFinished(60000) && git.exitStatus() == QProcess::NormalExit && git.exitCode() == 0) {
        QSet<QString> seen;
        for (const QByteArray &p : git.readAllStandardOutput().split('\0'))
            if (!p.isEmpty()) {
                QString s = QString::fromUtf8(p);
                if (s.endsWith(QLatin1Char('/'))) // an untracked nested repository
                    s.chop(1);
                if (boxed) {
                    const QString inside = BoxFs::pathIn(root, s, root); // no `..` or absolute path out of the tree
                    if (inside.isEmpty() || inside == root)
                        continue;
                    s = inside.mid(root.size() + 1);
                }
                if (seen.contains(s))
                    continue;
                seen.insert(s);
                // A submodule (or nested repo) shows up as one entry for its directory: list what is inside it too.
                // (BoxFs: a symlink in a box leading to a repository elsewhere is no nested repository.)
                const QString sub = root + QLatin1Char('/') + s;
                if (depth < 4 && BoxFs::exists(sub + QStringLiteral("/.git")) && BoxFs::isDir(sub)) {
                    for (const QString &f : listFiles(sub, depth + 1))
                        out << s + QLatin1Char('/') + f;
                    continue;
                }
                out << s;
            }
        return out;
    }
    // Not git: walk it.
    walkTree(root, {}, 0, depth, out, repos);
    return out;
}

static QString dirOf(const QString &path)
{
    const qsizetype k = path.lastIndexOf(QLatin1Char('/'));
    return k < 0 ? QString() : path.left(k);
}

static QString joinPath(const QString &dir, const QString &rel)
{
    return QDir::cleanPath(dir.isEmpty() ? rel : dir + QLatin1Char('/') + rel);
}

static int resolveImport(const Snapshot &s, const QHash<QString, QVector<int>> &byName, int fromFile, const QString &imp)
{
    const File &f = *s.files.at(fromFile);
    const QString lang = f.parse.lang;
    const QString dir = dirOf(f.path);
    auto exists = [&s](const QString &p) { return s.fileIndex.value(p, -1); };
    if (lang == QLatin1String("c") || lang == QLatin1String("cpp") || lang == QLatin1String("objc")) {
        int k = exists(joinPath(dir, imp));
        if (k >= 0)
            return k;
        k = exists(imp);
        if (k >= 0)
            return k;
        const QString base = imp.section(QLatin1Char('/'), -1);
        int found = -1;
        for (int c : byName.value(base))
            if (s.files.at(c)->path.endsWith(QLatin1Char('/') + imp) || s.files.at(c)->path == imp) {
                if (found >= 0)
                    return found; // ambiguous: first wins
                found = c;
            }
        return found;
    }
    if (lang == QLatin1String("js") || lang == QLatin1String("ts")) {
        const QString target = joinPath(dir, imp);
        static const QStringList exts = {QString(), QStringLiteral(".ts"), QStringLiteral(".tsx"), QStringLiteral(".js"), QStringLiteral(".jsx"),
                                         QStringLiteral(".mjs"), QStringLiteral(".cjs"), QStringLiteral("/index.ts"), QStringLiteral("/index.tsx"),
                                         QStringLiteral("/index.js"), QStringLiteral("/index.jsx")};
        for (const QString &e : exts) {
            const int k = exists(target + e);
            if (k >= 0)
                return k;
        }
        // "./x.js" written for a "./x.ts" source
        QString noExt = target;
        noExt.remove(QRegularExpression(QStringLiteral("\\.(m|c)?js$")));
        for (const QString &e : {QStringLiteral(".ts"), QStringLiteral(".tsx")}) {
            const int k = exists(noExt + e);
            if (k >= 0)
                return k;
        }
        return -1;
    }
    if (lang == QLatin1String("python")) {
        QString mod = imp;
        QString base;
        if (mod.startsWith(QLatin1Char('.'))) {
            int dots = 0;
            while (dots < mod.size() && mod.at(dots) == QLatin1Char('.'))
                ++dots;
            base = dir;
            for (int i = 1; i < dots; ++i)
                base = dirOf(base);
            mod = mod.mid(dots);
        }
        const QString rel = mod.replace(QLatin1Char('.'), QLatin1Char('/'));
        const QString p = base.isEmpty() ? rel : (rel.isEmpty() ? base : base + QLatin1Char('/') + rel);
        for (const QString &cand : {p + QStringLiteral(".py"), p + QStringLiteral("/__init__.py")}) {
            const int k = exists(cand);
            if (k >= 0)
                return k;
        }
        const QString file = rel.section(QLatin1Char('/'), -1) + QStringLiteral(".py");
        for (int c : byName.value(file))
            if (s.files.at(c)->path.endsWith(rel + QStringLiteral(".py")))
                return c;
        return -1;
    }
    if (lang == QLatin1String("java") || lang == QLatin1String("kotlin") || lang == QLatin1String("scala")) {
        const QString rel = QString(imp).replace(QLatin1Char('.'), QLatin1Char('/'));
        const QString cls = imp.section(QLatin1Char('.'), -1);
        for (const QString &ext : {QStringLiteral(".java"), QStringLiteral(".kt"), QStringLiteral(".scala")})
            for (int c : byName.value(cls + ext))
                if (s.files.at(c)->path.endsWith(rel + ext))
                    return c;
        return -1;
    }
    if (lang == QLatin1String("rust") && imp.startsWith(QLatin1String("mod:"))) {
        const QString m = imp.mid(4);
        for (const QString &cand : {joinPath(dir, m + QStringLiteral(".rs")), joinPath(dir, m + QStringLiteral("/mod.rs"))}) {
            const int k = exists(cand);
            if (k >= 0)
                return k;
        }
    }
    return -1;
}

static void dedupe(QVector<int> &v)
{
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
}

// Read the disk cache: path → file entry.
static QHash<QString, FilePtr> readCache(const QString &cacheFile, const QString &root)
{
    QHash<QString, FilePtr> out;
    QFile f(cacheFile);
    if (cacheFile.isEmpty() || !f.open(QIODevice::ReadOnly))
        return out;
    QDataStream in(&f);
    in.setVersion(QDataStream::Qt_6_5);
    quint32 magic = 0;
    qint32 version = 0;
    QString cachedRoot;
    qint32 count = 0;
    in >> magic >> version >> cachedRoot >> count;
    if (magic != kCacheMagic || version != kCacheVersion || cachedRoot != root)
        return out;
    for (qint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
        auto file = std::make_shared<File>();
        in >> file->path >> file->size >> file->mtime >> file->hash;
        CodeParse::read(in, file->parse);
        if (in.status() == QDataStream::Ok)
            out.insert(file->path, file);
    }
    return out;
}

static void writeCache(const QString &cacheFile, const Snapshot &s)
{
    if (cacheFile.isEmpty())
        return;
    QDir().mkpath(QFileInfo(cacheFile).path());
    QSaveFile f(cacheFile);
    if (!f.open(QIODevice::WriteOnly))
        return;
    QDataStream out(&f);
    out.setVersion(QDataStream::Qt_6_5);
    out << kCacheMagic << kCacheVersion << s.root << qint32(s.files.size());
    for (const FilePtr &file : s.files) {
        out << file->path << file->size << file->mtime << file->hash;
        CodeParse::write(out, file->parse);
    }
    f.commit();
}

struct BuildResult {
    std::shared_ptr<const Snapshot> snap;
    QString error;
    bool changed = false;
};

// List, stat, re-parse what changed, rebuild the graph. Runs on a worker thread.
static BuildResult build(const QString &root, std::shared_ptr<const Snapshot> prev, const QString &loadCacheFrom, const QString &saveCacheTo,
                         BuildProgress *progressOut = nullptr)
{
    BuildProgress none;
    BuildProgress *progress = progressOut ? progressOut : &none;
    BuildResult r;
    QElapsedTimer t;
    t.start();
    if (!BoxFs::isDir(root)) {
        r.error = QStringLiteral("%1 doesn't exist").arg(root);
        return r;
    }
    progress->phase = 1;
    QHash<QString, FilePtr> known;
    if (prev)
        for (const FilePtr &f : prev->files)
            known.insert(f->path, f);
    else if (!loadCacheFrom.isEmpty())
        known = readCache(loadCacheFrom, root);

    QStringList repos;
    QStringList paths = listFiles(root, 0, &repos);
    std::sort(paths.begin(), paths.end());
    progress->total = int(paths.size());
    progress->phase = 2;
    auto snap = std::make_shared<Snapshot>();
    snap->root = root;
    snap->repos = repos;
    bool changed = !prev;
    int reused = 0;
    for (const QString &rel : std::as_const(paths)) {
        ++progress->done;
        if (snap->files.size() >= kMaxFiles)
            break;
        if (!CodeParse::indexable(rel) || skippedDir(rel))
            continue;
        const QString path = root + QLatin1Char('/') + rel;
        // A box's file is opened beneath its folder (BoxFs): a link out of it, a FIFO or a device is no file of the
        // tree. Its size and time are those of what was opened, and no more than the cap is read.
        const bool boxFile = BoxFs::boxControlled(path);
        QFile f;
        qint64 size = 0, mtime = 0;
        if (boxFile) {
            if (!BoxFs::openRead(path, &f))
                continue;
            size = f.size();
            mtime = f.fileTime(QFileDevice::FileModificationTime).toMSecsSinceEpoch();
        } else {
            const QFileInfo fi(path);
            if (!fi.isFile())
                continue;
            size = fi.size();
            mtime = fi.lastModified().toMSecsSinceEpoch();
        }
        if (size > kMaxFileBytes || size == 0)
            continue;
        const FilePtr old = known.value(rel);
        if (old && old->size == size && old->mtime == mtime) {
            snap->fileIndex.insert(rel, int(snap->files.size()));
            snap->files << old;
            ++reused;
            continue;
        }
        if (!boxFile) {
            f.setFileName(path);
            if (!f.open(QIODevice::ReadOnly))
                continue;
        }
        const QByteArray bytes = boxFile ? f.read(kMaxFileBytes) : f.readAll();
        if (bytes.left(8000).contains('\0'))
            continue; // binary
        const QString hash = QString::fromLatin1(hashing::sha1(bytes).toHex().left(16));
        auto file = std::make_shared<File>();
        file->path = rel;
        file->size = size;
        file->mtime = mtime;
        file->hash = hash;
        if (old && old->hash == hash)
            file->parse = old->parse; // touched, not changed
        else
            file->parse = CodeParse::parse(rel, QString::fromUtf8(bytes));
        changed = changed || !old || old->hash != hash;
        snap->fileIndex.insert(rel, int(snap->files.size()));
        snap->files << file;
    }
    if (prev && !changed && snap->files.size() == prev->files.size() && snap->repos == prev->repos) {
        r.snap = prev; // nothing moved
        return r;
    }
    r.changed = true;

    // ---- nodes ---------------------------------------------------------------------------------
    progress->phase = 3;
    const int nFiles = int(snap->files.size());
    snap->fileNode.resize(nFiles);
    snap->symBase.resize(nFiles);
    for (int f = 0; f < nFiles; ++f) {
        snap->fileNode[f] = int(snap->nodes.size());
        snap->nodes.append({f, -1});
        snap->totalChars += snap->files.at(f)->size;
    }
    for (int f = 0; f < nFiles; ++f) {
        snap->symBase[f] = int(snap->nodes.size());
        for (int si = 0; si < snap->files.at(f)->parse.symbols.size(); ++si)
            snap->nodes.append({f, si});
    }
    const int N = int(snap->nodes.size());
    snap->adj.resize(N);
    snap->out.resize(N);
    snap->in.resize(N);
    snap->docLen.resize(N);

    // ---- definitions, names, paths ---------------------------------------------------------------
    QHash<QString, QVector<int>> byFileName;
    for (int f = 0; f < nFiles; ++f) {
        const File &file = *snap->files.at(f);
        byFileName[file.path.section(QLatin1Char('/'), -1)] << f;
        QSet<QString> pw;
        for (const QString &w : CodeParse::words(file.path))
            pw.insert(w);
        for (const QString &w : pw)
            snap->pathPostings[w] << f;
        for (int si = 0; si < file.parse.symbols.size(); ++si) {
            const CodeParse::Symbol &sym = file.parse.symbols.at(si);
            const int n = snap->symBase.at(f) + si;
            // constructors and destructors share their class's name: uses of the type go to the class
            const bool ctor = sym.name.startsWith(QLatin1Char('~')) || sym.qualified.endsWith(sym.name + QStringLiteral("::") + sym.name)
                              || (sym.parent >= 0 && sym.name == file.parse.symbols.at(sym.parent).name);
            if (sym.kind != QLatin1String("heading") && !ctor)
                snap->defs[sym.name] << n;
            QSet<QString> nw;
            for (const QString &w : CodeParse::words(sym.name))
                nw.insert(w);
            for (const QString &w : nw)
                snap->namePostings[w] << n;
        }
    }

    // ---- edges -----------------------------------------------------------------------------------
    auto link = [&snap](int a, int b, bool directed) {
        if (a == b)
            return;
        snap->adj[a] << b;
        snap->adj[b] << a;
        if (directed) {
            snap->out[a] << b;
            snap->in[b] << a;
        }
    };
    // Short lower-case names used all over ("path", "size", "name") are mostly local variables, not uses
    // of the one definition that happens to share the name.
    QHash<QString, int> refCount;
    for (const FilePtr &file : std::as_const(snap->files)) {
        for (const QString &r : file->parse.fileRefs)
            ++refCount[r];
        for (const CodeParse::Symbol &sym : file->parse.symbols)
            for (const QString &r : sym.refs)
                ++refCount[r];
    }
    auto looksLikeVariable = [&refCount](const QString &name) {
        if (name.size() > 6 || refCount.value(name) <= 30)
            return false;
        for (const QChar c : name)
            if (!c.isLower())
                return false;
        return true;
    };
    // Languages that can use each other's definitions by bare name.
    auto family = [](const QString &lang) {
        if (lang == QLatin1String("c") || lang == QLatin1String("cpp") || lang == QLatin1String("objc"))
            return QStringLiteral("c");
        if (lang == QLatin1String("js") || lang == QLatin1String("ts") || lang == QLatin1String("qml"))
            return QStringLiteral("js");
        return lang;
    };
    // Languages whose calls need no parentheses: any use of a function's name counts there.
    static const QSet<QString> bareCalls = {QStringLiteral("ruby"), QStringLiteral("shell"), QStringLiteral("perl"), QStringLiteral("elixir"),
                                            QStringLiteral("scala"), QStringLiteral("crystal")};
    QVector<bool> testFile(nFiles);
    for (int f = 0; f < nFiles; ++f)
        testFile[f] = ::isTestPath(snap->files.at(f)->path);
    auto resolveRefs = [&](int fromNode, int fromFile, const QStringList &refs, const QStringList &calls) {
        const QString fromFamily = family(snap->files.at(fromFile)->parse.lang);
        const bool needCall = !bareCalls.contains(snap->files.at(fromFile)->parse.lang);
        for (const QString &r : refs) {
            const auto it = snap->defs.constFind(r);
            if (it == snap->defs.cend() || looksLikeVariable(r))
                continue;
            // a function is used by calling it: "projectRoot" the parameter is not a use of projectRoot()
            const bool called = !needCall || std::binary_search(calls.cbegin(), calls.cend(), r);
            const QVector<int> &targets = it.value();
            QVector<int> same;
            for (int t : targets)
                if (snap->nodes.at(t).file == fromFile)
                    same << t;
            QVector<int> near;
            if (same.isEmpty() && targets.size() > 1 && targets.size() <= 6) {
                // several definitions: the ones closest in the directory tree (a mobile app's Theme, not the desktop's)
                const QStringList from = snap->files.at(fromFile)->path.split(QLatin1Char('/'));
                int best = -1;
                for (int t : targets) {
                    const QStringList to = snap->files.at(snap->nodes.at(t).file)->path.split(QLatin1Char('/'));
                    int common = 0;
                    while (common < from.size() - 1 && common < to.size() - 1 && from.at(common) == to.at(common))
                        ++common;
                    if (common > best) {
                        best = common;
                        near.clear();
                    }
                    if (common == best)
                        near << t;
                }
            }
            const QVector<int> &use = !same.isEmpty() ? same : !near.isEmpty() ? near : targets;
            if (use.size() > 6)
                continue; // a name defined all over the place says little
            for (int t : use) {
                // "color: …" in one QML file isn't a use of every component's color property
                const QString &kind = snap->symbol(t)->kind;
                if (!called && (kind == QLatin1String("function") || kind == QLatin1String("method")
                                || (kind == QLatin1String("decl") && snap->symbol(t)->signature.contains(QLatin1Char('(')))))
                    continue;
                // code doesn't use its tests' helpers, and C++ doesn't call QML / JS functions by name
                const int toFile = snap->nodes.at(t).file;
                const QString toFamily = family(snap->files.at(toFile)->parse.lang);
                if ((testFile.at(toFile) && !testFile.at(fromFile)) || (fromFamily == QLatin1String("c") && toFamily == QLatin1String("js")))
                    continue;
                if (use.size() > 1 && (kind == QLatin1String("property") || kind == QLatin1String("signal") || kind == QLatin1String("object")))
                    continue;
                // Across languages only calls and properties (QML using a C++ invokable or Q_PROPERTY), and only
                // unambiguous ones: QML's "Layout" is not a C++ struct Layout.
                if (toFamily != fromFamily
                    && (use.size() > 1 || !(kind == QLatin1String("function") || kind == QLatin1String("method") || kind == QLatin1String("decl")
                                            || kind == QLatin1String("property") || kind == QLatin1String("signal"))))
                    continue;
                link(fromNode, t, true);
            }
        }
    };
    for (int f = 0; f < nFiles; ++f) {
        const File &file = *snap->files.at(f);
        const int fn = snap->fileNode.at(f);
        for (int si = 0; si < file.parse.symbols.size(); ++si) {
            const CodeParse::Symbol &sym = file.parse.symbols.at(si);
            const int n = snap->symBase.at(f) + si;
            link(sym.parent >= 0 ? snap->symBase.at(f) + sym.parent : fn, n, false);
            resolveRefs(n, f, sym.refs, sym.calls);
        }
        resolveRefs(fn, f, file.parse.fileRefs, file.parse.fileCalls);
        for (const QString &imp : file.parse.imports) {
            const int t = resolveImport(*snap, byFileName, f, imp);
            if (t >= 0 && t != f)
                link(fn, snap->fileNode.at(t), true);
        }
    }
    // C++: a declaration in a header and its definition elsewhere are one thing.
    for (auto it = snap->defs.cbegin(); it != snap->defs.cend(); ++it) {
        const QVector<int> &ns = it.value();
        if (ns.size() < 2 || ns.size() > 12)
            continue;
        for (int a : ns) {
            const CodeParse::Symbol *sa = snap->symbol(a);
            if (sa->kind != QLatin1String("decl") && sa->kind != QLatin1String("signal"))
                continue;
            for (int b : ns)
                if (b != a && snap->symbol(b)->qualified == sa->qualified && snap->symbol(b)->kind != sa->kind)
                    link(a, b, false);
        }
    }
    for (int n = 0; n < N; ++n) {
        dedupe(snap->adj[n]);
        dedupe(snap->out[n]);
        dedupe(snap->in[n]);
    }

    // ---- body postings -------------------------------------------------------------------------
    progress->phase = 4;
    qint64 lenSum = 0;
    for (int f = 0; f < nFiles; ++f) {
        const File &file = *snap->files.at(f);
        auto addTerms = [&](int n, const QHash<QString, int> &terms) {
            int len = 0;
            for (auto it = terms.cbegin(); it != terms.cend(); ++it) {
                snap->postings[it.key()].append({n, it.value()});
                len += it.value();
            }
            snap->docLen[n] = len;
            lenSum += len;
        };
        addTerms(snap->fileNode.at(f), file.parse.fileTerms);
        for (int si = 0; si < file.parse.symbols.size(); ++si)
            addTerms(snap->symBase.at(f) + si, file.parse.symbols.at(si).terms);
    }
    snap->avgDocLen = N > 0 ? std::max(1.0, double(lenSum) / N) : 1.0;
    snap->builtMs = t.elapsed();
    writeCache(saveCacheTo, *snap);
    Q_UNUSED(reused);
    r.snap = snap;
    return r;
}

// Personalised PageRank (random walk with restart) over the undirected graph, seeded by lexical scores.
// Normalised so the top node is 1.
static QVector<double> pageRank(const Snapshot &s, const QVector<QPair<int, double>> &seeds, double alpha = 0.25, int iters = 25)
{
    const int N = int(s.nodes.size());
    QVector<double> restart(N, 0.0), rank(N, 0.0), next(N, 0.0);
    double total = 0;
    for (const auto &sd : seeds)
        total += sd.second;
    if (total <= 0)
        return {};
    for (const auto &sd : seeds) {
        restart[sd.first] += sd.second / total;
        rank[sd.first] = restart[sd.first];
    }
    for (int it = 0; it < iters; ++it) {
        std::fill(next.begin(), next.end(), 0.0);
        double dangling = 0;
        for (int n = 0; n < N; ++n) {
            const double mass = rank.at(n);
            if (mass == 0)
                continue;
            const QVector<int> &nb = s.adj.at(n);
            if (nb.isEmpty()) {
                dangling += mass;
                continue;
            }
            const double share = (1 - alpha) * mass / nb.size();
            for (int m : nb)
                next[m] += share;
        }
        for (const auto &sd : seeds)
            next[sd.first] += (alpha + (1 - alpha) * dangling) * restart.at(sd.first);
        std::swap(rank, next);
    }
    double mx = 0;
    for (double v : rank)
        mx = std::max(mx, v);
    if (mx > 0)
        for (double &v : rank)
            v /= mx;
    return rank;
}

} // namespace CodeIx

using CodeIx::Snapshot;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static QString fmtInt(qint64 n)
{
    return QLocale(QLocale::English).toString(n);
}

static QString spanText(const CodeParse::Symbol &s)
{
    return s.endLine > s.line ? QStringLiteral("L%1-%2").arg(s.line).arg(s.endLine) : QStringLiteral("L%1").arg(s.line);
}

static QString firstSentence(const QString &text, int max = 160)
{
    QString t = text.simplified();
    static const QRegularExpression end(QStringLiteral("[.!?](\\s|$)"));
    const QRegularExpressionMatch m = end.match(t);
    if (m.hasMatch() && m.capturedStart() > 20)
        t = t.left(m.capturedStart() + 1);
    return AgentUtil::truncate(t, max);
}

static bool isTestPath(const QString &path)
{
    static const QRegularExpression re(QStringLiteral("(^|/)(tests?|__tests__|spec|specs)/|(^|/)(test_|tst_)|_test\\.|\\.test\\.|\\.spec\\.|Tests?\\.\\w+$"));
    return re.match(path).hasMatch();
}

static QString langTag(const QString &lang)
{
    if (lang == QLatin1String("cpp") || lang == QLatin1String("c") || lang == QLatin1String("objc"))
        return QStringLiteral("cpp");
    if (lang == QLatin1String("shell"))
        return QStringLiteral("sh");
    return lang;
}

static QStringList readLines(const QString &path)
{
    // BoxFs: a box's file beneath its folder only (no link out of it, no FIFO to hang on), no larger than the index takes.
    bool ok = false;
    const QByteArray data = BoxFs::readAll(path, BoxFs::boxControlled(path) ? CodeIx::kMaxFileBytes : -1, &ok);
    if (!ok)
        return {};
    QString text = QString::fromUtf8(data);
    text.remove(QLatin1Char('\r'));
    return text.split(QLatin1Char('\n'));
}

static QString slugFor(const QString &root)
{
    QString base = QFileInfo(root).fileName();
    base.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]")), QStringLiteral("_"));
    return base + QLatin1Char('-') + QString::fromLatin1(hashing::sha1(root.toUtf8()).toHex().left(10));
}

static QString b64Lines(const QVector<quint32> &v)
{
    QByteArray b;
    QDataStream ds(&b, QIODevice::WriteOnly);
    ds << v;
    return QString::fromLatin1(b.toBase64());
}

static QVector<quint32> linesFromB64(const QString &s)
{
    QVector<quint32> v;
    QByteArray b = QByteArray::fromBase64(s.toLatin1());
    QDataStream ds(&b, QIODevice::ReadOnly);
    ds >> v;
    return v;
}

// Files the agent has whole in its context: read without offset/limit (or written) since its last compaction,
// with the time it did (by host path: a boxed agent's are as its box sees them).
static QHash<QString, QDateTime> loadedFiles(const Agent *a, const Boxes *boxes)
{
    QHash<QString, QDateTime> out;
    const auto &items = a->transcript()->items();
    for (auto it = items.crbegin(); it != items.crend(); ++it) {
        if (it->kind == QLatin1String("system") && it->text.startsWith(QLatin1String("Context compacted")))
            break;
        if (it->kind != QLatin1String("tool") || it->toolStatus != QLatin1String("done"))
            continue;
        if (it->toolKind != QLatin1String("read") && it->toolKind != QLatin1String("write"))
            continue;
        if (it->toolKind == QLatin1String("read") && (it->toolDetail.contains(QStringLiteral("offset")) || it->toolDetail.contains(QStringLiteral("limit"))))
            continue;
        QString p;
        for (const char *k : {"file_path", "path", "filePath", "notebook_path"}) {
            p = it->toolDetail.value(QLatin1String(k)).toString();
            if (!p.isEmpty())
                break;
        }
        if (p.isEmpty())
            continue;
        if (QFileInfo(p).isRelative())
            p = a->cwd() + QLatin1Char('/') + p;
        else if (!a->box().isEmpty())
            p = boxes->hostPath(a->box(), p);
        p = QDir::cleanPath(p);
        if (!p.isEmpty() && !out.contains(p))
            out.insert(p, it->timestamp);
    }
    return out;
}

// "a, b, c, … 12 more": a folder of repositories' repositories, for answers and the project map.
static QString repoList(const Snapshot &s, int max = 60)
{
    QString text = s.repos.mid(0, max).join(QStringLiteral(", "));
    if (s.repos.size() > max)
        text += QStringLiteral(", … %1 more").arg(s.repos.size() - max);
    return text;
}

// One of a folder of repositories' repositories by its path or, when that is unique, its folder's name ("" = none).
static QString findRepo(const Snapshot &s, const QString &nameIn)
{
    QString name = nameIn.trimmed();
    if (name.startsWith(s.root + QLatin1Char('/')))
        name = name.mid(s.root.size() + 1);
    while (name.endsWith(QLatin1Char('/')))
        name.chop(1);
    if (s.repos.contains(name))
        return name;
    QString found;
    for (const QString &r : s.repos)
        if (r.compare(name, Qt::CaseInsensitive) == 0 || r.section(QLatin1Char('/'), -1).compare(name, Qt::CaseInsensitive) == 0) {
            if (!found.isEmpty())
                return {};
            found = r;
        }
    return found;
}

// A tool call's scope: `path` (a directory relative to the root) and, in a folder of repositories, `repos` (their names;
// with a path, that directory inside each). Empty = the whole tree. False, with *error, for a repository that isn't there.
static bool scopeOf(const Snapshot &s, const QString &pathIn, const QJsonValue &reposIn, QStringList *scope, QString *error)
{
    QString path = pathIn.trimmed();
    if (path.startsWith(s.root + QLatin1Char('/')))
        path = path.mid(s.root.size() + 1);
    else if (path == s.root || path == QLatin1String(".") || path == QLatin1String("/"))
        path.clear();
    while (path.startsWith(QLatin1String("./")))
        path = path.mid(2);
    while (path.endsWith(QLatin1Char('/')))
        path.chop(1);
    QStringList names;
    if (reposIn.isArray()) {
        for (const QJsonValue &v : reposIn.toArray())
            if (!v.toString().trimmed().isEmpty())
                names << v.toString().trimmed();
    } else if (reposIn.isString()) { // "a, b" for ["a", "b"]
        for (const QString &n : reposIn.toString().split(QLatin1Char(',')))
            if (!n.trimmed().isEmpty())
                names << n.trimmed();
    }
    scope->clear();
    if (names.isEmpty()) {
        if (!path.isEmpty())
            *scope << path;
        return true;
    }
    for (const QString &name : std::as_const(names)) {
        const QString repo = findRepo(s, name);
        if (repo.isEmpty()) {
            *error = s.repos.isEmpty() ? QStringLiteral("%1 is one repository, not a folder of them: give path to look in one directory of it.").arg(s.root)
                                       : QStringLiteral("No repository \"%1\" in %2. Its repositories: %3").arg(name, s.root, repoList(s));
            return false;
        }
        const QString dir = path.isEmpty() ? repo : (path == repo || path.startsWith(repo + QLatin1Char('/'))) ? path : repo + QLatin1Char('/') + path;
        if (!scope->contains(dir))
            *scope << dir;
    }
    return true;
}

// Whether a file is in a scope (scopeOf: directories, or a file; empty = everywhere).
static bool inScope(const QString &path, const QStringList &scope)
{
    if (scope.isEmpty())
        return true;
    for (const QString &d : scope)
        if (path.startsWith(d) && (path.size() == d.size() || path.at(d.size()) == QLatin1Char('/')))
            return true;
    return false;
}

// ---------------------------------------------------------------------------
// CodeIndex
// ---------------------------------------------------------------------------

CodeIndex::CodeIndex(AppController *app)
    : QObject(app)
    , m_app(app)
{
    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(1500);
    connect(m_saveTimer, &QTimer::timeout, this, [this] {
        const QSet<QString> dirty = std::exchange(m_dirtyProjects, {});
        for (const QString &k : dirty)
            if (m_projects.contains(k))
                saveProject(m_projects[k]);
    });
    m_notifyTimer = new QTimer(this);
    m_notifyTimer->setSingleShot(true);
    m_notifyTimer->setInterval(250);
    connect(m_notifyTimer, &QTimer::timeout, this, [this] {
        emit projectsChanged();
        emit savingsChanged();
    });
    auto *evictTimer = new QTimer(this);
    evictTimer->setInterval(2 * 60 * 1000);
    connect(evictTimer, &QTimer::timeout, this, &CodeIndex::evictIdleTrees);
    evictTimer->start();
    // Summaries a previous run (or the instance this one took over from) left queued carry on.
    QTimer::singleShot(8000, this, [this] {
        if (!m_app->persists())
            return;
        QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (base.isEmpty())
            base = QDir::homePath() + QStringLiteral("/.local/share/Orchestrator");
        for (const QFileInfo &fi : QDir(base + QStringLiteral("/code-index")).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            QFile f(fi.filePath() + QStringLiteral("/state.json"));
            if (!f.open(QIODevice::ReadOnly))
                continue;
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            if (o.value(QStringLiteral("auto")).toBool() && !o.value(QStringLiteral("paused")).toBool()
                && !o.value(QStringLiteral("queue")).toArray().isEmpty() && QFileInfo(o.value(QStringLiteral("root")).toString()).isDir())
                project(o.value(QStringLiteral("root")).toString()); // loading it schedules the queue
        }
    });
}

CodeIndex::~CodeIndex()
{
    // Cheap-model calls still running: end them first, without their callbacks (which use the members below).
    for (QProcess *proc : findChildren<QProcess *>(Qt::FindDirectChildrenOnly)) {
        proc->disconnect();
        proc->kill();
        proc->waitForFinished(1000);
        delete proc;
    }
    for (Project &p : m_projects)
        for (const QString &path : std::as_const(p.inFlight))
            if (!p.queued.contains(path))
                m_dirtyProjects.insert(p.root); // saved with the queue, so the next instance carries on
    for (const QString &k : std::as_const(m_dirtyProjects))
        if (m_projects.contains(k))
            saveProject(m_projects[k]);
}

bool CodeIndex::enabled() const
{
    return m_app->setting(QStringLiteral("codeIndex/enabled"), true).toBool();
}

QString CodeIndex::engine() const
{
    const QString e = m_app->setting(QStringLiteral("codeIndex/engine")).toString();
    if (CheapModel::supported(e))
        return e;
    if (m_app->claudeAvailable())
        return QStringLiteral("claude");
    return m_app->cmdAvailable() ? QStringLiteral("cmd") : QStringLiteral("claude");
}

QString CodeIndex::model() const
{
    const QString m = m_app->setting(QStringLiteral("codeIndex/model")).toString().trimmed();
    return m.isEmpty() ? CheapModel::defaultModel(engine()) : m;
}

int CodeIndex::bigChangePercent() const
{
    return qBound(10, m_app->setting(QStringLiteral("codeIndex/bigChangePercent"), 50).toInt(), 100);
}

QString CodeIndex::treeRootFor(const QString &dirIn) const
{
    if (dirIn.isEmpty())
        return {};
    const QString dir = QDir::cleanPath(dirIn);
    const auto cached = m_rootCache.constFind(dir);
    if (cached != m_rootCache.cend())
        return cached.value();
    QString root;
    // In a box's folder the tree stays inside it (BoxFs: a .git the box links elsewhere is none, and a repository of
    // the host's around the folder is no tree of the box's, whose agents would read the host's files through it).
    const QString boxDir = BoxFs::rootFor(dir);
    for (QDir d(dir);;) {
        if (BoxFs::exists(d.filePath(QStringLiteral(".git")))) {
            root = d.absolutePath();
            break;
        }
        if (!d.cdUp() || (!boxDir.isEmpty() && BoxFs::rootFor(d.absolutePath()) != boxDir))
            break;
    }
    // Outside any work tree, a folder of repositories is a tree of its own: all of them, each listed by its git.
    if (root.isEmpty() && dir != QDir::homePath() && dir != QStringLiteral("/") && CodeIx::holdsRepos(dir))
        root = QDir(dir).absolutePath();
    if (root == QDir::homePath() || root == QStringLiteral("/"))
        root.clear();
    m_rootCache.insert(dir, root);
    return root;
}

bool CodeIndex::enabledFor(const Agent *agent) const
{
    if (!agent || !enabled() || agent->role() == QLatin1String("helper"))
        return false;
    return !treeRootFor(agent->cwd()).isEmpty();
}

const QStringList &CodeIndex::toolNames()
{
    static const QStringList names = {QStringLiteral("code_search"), QStringLiteral("file_outline"), QStringLiteral("find_references"),
                                      QStringLiteral("code_map"), QStringLiteral("ask_files")};
    return names;
}

bool CodeIndex::isTool(const QString &name)
{
    return toolNames().contains(name.startsWith(QLatin1String("mcp__orchestrator__")) ? name.mid(19) : name);
}

QString CodeIndex::projectKey(const QString &dir) const
{
    const QString p = m_app->workspace()->projectFor(dir);
    return p.isEmpty() ? dir : p;
}

QString CodeIndex::dataDirFor(const QString &root) const
{
    // next to the app's other data (Workspace::dataDir): <data>/code-index/<name>-<hash>/
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/.local/share/Orchestrator");
    return base + QStringLiteral("/code-index/") + slugFor(root);
}

CodeIndex::Tree &CodeIndex::tree(const QString &root)
{
    auto it = m_trees.find(root);
    if (it == m_trees.end()) {
        Tree t;
        t.root = root;
        t.project = projectKey(root);
        it = m_trees.insert(root, t);
        project(t.project); // load its state
    }
    it->usedMs = QDateTime::currentMSecsSinceEpoch();
    return it.value();
}

void CodeIndex::evictIdleTrees()
{
    // A snapshot is a tree's whole parsed structure, often hundreds of MB in memory. Agents' worktrees come and go, and
    // keeping every snapshot ever loaded grew the server to 10 GB (mostly swapped out). A tree nobody asked for in a
    // while is dropped; its next use loads it back from the disk cache off the main thread (only changed files are
    // parsed again), as after a restart. The workspace's projects stay: Settings and the Code map show them.
    constexpr qint64 kIdleMs = 10 * 60 * 1000;
    if (!m_app->persists())
        return; // no disk cache to come back from
    QSet<QString> keep;
    for (const QVariant &v : m_app->workspace()->projects())
        if (const QString root = treeRootFor(v.toMap().value(QStringLiteral("path")).toString()); !root.isEmpty())
            keep.insert(root);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    int dropped = 0;
    for (auto it = m_trees.begin(); it != m_trees.end(); ++it) {
        Tree &t = it.value();
        if (!t.snap || t.running || !t.waiters.isEmpty() || keep.contains(t.root) || now - t.usedMs < kIdleMs)
            continue;
        if (!QFileInfo::exists(dataDirFor(t.root) + QStringLiteral("/structure.cache")))
            continue;
        t.snap.reset();
        t.cacheLoaded = false; // the next build starts from the disk cache
        t.checkedMs = 0;
        ++dropped;
    }
    // A Code map layout holds its snapshot too; one that isn't its tree's current snapshot is never used again.
    for (auto it = m_layouts.begin(); it != m_layouts.end();) {
        const auto tit = m_trees.constFind(treeRootFor(it.key()));
        if (tit == m_trees.cend() || tit->snap != it->snap)
            it = m_layouts.erase(it);
        else
            ++it;
    }
    if (dropped > 0) {
        qInfo("code index: dropped %d idle tree(s) from memory", dropped);
        notifyProjects();
    }
}

CodeIndex::Project &CodeIndex::project(const QString &root)
{
    auto it = m_projects.find(root);
    if (it == m_projects.end()) {
        Project p;
        p.root = root;
        it = m_projects.insert(root, p);
    }
    if (!it->loaded) {
        it->loaded = true;
        loadProject(it.value());
    }
    return it.value();
}

// ---------------------------------------------------------------------------
// Refreshing
// ---------------------------------------------------------------------------

void CodeIndex::withFresh(const QString &treeRoot, std::function<void(SnapPtr)> fn, bool force)
{
    Tree &t = tree(treeRoot);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!force && t.snap && !t.running && now - t.checkedMs < 2000) {
        fn(t.snap);
        return;
    }
    t.waiters << [this, treeRoot, fn] {
        const auto it = m_trees.constFind(treeRoot);
        fn(it == m_trees.cend() ? SnapPtr() : it->snap);
    };
    if (force)
        t.force = true;
    startRefresh(treeRoot);
}

void CodeIndex::startRefresh(const QString &treeRoot)
{
    Tree &t = tree(treeRoot);
    if (t.running) {
        t.again = true;
        return;
    }
    t.running = true;
    t.force = false;
    const SnapPtr prev = t.snap;
    t.started = QDateTime::currentDateTime();
    t.progress = std::make_shared<CodeIx::BuildProgress>();
    const auto progress = t.progress;
    const QString cache = m_app->persists() ? dataDirFor(treeRoot) + QStringLiteral("/structure.cache") : QString();
    const QString loadFrom = t.cacheLoaded ? QString() : cache;
    t.cacheLoaded = true;
    notifyProjects();
    const int gen = t.gen;
    auto *watcher = new QFutureWatcher<CodeIx::BuildResult>(this);
    // the progress is read from the worker thread: tell the UI now and then while it runs
    auto *ticker = new QTimer(watcher);
    ticker->setInterval(500);
    connect(ticker, &QTimer::timeout, this, &CodeIndex::notifyProjects);
    ticker->start();
    connect(watcher, &QFutureWatcher<CodeIx::BuildResult>::finished, this, [this, watcher, treeRoot, gen] {
        const CodeIx::BuildResult r = watcher->result();
        watcher->deleteLater();
        Tree &t = tree(treeRoot);
        if (t.gen != gen)
            return; // abandoned by restartIndexing(): a newer build owns the tree now
        t.running = false;
        t.progress.reset();
        t.checkedMs = QDateTime::currentMSecsSinceEpoch();
        t.error = r.error;
        if (r.snap)
            t.snap = r.snap;
        else if (!r.error.isEmpty())
            qWarning("code index: %s: %s", qPrintable(treeRoot), qPrintable(r.error));
        const auto waiters = std::exchange(t.waiters, {});
        const bool again = std::exchange(t.again, false);
        if (r.changed) {
            notifyProjects();
            emit graphChanged(t.project);
        }
        for (const auto &w : waiters)
            w();
        if (again)
            startRefresh(treeRoot);
        else
            notifyProjects();
    });
    watcher->setFuture(QtConcurrent::run([treeRoot, prev, loadFrom, cache, progress] { return CodeIx::build(treeRoot, prev, loadFrom, cache, progress.get()); }));
}

void CodeIndex::indexProject(const QString &path)
{
    const QString root = treeRootFor(path);
    if (root.isEmpty())
        return;
    withFresh(root, [](SnapPtr) {});
}

void CodeIndex::rebuild(const QString &projectRoot)
{
    for (auto it = m_trees.begin(); it != m_trees.end(); ++it) {
        if (it->project != projectRoot)
            continue;
        QFile::remove(dataDirFor(it->root) + QStringLiteral("/structure.cache"));
        if (!it->running)
            it->snap.reset();
        it->cacheLoaded = true;
        withFresh(it->root, [](SnapPtr) {}, true);
    }
    if (!m_trees.contains(projectRoot) && !treeRootFor(projectRoot).isEmpty())
        withFresh(treeRootFor(projectRoot), [](SnapPtr) {}, true);
}

void CodeIndex::restartIndexing(const QString &projectRoot)
{
    // the structure builds of the project's trees
    for (auto it = m_trees.begin(); it != m_trees.end(); ++it) {
        if (it->project != projectRoot && it->root != projectRoot)
            continue;
        ++it->gen;
        it->running = false;
        it->again = false;
        it->progress.reset();
        it->error.clear();
        it->checkedMs = 0;
        withFresh(it->root, [](SnapPtr) {}, true);
    }
    const QString root = treeRootFor(projectRoot);
    if (!root.isEmpty() && !m_trees.contains(root))
        withFresh(root, [](SnapPtr) {}, true);
    // the map's layout
    m_layoutRunning.remove(projectRoot);
    m_layouts.remove(projectRoot);
    // summaries: calls in flight are abandoned (the callback ignores a call it no longer knows) and their files queued again
    Project &p = project(projectRoot);
    const auto abandoned = std::exchange(p.batches, {});
    p.inFlight.clear();
    p.running = 0;
    for (const Batch &b : abandoned)
        for (const QString &f : b.files)
            for (const auto &tr : std::as_const(m_trees))
                if (tr.project == projectRoot && BoxFs::exists(tr.root + QLatin1Char('/') + f)) {
                    enqueue(p, tr.root, f, true);
                    break;
                }
    p.paused = false;
    p.retryAt = {};
    p.retryScheduled = false;
    p.consecutiveFailures = 0;
    p.error.clear();
    scheduleSave(projectRoot);
    notifyProjects();
    emit graphChanged(projectRoot);
    pump(projectRoot);
}

bool CodeIndex::busy() const
{
    for (const Tree &t : m_trees)
        if (t.running)
            return true;
    for (const Project &p : m_projects)
        if (p.running > 0 || (!p.queue.isEmpty() && !p.paused))
            return true;
    return false;
}

// ---------------------------------------------------------------------------
// Persistence (per project: summaries, queue, savings)
// ---------------------------------------------------------------------------

static QJsonObject tallyJson(qint64 tokens, double usd, int calls)
{
    return {{QStringLiteral("tokens"), double(tokens)}, {QStringLiteral("usd"), usd}, {QStringLiteral("calls"), calls}};
}

void CodeIndex::loadProject(Project &p)
{
    if (!m_app->persists())
        return;
    QFile f(dataDirFor(p.root) + QStringLiteral("/state.json"));
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    p.autoOn = o.value(QStringLiteral("auto")).toBool();
    p.paused = o.value(QStringLiteral("paused")).toBool();
    p.error = o.value(QStringLiteral("error")).toString();
    auto tally = [](const QJsonObject &t) {
        Tally x;
        x.tokens = qint64(t.value(QStringLiteral("tokens")).toDouble());
        x.usd = t.value(QStringLiteral("usd")).toDouble();
        x.calls = t.value(QStringLiteral("calls")).toInt();
        return x;
    };
    p.saved = tally(o.value(QStringLiteral("saved")).toObject());
    p.summarySpend = tally(o.value(QStringLiteral("summarySpend")).toObject());
    p.askSpend = tally(o.value(QStringLiteral("askSpend")).toObject());
    const QJsonObject byAgent = o.value(QStringLiteral("savedByAgent")).toObject();
    for (auto it = byAgent.begin(); it != byAgent.end(); ++it)
        p.savedByAgent.insert(it.key(), tally(it.value().toObject()));
    const QJsonObject askByAgent = o.value(QStringLiteral("askSpendByAgent")).toObject();
    for (auto it = askByAgent.begin(); it != askByAgent.end(); ++it)
        p.askSpendByAgent.insert(it.key(), tally(it.value().toObject()));
    const QJsonObject calls = o.value(QStringLiteral("toolCalls")).toObject();
    for (auto it = calls.begin(); it != calls.end(); ++it)
        p.toolCalls.insert(it.key(), it.value().toInt());
    const QJsonObject sums = o.value(QStringLiteral("summaries")).toObject();
    for (auto it = sums.begin(); it != sums.end(); ++it) {
        const QJsonObject s = it.value().toObject();
        Summary sum;
        sum.hash = s.value(QStringLiteral("hash")).toString();
        sum.lines = linesFromB64(s.value(QStringLiteral("lines")).toString());
        sum.text = s.value(QStringLiteral("summary")).toString();
        sum.model = s.value(QStringLiteral("model")).toString();
        sum.at = QDateTime::fromString(s.value(QStringLiteral("at")).toString(), Qt::ISODate);
        const QJsonObject syms = s.value(QStringLiteral("symbols")).toObject();
        for (auto si = syms.begin(); si != syms.end(); ++si) {
            const QJsonObject n = si.value().toObject();
            sum.symbols.insert(si.key(), {n.value(QStringLiteral("about")).toString(), n.value(QStringLiteral("crux")).toString()});
        }
        p.summaries.insert(it.key(), sum);
    }
    const QJsonObject failed = o.value(QStringLiteral("failed")).toObject();
    for (auto it = failed.begin(); it != failed.end(); ++it)
        p.failed.insert(it.key(), it.value().toString());
    for (const QJsonValue &v : o.value(QStringLiteral("queue")).toArray()) {
        const QJsonObject j = v.toObject();
        const QString path = j.value(QStringLiteral("path")).toString();
        if (!path.isEmpty() && !p.queued.contains(path)) {
            p.queue.append({j.value(QStringLiteral("tree")).toString(p.root), path, 0});
            p.queued.insert(path);
        }
    }
    if (!p.queue.isEmpty() && p.autoOn && !p.paused) {
        const QString key = p.root;
        QTimer::singleShot(3000, this, [this, key] { pump(key); }); // carry on with what a previous run left
    }
}

void CodeIndex::saveProject(const Project &p)
{
    if (!m_app->persists())
        return;
    QJsonObject sums;
    for (auto it = p.summaries.cbegin(); it != p.summaries.cend(); ++it) {
        const Summary &s = it.value();
        QJsonObject syms;
        for (auto si = s.symbols.cbegin(); si != s.symbols.cend(); ++si) {
            QJsonObject n{{QStringLiteral("about"), si->about}};
            if (!si->crux.isEmpty())
                n.insert(QStringLiteral("crux"), si->crux);
            syms.insert(si.key(), n);
        }
        sums.insert(it.key(), QJsonObject{{QStringLiteral("hash"), s.hash},
                                          {QStringLiteral("lines"), b64Lines(s.lines)},
                                          {QStringLiteral("summary"), s.text},
                                          {QStringLiteral("model"), s.model},
                                          {QStringLiteral("at"), s.at.toString(Qt::ISODate)},
                                          {QStringLiteral("symbols"), syms}});
    }
    QJsonArray queue;
    QSet<QString> listed;
    for (const QString &path : p.inFlight) {
        queue.append(QJsonObject{{QStringLiteral("tree"), p.root}, {QStringLiteral("path"), path}});
        listed.insert(path);
    }
    for (const Job &j : p.queue)
        if (!listed.contains(j.path))
            queue.append(QJsonObject{{QStringLiteral("tree"), j.tree}, {QStringLiteral("path"), j.path}});
    QJsonObject byAgent, askByAgent, calls;
    for (auto it = p.savedByAgent.cbegin(); it != p.savedByAgent.cend(); ++it)
        byAgent.insert(it.key(), tallyJson(it->tokens, it->usd, it->calls));
    for (auto it = p.askSpendByAgent.cbegin(); it != p.askSpendByAgent.cend(); ++it)
        askByAgent.insert(it.key(), tallyJson(it->tokens, it->usd, it->calls));
    for (auto it = p.toolCalls.cbegin(); it != p.toolCalls.cend(); ++it)
        calls.insert(it.key(), it.value());
    const QJsonObject o{{QStringLiteral("root"), p.root},
                        {QStringLiteral("auto"), p.autoOn},
                        {QStringLiteral("paused"), p.paused},
                        {QStringLiteral("error"), p.error},
                        {QStringLiteral("saved"), tallyJson(p.saved.tokens, p.saved.usd, p.saved.calls)},
                        {QStringLiteral("summarySpend"), tallyJson(p.summarySpend.tokens, p.summarySpend.usd, p.summarySpend.calls)},
                        {QStringLiteral("askSpend"), tallyJson(p.askSpend.tokens, p.askSpend.usd, p.askSpend.calls)},
                        {QStringLiteral("savedByAgent"), byAgent},
                        {QStringLiteral("askSpendByAgent"), askByAgent},
                        {QStringLiteral("toolCalls"), calls},
                        {QStringLiteral("queue"), queue},
                        {QStringLiteral("failed"), QJsonObject::fromVariantHash([&p] {
                             QVariantHash h;
                             for (auto it = p.failed.cbegin(); it != p.failed.cend(); ++it)
                                 h.insert(it.key(), it.value());
                             return h;
                         }())},
                        {QStringLiteral("summaries"), sums}};
    const QString dir = dataDirFor(p.root);
    QDir().mkpath(dir);
    QSaveFile f(dir + QStringLiteral("/state.json"));
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
        f.commit();
    }
}

void CodeIndex::scheduleSave(const QString &projectRoot)
{
    m_dirtyProjects.insert(projectRoot);
    m_saveTimer->start();
}

void CodeIndex::notifyProjects()
{
    if (!m_notifyTimer->isActive())
        m_notifyTimer->start();
}

// ---------------------------------------------------------------------------
// Properties for the UI
// ---------------------------------------------------------------------------

// Vendored libraries are indexed for search, not summarized: big, and not the project's own code.
static bool vendoredPath(const QString &path)
{
    static const QRegularExpression vendored(QStringLiteral("(^|/)(third[_-]?party|vendor|vendored|external|extern|deps)/"),
                                             QRegularExpression::CaseInsensitiveOption);
    return vendored.match(path).hasMatch();
}

bool CodeIndex::summarizable(const CodeParse::FileParse &f, const QString &path) const
{
    return !f.lang.isEmpty() && f.lineHashes.size() >= 5 && !vendoredPath(path);
}

void CodeIndex::countSummaries(const QString &projectRoot, const Snapshot *s, int *nSum, int *nDone, int *nStale, int *nMissing,
                               const QStringList &scope) const
{
    *nSum = *nDone = *nStale = *nMissing = 0;
    if (!s)
        return;
    const auto pit = m_projects.constFind(projectRoot);
    const int threshold = bigChangePercent();
    for (const auto &f : s->files) {
        if (!summarizable(f->parse, f->path) || !inScope(f->path, scope))
            continue;
        ++*nSum;
        const Summary *sum = nullptr;
        if (pit != m_projects.cend()) {
            const auto sit = pit->summaries.constFind(f->path);
            if (sit != pit->summaries.cend())
                sum = &sit.value();
        }
        if (!sum) {
            ++*nMissing;
            continue;
        }
        ++*nDone;
        if (sum->hash != f->hash && CodeParse::changeRatio(sum->lines, f->parse.lineHashes) * 100 >= threshold)
            ++*nStale;
    }
}

// What the structure build of a tree is doing right now, for the UI: {building, buildPhase, buildDone, buildTotal,
// buildStarted} while it runs, {buildError} when the last one gave nothing.
static void buildStatus(QVariantMap &m, bool running, const QDateTime &started, const CodeIx::BuildProgress *progress, const QString &error)
{
    m.insert(QStringLiteral("building"), running);
    if (running) {
        static const char *const phases[] = {"Starting", "Listing files", "Reading files", "Linking definitions", "Building the text index"};
        const int phase = progress ? std::clamp(int(progress->phase), 0, 4) : 0;
        m.insert(QStringLiteral("buildPhase"), QString::fromLatin1(phases[phase]));
        m.insert(QStringLiteral("buildDone"), progress && phase == 2 ? int(progress->done) : 0);
        m.insert(QStringLiteral("buildTotal"), progress && phase == 2 ? int(progress->total) : 0);
        if (started.isValid())
            m.insert(QStringLiteral("buildStarted"), started);
    } else if (!error.isEmpty()) {
        m.insert(QStringLiteral("buildError"), error);
    }
}

QVariantList CodeIndex::projects() const
{
    QStringList roots;
    for (const QVariant &v : m_app->workspace()->projects()) {
        const QString path = v.toMap().value(QStringLiteral("path")).toString();
        if (!path.isEmpty() && !roots.contains(path) && !treeRootFor(path).isEmpty())
            roots << path;
    }
    for (auto it = m_projects.cbegin(); it != m_projects.cend(); ++it)
        if (!roots.contains(it.key()) && (!it->summaries.isEmpty() || it->saved.calls > 0 || m_trees.contains(it.key())))
            roots << it.key();
    QVariantList out;
    for (const QString &root : std::as_const(roots)) {
        const auto tit = m_trees.constFind(root);
        const Snapshot *s = tit == m_trees.cend() ? nullptr : tit->snap.get();
        const auto pit = m_projects.constFind(root);
        int nSum = 0, nDone = 0, nStale = 0, nMissing = 0;
        countSummaries(root, s, &nSum, &nDone, &nStale, &nMissing);
        int defs = 0;
        if (s)
            defs = int(s->nodes.size() - s->files.size());
        QVariantMap m{{QStringLiteral("path"), root},
                      {QStringLiteral("name"), QFileInfo(root).fileName()},
                      {QStringLiteral("indexed"), s != nullptr},
                      {QStringLiteral("files"), s ? int(s->files.size()) : 0},
                      {QStringLiteral("definitions"), defs},
                      {QStringLiteral("summarizable"), nSum},
                      {QStringLiteral("summarized"), nDone},
                      {QStringLiteral("stale"), nStale},
                      {QStringLiteral("missing"), nMissing}};
        if (tit != m_trees.cend())
            buildStatus(m, tit->running, tit->started, tit->progress.get(), tit->error);
        else
            m.insert(QStringLiteral("building"), false);
        if (pit != m_projects.cend()) {
            const Project &p = pit.value();
            m.insert(QStringLiteral("queued"), int(p.queue.size()) + int(p.inFlight.size()));
            m.insert(QStringLiteral("summarizing"), p.running > 0);
            m.insert(QStringLiteral("auto"), p.autoOn);
            m.insert(QStringLiteral("paused"), p.paused);
            m.insert(QStringLiteral("error"), p.error);
            m.insert(QStringLiteral("savedTokens"), double(p.saved.tokens));
            m.insert(QStringLiteral("savedUsd"), p.saved.usd);
            m.insert(QStringLiteral("calls"), p.saved.calls);
            m.insert(QStringLiteral("spentTokens"), double(p.summarySpend.tokens + p.askSpend.tokens));
            m.insert(QStringLiteral("spentUsd"), p.summarySpend.usd + p.askSpend.usd);
            m.insert(QStringLiteral("summaryCalls"), p.summarySpend.calls);
            m.insert(QStringLiteral("askCalls"), p.askSpend.calls);
            // what summarization is doing right now
            const bool waiting = p.retryAt.isValid() && QDateTime::currentDateTime() < p.retryAt;
            const QString state = p.paused ? QStringLiteral("paused")
                                  : p.running > 0 ? QStringLiteral("running")
                                  : waiting && !p.queue.isEmpty() ? QStringLiteral("waiting")
                                  : !p.queue.isEmpty() ? QStringLiteral("running")
                                  : p.runStarted.isValid() ? QStringLiteral("done") : QStringLiteral("idle");
            m.insert(QStringLiteral("state"), state);
            QVariantList runningFiles;
            for (const Batch &b : p.batches)
                for (const QString &f : b.files)
                    runningFiles << QVariantMap{{QStringLiteral("path"), f}, {QStringLiteral("started"), b.started}};
            m.insert(QStringLiteral("runningFiles"), runningFiles);
            m.insert(QStringLiteral("running"), p.running);
            if (p.retryAt.isValid())
                m.insert(QStringLiteral("retryAt"), p.retryAt);
            m.insert(QStringLiteral("failed"), int(p.failed.size()));
            QVariantList failedFiles;
            for (auto it = p.failed.cbegin(); it != p.failed.cend() && failedFiles.size() < 20; ++it)
                failedFiles << QVariantMap{{QStringLiteral("path"), it.key()}, {QStringLiteral("why"), it.value()}};
            m.insert(QStringLiteral("failedFiles"), failedFiles);
            m.insert(QStringLiteral("doneThisRun"), p.doneThisRun);
            m.insert(QStringLiteral("failedCalls"), p.failedCallsThisRun);
            if (p.runStarted.isValid())
                m.insert(QStringLiteral("runStarted"), p.runStarted);
            const int pending = int(p.queue.size() + p.inFlight.size());
            if (pending > 0 && p.msPerFile > 0) {
                const int parallel = qBound(1, m_app->setting(QStringLiteral("codeIndex/parallel"), 4).toInt(), 8);
                m.insert(QStringLiteral("secondsLeft"), qRound64(pending * p.msPerFile / 1000.0 / parallel));
            }
            QVariantList recent;
            for (const auto &r : p.recent)
                recent << QVariantMap{{QStringLiteral("path"), r.first}, {QStringLiteral("at"), r.second}};
            m.insert(QStringLiteral("recent"), recent);
            if (s && !p.summaries.isEmpty()) {
                // when the newest summary was written
                QDateTime last;
                for (const Summary &sum : p.summaries)
                    if (sum.at > last)
                        last = sum.at;
                m.insert(QStringLiteral("lastSummary"), last);
            }
        }
        out << m;
    }
    return out;
}

QVariantMap CodeIndex::agentSavings() const
{
    QVariantMap out;
    QHash<QString, Tally> saved, spent;
    for (const Project &p : m_projects) {
        for (auto it = p.savedByAgent.cbegin(); it != p.savedByAgent.cend(); ++it) {
            Tally &t = saved[it.key()];
            t.tokens += it->tokens;
            t.usd += it->usd;
            t.calls += it->calls;
        }
        for (auto it = p.askSpendByAgent.cbegin(); it != p.askSpendByAgent.cend(); ++it) {
            Tally &t = spent[it.key()];
            t.tokens += it->tokens;
            t.usd += it->usd;
            t.calls += it->calls;
        }
    }
    for (auto it = saved.cbegin(); it != saved.cend(); ++it) {
        if (!m_app->agentById(it.key()))
            continue;
        const Tally sp = spent.value(it.key());
        out.insert(it.key(), QVariantMap{{QStringLiteral("tokens"), double(it->tokens)},
                                         {QStringLiteral("usd"), it->usd},
                                         {QStringLiteral("calls"), it->calls},
                                         {QStringLiteral("spentTokens"), double(sp.tokens)},
                                         {QStringLiteral("spentUsd"), sp.usd}});
    }
    return out;
}

QVariantMap CodeIndex::totals() const
{
    Tally saved, spent;
    int summaryCalls = 0;
    for (const Project &p : m_projects) {
        saved.tokens += p.saved.tokens;
        saved.usd += p.saved.usd;
        saved.calls += p.saved.calls;
        spent.tokens += p.summarySpend.tokens + p.askSpend.tokens;
        spent.usd += p.summarySpend.usd + p.askSpend.usd;
        summaryCalls += p.summarySpend.calls;
        spent.calls += p.askSpend.calls;
    }
    return {{QStringLiteral("tokens"), double(saved.tokens)}, {QStringLiteral("usd"), saved.usd}, {QStringLiteral("calls"), saved.calls},
            {QStringLiteral("spentTokens"), double(spent.tokens)}, {QStringLiteral("spentUsd"), spent.usd},
            {QStringLiteral("summaryCalls"), summaryCalls}, {QStringLiteral("askCalls"), spent.calls}};
}

void CodeIndex::resetSavings(const QString &projectRoot)
{
    Project &p = project(projectRoot);
    p.saved = {};
    p.savedByAgent.clear();
    p.summarySpend = {};
    p.askSpend = {};
    p.askSpendByAgent.clear();
    p.toolCalls.clear();
    scheduleSave(projectRoot);
    notifyProjects();
}

// ---------------------------------------------------------------------------
// Savings
// ---------------------------------------------------------------------------

double CodeIndex::inputRate(const Agent *agent) const
{
    if (!agent)
        return 0;
    if (agent->inputRateUsdPerMtok() > 0)
        return agent->inputRateUsdPerMtok();
    // Its first turn hasn't reported prices yet: what another agent on the same engine and model pays.
    for (const Agent *other : m_app->agents()->agents())
        if (other != agent && other->engine() == agent->engine() && other->model() == agent->model() && other->inputRateUsdPerMtok() > 0)
            return other->inputRateUsdPerMtok();
    return 0;
}

void CodeIndex::noteSavings(const QString &projectRoot, const QString &tool, const Agent *caller, qint64 baselineChars, int files,
                            qint64 answerChars)
{
    Project &p = project(projectRoot);
    p.toolCalls[tool] += 1;
    const qint64 base = qRound64(baselineChars / 4.0);
    const qint64 pack = qRound64(answerChars / 4.0);
    const qint64 saved = base - pack;
    Tally &byAgent = p.savedByAgent[caller ? caller->id() : QStringLiteral("-")];
    p.saved.calls += 1;
    byAgent.calls += 1;
    if (files > 0 && saved > 0) {
        const double rate = inputRate(caller);
        const double usd = rate > 0 ? saved * rate / 1e6 : 0;
        p.saved.tokens += saved;
        p.saved.usd += usd;
        byAgent.tokens += saved;
        byAgent.usd += usd;
    }
    scheduleSave(projectRoot);
    notifyProjects();
}

QString CodeIndex::finishAnswer(const QString &projectRoot, const Snapshot &s, const QString &tool, const Agent *caller, const QString &body,
                                const QStringList &covered)
{
    qint64 baseline = 0;
    int files = 0;
    QSet<QString> seen;
    for (const QString &path : covered) {
        if (seen.contains(path))
            continue;
        seen.insert(path);
        const int f = s.fileIndex.value(path, -1);
        if (f < 0)
            continue;
        baseline += s.files.at(f)->size;
        ++files;
    }
    noteSavings(projectRoot, tool, caller, baseline, files, body.size());
    return body;
}

// ---------------------------------------------------------------------------
// Tools
// ---------------------------------------------------------------------------

// A path argument → a file of the snapshot (absolute, relative to the agent's cwd or the tree root, or a unique suffix).
static int findFile(const Snapshot &s, const QString &cwd, const QString &argIn, QString *error)
{
    QString arg = argIn.trimmed();
    if (arg.isEmpty()) {
        *error = QStringLiteral("Give a file path.");
        return -1;
    }
    if (arg.startsWith(QLatin1String("~/")))
        arg = QDir::homePath() + arg.mid(1);
    QStringList candidates;
    if (QFileInfo(arg).isAbsolute())
        candidates << QDir::cleanPath(arg);
    else {
        candidates << QDir::cleanPath(cwd + QLatin1Char('/') + arg) << QDir::cleanPath(s.root + QLatin1Char('/') + arg);
    }
    for (const QString &c : std::as_const(candidates))
        if (c.startsWith(s.root + QLatin1Char('/'))) {
            const int f = s.fileIndex.value(c.mid(s.root.size() + 1), -1);
            if (f >= 0)
                return f;
        }
    // a unique suffix: "AppController.cpp", "core/Agent.h"
    QString tail = arg;
    if (tail.startsWith(s.root + QLatin1Char('/')))
        tail = tail.mid(s.root.size() + 1);
    QVector<int> hits;
    for (int f = 0; f < s.files.size(); ++f) {
        const QString &p = s.files.at(f)->path;
        if (p == tail || p.endsWith(QLatin1Char('/') + tail))
            hits << f;
    }
    if (hits.size() == 1)
        return hits.first();
    if (hits.size() > 1) {
        QStringList names;
        for (int f : hits.mid(0, 8))
            names << s.files.at(f)->path;
        *error = QStringLiteral("\"%1\" matches several files: %2").arg(argIn, names.join(QStringLiteral(", ")));
        return -1;
    }
    *error = BoxFs::isFile(candidates.value(0))
                 ? QStringLiteral("%1 isn't in the code index (binary, too large, ignored by git, or not a source/text file).").arg(argIn)
                 : QStringLiteral("No file \"%1\" in %2.").arg(argIn, s.root);
    return -1;
}

QStringList CodeIndex::summaryWords(Project &p, const QString &key, const QString &text)
{
    auto it = p.wordCache.find(key);
    if (it == p.wordCache.end()) {
        QStringList w = CodeParse::queryTerms(text); // unique, stopwords dropped
        it = p.wordCache.insert(key, w);
    }
    return it.value();
}

QString CodeIndex::aboutOf(const QString &projectRoot, const QString &path, const QString &name) const
{
    const auto pit = m_projects.constFind(projectRoot);
    if (pit == m_projects.cend())
        return {};
    const auto sit = pit->summaries.constFind(path);
    if (sit == pit->summaries.cend())
        return {};
    return sit->symbols.value(name).about;
}

QString CodeIndex::staleNote(const QString &projectRoot, const Snapshot &s, int file) const
{
    const auto pit = m_projects.constFind(projectRoot);
    if (pit == m_projects.cend())
        return {};
    const CodeIx::File &f = *s.files.at(file);
    const auto sit = pit->summaries.constFind(f.path);
    if (sit == pit->summaries.cend() || sit->hash == f.hash)
        return {};
    const double ratio = CodeParse::changeRatio(sit->lines, f.parse.lineHashes);
    if (ratio < 0.15)
        return {};
    return QStringLiteral(" [summary predates edits: ~%1% of lines changed since]").arg(qRound(ratio * 100));
}

QString CodeIndex::describe(const QString &projectRoot, const Snapshot &s, int node, bool withAbout) const
{
    const CodeIx::File &f = s.fileOf(node);
    const CodeParse::Symbol *sym = s.symbol(node);
    const int inDeg = int(s.in.at(node).size());
    if (!sym) {
        QString line = QStringLiteral("%1 · %2 file, %3 lines").arg(f.path, CodeParse::languageName(f.parse.lang)).arg(f.parse.lines);
        if (inDeg > 0)
            line += QStringLiteral(" (←%1)").arg(inDeg);
        if (withAbout) {
            const auto pit = m_projects.constFind(projectRoot);
            const QString sum = pit == m_projects.cend() ? QString() : pit->summaries.value(f.path).text;
            if (!sum.isEmpty())
                line += QStringLiteral("\n   ") + firstSentence(sum, 240);
        }
        return line;
    }
    QString line = QStringLiteral("%1:%2 · %3 %4").arg(f.path, spanText(*sym), sym->kind, sym->qualified);
    if (inDeg > 0)
        line += QStringLiteral(" (←%1)").arg(inDeg);
    if (withAbout) {
        const QString about = aboutOf(projectRoot, f.path, sym->name);
        const QString sig = sym->signature.isEmpty() ? QString() : AgentUtil::truncate(sym->signature, 160);
        if (!about.isEmpty())
            line += QStringLiteral("\n   ") + AgentUtil::truncate(about, 220);
        else if (!sig.isEmpty() && sig != sym->qualified)
            line += QStringLiteral("\n   ") + sig;
    }
    return line;
}

QString CodeIndex::excerpt(const QString &projectRoot, const Snapshot &s, int node, const QStringList &lines, int maxLines) const
{
    const CodeParse::Symbol *sym = s.symbol(node);
    if (!sym || lines.isEmpty())
        return {};
    const int a = std::max(1, sym->line), b = std::min(int(lines.size()), sym->endLine);
    if (b < a)
        return {};
    const CodeIx::File &f = s.fileOf(node);
    // The crux a summary named: found again by its text (line numbers drift, the text doesn't).
    const auto pit = m_projects.constFind(projectRoot);
    const QString crux = pit == m_projects.cend() ? QString() : pit->summaries.value(f.path).symbols.value(sym->name).crux;
    if (!crux.isEmpty() && b - a + 1 > maxLines) {
        const QStringList cl = crux.split(QLatin1Char('\n'));
        const QString first = cl.value(0).trimmed();
        for (int l = a; l <= b && !first.isEmpty(); ++l) {
            if (lines.at(l - 1).trimmed() != first)
                continue;
            bool match = true;
            for (int k = 1; k < cl.size() && match; ++k)
                match = l + k <= b && lines.at(l + k - 1).trimmed() == cl.at(k).trimmed();
            if (!match)
                continue;
            const int e = l + int(cl.size()) - 1;
            QStringList out;
            if (l > a)
                out << lines.at(a - 1) << QStringLiteral("    …");
            for (int k = l; k <= e; ++k)
                out << lines.at(k - 1);
            if (e < b)
                out << QStringLiteral("    …");
            return QStringLiteral("key lines L%1-%2 of %3:\n```%4\n%5\n```").arg(l).arg(e).arg(spanText(*sym), langTag(f.parse.lang), out.join(QLatin1Char('\n')));
        }
    }
    const int n = b - a + 1;
    const int show = n <= maxLines ? n : std::max(8, maxLines * 2 / 3);
    QStringList out;
    for (int l = a; l < a + show; ++l)
        out << lines.at(l - 1);
    QString text = QStringLiteral("```%1\n%2\n```").arg(langTag(f.parse.lang), out.join(QLatin1Char('\n')));
    if (show < n)
        text += QStringLiteral("\n   (%1 more lines: L%2-%3)").arg(n - show).arg(a + show).arg(b);
    return text;
}

QVector<int> CodeIndex::rank(const QString &projectRoot, const Snapshot &s, const QStringList &q, const QStringList &scope, int limit, int *matchesOut)
{
    const int N = int(s.nodes.size());
    *matchesOut = 0;
    if (N == 0 || q.isEmpty())
        return {};
    Project &p = project(projectRoot);
    auto idf = [&s, N](const QString &t) {
        const int df = int(s.postings.value(t).size());
        return std::log(1.0 + (N - df + 0.5) / (df + 0.5));
    };
    const bool wantTests = q.contains(QStringLiteral("test")) || q.contains(QStringLiteral("spec")) || q.contains(QStringLiteral("tst"));
    QVector<double> lex(N, 0.0);
    QHash<int, double> pathHit;
    const double k1 = 1.2, b = 0.75;
    for (const QString &t : q) {
        const double w = idf(t);
        const auto pit = s.postings.constFind(t);
        if (pit != s.postings.cend())
            for (const auto &pr : pit.value()) {
                const double tf = pr.second;
                const double norm = k1 * (1 - b + b * s.docLen.at(pr.first) / s.avgDocLen);
                lex[pr.first] += w * tf * (k1 + 1) / (tf + norm);
            }
        for (int n : s.namePostings.value(t))
            lex[n] += 3 * w;
        for (int f : s.pathPostings.value(t))
            pathHit[f] += 2 * w;
    }
    for (auto it = pathHit.cbegin(); it != pathHit.cend(); ++it) {
        const int f = it.key();
        lex[s.fileNode.at(f)] += it.value();
        const int base = s.symBase.at(f);
        for (int si = 0; si < s.files.at(f)->parse.symbols.size(); ++si)
            lex[base + si] += it.value() * 0.5;
    }
    // the cheap model's summaries: words the code itself may not use
    for (auto it = p.summaries.cbegin(); it != p.summaries.cend(); ++it) {
        const int f = s.fileIndex.value(it.key(), -1);
        if (f < 0)
            continue;
        double fileScore = 0;
        const QStringList fw = summaryWords(p, it.key(), it->text);
        for (const QString &t : q)
            if (fw.contains(t))
                fileScore += idf(t);
        if (fileScore > 0)
            lex[s.fileNode.at(f)] += 1.5 * fileScore;
        if (it->symbols.isEmpty())
            continue;
        const auto &syms = s.files.at(f)->parse.symbols;
        for (int si = 0; si < syms.size(); ++si) {
            const auto nit = it->symbols.constFind(syms.at(si).name);
            if (nit == it->symbols.cend() || nit->about.isEmpty())
                continue;
            const QStringList sw = summaryWords(p, it.key() + QLatin1Char('#') + syms.at(si).name, nit->about);
            double sc = 0;
            for (const QString &t : q)
                if (sw.contains(t))
                    sc += idf(t);
            lex[s.symBase.at(f) + si] += 1.5 * sc;
        }
    }
    auto factor = [&](int n) {
        const CodeIx::File &f = s.fileOf(n);
        double x = (!wantTests && isTestPath(f.path)) ? 0.35 : 1.0;
        const CodeParse::Symbol *sym = s.symbol(n);
        if (!sym)
            x *= f.parse.symbols.isEmpty() ? 1.0 : 0.6; // prefer definitions over whole files
        else if (sym->kind == QLatin1String("decl") || sym->kind == QLatin1String("signal"))
            x *= 0.7; // and bodies over prototypes
        if (!inScope(f.path, scope))
            x = 0;
        return x;
    };
    double maxLex = 0;
    QVector<QPair<int, double>> seeds;
    for (int n = 0; n < N; ++n) {
        if (lex.at(n) <= 0)
            continue;
        lex[n] *= factor(n);
        if (lex.at(n) <= 0)
            continue;
        maxLex = std::max(maxLex, lex.at(n));
        seeds.append({n, lex.at(n)});
    }
    if (seeds.isEmpty())
        return {};
    std::sort(seeds.begin(), seeds.end(), [](const auto &x, const auto &y) { return x.second > y.second; });
    *matchesOut = int(seeds.size());
    if (seeds.size() > 400)
        seeds.resize(400);
    const QVector<double> pr = CodeIx::pageRank(s, seeds);
    struct Cand {
        int node;
        double score;
    };
    QVector<Cand> cands;
    for (int n = 0; n < N; ++n) {
        const double l = maxLex > 0 ? lex.at(n) / maxLex : 0;
        const double g = pr.isEmpty() ? 0 : pr.at(n);
        if (l <= 0 && g < 0.15)
            continue;
        const double f = factor(n);
        const double score = (l + 0.5 * g) * f;
        if (score > 0)
            cands.append({n, score});
    }
    std::sort(cands.begin(), cands.end(), [](const Cand &x, const Cand &y) { return x.score > y.score; });

    QVector<int> picked;
    QHash<int, int> perFile;
    for (const Cand &c : std::as_const(cands)) {
        if (picked.size() >= limit)
            break;
        const int f = s.nodes.at(c.node).file;
        if (perFile.value(f) >= 3)
            continue;
        // a whole file next to one of its definitions says little more
        if (s.nodes.at(c.node).sym < 0 && perFile.value(f) > 0)
            continue;
        ++perFile[f];
        picked << c.node;
    }
    return picked;
}

QString CodeIndex::toolSearch(const QString &projectRoot, const Snapshot &s, const QJsonObject &args, const Agent *caller, QStringList *covered,
                              QString *error)
{
    Q_UNUSED(caller);
    const QString query = args.value(QStringLiteral("query")).toString().trimmed();
    const int limit = qBound(1, args.value(QStringLiteral("limit")).toInt(6), 15);
    const bool source = args.value(QStringLiteral("source")).toBool(true);
    QStringList scope;
    if (!scopeOf(s, args.value(QStringLiteral("path")).toString(), args.value(QStringLiteral("repos")), &scope, error))
        return {};
    const QStringList q = CodeParse::queryTerms(query);
    if (q.isEmpty()) {
        *error = QStringLiteral("Give a query: what you are looking for, in words or identifiers.");
        return {};
    }
    const int N = int(s.nodes.size());
    if (N == 0)
        return QStringLiteral("The index of %1 is empty.").arg(s.root);

    int matches = 0;
    const QVector<int> picked = rank(projectRoot, s, q, scope, limit, &matches);
    if (picked.isEmpty())
        return QStringLiteral("code_search \"%1\": no matches in %2 (%3 files indexed). Try other words, or code_map for an overview.")
            .arg(query, scope.isEmpty() ? s.root : scope.join(QStringLiteral(", "))).arg(s.files.size());

    QStringList outLines;
    outLines << QStringLiteral("code_search \"%1\": %2 of %3 matches%4").arg(query).arg(picked.size()).arg(matches)
                    .arg(caller && QDir::cleanPath(caller->cwd()) != s.root ? QStringLiteral(" (paths relative to %1)").arg(s.root) : QString());
    QHash<int, QStringList> fileLines;
    const int withSource = source ? std::min(3, int(picked.size())) : 0;
    for (int i = 0; i < picked.size(); ++i) {
        const int n = picked.at(i);
        const CodeIx::File &f = s.fileOf(n);
        covered->append(f.path);
        const CodeParse::Symbol *sym = s.symbol(n);
        QString ex;
        static const QSet<QString> containers = {QStringLiteral("class"), QStringLiteral("struct"), QStringLiteral("interface"),
                                                 QStringLiteral("namespace"), QStringLiteral("component"), QStringLiteral("impl"),
                                                 QStringLiteral("enum"), QStringLiteral("union"), QStringLiteral("object")};
        QStringList members;
        if (sym && containers.contains(sym->kind)) {
            const int self = s.nodes.at(n).sym;
            for (const auto &child : f.parse.symbols)
                if (child.parent == self && members.size() < 14 && !members.contains(child.name))
                    members << child.name;
        }
        if (!members.isEmpty() && sym->endLine - sym->line > 12) {
            ex = QStringLiteral("   members: ") + members.join(QStringLiteral(", ")) + QStringLiteral(" … (file_outline for all)");
        } else if (i < withSource && sym) {
            const int fi = s.nodes.at(n).file;
            if (!fileLines.contains(fi))
                fileLines.insert(fi, readLines(s.root + QLatin1Char('/') + f.path));
            ex = excerpt(projectRoot, s, n, fileLines.value(fi), 30);
        }
        // with the code right below, the signature line would only repeat it
        QString head = describe(projectRoot, s, n, ex.isEmpty());
        if (!ex.isEmpty()) {
            const QString about = aboutOf(projectRoot, f.path, sym->name);
            if (!about.isEmpty())
                head += QStringLiteral("\n   ") + AgentUtil::truncate(about, 220);
        }
        outLines << QString() << QStringLiteral("%1. %2%3").arg(i + 1).arg(head, staleNote(projectRoot, s, s.nodes.at(n).file));
        if (!ex.isEmpty()) {
            outLines << ex;
        } else if (!s.symbol(n) && !f.parse.symbols.isEmpty()) {
            QStringList names;
            for (const auto &sym : f.parse.symbols)
                if (sym.parent < 0 && names.size() < 10)
                    names << sym.name;
            outLines << QStringLiteral("   defines: ") + names.join(QStringLiteral(", "));
        }
    }
    if (picked.size() < matches)
        outLines << QString() << QStringLiteral("More: raise limit, narrow with path, or file_outline / find_references on a hit.");
    return outLines.join(QLatin1Char('\n'));
}

QString CodeIndex::toolOutline(const QString &projectRoot, const Snapshot &s, const QString &path, QStringList *covered, QString *error)
{
    Q_UNUSED(path);
    const int f = s.fileIndex.value(path, -1);
    if (f < 0) {
        *error = QStringLiteral("No such file in the index: %1").arg(path);
        return {};
    }
    const CodeIx::File &file = *s.files.at(f);
    covered->append(file.path);
    const auto pit = m_projects.constFind(projectRoot);
    const Summary *sum = nullptr;
    if (pit != m_projects.cend()) {
        const auto sit = pit->summaries.constFind(file.path);
        if (sit != pit->summaries.cend())
            sum = &sit.value();
    }
    QStringList out;
    out << QStringLiteral("%1 · %2 · %3 lines · %4 definitions").arg(file.path, CodeParse::languageName(file.parse.lang)).arg(file.parse.lines).arg(file.parse.symbols.size());
    if (sum && !sum->text.isEmpty())
        out << QStringLiteral("Summary: ") + sum->text.simplified() + staleNote(projectRoot, s, f);
    QStringList imports;
    for (int t : s.out.at(s.fileNode.at(f)))
        if (s.nodes.at(t).sym < 0)
            imports << s.fileOf(t).path;
    if (!imports.isEmpty())
        out << QStringLiteral("Imports: ") + imports.mid(0, 12).join(QStringLiteral(", ")) + (imports.size() > 12 ? QStringLiteral(", …") : QString());
    int usedBy = 0;
    for (int t : s.in.at(s.fileNode.at(f)))
        usedBy += s.nodes.at(t).sym < 0 ? 1 : 0;
    if (usedBy > 0)
        out << QStringLiteral("Imported by %1 file%2").arg(usedBy).arg(usedBy == 1 ? QString() : QStringLiteral("s"));
    if (file.parse.symbols.isEmpty()) {
        out << QStringLiteral("(no definitions found: data, docs or a language the index only searches as text)");
        return out.join(QLatin1Char('\n'));
    }
    out << QString();
    const int cap = 260;
    int shown = 0;
    for (const auto &sym : file.parse.symbols) {
        if (shown >= cap) {
            out << QStringLiteral("… %1 more definitions (code_search with path=\"%2\" to find one)").arg(file.parse.symbols.size() - shown).arg(file.path);
            break;
        }
        int depth = 0;
        for (int pnt = sym.parent; pnt >= 0 && depth < 6; pnt = file.parse.symbols.at(pnt).parent)
            ++depth;
        QString label = sym.signature.isEmpty() ? sym.name : AgentUtil::truncate(sym.signature, 120);
        QString line = QStringLiteral("%1%2  %3 %4").arg(QString(depth * 2, QLatin1Char(' ')), spanText(sym), sym.kind, label);
        const QString about = sum ? sum->symbols.value(sym.name).about : QString();
        if (!about.isEmpty())
            line += QStringLiteral(" — ") + AgentUtil::truncate(about, 160);
        out << line;
        ++shown;
    }
    return out.join(QLatin1Char('\n'));
}

QString CodeIndex::toolReferences(const QString &projectRoot, const Snapshot &s, const QJsonObject &args, QStringList *covered, QString *error)
{
    QString symbol = args.value(QStringLiteral("symbol")).toString().trimmed();
    symbol.remove(QRegularExpression(QStringLiteral("\\(.*$")));
    if (symbol.isEmpty()) {
        *error = QStringLiteral("Give a symbol name.");
        return {};
    }
    const QString direction = args.value(QStringLiteral("direction")).toString(QStringLiteral("in")).toLower();
    const bool outward = direction == QLatin1String("out");
    const QJsonValue depthV = args.value(QStringLiteral("depth"));
    const int depth = depthV.isString() && depthV.toString() == QLatin1String("all") ? 50 : qBound(1, depthV.toInt(1), 50);
    QStringList scope;
    if (!scopeOf(s, args.value(QStringLiteral("path")).toString(), args.value(QStringLiteral("repos")), &scope, error))
        return {};

    // "Class::method" / "obj.method" → its bare name, keeping the qualifier to pick among definitions
    QString bare = symbol;
    for (const QString &sep : {QStringLiteral("::"), QStringLiteral(".")}) {
        const qsizetype k = bare.lastIndexOf(sep);
        if (k >= 0)
            bare = bare.mid(k + sep.size());
    }
    QVector<int> defs = s.defs.value(bare);
    if (bare != symbol) {
        QVector<int> exact;
        for (int n : std::as_const(defs))
            if (s.symbol(n)->qualified.endsWith(symbol) || s.symbol(n)->qualified.endsWith(QString(symbol).replace(QStringLiteral("."), QStringLiteral("::"))))
                exact << n;
        if (!exact.isEmpty())
            defs = exact;
    }
    if (defs.isEmpty()) {
        // case-insensitive fallback
        for (auto it = s.defs.cbegin(); it != s.defs.cend() && defs.isEmpty(); ++it)
            if (it.key().compare(bare, Qt::CaseInsensitive) == 0) {
                defs = it.value();
                bare = it.key();
            }
    }
    if (!scope.isEmpty()) {
        // the definitions in scope when there are any (the same name in other repositories is another symbol), else
        // those elsewhere: one the scope uses from outside
        QVector<int> inside;
        for (int n : std::as_const(defs))
            if (inScope(s.fileOf(n).path, scope))
                inside << n;
        if (!inside.isEmpty())
            defs = inside;
    }
    QStringList out;
    QStringList defLines;
    for (int n : std::as_const(defs).mid(0, 12)) {
        defLines << QStringLiteral("  ") + describe(projectRoot, s, n, false);
        covered->append(s.fileOf(n).path);
    }

    if (outward || depth > 1) {
        if (defs.isEmpty()) {
            *error = QStringLiteral("\"%1\" isn't defined in this project's index, so there is nothing to follow %2.").arg(symbol, outward ? QStringLiteral("out of") : QStringLiteral("into"));
            return {};
        }
        out << QStringLiteral("\"%1\" — %2 definition%3:").arg(symbol).arg(defs.size()).arg(defs.size() == 1 ? QString() : QStringLiteral("s")) << defLines;
        QSet<int> seen(defs.cbegin(), defs.cend());
        QVector<int> frontier = defs;
        int listed = 0;
        QSet<QString> files;
        for (int level = 1; level <= depth && !frontier.isEmpty() && listed < 300; ++level) {
            QVector<int> next;
            for (int n : std::as_const(frontier))
                for (int m : outward ? s.out.at(n) : s.in.at(n))
                    if (!seen.contains(m)) {
                        seen.insert(m);
                        if (!inScope(s.fileOf(m).path, scope))
                            continue;
                        next << m;
                    }
            if (next.isEmpty())
                break;
            std::sort(next.begin(), next.end(), [&s](int a, int b) { return s.in.at(a).size() > s.in.at(b).size(); });
            out << QString() << (outward ? QStringLiteral("Level %1 — uses (%2):") : QStringLiteral("Level %1 — used by (%2):")).arg(level).arg(next.size());
            for (int m : std::as_const(next)) {
                if (listed >= 300) {
                    out << QStringLiteral("  … more (cap reached)");
                    break;
                }
                out << QStringLiteral("  ") + describe(projectRoot, s, m, false);
                files.insert(s.fileOf(m).path);
                covered->append(s.fileOf(m).path);
                ++listed;
            }
            frontier = next;
        }
        if (listed == 0)
            out << QString() << (outward ? QStringLiteral("It uses nothing else defined in this project.") : QStringLiteral("Nothing in the project references it (by name)."));
        else
            out << QString() << QStringLiteral("%1 definition%2 in %3 file%4 reached.").arg(listed).arg(listed == 1 ? QString() : QStringLiteral("s"))
                                    .arg(files.size()).arg(files.size() == 1 ? QString() : QStringLiteral("s"));
        return out.join(QLatin1Char('\n'));
    }

    // Every line that names it, grouped by the enclosing definition.
    const QRegularExpression word(QStringLiteral("(?<![\\w$])%1(?![\\w$])").arg(QRegularExpression::escape(bare)));
    struct Group {
        int file;
        int sym;
        QStringList lines;
    };
    QList<Group> groups;
    int total = 0, filesHit = 0, scanned = 0;
    bool capped = false;
    for (int f = 0; f < s.files.size(); ++f) {
        const CodeIx::File &file = *s.files.at(f);
        if (!inScope(file.path, scope))
            continue;
        bool mentions = std::binary_search(file.parse.fileRefs.cbegin(), file.parse.fileRefs.cend(), bare);
        for (int si = 0; si < file.parse.symbols.size() && !mentions; ++si) {
            const CodeParse::Symbol &sym = file.parse.symbols.at(si);
            mentions = sym.name == bare || std::binary_search(sym.refs.cbegin(), sym.refs.cend(), bare);
        }
        if (!mentions && (file.parse.lang.isEmpty() || file.parse.lang == QLatin1String("markdown")))
            mentions = true; // docs and data have no reference lists: look at them directly
        if (!mentions)
            continue;
        if (++scanned > 400) { // reading every file on the main thread has to stop somewhere
            capped = true;
            break;
        }
        const QStringList lines = readLines(s.root + QLatin1Char('/') + file.path);
        QHash<int, int> groupOf;
        int hitsHere = 0;
        for (int l = 1; l <= lines.size(); ++l) {
            const QString &text = lines.at(l - 1);
            if (!text.contains(bare) || !word.match(text).hasMatch())
                continue;
            int owner = -1;
            for (int si = 0; si < file.parse.symbols.size(); ++si) {
                const CodeParse::Symbol &sym = file.parse.symbols.at(si);
                if (sym.line <= l && sym.endLine >= l)
                    owner = si; // innermost wins: later symbols nest inside earlier ones
                if (sym.line > l)
                    break;
            }
            int g = groupOf.value(owner, -1);
            if (g < 0) {
                g = int(groups.size());
                groupOf.insert(owner, g);
                groups.append({f, owner, {}});
            }
            groups[g].lines << QStringLiteral("L%1  %2").arg(l).arg(AgentUtil::truncate(text.trimmed(), 160));
            ++hitsHere;
        }
        if (hitsHere > 0) {
            ++filesHit;
            total += hitsHere;
            covered->append(file.path);
        }
    }
    if (groups.isEmpty()) {
        if (defs.isEmpty()) {
            *error = QStringLiteral("\"%1\" doesn't appear in any indexed file of %2.").arg(symbol, s.root);
            return {};
        }
        out << QStringLiteral("\"%1\" is defined but never used by name elsewhere:").arg(symbol) << defLines;
        return out.join(QLatin1Char('\n'));
    }
    // Files with the most uses first, then the most-referenced enclosing definitions.
    QHash<int, int> perFile;
    for (const Group &g : std::as_const(groups))
        perFile[g.file] += int(g.lines.size());
    std::stable_sort(groups.begin(), groups.end(), [&](const Group &a, const Group &b) {
        if (a.file == b.file)
            return false;
        const bool ta = isTestPath(s.files.at(a.file)->path), tb = isTestPath(s.files.at(b.file)->path);
        if (ta != tb)
            return tb; // tests after the code
        return perFile.value(a.file) != perFile.value(b.file) ? perFile.value(a.file) > perFile.value(b.file) : a.file < b.file;
    });
    out << QStringLiteral("\"%1\": %2 line%3 in %4 file%5%6").arg(symbol).arg(total).arg(total == 1 ? QString() : QStringLiteral("s"))
                .arg(filesHit).arg(filesHit == 1 ? QString() : QStringLiteral("s"),
                     capped ? QStringLiteral(" (the first 400 files that mention it; narrow with path for the rest)") : QString());
    if (!defLines.isEmpty())
        out << QStringLiteral("Defined at:") << defLines;
    int shownLines = 0;
    int lastFile = -1;
    for (const Group &g : std::as_const(groups)) {
        if (shownLines >= 150) {
            out << QString() << QStringLiteral("… %1 more lines (narrow with path, or use depth 2 for the definitions that use it)").arg(total - shownLines);
            break;
        }
        const CodeIx::File &file = *s.files.at(g.file);
        if (g.file != lastFile) {
            out << QString() << file.path;
            lastFile = g.file;
        }
        if (g.sym >= 0) {
            const CodeParse::Symbol &sym = file.parse.symbols.at(g.sym);
            out << QStringLiteral("  %1 %2 (%3):").arg(sym.kind, sym.qualified, spanText(sym));
        } else {
            out << QStringLiteral("  (top level):");
        }
        for (const QString &l : g.lines) {
            if (shownLines >= 150)
                break;
            out << QStringLiteral("    ") + l;
            ++shownLines;
        }
    }
    return out.join(QLatin1Char('\n'));
}

// References into a file and its definitions: how central it is.
static int fileInDegree(const Snapshot &s, int f)
{
    int d = int(s.in.at(s.fileNode.at(f)).size());
    const int base = s.symBase.at(f);
    for (int si = 0; si < s.files.at(f)->parse.symbols.size(); ++si)
        d += int(s.in.at(base + si).size());
    return d;
}

// The project's directories for an overview: top level (in a folder of repositories, each repository), and up to two
// levels deeper where a directory holds a big share of the files (its own files stay under its name); largest first,
// each one's files most-referenced first. "." = files at the root. Only the files in `scope` (scopeOf) when it is given.
static QVector<QPair<QString, QVector<int>>> overviewDirs(const Snapshot &s, const QStringList &scope = {})
{
    QHash<QString, QVector<int>> byDir;
    auto topOf = [](const QString &path, int levels) {
        const QStringList parts = path.split(QLatin1Char('/'));
        if (parts.size() <= 1)
            return QStringLiteral(".");
        return parts.mid(0, std::min(levels, int(parts.size()) - 1)).join(QLatin1Char('/'));
    };
    auto repoOf = [&s](const QString &path) { // in a folder of repositories, they come first
        for (const QString &r : s.repos)
            if (path.startsWith(r) && path.size() > r.size() && path.at(r.size()) == QLatin1Char('/'))
                return r;
        return QString();
    };
    qsizetype total = 0;
    for (int f = 0; f < s.files.size(); ++f)
        if (inScope(s.files.at(f)->path, scope)) {
            const QString repo = repoOf(s.files.at(f)->path);
            byDir[repo.isEmpty() ? topOf(s.files.at(f)->path, 1) : repo] << f;
            ++total;
        }
    const qsizetype big = std::max<qsizetype>(40, total / 5);
    for (int level = 2; level <= 3; ++level) {
        for (const QString &key : byDir.keys()) {
            const qsizetype n = byDir.value(key).size();
            if (key == QLatin1String(".") || key.count(QLatin1Char('/')) != level - 2 || (n < big && (n < 3 || n < total * 0.5)))
                continue;
            QHash<QString, QVector<int>> split;
            for (int f : byDir.value(key))
                split[topOf(s.files.at(f)->path, level)] << f;
            if (split.size() == 1 && split.contains(key))
                continue; // no subdirectories
            byDir.remove(key);
            for (auto it = split.cbegin(); it != split.cend(); ++it)
                byDir[it.key()] << it.value();
        }
    }
    QVector<int> inDeg(s.files.size());
    for (int f = 0; f < s.files.size(); ++f)
        inDeg[f] = fileInDegree(s, f);
    QVector<QPair<QString, QVector<int>>> out;
    for (auto it = byDir.begin(); it != byDir.end(); ++it) {
        std::sort(it->begin(), it->end(), [&inDeg](int a, int b) { return inDeg.at(a) > inDeg.at(b); });
        out.append({it.key(), it.value()});
    }
    std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) {
        return a.second.size() != b.second.size() ? a.second.size() > b.second.size() : a.first < b.first;
    });
    return out;
}

// "C++ 120, QML 80, Markdown 12": the languages, most files first.
static QString languageMix(const Snapshot &s, const QStringList &scope = {})
{
    QHash<QString, int> langs;
    for (const auto &f : s.files)
        if (inScope(f->path, scope))
            langs[CodeParse::languageName(f->parse.lang)] += 1;
    QStringList langList = langs.keys();
    std::sort(langList.begin(), langList.end(), [&](const QString &a, const QString &b) {
        return langs.value(a) != langs.value(b) ? langs.value(a) > langs.value(b) : a < b;
    });
    QStringList langText;
    for (const QString &l : langList.mid(0, 6))
        langText << QStringLiteral("%1 %2").arg(l).arg(langs.value(l));
    return langText.join(QStringLiteral(", "));
}

QString CodeIndex::toolMap(const QString &projectRoot, const Snapshot &s, const QStringList &scope, QStringList *covered)
{
    const auto pit = m_projects.constFind(projectRoot);
    auto fileSummary = [&](const QString &path) {
        return pit == m_projects.cend() ? QString() : pit->summaries.value(path).text;
    };
    auto fileInDeg = [&s](int f) { return fileInDegree(s, f); };
    bool wholeRepos = true; // repositories of a folder of them get the overview, like the whole tree
    for (const QString &d : scope)
        wholeRepos = wholeRepos && s.repos.contains(d);
    QStringList out;
    if (!wholeRepos) {
        // directories: their files, one line each
        const QString dirs = scope.join(QStringLiteral("/, ")) + QLatin1Char('/');
        QVector<int> files;
        for (int f = 0; f < s.files.size(); ++f)
            if (inScope(s.files.at(f)->path, scope))
                files << f;
        if (files.isEmpty())
            return QStringLiteral("No indexed files under %1.").arg(dirs);
        std::sort(files.begin(), files.end(), [&](int a, int b) { return fileInDeg(a) > fileInDeg(b); });
        out << QStringLiteral("%1 — %2 files (most referenced first)").arg(dirs).arg(files.size());
        const QString base = scope.size() == 1 ? scope.first() + QLatin1Char('/') : QString();
        int shown = 0;
        for (int f : std::as_const(files)) {
            if (shown >= 80) {
                out << QStringLiteral("… %1 more").arg(files.size() - shown);
                break;
            }
            const CodeIx::File &file = *s.files.at(f);
            QString line = QStringLiteral("%1 · %2 lines").arg(file.path.startsWith(base) ? file.path.mid(base.size()) : file.path).arg(file.parse.lines);
            const QString sum = fileSummary(file.path);
            if (!sum.isEmpty()) {
                line += QStringLiteral(" — ") + firstSentence(sum, 150);
            } else if (!file.parse.symbols.isEmpty()) {
                QStringList names;
                for (const auto &sym : file.parse.symbols)
                    if (sym.parent < 0 && names.size() < 6)
                        names << sym.name;
                line += QStringLiteral(" — defines ") + names.join(QStringLiteral(", "));
            }
            out << line;
            covered->append(file.path);
            ++shown;
        }
        return out.join(QLatin1Char('\n'));
    }

    // the whole tree (or some of its repositories): directory clusters, each with its hubs, plus the most-referenced definitions
    const auto dirs = overviewDirs(s, scope);
    int nSum = 0, nDone = 0, nStale = 0, nMissing = 0;
    countSummaries(projectRoot, &s, &nSum, &nDone, &nStale, &nMissing, scope);
    int nFiles = 0, nDefs = 0;
    for (const auto &f : s.files)
        if (inScope(f->path, scope)) {
            ++nFiles;
            nDefs += int(f->parse.symbols.size());
        }
    out << QStringLiteral("%1 — %2 files (%3), %4 definitions; summaries for %5 of %6 source files")
               .arg(scope.isEmpty() ? QFileInfo(s.root).fileName() : scope.join(QStringLiteral(", "))).arg(nFiles).arg(languageMix(s, scope))
               .arg(nDefs).arg(nDone).arg(nSum);
    if (scope.isEmpty() && !s.repos.isEmpty())
        out << QStringLiteral("A folder of %1 git repositories: %2. code_search, find_references and code_map take repos: [names] to look in "
                              "some of them only.").arg(s.repos.size()).arg(repoList(s));
    out << QString();
    int shownDirs = 0;
    for (const auto &[d, files] : dirs) {
        if (shownDirs >= 16) {
            out << QStringLiteral("… %1 more directories (code_map with path for one)").arg(dirs.size() - shownDirs);
            break;
        }
        int lines = 0;
        for (int f : files)
            lines += s.files.at(f)->parse.lines;
        out << QStringLiteral("%1/ — %2 file%3, %4 lines").arg(d == QLatin1String(".") ? QStringLiteral("(root)") : d).arg(files.size())
                   .arg(files.size() == 1 ? QString() : QStringLiteral("s")).arg(fmtInt(lines));
        for (int f : files.mid(0, 3)) {
            const CodeIx::File &file = *s.files.at(f);
            const QString sum = fileSummary(file.path);
            out << QStringLiteral("   %1%2").arg(file.path, sum.isEmpty() ? QString() : QStringLiteral(" — ") + firstSentence(sum, 140));
            covered->append(file.path);
        }
        ++shownDirs;
    }
    // hotspots
    static const QSet<QString> hotKinds = {QStringLiteral("function"), QStringLiteral("method"), QStringLiteral("class"), QStringLiteral("struct"),
                                           QStringLiteral("interface"), QStringLiteral("component"), QStringLiteral("enum"), QStringLiteral("type"),
                                           QStringLiteral("namespace"), QStringLiteral("macro")};
    QVector<int> syms;
    for (int n = int(s.files.size()); n < s.nodes.size(); ++n)
        if (!s.in.at(n).isEmpty() && hotKinds.contains(s.symbol(n)->kind) && inScope(s.fileOf(n).path, scope))
            syms << n;
    std::sort(syms.begin(), syms.end(), [&s](int a, int b) { return s.in.at(a).size() > s.in.at(b).size(); });
    if (!syms.isEmpty()) {
        out << QString() << QStringLiteral("Most referenced:");
        for (int n : syms.mid(0, 12)) {
            const CodeParse::Symbol *sym = s.symbol(n);
            out << QStringLiteral("   %1 %2 (←%3) %4:%5").arg(sym->kind, sym->qualified).arg(s.in.at(n).size()).arg(s.fileOf(n).path, spanText(*sym));
        }
    }
    out << QString() << QStringLiteral("More: %1code_map <directory>, code_map <file> (what it connects to), code_map query \"<feature>\" (its files).")
                            .arg(s.repos.isEmpty() ? QString() : QStringLiteral("code_map <repository> (its map), "));
    return out.join(QLatin1Char('\n'));
}

// code_map's arguments: query → a feature's files (under path, when that is a directory); path = a file (or a unique
// file name) → its neighbours; a directory or nothing → the map. With repos (a folder of repositories) path is a
// directory inside each of them.
QString CodeIndex::mapTool(const QString &projectRoot, const Snapshot &s, const QString &cwd, const QJsonObject &args, QStringList *covered,
                           QString *error)
{
    QString path = args.value(QStringLiteral("path")).toString().trimmed();
    const QString query = args.value(QStringLiteral("query")).toString().trimmed();
    const QJsonValue repos = args.value(QStringLiteral("repos"));
    const bool someRepos = (repos.isArray() && !repos.toArray().isEmpty()) || (repos.isString() && !repos.toString().trimmed().isEmpty());
    if (!path.isEmpty() && QFileInfo(path).isRelative()) {
        const QString abs = QDir::cleanPath(cwd + QLatin1Char('/') + path);
        if (abs.startsWith(s.root + QLatin1Char('/')) && BoxFs::isDir(abs))
            path = abs;
    }
    const QString target = QFileInfo(path).isRelative() ? s.root + QLatin1Char('/') + path : path;
    const bool isDir = path.isEmpty() || path == QLatin1String(".") || path == QLatin1String("/") || someRepos || BoxFs::isDir(target);
    if (!isDir) {
        const int f = findFile(s, cwd, path, error);
        return f >= 0 ? toolNeighbours(projectRoot, s, f, covered) : QString();
    }
    QStringList scope;
    if (!scopeOf(s, path, repos, &scope, error))
        return {};
    if (!query.isEmpty())
        return toolFeature(projectRoot, s, query, scope, covered);
    return toolMap(projectRoot, s, scope, covered);
}

// code_map <file>: the files it depends on and the files that depend on it (imports and references), with summaries.
QString CodeIndex::toolNeighbours(const QString &projectRoot, const Snapshot &s, int f, QStringList *covered)
{
    const CodeIx::File &file = *s.files.at(f);
    const auto pit = m_projects.constFind(projectRoot);
    QHash<int, int> uses, usedBy;  // file → references
    QSet<int> imports, importedBy;
    const auto collect = [&](int node, bool isFile) {
        for (int m : s.out.at(node)) {
            const int g = s.nodes.at(m).file;
            if (g == f)
                continue;
            if (isFile && s.nodes.at(m).sym < 0)
                imports << g;
            else
                ++uses[g];
        }
        for (int m : s.in.at(node)) {
            const int g = s.nodes.at(m).file;
            if (g == f)
                continue;
            if (isFile && s.nodes.at(m).sym < 0)
                importedBy << g;
            else
                ++usedBy[g];
        }
    };
    collect(s.fileNode.at(f), true);
    for (int si = 0; si < file.parse.symbols.size(); ++si)
        collect(s.symBase.at(f) + si, false);
    for (int g : std::as_const(imports))
        uses.insert(g, uses.value(g));
    for (int g : std::as_const(importedBy))
        usedBy.insert(g, usedBy.value(g));

    QStringList out;
    const QString sum = pit == m_projects.cend() ? QString() : pit->summaries.value(file.path).text;
    out << QStringLiteral("code_map %1 (%2 lines)%3%4").arg(file.path).arg(file.parse.lines)
               .arg(sum.isEmpty() ? QString() : QStringLiteral(" — ") + firstSentence(sum, 220), staleNote(projectRoot, s, f));
    covered->append(file.path); // what it stands in for: reading this file (its neighbours are only named)
    const auto list = [&](const QString &title, const QHash<int, int> &refs, const QSet<int> &linked, const QString &linkWord) {
        if (refs.isEmpty())
            return;
        QList<int> files = refs.keys();
        std::sort(files.begin(), files.end(), [&](int a, int b) {
            const int ka = refs.value(a) + (linked.contains(a) ? 3 : 0), kb = refs.value(b) + (linked.contains(b) ? 3 : 0);
            return ka != kb ? ka > kb : s.files.at(a)->path < s.files.at(b)->path;
        });
        out << QString() << QStringLiteral("%1 (%2 file%3, most references first):").arg(title).arg(files.size()).arg(files.size() == 1 ? QString() : QStringLiteral("s"));
        for (int g : files.mid(0, 15)) {
            const QString path = s.files.at(g)->path;
            QStringList how;
            if (linked.contains(g))
                how << linkWord;
            if (refs.value(g) > 0)
                how << QStringLiteral("%1 ref%2").arg(refs.value(g)).arg(refs.value(g) == 1 ? QString() : QStringLiteral("s"));
            const QString gs = pit == m_projects.cend() ? QString() : pit->summaries.value(path).text;
            out << QStringLiteral("   %1 (%2)%3").arg(path, how.join(QStringLiteral(", ")), gs.isEmpty() ? QString() : QStringLiteral(" — ") + firstSentence(gs, 140));
        }
        if (files.size() > 15)
            out << QStringLiteral("   … %1 more").arg(files.size() - 15);
    };
    list(QStringLiteral("Depends on"), uses, imports, QStringLiteral("imported"));
    list(QStringLiteral("Used by"), usedBy, importedBy, QStringLiteral("imports it"));
    if (uses.isEmpty() && usedBy.isEmpty())
        out << QString() << QStringLiteral("No links to other indexed files found (loaded dynamically, or by names the index can't resolve).");
    out << QString() << QStringLiteral("Exact uses of one definition: find_references <symbol>. Its definitions: file_outline.");
    return out.join(QLatin1Char('\n'));
}

// code_map query: the files that make up a feature (code_search's ranking, summed per file), by directory, and the
// links among them.
QString CodeIndex::toolFeature(const QString &projectRoot, const Snapshot &s, const QString &query, const QStringList &scope, QStringList *covered)
{
    const QStringList q = CodeParse::queryTerms(query);
    if (q.isEmpty())
        return {};
    int matches = 0;
    const QVector<int> picked = rank(projectRoot, s, q, scope, 60, &matches);
    if (picked.isEmpty())
        return QStringLiteral("code_map query \"%1\": no matches in %2 (%3 files indexed). Try other words.").arg(query, s.root).arg(s.files.size());
    QHash<int, double> score;
    QHash<int, QStringList> hits;
    for (int i = 0; i < picked.size(); ++i) {
        const int fi = s.nodes.at(picked.at(i)).file;
        score[fi] += 1.0 / (i + 2);
        const CodeParse::Symbol *sym = s.symbol(picked.at(i));
        if (sym && hits[fi].size() < 4 && !hits[fi].contains(sym->name))
            hits[fi] << sym->name;
    }
    QList<int> files = score.keys();
    std::sort(files.begin(), files.end(), [&](int a, int b) {
        return score.value(a) != score.value(b) ? score.value(a) > score.value(b) : s.files.at(a)->path < s.files.at(b)->path;
    });
    const double top = score.value(files.first());
    while (files.size() > 3 && score.value(files.last()) < top * 0.15)
        files.removeLast();
    files = files.mid(0, 10);
    const QSet<int> chosen(files.cbegin(), files.cend());
    for (int fi : files.mid(0, 3)) // what it stands in for: opening the top few files
        covered->append(s.files.at(fi)->path);
    // grouped by directory, the directory of the best file first
    QStringList dirOrder;
    QHash<QString, QVector<int>> byDir;
    for (int fi : std::as_const(files)) {
        const QString path = s.files.at(fi)->path;
        const QString dir = path.contains(QLatin1Char('/')) ? path.section(QLatin1Char('/'), 0, -2) : QStringLiteral(".");
        if (!byDir.contains(dir))
            dirOrder << dir;
        byDir[dir] << fi;
    }
    const auto pit = m_projects.constFind(projectRoot);
    QStringList out;
    out << QStringLiteral("code_map query \"%1\": the %2 files most involved (from %3 matching definitions), by directory")
               .arg(query).arg(files.size()).arg(matches);
    for (const QString &dir : std::as_const(dirOrder)) {
        out << QString() << (dir == QLatin1String(".") ? QStringLiteral("(root)") : dir + QLatin1Char('/'));
        for (int fi : byDir.value(dir)) {
            const QString path = s.files.at(fi)->path;
            const QString sum = pit == m_projects.cend() ? QString() : pit->summaries.value(path).text;
            QString line = QStringLiteral("   %1").arg(dir == QLatin1String(".") ? path : path.mid(dir.size() + 1));
            if (!sum.isEmpty())
                line += QStringLiteral(" — ") + firstSentence(sum, 140);
            if (!hits.value(fi).isEmpty())
                line += QStringLiteral(" [%1]").arg(hits.value(fi).join(QStringLiteral(", ")));
            out << line;
        }
    }
    // how they connect: references between the chosen files (not a header and its implementation)
    const auto stem = [&s](int fi) { return s.files.at(fi)->path.section(QLatin1Char('.'), 0, 0); };
    QHash<QPair<int, int>, int> links;
    for (int a : std::as_const(files)) {
        QVector<int> nodes{s.fileNode.at(a)};
        for (int si = 0; si < s.files.at(a)->parse.symbols.size(); ++si)
            nodes << s.symBase.at(a) + si;
        for (int n : std::as_const(nodes))
            for (int m : s.out.at(n)) {
                const int b = s.nodes.at(m).file;
                if (b != a && chosen.contains(b) && stem(a) != stem(b))
                    ++links[{a, b}];
            }
    }
    if (!links.isEmpty()) {
        QHash<QString, int> baseCount;
        for (int fi : std::as_const(files))
            ++baseCount[s.files.at(fi)->path.section(QLatin1Char('/'), -1)];
        const auto shortName = [&](int fi) {
            const QString path = s.files.at(fi)->path;
            const QString base = path.section(QLatin1Char('/'), -1);
            return baseCount.value(base) > 1 ? path : base;
        };
        QVector<QPair<QPair<int, int>, int>> v;
        for (auto it = links.cbegin(); it != links.cend(); ++it)
            v.append({it.key(), it.value()});
        std::sort(v.begin(), v.end(), [](const auto &x, const auto &y) { return x.second != y.second ? x.second > y.second : x.first < y.first; });
        out << QString() << QStringLiteral("How they connect (A → B: A uses B):");
        for (const auto &[pair, n] : v.mid(0, 12))
            out << QStringLiteral("   %1 → %2 (%3)").arg(shortName(pair.first), shortName(pair.second)).arg(n);
    }
    out << QString() << QStringLiteral("The code itself: code_search \"%1\". One file's neighbours: code_map <file>.").arg(query);
    return out.join(QLatin1Char('\n'));
}

// The project map at the head of a new conversation (like graft's session-start orientation): the main directories,
// their most-used files and what the top one does. Built from the disk cache when nothing is in memory yet; empty for a
// tree never indexed (indexing starts, for the next conversation).
QString CodeIndex::orientation(const QString &cwd)
{
    const QString root = treeRootFor(cwd);
    if (root.isEmpty())
        return {};
    const SnapPtr snap = snapshotNow(root);
    if (!snap || snap->files.isEmpty())
        return {};
    const Snapshot &s = *snap;
    const auto pit = m_projects.constFind(tree(root).project);
    QStringList out;
    out << QStringLiteral("# Project map\n%1: %2 files (%3). The main directories and their most-used files, from the code index "
                          "(code_map <directory> lists one; code_map query \"<feature>\" finds a feature's files):")
               .arg(QFileInfo(s.root).fileName()).arg(s.files.size()).arg(languageMix(s));
    if (!s.repos.isEmpty())
        out << QStringLiteral("A folder of %1 git repositories: %2. code_search, find_references and code_map take repos: [names] to "
                              "look in some of them only; code_map <repository> maps one.")
                   .arg(s.repos.size()).arg(repoList(s, 40));
    qsizetype size = out.join(QLatin1Char('\n')).size();
    const auto dirs = overviewDirs(s);
    int shown = 0, skipped = 0;
    for (const auto &[d, files] : dirs) {
        if (d.startsWith(QLatin1Char('.')) && d != QLatin1String(".")) {
            ++skipped; // .github/, .claude/: settings, not the code
            continue;
        }
        const QString name = d == QLatin1String(".") ? QStringLiteral("(root)") : d + QLatin1Char('/');
        QString line;
        if (d != QLatin1String(".") && vendoredPath(d + QLatin1Char('/'))) {
            line = QStringLiteral("- %1 (%2 files, vendored)").arg(name).arg(files.size());
        } else {
            QStringList hubs;
            for (int f : files.mid(0, 3)) {
                const QString path = s.files.at(f)->path;
                hubs << (d == QLatin1String(".") ? path : path.mid(d.size() + 1));
            }
            line = QStringLiteral("- %1 (%2 file%3): %4").arg(name).arg(files.size()).arg(files.size() == 1 ? QString() : QStringLiteral("s"))
                       .arg(hubs.join(QStringLiteral(", ")));
            const QString sum = pit == m_projects.cend() ? QString() : pit->summaries.value(s.files.at(files.first())->path).text;
            if (!sum.isEmpty())
                line += QStringLiteral(" — %1: %2").arg(hubs.first(), firstSentence(sum, 90));
        }
        if (size + line.size() > 2000)
            break;
        out << line;
        size += line.size() + 1;
        ++shown;
    }
    if (shown + skipped < dirs.size())
        out << QStringLiteral("- … %1 more directories").arg(dirs.size() - shown - skipped);
    return out.join(QLatin1Char('\n'));
}

CodeIndex::SnapPtr CodeIndex::snapshotNow(const QString &treeRoot)
{
    Tree &t = tree(treeRoot);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (t.snap) {
        if (!t.running && now - t.checkedMs > 5000)
            withFresh(treeRoot, [](SnapPtr) {}); // edits since: for the tools, this map can be a little behind
        return t.snap;
    }
    // Not in memory: load it (from the disk cache when there is one) off the main thread, and go on without it.
    // Loading it here blocked the server, and every window waiting on it, for about 1 s for a worktree, 12-18 s for
    // a big repository and minutes for a folder of repositories.
    withFresh(treeRoot, [](SnapPtr) {});
    return {};
}

// A boxed agent names files as its box sees them (Agent::box): an absolute path (or ~/…) becomes the host's, a relative
// one stays relative (to its cwd or the tree root, both host paths) unless `..` takes it up: then it is resolved from its
// cwd. A path that leads out of the box's folders is refused: the host's files are none of the box's business.
// False with *error then.
static bool hostArgs(const Boxes *boxes, const Agent *caller, QJsonObject *args, QString *error)
{
    const QString box = caller->box();
    const auto map = [&](const QString &argIn, QString *out) {
        QString arg = argIn.trimmed();
        *out = arg;
        if (arg.isEmpty() || arg == QLatin1String("/")) // "/": code_map's whole project
            return true;
        if (arg == QLatin1String("~") || arg.startsWith(QLatin1String("~/")))
            arg = QDir::homePath() + arg.mid(1); // the box's home is at the user's home path
        if (QDir::isAbsolutePath(arg)) {
            const QString host = boxes->hostPath(box, arg);
            *out = host;
            return !host.isEmpty() && !BoxFs::pathIn(boxes->boxDirFor(box, host), host).isEmpty();
        }
        if (!arg.split(QLatin1Char('/')).contains(QLatin1String("..")))
            return true;
        *out = BoxFs::pathIn(boxes->boxDirFor(box, caller->cwd()), arg, caller->cwd());
        return !out->isEmpty();
    };
    QString mapped;
    if (args->value(QStringLiteral("path")).isString()) {
        if (!map(args->value(QStringLiteral("path")).toString(), &mapped)) {
            *error = QStringLiteral("%1 is outside your box's folders.").arg(args->value(QStringLiteral("path")).toString());
            return false;
        }
        args->insert(QStringLiteral("path"), mapped);
    }
    if (args->value(QStringLiteral("paths")).isArray()) {
        QJsonArray paths;
        for (const QJsonValue &v : args->value(QStringLiteral("paths")).toArray()) {
            if (!map(v.toString(), &mapped)) {
                *error = QStringLiteral("%1 is outside your box's folders.").arg(v.toString());
                return false;
            }
            paths << mapped;
        }
        args->insert(QStringLiteral("paths"), paths);
    }
    return true;
}

void CodeIndex::callTool(Agent *caller, const QString &toolIn, const QJsonObject &argsIn, std::function<void(bool, const QString &)> done)
{
    const QString tool = toolIn.startsWith(QLatin1String("mcp__orchestrator__")) ? toolIn.mid(19) : toolIn;
    const QString root = caller ? treeRootFor(caller->cwd()) : QString();
    if (root.isEmpty()) {
        done(false, QStringLiteral("There is no code index here: the working directory isn't inside a git work tree or a folder of repositories."));
        return;
    }
    QJsonObject args = argsIn;
    QString refused;
    if (!caller->box().isEmpty() && !hostArgs(m_app->boxes(), caller, &args, &refused)) {
        done(false, refused);
        return;
    }
    if (tool == QLatin1String("ask_files")) {
        toolAskFiles(caller, root, args, done);
        return;
    }
    QPointer<Agent> guard(caller);
    const QString cwd = caller->cwd();
    withFresh(root, [this, guard, tool, args, done, root, cwd](SnapPtr snap) {
        if (!snap) {
            done(false, QStringLiteral("The code index of %1 couldn't be built.").arg(root));
            return;
        }
        const Snapshot &s = *snap;
        const QString proj = tree(root).project;
        QStringList covered;
        QString error, body;
        if (tool == QLatin1String("code_search")) {
            body = toolSearch(proj, s, args, guard, &covered, &error);
        } else if (tool == QLatin1String("file_outline")) {
            const int f = findFile(s, cwd, args.value(QStringLiteral("path")).toString(), &error);
            if (f >= 0)
                body = toolOutline(proj, s, s.files.at(f)->path, &covered, &error);
        } else if (tool == QLatin1String("find_references")) {
            body = toolReferences(proj, s, args, &covered, &error);
        } else if (tool == QLatin1String("code_map")) {
            body = mapTool(proj, s, cwd, args, &covered, &error);
        } else {
            error = QStringLiteral("Unknown code index tool %1").arg(tool);
        }
        if (body.isEmpty()) {
            done(false, error.isEmpty() ? QStringLiteral("No result.") : error);
            return;
        }
        done(true, finishAnswer(proj, s, tool, guard, body, covered));
    });
}

// ---------------------------------------------------------------------------
// ask_files: the cheap model reads files the agent hasn't loaded
// ---------------------------------------------------------------------------

// Everything the cheap model writes is read by agents at full price: dense facts, no padding.
static const char *kAskSystem =
    "You answer a coding agent's question about source files it has not read. Use only the files given. Every word costs "
    "the reader tokens: give all the facts, in as few words as possible. Answer first, then evidence as path:line "
    "references (quote a line only when the wording matters). Terse bullets or fragments are fine. No preamble, no "
    "restating the question, no headings, no closing summary, no hedging. If the files don't answer it, say so in one "
    "line and, if they point elsewhere, where to look. Usually under 120 words.";

void CodeIndex::toolAskFiles(Agent *caller, const QString &root, const QJsonObject &args, std::function<void(bool, const QString &)> done)
{
    QStringList paths;
    for (const QJsonValue &v : args.value(QStringLiteral("paths")).toArray())
        if (!v.toString().trimmed().isEmpty())
            paths << v.toString().trimmed();
    if (paths.isEmpty() && !args.value(QStringLiteral("path")).toString().trimmed().isEmpty())
        paths << args.value(QStringLiteral("path")).toString().trimmed();
    const QString question = args.value(QStringLiteral("question")).toString().trimmed();
    if (paths.isEmpty() || question.isEmpty()) {
        done(false, QStringLiteral("Give paths (the files to read) and a question."));
        return;
    }
    if (paths.size() > 8) {
        done(false, QStringLiteral("At most 8 files per question."));
        return;
    }
    const QString cwd = caller->cwd();
    const QHash<QString, QDateTime> loaded = loadedFiles(caller, m_app->boxes());
    QStringList errors, already;
    struct In {
        QString abs, rel;
        QString text;
        qint64 size;
    };
    QList<In> files;
    for (const QString &p : std::as_const(paths)) {
        QString abs = p.startsWith(QLatin1String("~/")) ? QDir::homePath() + p.mid(1) : p;
        if (QFileInfo(abs).isRelative()) {
            const QString viaCwd = QDir::cleanPath(cwd + QLatin1Char('/') + abs);
            abs = BoxFs::isFile(viaCwd) ? viaCwd : QDir::cleanPath(root + QLatin1Char('/') + abs);
        }
        abs = QDir::cleanPath(abs);
        // BoxFs: a box's file beneath its folder only (a link out of it or a FIFO is no file here); a boxed caller's
        // never outside its box's folders, whatever the tree.
        QFile f;
        const QString boxDir = caller->box().isEmpty() ? QString() : m_app->boxes()->boxDirFor(caller->box(), abs);
        if (!abs.startsWith(root + QLatin1Char('/')) || !BoxFs::isFile(abs) || (!caller->box().isEmpty() && boxDir.isEmpty())) {
            errors << QStringLiteral("%1: not a file in %2").arg(p, root);
            continue;
        }
        if (!(boxDir.isEmpty() ? BoxFs::openRead(abs, &f) : BoxFs::openReadIn(boxDir, abs, &f))) {
            errors << QStringLiteral("%1: can't read it").arg(p);
            continue;
        }
        const auto lit = loaded.constFind(abs);
        if (lit != loaded.cend() && lit.value().isValid() && f.fileTime(QFileDevice::FileModificationTime) <= lit.value()) {
            already << abs.mid(root.size() + 1);
            continue;
        }
        const QByteArray bytes = f.read(400 * 1024);
        if (bytes.left(8000).contains('\0')) {
            errors << QStringLiteral("%1: binary file").arg(p);
            continue;
        }
        files.append({abs, abs.mid(root.size() + 1), QString::fromUtf8(bytes), f.size()});
    }
    const QString projectRoot = projectKey(root);
    const QString alreadyNote = already.isEmpty() ? QString()
                                                  : QStringLiteral("Already in your context (read in this conversation, unchanged since), so not sent: %1 — answer from it.")
                                                        .arg(already.join(QStringLiteral(", ")));
    if (files.isEmpty()) {
        if (!already.isEmpty()) {
            noteSavings(projectRoot, QStringLiteral("ask_files"), caller, 0, 0, 0);
            done(true, alreadyNote + (errors.isEmpty() ? QString() : QStringLiteral("\n") + errors.join(QLatin1Char('\n'))));
        } else {
            done(false, errors.join(QLatin1Char('\n')));
        }
        return;
    }
    // Line-numbered, so the answer can cite lines. ~200k characters at most.
    QString prompt = QStringLiteral("Question: %1\n\n").arg(question);
    qint64 budget = 200000;
    qint64 baseline = 0;
    for (const In &in : std::as_const(files)) {
        baseline += in.size;
        QStringList lines = in.text.split(QLatin1Char('\n'));
        QString body;
        int n = 0;
        for (const QString &l : std::as_const(lines)) {
            ++n;
            const QString row = QStringLiteral("%1 %2\n").arg(n, 5).arg(l);
            if (body.size() + row.size() > budget) {
                body += QStringLiteral("… (truncated at line %1 of %2)\n").arg(n - 1).arg(lines.size());
                break;
            }
            body += row;
        }
        budget = std::max<qint64>(20000, budget - body.size());
        prompt += QStringLiteral("=== %1 (%2 lines) ===\n%3\n").arg(in.rel).arg(lines.size()).arg(body);
    }
    prompt += QStringLiteral("\nQuestion again: %1\n").arg(question);

    const QString eng = engine();
    const QString mdl = model();
    const QString program = eng == QLatin1String("cmd") ? m_app->cmdPath() : m_app->claudePath();
    QPointer<Agent> guard(caller);
    const QString agentId = caller->id();
    QStringList rels;
    for (const In &in : std::as_const(files))
        rels << in.rel;
    // In the caller's basebox box, if it has one (with basebox, nothing runs on the host).
    CheapModel::runInBox(caller->box(), this, eng, program, mdl, QString::fromLatin1(kAskSystem), prompt, 180000,
                    [this, guard, agentId, projectRoot, baseline, rels, errors, alreadyNote, eng, mdl, done](const CheapModel::Result &r) {
        Project &p = project(projectRoot);
        p.askSpend.tokens += r.inputTokens + r.outputTokens;
        p.askSpend.usd += r.costUsd;
        p.askSpend.calls += 1;
        Tally &t = p.askSpendByAgent[agentId];
        t.tokens += r.inputTokens + r.outputTokens;
        t.usd += r.costUsd;
        t.calls += 1;
        scheduleSave(projectRoot);
        notifyProjects();
        if (!r.ok) {
            done(false, QStringLiteral("The cheap model (%1 %2) couldn't answer: %3. Read the file%4 yourself.")
                            .arg(eng == QLatin1String("cmd") ? QStringLiteral("Command Code") : QStringLiteral("Claude Code"), mdl, r.error,
                                 rels.size() == 1 ? QString() : QStringLiteral("s")));
            return;
        }
        QString body = r.text.trimmed();
        body += QStringLiteral("\n\n(answered by %1 from %2; read a file yourself before editing it)").arg(mdl, rels.join(QStringLiteral(", ")));
        if (!alreadyNote.isEmpty())
            body += QLatin1Char('\n') + alreadyNote;
        if (!errors.isEmpty())
            body += QLatin1Char('\n') + errors.join(QLatin1Char('\n'));
        noteSavings(projectRoot, QStringLiteral("ask_files"), guard, baseline, int(rels.size()), body.size());
        done(true, body);
    });
}

// ---------------------------------------------------------------------------
// Summaries
// ---------------------------------------------------------------------------

static const char *kSummarySystem =
    "You write a code index for coding agents, who read it at full price: every fact, as few words as possible. "
    "Reply with one JSON object only: no prose, no code fences.";

// The prompt for a batch of files; `parses` gives each file's definitions (with line numbers matching `contents`).
static QString summaryPrompt(const QList<QPair<QString, QString>> &contents, const QHash<QString, CodeParse::FileParse> &parses)
{
    QString p = QStringLiteral(
        "For each file below write:\n"
        "- \"summary\": at most 3 short sentences, under ~60 words: what the file is for, its main responsibilities, what it connects to. "
        "Dense and specific: names, mechanisms, numbers. No filler (\"This file\", \"is responsible for\", \"provides "
        "functionality\", \"various\"), nothing obvious from the path or the names.\n"
        "- \"symbols\": for each listed definition worth describing (skip trivial getters, setters and one-liners), "
        "{\"name\": its name exactly as listed, \"about\": what it does and why, verb first, at most ~15 words (\"Parses the "
        "/usage panel into plan, percent used and reset times\"), \"crux\": \"start-end\" — the 2 to 8 line numbers that show "
        "the heart of it, or \"\" if nothing stands out}.\n"
        "Reply as {\"files\":[{\"path\":\"…\",\"summary\":\"…\",\"symbols\":[…]}]} with one entry per file.\n");
    for (const auto &c : contents) {
        const CodeParse::FileParse &fp = parses.value(c.first);
        QStringList defs;
        QVector<int> order;
        for (int i = 0; i < fp.symbols.size(); ++i)
            order << i;
        // the 60 largest definitions, listed in source order
        if (order.size() > 60) {
            std::sort(order.begin(), order.end(), [&fp](int a, int b) {
                return fp.symbols.at(a).endLine - fp.symbols.at(a).line > fp.symbols.at(b).endLine - fp.symbols.at(b).line;
            });
            order.resize(60);
            std::sort(order.begin(), order.end());
        }
        for (int i : std::as_const(order)) {
            const CodeParse::Symbol &s = fp.symbols.at(i);
            defs << QStringLiteral("%1 %2 %3").arg(spanText(s), s.kind, s.name);
        }
        const QStringList lines = c.second.split(QLatin1Char('\n'));
        p += QStringLiteral("\n=== %1 (%2, %3 lines) ===\n").arg(c.first, CodeParse::languageName(fp.lang)).arg(lines.size());
        if (!defs.isEmpty())
            p += QStringLiteral("Definitions: ") + defs.join(QStringLiteral("; ")) + QLatin1Char('\n');
        int n = 0;
        for (const QString &l : lines)
            p += QStringLiteral("%1 %2\n").arg(++n, 4).arg(l);
    }
    return p;
}

void CodeIndex::enqueue(Project &p, const QString &treeRoot, const QString &path, bool front)
{
    if (p.queued.contains(path) || p.inFlight.contains(path))
        return;
    p.queued.insert(path);
    if (front)
        p.queue.prepend({treeRoot, path, 0});
    else
        p.queue.append({treeRoot, path, 0});
}

QVariantMap CodeIndex::estimate(const QString &projectRoot, bool all)
{
    const QString root = treeRootFor(projectRoot);
    const auto tit = m_trees.constFind(root);
    if (root.isEmpty() || tit == m_trees.cend() || !tit->snap)
        return {{QStringLiteral("indexed"), false}};
    const Project &p = project(projectRoot);
    const int threshold = bigChangePercent();
    qint64 chars = 0;
    int files = 0;
    for (const auto &f : tit->snap->files) {
        if (!summarizable(f->parse, f->path))
            continue;
        const auto sit = p.summaries.constFind(f->path);
        const bool need = all || sit == p.summaries.cend()
                          || (sit->hash != f->hash && CodeParse::changeRatio(sit->lines, f->parse.lineHashes) * 100 >= threshold);
        if (!need)
            continue;
        ++files;
        chars += std::min<qint64>(f->size, 60000);
    }
    const int calls = files == 0 ? 0 : std::max(1, int(std::ceil(chars / 24000.0)));
    // line numbers and the definition lists add ~15%; Claude Code's own overhead is ~600 tokens a call
    const qint64 tokens = qRound64(chars / 4.0 * 1.15) + calls * (engine() == QLatin1String("cmd") ? 7000 : 600) + files * 120;
    return {{QStringLiteral("indexed"), true}, {QStringLiteral("files"), files}, {QStringLiteral("chars"), double(chars)},
            {QStringLiteral("tokens"), double(tokens)}, {QStringLiteral("calls"), calls}};
}

void CodeIndex::summarize(const QString &projectRoot, bool all)
{
    const QString root = treeRootFor(projectRoot);
    if (root.isEmpty())
        return;
    Project &p = project(projectRoot);
    p.autoOn = true;
    p.paused = false;
    p.error.clear();
    p.retryAt = {};
    p.consecutiveFailures = 0;
    p.failed.clear();
    p.runStarted = QDateTime::currentDateTime();
    p.doneThisRun = 0;
    p.failedCallsThisRun = 0;
    scheduleSave(projectRoot);
    notifyProjects();
    withFresh(root, [this, projectRoot, root, all](SnapPtr s) {
        if (!s)
            return;
        Project &p = project(projectRoot);
        const int threshold = bigChangePercent();
        // the most-referenced files first: they matter most to searches
        QVector<int> order;
        for (int f = 0; f < s->files.size(); ++f)
            if (summarizable(s->files.at(f)->parse, s->files.at(f)->path))
                order << f;
        auto weight = [&s](int f) {
            int d = int(s->in.at(s->fileNode.at(f)).size());
            for (int si = 0; si < s->files.at(f)->parse.symbols.size(); ++si)
                d += int(s->in.at(s->symBase.at(f) + si).size());
            return d;
        };
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return weight(a) > weight(b); });
        for (int f : std::as_const(order)) {
            const CodeIx::File &file = *s->files.at(f);
            const auto sit = p.summaries.constFind(file.path);
            const bool need = all || sit == p.summaries.cend()
                              || (sit->hash != file.hash && CodeParse::changeRatio(sit->lines, file.parse.lineHashes) * 100 >= threshold);
            if (need)
                enqueue(p, root, file.path);
        }
        scheduleSave(projectRoot);
        notifyProjects();
        pump(projectRoot);
    });
}

void CodeIndex::stopSummaries(const QString &projectRoot)
{
    Project &p = project(projectRoot);
    p.autoOn = false;
    p.queue.clear();
    p.queued.clear();
    p.retryAt = {};
    p.consecutiveFailures = 0;
    scheduleSave(projectRoot);
    notifyProjects();
}

void CodeIndex::clearSummaries(const QString &projectRoot)
{
    Project &p = project(projectRoot);
    p.autoOn = false;
    p.paused = false;
    p.error.clear();
    p.queue.clear();
    p.queued.clear();
    p.summaries.clear();
    p.wordCache.clear();
    scheduleSave(projectRoot);
    notifyProjects();
    emit graphChanged(projectRoot);
}

void CodeIndex::pump(const QString &projectRoot)
{
    Project &p = project(projectRoot);
    if (p.paused)
        return;
    // backing off after failed calls: try again later, by itself
    const QDateTime now = QDateTime::currentDateTime();
    if (p.retryAt.isValid() && now < p.retryAt) {
        if (!p.retryScheduled) {
            p.retryScheduled = true;
            QTimer::singleShot(std::max<qint64>(1000, now.msecsTo(p.retryAt)), this, [this, projectRoot] {
                Project &p = project(projectRoot);
                p.retryScheduled = false;
                pump(projectRoot);
            });
        }
        return;
    }
    // after failures, one call at a time until one works
    const int parallel = p.consecutiveFailures > 0 ? 1 : qBound(1, m_app->setting(QStringLiteral("codeIndex/parallel"), 4).toInt(), 8);
    while (p.running < parallel && !p.queue.isEmpty()) {
        QList<Job> batch;
        qint64 chars = 0;
        QString tree;
        for (int i = 0; i < p.queue.size() && batch.size() < 8;) {
            const Job &j = p.queue.at(i);
            if (vendoredPath(j.path)) { // queued before vendored code was left out
                p.queued.remove(j.path);
                p.queue.removeAt(i);
                continue;
            }
            if ((!tree.isEmpty() && j.tree != tree) || (!batch.isEmpty() && j.alone)) {
                ++i;
                continue;
            }
            const qint64 size = std::max<qint64>(0, BoxFs::fileSize(j.tree + QLatin1Char('/') + j.path));
            if (!batch.isEmpty() && (chars + size > 24000 || size > 12000)) {
                ++i;
                continue;
            }
            tree = j.tree;
            chars += size;
            batch << j;
            p.queued.remove(j.path);
            p.queue.removeAt(i);
            if (chars > 24000 || batch.last().alone)
                break;
        }
        if (batch.isEmpty())
            break;
        runBatch(projectRoot, batch);
    }
    notifyProjects();
}

void CodeIndex::runBatch(const QString &projectRoot, const QList<Job> &batch)
{
    Project &p = project(projectRoot);
    QList<QPair<QString, QString>> contents;
    QHash<QString, CodeParse::FileParse> parses;
    QList<Job> jobs;
    for (const Job &j : batch) {
        // Only inside the tree; a box's file through BoxFs (beneath its folder: no link out of it, no FIFO to hang on).
        const QString tree = QDir::cleanPath(j.tree);
        const QString path = QDir::cleanPath(tree + QLatin1Char('/') + j.path);
        QFile f;
        if (!path.startsWith(tree + QLatin1Char('/')) || !BoxFs::openRead(path, &f))
            continue; // deleted meanwhile
        QString text = QString::fromUtf8(f.read(60000));
        text.remove(QLatin1Char('\r'));
        if (f.size() > 60000)
            text += QStringLiteral("\n… (file truncated here for the summary)");
        parses.insert(j.path, CodeParse::parse(j.path, text));
        contents.append({j.path, text});
        jobs << j;
        p.inFlight.insert(j.path);
    }
    if (jobs.isEmpty())
        return;
    ++p.running;
    const int id = ++p.batchSeq;
    Batch running;
    running.started = QDateTime::currentDateTime();
    for (const Job &j : jobs)
        running.files << j.path;
    p.batches.insert(id, running);
    const QString prompt = summaryPrompt(contents, parses);
    const QString eng = engine();
    const QString mdl = model();
    const QString program = eng == QLatin1String("cmd") ? m_app->cmdPath() : m_app->claudePath();
    CheapModel::runInBox(m_app->boxes()->boxFor(projectRoot), this, eng, program, mdl, QString::fromLatin1(kSummarySystem), prompt, 300000,
                    [this, projectRoot, jobs, contents, mdl, id](const CheapModel::Result &r) {
        Project &p = project(projectRoot);
        p.summarySpend.tokens += r.inputTokens + r.outputTokens;
        p.summarySpend.usd += r.costUsd;
        p.summarySpend.calls += 1;
        if (!p.batches.contains(id))
            return; // abandoned by restartIndexing(): its files were queued again
        --p.running;
        p.batches.remove(id);
        for (const Job &j : jobs)
            p.inFlight.remove(j.path);
        QJsonObject reply;
        if (r.ok) {
            const qsizetype a = r.text.indexOf(QLatin1Char('{'));
            const qsizetype b = r.text.lastIndexOf(QLatin1Char('}'));
            if (a >= 0 && b > a)
                reply = QJsonDocument::fromJson(r.text.mid(a, b - a + 1).toUtf8()).object();
        }
        if (!r.ok || reply.isEmpty())
            qWarning("code index: summary call failed (%s, %d file(s), %lld ms): %s | %s", qPrintable(mdl), int(contents.size()), r.ms,
                     qPrintable(r.error), qPrintable(r.text.left(300)));
        QHash<QString, QJsonObject> byPath;
        for (const QJsonValue &v : reply.value(QStringLiteral("files")).toArray()) {
            const QJsonObject o = v.toObject();
            byPath.insert(o.value(QStringLiteral("path")).toString().trimmed(), o);
        }
        QSet<QString> stored;
        for (const auto &c : contents) {
            QJsonObject o = byPath.value(c.first);
            if (o.isEmpty() && contents.size() == 1 && byPath.size() == 1)
                o = byPath.cbegin().value(); // one file: whatever path it echoed
            if (o.isEmpty())
                for (auto it = byPath.cbegin(); it != byPath.cend() && o.isEmpty(); ++it)
                    if (!it.key().isEmpty() && (c.first.endsWith(it.key()) || it.key().endsWith(c.first)))
                        o = it.value();
            const QString text = o.value(QStringLiteral("summary")).toString().trimmed();
            if (text.isEmpty())
                continue;
            Summary sum;
            sum.text = text;
            sum.model = mdl;
            sum.at = QDateTime::currentDateTime();
            sum.lines = CodeParse::lineHashes(c.second);
            sum.hash = QString::fromLatin1(hashing::sha1(c.second.toUtf8()).toHex().left(16));
            const QStringList lines = c.second.split(QLatin1Char('\n'));
            for (const QJsonValue &sv : o.value(QStringLiteral("symbols")).toArray()) {
                const QJsonObject so = sv.toObject();
                const QString name = so.value(QStringLiteral("name")).toString().trimmed();
                const QString about = so.value(QStringLiteral("about")).toString().trimmed();
                if (name.isEmpty() || about.isEmpty())
                    continue;
                SymNote note;
                note.about = about;
                static const QRegularExpression range(QStringLiteral("^\\s*L?(\\d+)\\s*[-–]\\s*L?(\\d+)\\s*$"));
                const QRegularExpressionMatch m = range.match(so.value(QStringLiteral("crux")).toVariant().toString());
                if (m.hasMatch()) {
                    // a range longer than asked for: its first ten lines
                    const int a = m.captured(1).toInt(), b = std::min({m.captured(2).toInt(), m.captured(1).toInt() + 9, int(lines.size())});
                    if (a >= 1 && b >= a)
                        note.crux = lines.mid(a - 1, b - a + 1).join(QLatin1Char('\n'));
                }
                sum.symbols.insert(name.section(QStringLiteral("::"), -1).section(QLatin1Char('.'), -1), note);
            }
            p.summaries.insert(c.first, sum);
            p.failed.remove(c.first);
            p.wordCache.remove(c.first);
            for (auto it = p.wordCache.begin(); it != p.wordCache.end();)
                it = it.key().startsWith(c.first + QLatin1Char('#')) ? p.wordCache.erase(it) : std::next(it);
            stored.insert(c.first);
            p.recent.prepend({c.first, sum.at});
        }
        while (p.recent.size() > 8)
            p.recent.removeLast();
        p.doneThisRun += int(stored.size());
        if (!stored.isEmpty()) {
            const double perFile = double(r.ms) / stored.size();
            p.msPerFile = p.msPerFile <= 0 ? perFile : p.msPerFile * 0.8 + perFile * 0.2;
        }

        const QDateTime now = QDateTime::currentDateTime();
        if (!r.ok && r.limited) {
            // a usage limit: stop calling until the user starts it again
            p.paused = true;
            p.error = QStringLiteral("Paused at %1: %2").arg(now.toString(QStringLiteral("HH:mm")), AgentUtil::truncate(r.error, 200));
            for (const Job &j : jobs)
                enqueue(p, j.tree, j.path, true);
        } else if (!r.ok) {
            // The call itself failed (CLI missing or updating, API down, timeout): nothing is the files' fault. Keep
            // them, and back off — 30 s, 1, 2, 4 … 15 min — instead of burning through the queue.
            ++p.consecutiveFailures;
            ++p.failedCallsThisRun;
            for (auto it = jobs.crbegin(); it != jobs.crend(); ++it)
                enqueue(p, it->tree, it->path, true);
            const int delay = int(std::min<qint64>(900, qint64(30) << std::min(5, p.consecutiveFailures - 1)));
            p.retryAt = now.addSecs(delay);
            p.error = QStringLiteral("%1 at %2: %3 — trying again at %4").arg(p.consecutiveFailures > 1 ? QStringLiteral("%1 calls failed in a row, the last").arg(p.consecutiveFailures) : QStringLiteral("A call failed"),
                                                                            now.toString(QStringLiteral("HH:mm")), AgentUtil::truncate(r.error, 160),
                                                                            p.retryAt.toString(QStringLiteral("HH:mm:ss")));
        } else {
            p.consecutiveFailures = 0;
            p.retryAt = {};
            if (stored.size() < contents.size()) {
                // the reply didn't cover every file: those once more, each in a call of its own; then give up on them
                for (const Job &j : jobs) {
                    if (stored.contains(j.path))
                        continue;
                    if (j.attempts == 0) {
                        if (!p.queued.contains(j.path)) {
                            p.queue.append({j.tree, j.path, 1, true});
                            p.queued.insert(j.path);
                        }
                    } else {
                        p.failed.insert(j.path, reply.isEmpty() ? QStringLiteral("the reply wasn't valid JSON") : QStringLiteral("the reply had no summary for it"));
                    }
                }
            }
        }
        scheduleSave(projectRoot);
        notifyProjects();
        emit graphChanged(projectRoot);
        pump(projectRoot);
    });
}

void CodeIndex::resumeSummaries(const QString &projectRoot)
{
    Project &p = project(projectRoot);
    p.paused = false;
    p.retryAt = {};
    p.consecutiveFailures = 0;
    p.error.clear();
    scheduleSave(projectRoot);
    notifyProjects();
    pump(projectRoot);
}

void CodeIndex::retryFailed(const QString &projectRoot)
{
    const QString root = treeRootFor(projectRoot);
    Project &p = project(projectRoot);
    const QStringList paths = p.failed.keys();
    p.failed.clear();
    for (const QString &path : paths)
        if (!p.queued.contains(path) && !p.inFlight.contains(path)) {
            p.queue.append({root, path, 0, true});
            p.queued.insert(path);
        }
    resumeSummaries(projectRoot);
}

void CodeIndex::checkBigChanges(const QString &treeRoot, const QStringList &paths, const SnapPtr &before, const SnapPtr &after)
{
    if (!after)
        return;
    const QString projectRoot = tree(treeRoot).project;
    Project &p = project(projectRoot);
    if (!p.autoOn || p.paused)
        return;
    const int threshold = bigChangePercent();
    bool added = false;
    for (const QString &rel : paths) {
        const int f = after->fileIndex.value(rel, -1);
        if (f < 0)
            continue;
        const CodeIx::File &file = *after->files.at(f);
        if (!summarizable(file.parse, file.path))
            continue;
        const auto sit = p.summaries.constFind(rel);
        double ratio = 1.0;
        int changed = int(file.parse.lineHashes.size());
        if (sit != p.summaries.cend()) {
            if (sit->hash == file.hash)
                continue;
            ratio = CodeParse::changeRatio(sit->lines, file.parse.lineHashes);
            changed = CodeParse::changedLines(sit->lines, file.parse.lineHashes);
        } else if (before) {
            const int old = before->fileIndex.value(rel, -1);
            if (old >= 0) {
                ratio = CodeParse::changeRatio(before->files.at(old)->parse.lineHashes, file.parse.lineHashes);
                changed = CodeParse::changedLines(before->files.at(old)->parse.lineHashes, file.parse.lineHashes);
            }
        }
        if (ratio * 100 >= threshold && changed >= 8) {
            enqueue(p, treeRoot, rel);
            added = true;
        }
    }
    if (added) {
        scheduleSave(projectRoot);
        pump(projectRoot);
    }
}

// ---------------------------------------------------------------------------
// Agents
// ---------------------------------------------------------------------------

void CodeIndex::agentStatusChanged(Agent *a)
{
    const bool busyNow = a->isBusy();
    const bool was = m_wasBusy.value(a->id(), false);
    m_wasBusy.insert(a->id(), busyNow);
    const qsizetype count = a->transcript()->items().size();
    if (!m_seenItems.contains(a->id()) || m_seenItems.value(a->id()) > count)
        m_seenItems.insert(a->id(), int(count)); // edits from before we watched (or a cleared / rewound transcript) are old news
    if (busyNow || !was)
        return;
    // The turn is over: which files did it edit or write?
    const auto &items = a->transcript()->items();
    const int from = m_seenItems.value(a->id());
    m_seenItems.insert(a->id(), int(items.size()));
    QHash<QString, QStringList> byTree;
    for (int i = from; i < items.size(); ++i) {
        const TranscriptItem &it = items.at(i);
        if (it.kind != QLatin1String("tool") || (it.toolKind != QLatin1String("edit") && it.toolKind != QLatin1String("write"))
            || it.toolStatus == QLatin1String("error") || it.toolStatus == QLatin1String("denied"))
            continue;
        QString path;
        for (const char *k : {"file_path", "path", "filePath", "notebook_path"}) {
            path = it.toolDetail.value(QLatin1String(k)).toString();
            if (!path.isEmpty())
                break;
        }
        if (path.isEmpty())
            continue;
        if (QFileInfo(path).isRelative())
            path = a->cwd() + QLatin1Char('/') + path;
        else if (!a->box().isEmpty())
            path = m_app->boxes()->hostPath(a->box(), path); // as its box sees it
        path = QDir::cleanPath(path);
        if (path.isEmpty() || (!a->box().isEmpty() && m_app->boxes()->boxDirFor(a->box(), path).isEmpty()))
            continue; // a boxed agent's edits are in its box's folders (its transcript is the box's word)
        const QString root = treeRootFor(QFileInfo(path).path());
        if (!root.isEmpty()) {
            const QString rel = path.mid(root.size() + 1);
            if (!byTree[root].contains(rel))
                byTree[root] << rel;
        }
        // a folder of repositories around it is a tree of its own
        for (const Tree &t : std::as_const(m_trees))
            if (t.root != root && t.snap && !t.snap->repos.isEmpty() && path.startsWith(t.root + QLatin1Char('/'))) {
                const QString rel = path.mid(t.root.size() + 1);
                if (!byTree[t.root].contains(rel))
                    byTree[t.root] << rel;
            }
    }
    for (auto it = byTree.cbegin(); it != byTree.cend(); ++it) {
        const QString root = it.key();
        const bool known = m_trees.contains(root);
        const QString projectRoot = projectKey(root);
        const bool summaries = project(projectRoot).autoOn;
        if (!known && !summaries)
            continue; // nobody uses this tree's index yet: it's built when asked
        const SnapPtr before = known ? m_trees.value(root).snap : SnapPtr();
        const QStringList rels = it.value();
        withFresh(root, [this, root, rels, before](SnapPtr after) { checkBigChanges(root, rels, before, after); }, true);
    }
}

void CodeIndex::agentRemoved(const QString &agentId)
{
    m_seenItems.remove(agentId);
    m_wasBusy.remove(agentId);
    notifyProjects();
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

QString CodeIndex::runToolSync(const QString &cwd, const QString &tool, const QJsonObject &args, bool *ok, int timeoutMs)
{
    const QString root = treeRootFor(cwd);
    bool done = false;
    bool good = false;
    QString text;
    if (root.isEmpty()) {
        if (ok)
            *ok = false;
        return QStringLiteral("no work tree");
    }
    withFresh(root, [&](SnapPtr snap) {
        done = true;
        if (!snap)
            return;
        const Snapshot &s = *snap;
        const QString proj = tree(root).project;
        QStringList covered;
        QString error, body;
        if (tool == QLatin1String("code_search"))
            body = toolSearch(proj, s, args, nullptr, &covered, &error);
        else if (tool == QLatin1String("file_outline")) {
            const int f = findFile(s, cwd, args.value(QStringLiteral("path")).toString(), &error);
            if (f >= 0)
                body = toolOutline(proj, s, s.files.at(f)->path, &covered, &error);
        } else if (tool == QLatin1String("find_references"))
            body = toolReferences(proj, s, args, &covered, &error);
        else if (tool == QLatin1String("code_map"))
            body = mapTool(proj, s, cwd, args, &covered, &error);
        good = !body.isEmpty();
        text = good ? finishAnswer(proj, s, tool, nullptr, body, covered) : error;
    });
    QElapsedTimer t;
    t.start();
    while (!done && t.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    if (ok)
        *ok = good;
    return text;
}

// ---------------------------------------------------------------------------
// The Code map page
// ---------------------------------------------------------------------------

CodeIndex::SnapPtr CodeIndex::mainSnapshot(const QString &projectRoot, bool startIndexing)
{
    const QString root = treeRootFor(projectRoot);
    if (root.isEmpty())
        return {};
    const auto it = m_trees.constFind(root);
    if (it != m_trees.cend() && it->snap) {
        if (startIndexing && !it->running && QDateTime::currentMSecsSinceEpoch() - it->checkedMs > 5000)
            withFresh(root, [](SnapPtr) {}); // picks up edits; graphChanged follows if anything moved
        return it->snap;
    }
    if (startIndexing)
        withFresh(root, [](SnapPtr) {});
    return {};
}

// Group a file belongs to on the map: its top directory, one level deeper where one directory holds most files.
static QStringList fileGroups(const Snapshot &s)
{
    auto topOf = [](const QString &path, int levels) {
        const QStringList parts = path.split(QLatin1Char('/'));
        if (parts.size() <= 1)
            return QStringLiteral("(root)");
        return parts.mid(0, std::min(levels, int(parts.size()) - 1)).join(QLatin1Char('/'));
    };
    QStringList out;
    QVector<int> level(s.files.size(), 1);
    for (const auto &f : s.files)
        out << topOf(f->path, 1);
    // a directory with many files splits into its subdirectories (up to three levels deep)
    for (int pass = 0; pass < 2; ++pass) {
        QHash<QString, int> counts;
        for (const QString &g : std::as_const(out))
            ++counts[g];
        for (int i = 0; i < out.size(); ++i)
            if (out.at(i) != QLatin1String("(root)") && counts.value(out.at(i)) > std::max<qsizetype>(40, s.files.size() / 8)) {
                const QString deeper = topOf(s.files.at(i)->path, level.at(i) + 1);
                if (deeper != out.at(i)) {
                    out[i] = deeper;
                    ++level[i];
                }
            }
    }
    return out;
}

// Two levels, so directories read as places: each group (directory) is a circle sized by its file count, packed
// so that groups that use each other sit close; inside its circle, a group's files are laid out by Fruchterman–
// Reingold on the links among them, nudged towards the groups they link to. Deterministic (seeded by paths).
// Coordinates end up in a 1000×1000 box; gcx/gcy/gr are the circles.
static void clusterLayout(int n, const QVector<QPair<int, int>> &edges, const QVector<double> &weights, const QVector<int> &group, int nGroups,
                          const QVector<quint32> &seeds, QVector<double> &x, QVector<double> &y, QVector<double> &gcx, QVector<double> &gcy,
                          QVector<double> &gr)
{
    x.resize(n);
    y.resize(n);
    gcx.resize(nGroups);
    gcy.resize(nGroups);
    gr.resize(nGroups);
    if (n == 0)
        return;
    QVector<int> count(nGroups, 0);
    for (int g : group)
        ++count[g];
    for (int g = 0; g < nGroups; ++g)
        gr[g] = 13.0 * std::sqrt(double(std::max(1, count.at(g)))) + 9;
    // group-to-group link weights
    QHash<QPair<int, int>, double> gw;
    double gwMax = 0;
    for (int e = 0; e < edges.size(); ++e) {
        const int a = group.at(edges.at(e).first), b = group.at(edges.at(e).second);
        if (a == b)
            continue;
        double &w = gw[{std::min(a, b), std::max(a, b)}];
        w += weights.at(e);
        gwMax = std::max(gwMax, w);
    }
    // groups: biggest in the middle, the rest on a spiral, then relax (no overlap, linked groups closer)
    QVector<int> order(nGroups);
    for (int g = 0; g < nGroups; ++g)
        order[g] = g;
    std::sort(order.begin(), order.end(), [&count](int a, int b) { return count.at(a) > count.at(b); });
    for (int i = 0; i < nGroups; ++i) {
        const int g = order.at(i);
        const double a = i * 2.39996; // golden angle
        const double r = i == 0 ? 0 : 60 * std::sqrt(double(i)) + gr.at(order.at(0));
        gcx[g] = r * std::cos(a);
        gcy[g] = r * std::sin(a);
    }
    for (int it = 0; it < 400; ++it) {
        QVector<double> dx(nGroups, 0.0), dy(nGroups, 0.0);
        for (int a = 0; a < nGroups; ++a)
            for (int b = a + 1; b < nGroups; ++b) {
                double ddx = gcx.at(a) - gcx.at(b), ddy = gcy.at(a) - gcy.at(b);
                double d = std::sqrt(ddx * ddx + ddy * ddy);
                if (d < 0.01) {
                    ddx = 0.01 * (a - b);
                    ddy = 0.01;
                    d = std::sqrt(ddx * ddx + ddy * ddy);
                }
                const double minD = gr.at(a) + gr.at(b) + 14;
                if (d < minD) { // overlap: push apart, smaller ones move more
                    const double push = (minD - d) / d * 0.5;
                    const double wa = gr.at(b) / (gr.at(a) + gr.at(b)), wb = 1 - wa;
                    dx[a] += ddx * push * wa * 2;
                    dy[a] += ddy * push * wa * 2;
                    dx[b] -= ddx * push * wb * 2;
                    dy[b] -= ddy * push * wb * 2;
                }
                const double w = gwMax > 0 ? gw.value({a, b}) / gwMax : 0;
                if (w > 0 && d > minD) { // linked: pull together
                    const double pull = 0.02 * (0.3 + w) * (d - minD) / d;
                    dx[a] -= ddx * pull;
                    dy[a] -= ddy * pull;
                    dx[b] += ddx * pull;
                    dy[b] += ddy * pull;
                }
            }
        for (int g = 0; g < nGroups; ++g) {
            dx[g] -= gcx.at(g) * 0.004; // gravity
            dy[g] -= gcy.at(g) * 0.004;
            gcx[g] += dx.at(g);
            gcy[g] += dy.at(g);
        }
    }
    for (int it = 0; it < 300; ++it) { // then nothing may overlap
        bool moved = false;
        for (int a = 0; a < nGroups; ++a)
            for (int b = a + 1; b < nGroups; ++b) {
                double ddx = gcx.at(a) - gcx.at(b), ddy = gcy.at(a) - gcy.at(b);
                const double d = std::max(0.01, std::sqrt(ddx * ddx + ddy * ddy));
                const double minD = gr.at(a) + gr.at(b) + 12;
                if (d >= minD)
                    continue;
                moved = true;
                const double push = (minD - d) / d;
                const double wa = gr.at(b) / (gr.at(a) + gr.at(b)), wb = 1 - wa;
                gcx[a] += ddx * push * wa;
                gcy[a] += ddy * push * wa;
                gcx[b] -= ddx * push * wb;
                gcy[b] -= ddy * push * wb;
            }
        if (!moved)
            break;
    }
    // files inside their group's circle
    QVector<QVector<int>> members(nGroups);
    for (int i = 0; i < n; ++i)
        members[group.at(i)] << i;
    QVector<QVector<QPair<int, double>>> local(n);   // links within the group
    QVector<QVector<QPair<int, double>>> outward(n); // other groups it links to (group, weight)
    for (int e = 0; e < edges.size(); ++e) {
        const int a = edges.at(e).first, b = edges.at(e).second;
        if (group.at(a) == group.at(b)) {
            local[a].append({b, weights.at(e)});
            local[b].append({a, weights.at(e)});
        } else {
            outward[a].append({group.at(b), weights.at(e)});
            outward[b].append({group.at(a), weights.at(e)});
        }
    }
    for (int g = 0; g < nGroups; ++g) {
        const QVector<int> &m = members.at(g);
        const double R = gr.at(g) * 0.92;
        const double k = std::max(6.0, 1.15 * R * std::sqrt(M_PI / std::max<qsizetype>(1, m.size())));
        for (int i : m) {
            const double a = (seeds.at(i) % 3600) / 3600.0 * 2 * M_PI;
            const double r = std::sqrt((seeds.at(i) / 3600 % 1000) / 1000.0) * R;
            x[i] = gcx.at(g) + r * std::cos(a);
            y[i] = gcy.at(g) + r * std::sin(a);
        }
        const int iters = m.size() > 600 ? 70 : 140;
        QVector<double> dx(n), dy(n);
        for (int it = 0; it < iters; ++it) {
            for (int i : m)
                dx[i] = dy[i] = 0;
            auto repel = [&](int i, int j, int salt) {
                double ddx = x.at(i) - x.at(j), ddy = y.at(i) - y.at(j);
                double d2 = ddx * ddx + ddy * ddy;
                if (d2 > 9 * k * k)
                    return;
                if (d2 < 0.01) {
                    ddx = 0.1 * ((salt * 7) % 5 - 2);
                    ddy = 0.1 * ((salt * 3) % 5 - 2);
                    d2 = ddx * ddx + ddy * ddy + 0.01;
                }
                const double f = k * k / d2;
                dx[i] += ddx * f;
                dy[i] += ddy * f;
                dx[j] -= ddx * f;
                dy[j] -= ddy * f;
            };
            if (m.size() <= 400) {
                for (int ii = 0; ii < m.size(); ++ii)
                    for (int jj = ii + 1; jj < m.size(); ++jj)
                        repel(m.at(ii), m.at(jj), ii + jj);
            } else {
                // a big directory: only neighbours within three spacings matter, found through a grid
                const double cell = 3 * k;
                QHash<qint64, QVector<int>> grid;
                auto cellOf = [cell](double px, double py) { return QPair<qint64, qint64>(qint64(std::floor(px / cell)), qint64(std::floor(py / cell))); };
                for (int i : m) {
                    const auto c = cellOf(x.at(i), y.at(i));
                    grid[(c.first << 32) ^ quint32(c.second)] << i;
                }
                for (int i : m) {
                    const auto c = cellOf(x.at(i), y.at(i));
                    for (qint64 ox = -1; ox <= 1; ++ox)
                        for (qint64 oy = -1; oy <= 1; ++oy) {
                            const auto it = grid.constFind(((c.first + ox) << 32) ^ quint32(c.second + oy));
                            if (it != grid.cend())
                                for (int j : it.value())
                                    if (j > i)
                                        repel(i, j, i + j);
                        }
                }
            }
            for (int i : m) {
                // a file linked to most of its directory shouldn't drag it all into a ball
                const double spread = 1.0 / std::sqrt(std::max<qsizetype>(1, local.at(i).size()));
                for (const auto &l : local.at(i)) {
                    const double ddx = x.at(i) - x.at(l.first), ddy = y.at(i) - y.at(l.first);
                    const double d = std::sqrt(ddx * ddx + ddy * ddy) + 0.01;
                    const double f = d / k * (0.5 + 0.25 * std::log1p(l.second)) * 0.35 * spread;
                    dx[i] -= ddx * f;
                    dy[i] -= ddy * f;
                }
                // lean towards the groups it talks to
                for (const auto &o : outward.at(i)) {
                    const double ddx = gcx.at(o.first) - x.at(i), ddy = gcy.at(o.first) - y.at(i);
                    const double d = std::sqrt(ddx * ddx + ddy * ddy) + 0.01;
                    dx[i] += ddx / d * k * 0.08 * std::log1p(o.second);
                    dy[i] += ddy / d * k * 0.08 * std::log1p(o.second);
                }
            }
            const double t = R / 6 * (1.0 - double(it) / iters) + 0.3;
            for (int i : m) {
                const double d = std::sqrt(dx.at(i) * dx.at(i) + dy.at(i) * dy.at(i));
                if (d > 0) {
                    x[i] += dx.at(i) / d * std::min(d, t);
                    y[i] += dy.at(i) / d * std::min(d, t);
                }
                const double ox = x.at(i) - gcx.at(g), oy = y.at(i) - gcy.at(g);
                const double od = std::sqrt(ox * ox + oy * oy);
                if (od > R) { // stay inside the circle
                    x[i] = gcx.at(g) + ox / od * R;
                    y[i] = gcy.at(g) + oy / od * R;
                }
            }
        }
    }
    // into the 1000×1000 box
    double minX = 1e18, maxX = -1e18, minY = 1e18, maxY = -1e18;
    for (int g = 0; g < nGroups; ++g) {
        minX = std::min(minX, gcx.at(g) - gr.at(g));
        maxX = std::max(maxX, gcx.at(g) + gr.at(g));
        minY = std::min(minY, gcy.at(g) - gr.at(g));
        maxY = std::max(maxY, gcy.at(g) + gr.at(g));
    }
    const double W = 1000.0, margin = 40;
    const double span = std::max({maxX - minX, maxY - minY, 1.0});
    const double scale = (W - 2 * margin) / span;
    const double offX = margin + ((W - 2 * margin) - (maxX - minX) * scale) / 2, offY = margin + ((W - 2 * margin) - (maxY - minY) * scale) / 2;
    for (int i = 0; i < n; ++i) {
        x[i] = offX + (x.at(i) - minX) * scale;
        y[i] = offY + (y.at(i) - minY) * scale;
    }
    for (int g = 0; g < nGroups; ++g) {
        gcx[g] = offX + (gcx.at(g) - minX) * scale;
        gcy[g] = offY + (gcy.at(g) - minY) * scale;
        gr[g] *= scale;
    }
}

CodeIndex::Layout CodeIndex::computeLayout(const SnapPtr &snap)
{
    const Snapshot &s = *snap;
    Layout lay;
    lay.snap = snap;
    // file-level links: references and imports between different files
    QHash<QPair<int, int>, double> links;
    QVector<int> degree(s.files.size(), 0);
    for (int n = 0; n < s.nodes.size(); ++n) {
        const int fa = s.nodes.at(n).file;
        for (int m : s.out.at(n)) {
            const int fb = s.nodes.at(m).file;
            if (fa == fb)
                continue;
            links[{std::min(fa, fb), std::max(fa, fb)}] += 1;
        }
    }
    for (auto it = links.cbegin(); it != links.cend(); ++it) {
        ++degree[it.key().first];
        ++degree[it.key().second];
    }
    // the biggest projects: the 3000 most connected files
    QVector<int> files(s.files.size());
    for (int f = 0; f < files.size(); ++f)
        files[f] = f;
    if (files.size() > 3000) {
        std::stable_sort(files.begin(), files.end(), [&degree](int a, int b) { return degree.at(a) > degree.at(b); });
        files.resize(3000);
        std::sort(files.begin(), files.end());
    }
    QHash<int, int> nodeOf;
    for (int i = 0; i < files.size(); ++i)
        nodeOf.insert(files.at(i), i);
    const QStringList groups = fileGroups(s);
    QHash<QString, int> groupIndex;
    QVector<int> group(files.size());
    QVector<quint32> seeds(files.size());
    for (int i = 0; i < files.size(); ++i) {
        const QString &g = groups.at(files.at(i));
        if (!groupIndex.contains(g))
            groupIndex.insert(g, int(groupIndex.size()));
        group[i] = groupIndex.value(g);
        seeds[i] = quint32(qHash(s.files.at(files.at(i))->path, 7));
        lay.groupOf << g;
    }
    QVector<QPair<int, int>> edges;
    QVector<double> weights;
    QVector<QPair<double, QPair<int, int>>> sorted;
    for (auto it = links.cbegin(); it != links.cend(); ++it) {
        const int a = nodeOf.value(it.key().first, -1), b = nodeOf.value(it.key().second, -1);
        if (a >= 0 && b >= 0)
            sorted.append({it.value(), {a, b}});
    }
    std::sort(sorted.begin(), sorted.end(), [](const auto &l, const auto &r) { return l.first > r.first; });
    if (sorted.size() > 8000)
        sorted.resize(8000);
    for (const auto &e : std::as_const(sorted)) {
        edges << e.second;
        weights << e.first;
        lay.edges << QVariant(QVariantList{e.second.first, e.second.second, e.first});
    }
    QVector<double> gcx, gcy, gr;
    clusterLayout(int(files.size()), edges, weights, group, int(groupIndex.size()), seeds, lay.x, lay.y, gcx, gcy, gr);
    lay.files = files;
    QVector<int> groupCounts(groupIndex.size(), 0);
    for (int g : std::as_const(group))
        ++groupCounts[g];
    QVector<QString> names(groupIndex.size());
    for (auto it = groupIndex.cbegin(); it != groupIndex.cend(); ++it)
        names[it.value()] = it.key();
    for (int g = 0; g < names.size(); ++g)
        lay.groups << QVariantMap{{QStringLiteral("name"), names.at(g)}, {QStringLiteral("count"), groupCounts.at(g)},
                                  {QStringLiteral("x"), gcx.at(g)}, {QStringLiteral("y"), gcy.at(g)}, {QStringLiteral("r"), gr.at(g)}};
    return lay;
}

QVariantMap CodeIndex::graph(const QString &projectRoot)
{
    const QString root = treeRootFor(projectRoot);
    QVariantMap out{{QStringLiteral("root"), root}, {QStringLiteral("name"), QFileInfo(projectRoot).fileName()}};
    if (root.isEmpty()) {
        // a folder that isn't in a git work tree nor holds repositories (the home folder, "All projects"): nothing will ever be indexed
        out.insert(QStringLiteral("indexed"), false);
        out.insert(QStringLiteral("building"), false);
        out.insert(QStringLiteral("notGit"), true);
        out.insert(QStringLiteral("buildError"), projectRoot.isEmpty() ? QStringLiteral("No project is selected.")
                                                                         : QStringLiteral("%1 isn't inside a git work tree and holds no git repositories, so there is nothing to index.").arg(projectRoot));
        return out;
    }
    const SnapPtr snap = mainSnapshot(projectRoot, true);
    const auto tit = m_trees.constFind(root);
    if (tit != m_trees.cend())
        buildStatus(out, tit->running, tit->started, tit->progress.get(), tit->error);
    else
        out.insert(QStringLiteral("building"), false);
    if (!snap) {
        out.insert(QStringLiteral("indexed"), false);
        return out;
    }
    const Snapshot &s = *snap;
    const auto lit = m_layouts.constFind(projectRoot);
    if (lit == m_layouts.cend() || lit->snap != snap) {
        // laid out off the main thread (a big project takes a while); graphChanged when it's ready
        if (!m_layoutRunning.contains(projectRoot)) {
            m_layoutRunning.insert(projectRoot);
            auto *watcher = new QFutureWatcher<Layout>(this);
            connect(watcher, &QFutureWatcher<Layout>::finished, this, [this, watcher, projectRoot] {
                m_layouts.insert(projectRoot, watcher->result());
                m_layoutRunning.remove(projectRoot);
                watcher->deleteLater();
                emit graphChanged(projectRoot);
            });
            watcher->setFuture(QtConcurrent::run([snap] { return computeLayout(snap); }));
        }
        out.insert(QStringLiteral("indexed"), true);
        out.insert(QStringLiteral("layingOut"), true);
        out.insert(QStringLiteral("files"), int(s.files.size()));
        return out;
    }
    const Layout &lay = lit.value();
    // Per call: summary states change without the structure changing.
    const auto pit = m_projects.constFind(projectRoot);
    const int threshold = bigChangePercent();
    QVariantList nodes;
    int summarized = 0, summarizableCount = 0, stale = 0;
    QHash<QString, int> groupIndex;
    for (int g = 0; g < lay.groups.size(); ++g)
        groupIndex.insert(lay.groups.at(g).toMap().value(QStringLiteral("name")).toString(), g);
    for (int i = 0; i < lay.files.size(); ++i) {
        const int f = lay.files.at(i);
        const CodeIx::File &file = *s.files.at(f);
        int inFiles = 0, outFiles = 0;
        {
            QSet<int> ins, outs;
            const auto collect = [&](int node) {
                for (int m : s.in.at(node))
                    if (s.nodes.at(m).file != f)
                        ins.insert(s.nodes.at(m).file);
                for (int m : s.out.at(node))
                    if (s.nodes.at(m).file != f)
                        outs.insert(s.nodes.at(m).file);
            };
            collect(s.fileNode.at(f));
            for (int si = 0; si < file.parse.symbols.size(); ++si)
                collect(s.symBase.at(f) + si);
            inFiles = int(ins.size());
            outFiles = int(outs.size());
        }
        const bool canSummarize = summarizable(file.parse, file.path);
        bool hasSummary = false, isStale = false;
        if (pit != m_projects.cend()) {
            const auto sit = pit->summaries.constFind(file.path);
            if (sit != pit->summaries.cend()) {
                hasSummary = true;
                isStale = sit->hash != file.hash && CodeParse::changeRatio(sit->lines, file.parse.lineHashes) * 100 >= threshold;
            }
        }
        summarizableCount += canSummarize ? 1 : 0;
        summarized += canSummarize && hasSummary ? 1 : 0;
        stale += isStale ? 1 : 0;
        nodes << QVariantMap{{QStringLiteral("path"), file.path},
                             {QStringLiteral("name"), file.path.section(QLatin1Char('/'), -1)},
                             {QStringLiteral("group"), groupIndex.value(lay.groupOf.at(i))},
                             {QStringLiteral("lang"), CodeParse::languageName(file.parse.lang)},
                             {QStringLiteral("lines"), file.parse.lines},
                             {QStringLiteral("defs"), int(file.parse.symbols.size())},
                             {QStringLiteral("in"), inFiles},
                             {QStringLiteral("out"), outFiles},
                             {QStringLiteral("summarizable"), canSummarize},
                             {QStringLiteral("summary"), hasSummary},
                             {QStringLiteral("stale"), isStale},
                             {QStringLiteral("x"), lay.x.at(i)},
                             {QStringLiteral("y"), lay.y.at(i)}};
    }
    out.insert(QStringLiteral("indexed"), true);
    out.insert(QStringLiteral("files"), int(s.files.size()));
    out.insert(QStringLiteral("shown"), int(lay.files.size()));
    out.insert(QStringLiteral("definitions"), int(s.nodes.size() - s.files.size()));
    out.insert(QStringLiteral("summarized"), summarized);
    out.insert(QStringLiteral("summarizable"), summarizableCount);
    out.insert(QStringLiteral("stale"), stale);
    out.insert(QStringLiteral("nodes"), nodes);
    out.insert(QStringLiteral("edges"), lay.edges);
    out.insert(QStringLiteral("groups"), lay.groups);
    return out;
}

QVariantMap CodeIndex::fileDetails(const QString &projectRoot, const QString &path)
{
    const SnapPtr snap = mainSnapshot(projectRoot, false);
    if (!snap)
        return {};
    const Snapshot &s = *snap;
    const int f = s.fileIndex.value(path, -1);
    if (f < 0)
        return {};
    const CodeIx::File &file = *s.files.at(f);
    QVariantMap out{{QStringLiteral("path"), file.path},
                    {QStringLiteral("absolutePath"), s.root + QLatin1Char('/') + file.path},
                    {QStringLiteral("lang"), CodeParse::languageName(file.parse.lang)},
                    {QStringLiteral("lines"), file.parse.lines},
                    {QStringLiteral("size"), double(file.size)},
                    {QStringLiteral("summarizable"), summarizable(file.parse, file.path)}};
    const auto pit = m_projects.constFind(projectRoot);
    const Summary *sum = nullptr;
    if (pit != m_projects.cend()) {
        const auto sit = pit->summaries.constFind(file.path);
        if (sit != pit->summaries.cend())
            sum = &sit.value();
        out.insert(QStringLiteral("queued"), pit->queued.contains(file.path) || pit->inFlight.contains(file.path));
    }
    if (sum) {
        out.insert(QStringLiteral("summary"), sum->text);
        out.insert(QStringLiteral("model"), sum->model);
        out.insert(QStringLiteral("at"), sum->at);
        out.insert(QStringLiteral("changed"), sum->hash == file.hash ? 0.0 : CodeParse::changeRatio(sum->lines, file.parse.lineHashes));
    }
    QVariantList defs;
    for (int si = 0; si < file.parse.symbols.size(); ++si) {
        const CodeParse::Symbol &sym = file.parse.symbols.at(si);
        int depth = 0;
        for (int p = sym.parent; p >= 0 && depth < 8; p = file.parse.symbols.at(p).parent)
            ++depth;
        defs << QVariantMap{{QStringLiteral("name"), sym.name},
                            {QStringLiteral("qualified"), sym.qualified},
                            {QStringLiteral("kind"), sym.kind},
                            {QStringLiteral("line"), sym.line},
                            {QStringLiteral("endLine"), sym.endLine},
                            {QStringLiteral("signature"), sym.signature},
                            {QStringLiteral("about"), sum ? sum->symbols.value(sym.name).about : QString()},
                            {QStringLiteral("depth"), depth},
                            {QStringLiteral("refsIn"), int(s.in.at(s.symBase.at(f) + si).size())}};
    }
    out.insert(QStringLiteral("definitions"), defs);
    QStringList imports, importedBy;
    for (int m : s.out.at(s.fileNode.at(f)))
        if (s.nodes.at(m).sym < 0)
            imports << s.fileOf(m).path;
    for (int m : s.in.at(s.fileNode.at(f)))
        if (s.nodes.at(m).sym < 0)
            importedBy << s.fileOf(m).path;
    out.insert(QStringLiteral("imports"), imports);
    out.insert(QStringLiteral("importedBy"), importedBy);
    QHash<int, int> uses, usedBy;
    const auto collect = [&](int node) {
        for (int m : s.out.at(node))
            if (s.nodes.at(m).file != f && s.nodes.at(m).sym >= 0)
                ++uses[s.nodes.at(m).file];
        for (int m : s.in.at(node))
            if (s.nodes.at(m).file != f && s.nodes.at(m).sym >= 0)
                ++usedBy[s.nodes.at(m).file];
    };
    collect(s.fileNode.at(f));
    for (int si = 0; si < file.parse.symbols.size(); ++si)
        collect(s.symBase.at(f) + si);
    const auto listOf = [&s](const QHash<int, int> &h) {
        QVector<QPair<int, int>> v;
        for (auto it = h.cbegin(); it != h.cend(); ++it)
            v.append({it.value(), it.key()});
        std::sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
        QVariantList out;
        for (const auto &e : v.mid(0, 40))
            out << QVariantMap{{QStringLiteral("path"), s.files.at(e.second)->path}, {QStringLiteral("count"), e.first}};
        return out;
    };
    out.insert(QStringLiteral("uses"), listOf(uses));
    out.insert(QStringLiteral("usedBy"), listOf(usedBy));
    return out;
}

QVariantList CodeIndex::search(const QString &projectRoot, const QString &query, int limit)
{
    const SnapPtr snap = mainSnapshot(projectRoot, false);
    if (!snap)
        return {};
    int matches = 0;
    const QVector<int> picked = rank(projectRoot, *snap, CodeParse::queryTerms(query), {}, qBound(1, limit, 200), &matches);
    QVariantList out;
    for (int n : picked) {
        const CodeParse::Symbol *sym = snap->symbol(n);
        out << QVariantMap{{QStringLiteral("path"), snap->fileOf(n).path},
                           {QStringLiteral("line"), sym ? sym->line : 1},
                           {QStringLiteral("endLine"), sym ? sym->endLine : snap->fileOf(n).parse.lines},
                           {QStringLiteral("name"), sym ? sym->qualified : snap->fileOf(n).path.section(QLatin1Char('/'), -1)},
                           {QStringLiteral("kind"), sym ? sym->kind : QStringLiteral("file")}};
    }
    return out;
}

QVariantList CodeIndex::hotspots(const QString &projectRoot, int limit)
{
    const SnapPtr snap = mainSnapshot(projectRoot, false);
    if (!snap)
        return {};
    const Snapshot &s = *snap;
    static const QSet<QString> hotKinds = {QStringLiteral("function"), QStringLiteral("method"), QStringLiteral("class"), QStringLiteral("struct"),
                                           QStringLiteral("interface"), QStringLiteral("component"), QStringLiteral("enum"), QStringLiteral("type"),
                                           QStringLiteral("namespace"), QStringLiteral("macro")};
    QVector<int> syms;
    for (int n = int(s.files.size()); n < s.nodes.size(); ++n)
        if (!s.in.at(n).isEmpty() && hotKinds.contains(s.symbol(n)->kind))
            syms << n;
    std::sort(syms.begin(), syms.end(), [&s](int a, int b) { return s.in.at(a).size() > s.in.at(b).size(); });
    QVariantList out;
    for (int n : syms.mid(0, qBound(1, limit, 100))) {
        const CodeParse::Symbol *sym = s.symbol(n);
        out << QVariantMap{{QStringLiteral("path"), s.fileOf(n).path}, {QStringLiteral("line"), sym->line}, {QStringLiteral("name"), sym->qualified},
                           {QStringLiteral("kind"), sym->kind}, {QStringLiteral("refsIn"), int(s.in.at(n).size())}};
    }
    return out;
}

void CodeIndex::summarizeFile(const QString &projectRoot, const QString &path)
{
    const QString root = treeRootFor(projectRoot);
    if (root.isEmpty() || path.isEmpty())
        return;
    Project &p = project(projectRoot);
    p.paused = false;
    p.queued.remove(path);
    for (qsizetype i = p.queue.size() - 1; i >= 0; --i)
        if (p.queue.at(i).path == path)
            p.queue.removeAt(i);
    enqueue(p, root, path, true);
    scheduleSave(projectRoot);
    notifyProjects();
    emit graphChanged(projectRoot);
    pump(projectRoot);
}
