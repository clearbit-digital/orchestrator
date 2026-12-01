#pragma once

#include "AgentProcess.h"
#include "EngineSession.h"

#include <QElapsedTimer>
#include <QHash>
#include <QTimer>

// Pi (`pi --mode rpc`, https://pi.dev) as a child process: a JSONL protocol on stdin/stdout. Pi has no permission
// prompts and no sub-agents; the app's own tools reach it as MCP servers registered by a tiny extension (-e).
class PiSession : public EngineSession
{
    Q_OBJECT
public:
    // `provider`: a local OpenAI-compatible server (ollama, MLX-Serve) to register for this session and run `options.model` on:
    // {name, baseUrl, models: [{id, contextWindow}]}. Empty = pi's own providers.
    explicit PiSession(const EngineOptions &options, QObject *parent = nullptr, const QJsonObject &provider = {},
                       const QString &engine = QStringLiteral("pi"));
    ~PiSession() override;

    QString engine() const override { return m_engine; }
    void send(const QString &text) override;
    void interrupt() override;
    void stop() override;
    void respondPermission(const QString &, const QString &, const QString & = {}) override {}
    void answerQuestion(const QString &, const QVariantMap &) override {}
    void shutdown() override;

    // The command line for the options (also used by tests).
    static QStringList arguments(const EngineOptions &opts, const QString &sessionId, const QString &extensionFile, const QString &promptFile,
                                 const QString &providerName = {});
    // The extension's source: registers the provider (if any) and every MCP server of the options for the session.
    static QByteArray extensionSource(const QJsonObject &mcpServers, const QJsonObject &provider = {});

private:
    void launch();
    void onStdout();
    void onFinished(int code);
    void handle(const QJsonObject &msg);
    void handleUpdate(const QJsonObject &msg);
    void handleMessageEnd(const QJsonObject &message);
    void handleToolEnd(const QJsonObject &msg);
    void finishTurn(bool aborted);
    void writeJson(const QJsonObject &obj);
    void tick();
    void firstOutput();
    QString toolRowFor(const QString &callId, const QString &name, const QJsonObject &args);

    QString m_engine;
    QJsonObject m_provider;
    AgentProcess *m_proc = nullptr;
    QByteArray m_buf;
    QString m_stderrTail;
    bool m_turnActive = false;
    bool m_stopping = false;
    bool m_interrupted = false;
    QString m_extFile, m_promptFile;
    QHash<QString, QString> m_toolItems; // tool call id -> row id
    QHash<int, QString> m_blockItems;    // content index -> row id (text / thinking of the current message)
    QString m_turnError;
    int m_queued = 0;
    QElapsedTimer m_turnClock;
    QTimer m_ticker;            // while the model has said nothing yet: "Reading prompt… 12s"
    bool m_waiting = false;     // no output yet in this turn
    qint64 m_inTokens = 0, m_outTokens = 0;
    QString m_phase;
};
