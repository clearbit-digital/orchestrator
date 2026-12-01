#pragma once

#include <QJsonObject>
#include <QObject>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

class AppController;
class BoxGateway;

// Claude Code's -p mode (every agent this app starts) tags its requests as an sdk-cli; an interactive session tags
// itself cli. With basebox that is rewritten by a box's gateway (BoxGateway.h). Without basebox nothing stands between
// a host agent and Anthropic's API, so this keeps a gateway of its own for host sessions: the same entrypoint rewrite
// (User-Agent and the messages body), with the credential Claude Code itself sends passed straight through — unlike a
// box's gateway it never holds a token of its own.
//
// Agents reach it through `orch-bridge run`, the relay boxes use too: it listens on a loopback port in the agent's own
// process and points ANTHROPIC_BASE_URL there, so the server can restart without changing what a running session calls.
class ClaudeProxy : public QObject
{
    Q_OBJECT
public:
    explicit ClaudeProxy(AppController *app, QObject *parent = nullptr);

    // Run `program args` behind the proxy. False (and nothing changed) when it can't listen, the bridge is missing, or
    // the launch already names an API base of its own (ANTHROPIC_BASE_URL: the user's gateway).
    bool wrap(QString *program, QStringList *args, QProcessEnvironment *env);
    QString socketPath() const { return m_socketPath; }
    // Live handover: listen again on the socket path the old instance's relays point at.
    void adoptIdentity(const QJsonObject &state);
    QJsonObject handoverState() const;

private:
    bool ensureListening();

    AppController *m_app;
    BoxGateway *m_gateway = nullptr;
    QString m_socketPath;
    bool m_failed = false;
};
