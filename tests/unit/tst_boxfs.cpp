// BoxFs: reads beneath a box's directory never leave it (symlinks, `..`, a swapped directory), never block
// on a FIFO, and are capped; host paths open as usual.
#include "BoxFs.h"
#include "testenv.h"

#include <QDir>
#include <QFile>
#include <QtTest>

#include <sys/stat.h>
#include <unistd.h>

static void writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(data);
}

class TestBoxFs : public QObject
{
    Q_OBJECT

    QString m_base, m_box, m_secret;

private slots:
    void init()
    {
        BoxFs::clearRoots();
        m_base = TestEnv::root() + QStringLiteral("/boxfs-") + QString::number(qint64(QDateTime::currentMSecsSinceEpoch()));
        m_box = m_base + QStringLiteral("/box");
        m_secret = m_base + QStringLiteral("/host/secret.txt");
        writeFile(m_secret, "host secret");
        writeFile(m_box + QStringLiteral("/a.txt"), "inside");
        QDir().mkpath(m_box + QStringLiteral("/sub"));
        BoxFs::addRoot(m_box);
    }

    void readsInsideAndHost()
    {
        bool ok = false;
        QCOMPARE(BoxFs::readAll(m_box + QStringLiteral("/a.txt"), 1024, &ok), QByteArray("inside"));
        QVERIFY(ok);
        QCOMPARE(BoxFs::rootFor(m_box + QStringLiteral("/sub/x")), m_box);
        QVERIFY(BoxFs::rootFor(m_secret).isEmpty());
        QCOMPARE(BoxFs::readAll(m_secret, 1024, &ok), QByteArray("host secret")); // the host's own file
        QVERIFY(ok);
        // A link inside the box to a file inside it is fine.
        QVERIFY(QFile::link(QStringLiteral("a.txt"), m_box + QStringLiteral("/sub/../in-link")));
        QCOMPARE(BoxFs::readAll(m_box + QStringLiteral("/in-link"), 1024, &ok), QByteArray("inside"));
    }

    void symlinksOutAreRefused()
    {
        QVERIFY(QFile::link(m_secret, m_box + QStringLiteral("/abs-out")));
        QVERIFY(QFile::link(QStringLiteral("../host/secret.txt"), m_box + QStringLiteral("/rel-out")));
        QVERIFY(QFile::link(m_base + QStringLiteral("/host"), m_box + QStringLiteral("/dir-out")));
        for (const char *name : {"/abs-out", "/rel-out", "/dir-out/secret.txt"}) {
            bool ok = true;
            QString err;
            QVERIFY2(BoxFs::readAll(m_box + QLatin1String(name), 1024, &ok, &err).isEmpty(), name);
            QVERIFY2(!ok, name);
            QVERIFY(!err.isEmpty());
        }
        QVERIFY(!BoxFs::exists(m_box + QStringLiteral("/abs-out")));
        QVERIFY(!BoxFs::isDir(m_box + QStringLiteral("/dir-out")));
        const QList<BoxFs::Entry> entries = BoxFs::list(m_box);
        bool sawLink = false;
        for (const BoxFs::Entry &e : entries)
            if (e.name == QLatin1String("abs-out"))
                sawLink = e.isSymlink && !e.isFile;
        QVERIFY(sawLink);
        QVERIFY(BoxFs::list(m_box + QStringLiteral("/dir-out")).isEmpty());
    }

    void dotDotFromABoxPathIsRefused()
    {
        // A path an agent gave: `..` out of its box is refused, never opened on the host.
        bool ok = true;
        QVERIFY(BoxFs::readAllIn(m_box, m_box + QStringLiteral("/../host/secret.txt"), 1024, &ok).isEmpty());
        QVERIFY(!ok);
        QVERIFY(BoxFs::readAllIn(m_box, QStringLiteral("../host/secret.txt"), 1024, &ok).isEmpty());
        QVERIFY(BoxFs::pathIn(m_box, QStringLiteral("sub/../a.txt"), m_box) == m_box + QStringLiteral("/a.txt"));
        QVERIFY(BoxFs::pathIn(m_box, QStringLiteral("../box2/x"), m_box).isEmpty());
        QCOMPARE(BoxFs::readAllIn(m_box, QStringLiteral("a.txt"), 1024, &ok), QByteArray()); // relative without base: refused
        QCOMPARE(BoxFs::readAllIn(m_box, m_box + QStringLiteral("/sub/../a.txt"), 1024, &ok), QByteArray("inside"));
        QVERIFY(ok);
        // Not a box directory at all: refused even though the path is inside it.
        QVERIFY(BoxFs::readAllIn(m_base + QStringLiteral("/host"), m_secret, 1024, &ok).isEmpty());
        QVERIFY(!ok);
    }

