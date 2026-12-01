// Live handover over the real control socket: a forked "old instance" serves a takeover, this process takes over.
#include "Handover.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <csignal>
#include <sys/wait.h>
#include <unistd.h>

class TestHandover : public QObject
{
    Q_OBJECT

private slots:
    // A state far bigger than a unix socket's buffer, plus live pipes. On macOS accept() hands back a socket
    // that inherits the listener's O_NONBLOCK, and sending into a full buffer used to fail the transfer: the
    // old instance carried on and the new one started beside it.
    void bigStateAndPipesCrossTheSocket()
    {
        QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/ho-XXXXXX")); // short: unix socket paths are limited
        QVERIFY(dir.isValid());
        const QString path = dir.path() + QStringLiteral("/c.sock");
        constexpr int kPipes = 20;
        const QString filler(2 * 1024 * 1024, QLatin1Char('s'));

        const pid_t child = ::fork();
        QVERIFY(child >= 0);
        if (child == 0) {
            // the running instance: hands everything over, then _exit(0)s inside Handover::Server
            Handover::Server server(
                [&](QList<int> *fds) {
                    for (int i = 0; i < kPipes; ++i) {
                        int p[2];
                        if (::pipe(p) != 0)
                            ::_exit(5);
                        const char c = char('a' + i);
                        if (::write(p[1], &c, 1) != 1)
                            ::_exit(5);
                        ::close(p[1]);
                        fds->append(p[0]);
                    }
                    return QJsonObject{{QStringLiteral("agents"), QJsonArray{}}, {QStringLiteral("filler"), filler}};
                },
                [] { ::_exit(3); });
            if (!server.listen(path))
                ::_exit(2);
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 20000)
                QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents);
            ::_exit(4); // never taken over
        }

        Handover::Incoming in;
        for (int i = 0; i < 200 && !in.live && !in.resumeAll; ++i) {
            in = Handover::takeOver(path); // nothing listening yet: an empty answer, try again
            if (!in.live && !in.resumeAll)
                QThread::msleep(25);
        }
        if (!in.live)
            ::kill(child, SIGKILL);
        int status = 0;
        ::waitpid(child, &status, 0);

        QVERIFY2(in.live, "the transfer failed: the old instance would have kept running");
        QVERIFY(WIFEXITED(status));
        QCOMPARE(WEXITSTATUS(status), 0); // the old instance exited on "ready"
        QCOMPARE(in.state.value(QStringLiteral("filler")).toString().size(), filler.size());
        QCOMPARE(int(in.fds.size()), kPipes);
        for (int i = 0; i < kPipes; ++i) {
            char c = 0;
            QCOMPARE(::read(in.fds.at(i), &c, 1), ssize_t(1));
            QCOMPARE(c, char('a' + i));
            ::close(in.fds.at(i));
        }
    }
};

QTEST_GUILESS_MAIN(TestHandover)
#include "tst_handover.moc"
