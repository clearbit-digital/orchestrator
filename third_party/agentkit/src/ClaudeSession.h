#pragma once

#include "AgentProcess.h"
#include "EngineSession.h"

#include <QHash>

// Claude Code (`claude -p --input-format stream-json --output-format stream-json`) as a child process. Also the
// ollama engine: the same CLI on a local model (EngineSession::create sets its environment).
class ClaudeSession : public EngineSession
{
    Q_OBJECT
public:
    explicit ClaudeSession(const EngineOptions &options, QObject *parent = nullptr, const QString &engine = QStringLiteral("claude"));
    ~ClaudeSession() override;

    QString engine() const override { return m_engine; }
    void send(const QString &text) override;
    void interrupt() override;
    void stop() override;
    void respondPermission(const QString &requestId, const QString &decision, const QString &message = {}) override;
    void answerQuestion(const QString &requestId, const QVariantMap &answers) override;
    void shutdown() override;

    // The command line for the options (also used by tests).
    static QStringList arguments(const EngineOptions &opts, const QString &sessionId, bool resume, const QString &mcpConfigFile,
                                 const QString &promptFile);

private:
    void launch();
    void onStdout();
    void onFinished(int code);
    void handle(const QJsonObject &msg);
    void handleStreamEvent(const QJsonObject &ev);
    void handleAssistant(const QJsonObject &msg);
    void handleUser(const QJsonObject &msg);
    void handleResult(const QJsonObject &msg);
    void handleControlRequest(const QJsonObject &msg);
    void handleMcpMessage(const QString &requestId, const QJsonObject &req);
    void writeJson(const QJsonObject &obj);
    void controlResponse(const QString &requestId, const QJsonObject &response);
    void updateBusy();
    void publishPending();
    void denyAllPending(const QString &why);
    QJsonObject toolRow(const QString &name, const QJsonObject &input) const;

    QString m_engine;
    AgentProcess *m_proc = nullptr;
    QByteArray m_buf;
    QString m_stderrTail;
    bool m_initialized = false;
    bool m_turnActive = false;
    bool m_stopping = false;
    bool m_interrupted = false;
    bool m_started = false; // the CLI has had a message in this session (so --resume, not --session-id)
    QString m_mcpFile, m_promptFile;
    QHash<QString, QJsonObject> m_perm;       // requestId -> can_use_tool request
    QHash<QString, QString> m_toolItems;      // tool_use id -> row id
    QHash<int, QString> m_blockItems, m_blockTypes;
    QHash<QString, QStringList> m_msgTextItems;
    QString m_curMsgId;
    double m_lastTotalCost = 0;
};
