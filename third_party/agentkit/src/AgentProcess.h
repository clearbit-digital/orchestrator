#pragma once

#include <QByteArray>
#include <QObject>
#include <QProcess>

class QSocketNotifier;

// An agent CLI process: either started here (a QProcess underneath) or adopted from another
// instance of the app (live handover: the pipes are passed over a Unix socket). Same calls and
// signals as the QProcess subset the agents use, so they don't care which.
class AgentProcess : public QObject
{
    Q_OBJECT
public:
    explicit AgentProcess(QObject *parent = nullptr);
    ~AgentProcess() override;

    // ---- started here ----
    void setProgram(const QString &program);
    void setArguments(const QStringList &args);
    void setWorkingDirectory(const QString &dir);
    void setProcessEnvironment(const QProcessEnvironment &env);
    void start();

    // ---- adopted: a running process and our ends of its pipes (-1 = none); takes ownership ----
    void adopt(qint64 pid, int stdinFd, int stdoutFd, int stderrFd);

    qint64 write(const QByteArray &data);
    QByteArray readAllStandardOutput();
    QByteArray readAllStandardError();
    void closeWriteChannel();
    void terminate();
    void kill();
    QProcess::ProcessState state() const;
    qint64 processId() const;
    QString errorString() const;
    bool waitForFinished(int msecs);

    // For handing the process over: flushes pending writes, then returns duplicates of our ends of
    // its pipes (-1 = none). Whatever was already read but not consumed comes back in *stdoutData /
    // *stderrData. The process keeps running here until this instance exits.
    bool handoverFds(int *stdinFd, int *stdoutFd, int *stderrFd, QByteArray *stdoutData, QByteArray *stderrData);

    // Every running agent process is listed in <runtimeDir>/procs-<our pid>.json. A server that dies
    // without quitting (kill -9, a crash) leaves its agents running on their own: they'd keep working
    // invisibly and clash with the same sessions resumed by the next server. At startup (after a
    // live handover's processes were adopted) the next server ends those orphans and everything they
    // started. Servers still running and processes we own are left alone.
    static int reapOrphans();

    // Ends the processes outside this server still running one of these sessions: a print-mode CLI whose arguments name
    // it, with whatever wraps it (basebox, the relay) and everything it started. Run before a restart resumes them, so a
    // session never runs twice in the same folder even when reapOrphans had nothing to go on (its registry gone with the
    // runtime directory, or a process it couldn't trace). Ours, and the ones we adopted, are left alone.
    static int endStrays(const QStringList &sessionIds);

    // Let go of a process that is being wound down (its agent was removed): nobody listens to it any more
    // and it is deleted once it exits; terminated after 1.5 s and killed after 2.2 s if it hasn't. All on
    // the event loop, so removing an agent never blocks the app while its CLI finishes.
    static void reapAsync(AgentProcess *p);

signals:
    void readyReadStandardOutput();
    void readyReadStandardError();
    void errorOccurred(QProcess::ProcessError error);
    void finished(int exitCode, QProcess::ExitStatus status);

private:
    void readFd(int &fd, QSocketNotifier *&notifier, QByteArray &buf, bool standardOutput);
    void flushStdin();
    void onExited();
    void closeFd(int &fd, QSocketNotifier *&notifier);

    QProcess *m_qproc = nullptr; // started here

    // adopted
    qint64 m_pid = 0;
    int m_in = -1, m_out = -1, m_err = -1, m_pidfd = -1;
    QSocketNotifier *m_inN = nullptr, *m_outN = nullptr, *m_errN = nullptr, *m_exitN = nullptr;
    QByteArray m_inBuf, m_outBuf, m_errBuf;
    bool m_closeInAfterFlush = false;
    bool m_stdinClosedByUs = false;
    bool m_running = false;
    class QTimer *m_pollTimer = nullptr; // no pidfd support: poll for the exit
};
