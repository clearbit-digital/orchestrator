#pragma once

#include <QLocalServer>

class QTimer;

// A QLocalServer that keeps listening. Qt's own closes for good, and deletes its socket file, as soon as one accept()
// fails (the process out of file descriptors for a moment, ...): whatever connects afterwards (a box's agents, the UI)
// finds nothing until a restart. This one listens on the same path again (checked every 2 s) until close().
class LocalServer : public QLocalServer
{
public:
    explicit LocalServer(QObject *parent = nullptr);

    bool listen(const QString &path);
    void close();

private:
    void relisten();

    QString m_path;      // "" = not listening, or closed on purpose
    bool m_down = false; // Qt gave up on it: reported once, listening again as soon as it can
    QTimer *m_watch = nullptr;
};
