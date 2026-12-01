#pragma once

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>

class QSocketNotifier;

// Live handover between two instances of the app (e.g. launching a newer build while one runs).
//
// The running instance listens on $XDG_RUNTIME_DIR/orchestrator/control.sock. A new instance
// connects before it starts; the running one answers every blocking tool call, saves, and
// sends its runtime state (JSON) together with the open file descriptors of every agent
// process's pipes and every hub connection (SCM_RIGHTS). Once the new instance has them, the
// old one exits on the spot (no shutdown: its agent processes keep running) and the new one
// adopts them, so no session is restarted and nothing is re-sent.
//
// If the two builds don't speak the same handover protocol, the old instance quits normally
// instead and the new one resumes every agent in its own session (like "Resume all").
namespace Handover {

// Bump when the handed-over state, or the wire protocol between the hub and the bridges / the
// Command Code mod (which keep running across a handover), changes incompatibly.
constexpr int kProtocol = 1;

struct Incoming {
    bool live = false;      // `state` + `fds` came from the old instance
    bool resumeAll = false; // the old instance quit instead (incompatible build): resume everything
    QJsonObject state;
    QList<int> fds;         // indexed by the "fd" fields in `state`
    int fd(int index) const { return index >= 0 && index < fds.size() ? fds.at(index) : -1; }
};

QString controlPath();

// New instance, before the app is built: take over from the instance running now, if any.
Incoming takeOver(const QString &path = controlPath());

// What takeOver() got, for the app to adopt while it starts up (null when nothing was handed over).
void setIncoming(const Incoming &in);
const Incoming *incoming();

// Running instance: answers takeover requests.
class Server : public QObject
{
    Q_OBJECT
public:
    // build: answers / saves everything and returns the state; appends the fds to pass.
    // quit: graceful quit (incompatible new build).
    Server(std::function<QJsonObject(QList<int> *fds)> build, std::function<void()> quit, QObject *parent = nullptr);
    ~Server() override;
    bool listen(const QString &path = controlPath());

private:
    void onConnection();
    void serve(int conn);

    std::function<QJsonObject(QList<int> *)> m_build;
    std::function<void()> m_quit;
    QString m_path;
    int m_fd = -1;
    QSocketNotifier *m_notifier = nullptr;
};

} // namespace Handover
