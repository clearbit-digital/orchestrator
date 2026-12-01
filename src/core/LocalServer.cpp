#include "LocalServer.h"

#include <QFileInfo>
#include <QTimer>

namespace {
constexpr int kWatchMs = 2000;
}

LocalServer::LocalServer(QObject *parent)
    : QLocalServer(parent)
{
}

bool LocalServer::listen(const QString &path)
{
    if (!QLocalServer::listen(path))
        return false;
    m_path = path;
    m_down = false;
    if (!m_watch) {
        m_watch = new QTimer(this);
        m_watch->setInterval(kWatchMs);
        connect(m_watch, &QTimer::timeout, this, [this] { relisten(); });
    }
    m_watch->start();
    return true;
}

void LocalServer::close()
{
    m_path.clear();
    if (m_watch)
        m_watch->stop();
    QLocalServer::close();
}

void LocalServer::relisten()
{
    if (m_path.isEmpty() || isListening())
        return;
    if (!m_down) {
        m_down = true;
        qWarning("%s: stopped listening (%s): listening again", qPrintable(m_path), qPrintable(errorString()));
    }
    // Qt deleted the socket file when it gave up: one there now is someone else's (an instance that took over).
    if (QFileInfo::exists(m_path)) {
        qWarning("%s: taken by someone else meanwhile: not listening there any more", qPrintable(m_path));
        close();
        return;
    }
    if (QLocalServer::listen(m_path)) { // else: still out of descriptors, probably; the next check tries again
        m_down = false;
        qWarning("%s: listening again", qPrintable(m_path));
    }
}