    void fifosAndDevicesDontBlock()
    {
        const QString fifo = m_box + QStringLiteral("/pipe");
        QCOMPARE(::mkfifo(QFile::encodeName(fifo).constData(), 0600), 0);
        QElapsedTimer t;
        t.start();
        bool ok = true;
        QVERIFY(BoxFs::readAll(fifo, 1024, &ok).isEmpty());
        QVERIFY(!ok);
        QVERIFY(t.elapsed() < 2000);
        QVERIFY(!BoxFs::isFile(fifo));
        QVERIFY(BoxFs::readAll(m_box + QStringLiteral("/sub"), 1024, &ok).isEmpty()); // a directory
        QVERIFY(!ok);
    }

    void sizeCap()
    {
        writeFile(m_box + QStringLiteral("/big"), QByteArray(5000, 'x'));
        bool ok = true;
        QVERIFY(BoxFs::readAll(m_box + QStringLiteral("/big"), 4096, &ok).isEmpty());
        QVERIFY(!ok);
        QCOMPARE(BoxFs::readAll(m_box + QStringLiteral("/big"), 5000, &ok).size(), 5000);
        QVERIFY(ok);
        QCOMPARE(BoxFs::fileSize(m_box + QStringLiteral("/big")), qint64(5000));
    }

    void swappedBoxDirectoryIsRefused()
    {
        // A box that controls a parent of another box's directory replaces it with a link to the host.
        const QString outer = m_base + QStringLiteral("/outer"), inner = outer + QStringLiteral("/inner");
        writeFile(inner + QStringLiteral("/secret.txt"), "inner");
        BoxFs::addRoot(outer);
        BoxFs::addRoot(inner);
        bool ok = false;
        QCOMPARE(BoxFs::readAll(inner + QStringLiteral("/secret.txt"), 1024, &ok), QByteArray("inner"));
        QCOMPARE(BoxFs::rootFor(inner + QStringLiteral("/secret.txt")), inner); // the deepest one
        QVERIFY(QDir(inner).removeRecursively());
        QVERIFY(QFile::link(m_base + QStringLiteral("/host"), inner));
        QVERIFY(BoxFs::readAll(inner + QStringLiteral("/secret.txt"), 1024, &ok).isEmpty());
        QVERIFY(!ok);
    }

    void writesStayInside()
    {
        QString err;
        // New file, with its missing directories; an existing one is replaced.
        QVERIFY2(BoxFs::writeFile(m_box + QStringLiteral("/new/dir/f.json"), "one", 0600, &err), qPrintable(err));
        QVERIFY(BoxFs::writeFile(m_box + QStringLiteral("/new/dir/f.json"), "two", 0600, &err));
        bool ok = false;
        QCOMPARE(BoxFs::readAll(m_box + QStringLiteral("/new/dir/f.json"), 1024, &ok), QByteArray("two"));
        QCOMPARE(QFileInfo(m_box + QStringLiteral("/new/dir/f.json")).permissions() & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        // A symlink to the host is replaced, not written through.
        QVERIFY(QFile::link(m_secret, m_box + QStringLiteral("/sub/wauth.json")));
        QVERIFY(BoxFs::writeFile(m_box + QStringLiteral("/sub/wauth.json"), "boxed", 0600, &err));
        QCOMPARE(BoxFs::readAll(m_secret, 1024), QByteArray("host secret"));
        QVERIFY(!QFileInfo(m_box + QStringLiteral("/sub/wauth.json")).isSymLink());
        // A linked directory on the way, `..` out, or a host path: refused.
        QVERIFY(QFile::link(m_base + QStringLiteral("/host"), m_box + QStringLiteral("/wdir-out")));
        QVERIFY(!BoxFs::writeFile(m_box + QStringLiteral("/wdir-out/secret.txt"), "x", 0600, &err));
        QVERIFY(!BoxFs::writeFile(m_box + QStringLiteral("/../host/secret.txt"), "x", 0600, &err));
        QVERIFY(!BoxFs::writeFile(m_secret, "x", 0600, &err));
        QCOMPARE(BoxFs::readAll(m_secret, 1024), QByteArray("host secret"));
        // Removing: the link itself, never what it points to; a missing file is already gone.
        QVERIFY(QFile::link(m_secret, m_box + QStringLiteral("/wlink2")));
        QVERIFY(BoxFs::removeFile(m_box + QStringLiteral("/wlink2")));
        QVERIFY(QFile::exists(m_secret));
        QVERIFY(BoxFs::removeFile(m_box + QStringLiteral("/missing/x")));
        QVERIFY(!BoxFs::removeFile(m_box + QStringLiteral("/wdir-out/secret.txt"), &err));
        QVERIFY(QFile::exists(m_secret));
    }

    void cleanupTestCase() { BoxFs::clearRoots(); }
};

QTEST_GUILESS_MAIN(TestBoxFs)
#include "tst_boxfs.moc"
