#pragma once

#include "Agent.h"

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include "AgentProcess.h"

class CodexAgent : public Agent
{
    Q_OBJECT
public:
    CodexAgent(const QString &id, const Options &opts, QObject *parent = nullptr);
    ~CodexAgent() override;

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
    void answerToolQuestion(const QString &requestId, const QVariantMap &answers) override;
    void setModel(const QString &model) override;
    void setEffort(const QString &effort) override;
    void setPermissionMode(const QString &mode) override;
    void compact() override;
    void deliver(const QString &text) override;
    QVariantMap interactiveCommand() const override;
    void handleReadOutput() override { onStdout(); }
    bool turnInFlight() const override { return m_proc && !m_turnId.isEmpty() && m_approvals.isEmpty() && !m_interrupted && !m_stopRequested; }
    bool hasLiveWork() const override { return m_proc || outageRetryPending(); }
    void continueAfterOutage() override;
    QJsonObject handoverState(QList<int> *fds) override;
    void adoptState(const QJsonObject &state, const QList<int> &fds) override;
    QStringList pendingUserMessages() const override;
    QStringList pendingDeliveries() const override;
    void previewRewind(const QString &itemId) override;
    void rewind(const QString &itemId, bool conversation, bool files) override;

    bool isRunning() const { return m_proc != nullptr; }

private:
    struct Mode { QString approval; QString sandbox; };

    void launch();
    void connectProcess();
    void enqueue(const QString &text);
    void flushPending();
    void maybeSteer();
    void startThread();
    void startTurn(const QString &text);
    void rpc(const QString &method, const QJsonObject &params);
    void writeMessage(const QJsonObject &obj);
    void replyRpc(const QJsonValue &id, const QJsonObject &result);
    void onStdout();
    void onLine(const QJsonObject &msg);
    void onResult(const QJsonValue &id, const QJsonValue &result, const QJsonValue &error);
    void onNotification(const QString &method, const QJsonObject &params);
    void onServerRequest(const QString &method, const QJsonValue &id, const QJsonObject &params);
    void onThreadReady(const QJsonObject &result);
    void handleItem(const QJsonObject &item, bool done);
    void applyUsage(const QJsonObject &usage);
    void finishTurn(bool ok, bool interrupted, const QString &error);
    void finishProcess(int exitCode);
    void closeOpen(const QString &toolStatus);
    void refreshStatus();
    void noteCompactDone();
    QString ensureAssistant();
    QString ensureThinking();
    QJsonObject sessionConfig() const;
    QJsonObject threadParams(bool resume) const;
    Mode modeOf() const;
    int userTurnsFrom(const QString &itemId) const;

    AgentProcess *m_proc = nullptr;
    QByteArray m_buf;
    QString m_stderrTail;
    bool m_stopRequested = false;
    bool m_interrupted = false;
    bool m_initialized = false;
    bool m_threadReady = false;
    bool m_steerOk = true;
    bool m_clearAfter = false;
    bool m_compactAfter = false;
    bool m_compactNoted = false;
    bool m_compactInFlight = false; // thread/compact/start sent, no reply yet: messages wait for it
    bool m_sawTextDelta = false;
    int m_rpcSeq = 0;
    qint64 m_seenIn = 0;
    qint64 m_seenOut = 0;
    QString m_turnId;
    QString m_finalText;
    QString m_textItem;
    QString m_thinkingItem;
    QString m_rewindItem;
    QString m_rewindText;
    QStringList m_pending;
    QStringList m_steerBatch;
    QHash<int, QString> m_wait;
    QHash<QString, QJsonObject> m_approvals;
    QHash<QString, QString> m_questionKey;
    QHash<QString, QString> m_items;
    QHash<QString, QString> m_userItems;
};
