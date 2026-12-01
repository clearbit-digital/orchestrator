#pragma once

#include "Agent.h"

#include <QHash>
#include <QJsonObject>
#include "AgentProcess.h"

// Drives Command Code headless runs (`cmd -p --output-format json`), one
// process per run, continuing the same session with `--resume`.
// While a run is active, the per-session mod (orchestrator-mod.mjs) gives us
// a push channel into the agent loop and routes permission prompts here.
class CmdAgent : public Agent
{
    Q_OBJECT
public:
    CmdAgent(const QString &id, const Options &opts, QObject *parent = nullptr);
    ~CmdAgent() override;

    void start() override;
    bool loadHistory() override;
    void send(const QString &text) override;
    void interrupt() override;
    void stop() override;
    bool waitForExit(int msecs) override;
    void terminateProcess(bool force) override;
    void releaseProcess() override;
    void resume() override;
    void respondPermission(const QString &requestId, const QString &decision, const QString &message = {}) override;
    void setModel(const QString &model) override;
    void deliver(const QString &text) override;
    QVariantMap interactiveCommand() const override;
    void handleReadOutput() override { onStdout(); }
    bool turnInFlight() const override { return m_proc && m_permItems.isEmpty() && !m_interrupted && !m_stopRequested; }
    bool hasLiveWork() const override { return m_proc || outageRetryPending(); }
    void continueAfterOutage() override;
    QJsonObject handoverState(QList<int> *fds) override;
    void adoptState(const QJsonObject &state, const QList<int> &fds) override;

    bool isRunning() const { return m_proc != nullptr; }
    // Called by the hub.
    void modPermissionRequest(const QString &requestId, const QString &toolName, const QJsonObject &input);
    void requeue(const QStringList &texts);
    void pushPendingToMod();
    void markConsumed(const QStringList &texts);
    void setPermissionMode(const QString &mode) override;
    void compact() override;
    void compactFinished(bool ok, const QString &error);
    QStringList pendingUserMessages() const override;
    QStringList pendingDeliveries() const override;
    void previewRewind(const QString &itemId) override;
    void rewind(const QString &itemId, bool conversation, bool files) override;

private:
    QStringList btwPrefixArgs() const override;
    void startRun(const QString &prompt);
    void connectProcess(); // m_proc's signals (a launched or an adopted run)
    void submit(const QString &text, bool fromUser);
    void onStdout();
    void handleEvent(const QJsonObject &ev);
    void handleResult(const QJsonObject &res);
    void finishRun(int exitCode);
    void syncAssistant(const QJsonArray &content, bool final);
    void flushPending();
    // Rewind support: tag transcript user items with their session entry ids; plan a file restore.
    void syncEntryIds();
    struct FileRestore {
        QString error;                        // non-empty: can't restore
        QList<QPair<QString, QString>> files; // path -> backup file ("" = the file didn't exist: delete it)
    };
    FileRestore planFileRestore(const QString &entryId) const;

    AgentProcess *m_proc = nullptr;
    QByteArray m_buf;
    QString m_stderrTail;
    bool m_stopRequested = false;
    bool m_interrupted = false;
    bool m_gotResult = false;
    bool m_firstRun = true;
    bool m_compactRun = false;
    QString m_finalText;
    QString m_transientError;              // this run failed on an API outage / network error (retried)
    QStringList m_pending;                 // messages waiting for the next run
    bool m_clearAfterRun = false;          // /clear arrived during a run
    QHash<QString, QString> m_userItems;   // text -> queued user item id

    // current assistant message
    QString m_textItem;
    QString m_thinkingItem;
    QHash<QString, QString> m_toolItems;   // toolCallId -> item id
    QHash<QString, QString> m_permItems;   // request id -> transcript item id
    QString m_runMode;                     // permission mode the current run was launched in
};
