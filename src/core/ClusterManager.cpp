#include "ClusterManager.h"
#include "Session.h"

ClusterManager::ClusterManager(QObject *parent) : QObject(parent) {}

void ClusterManager::addSession(Session *session)
{
    if (session && !m_sessions.contains(session)) {
        m_sessions.append(session);
        connect(session, &QObject::destroyed, this, [this, session] { removeSession(session); });
        connect(session, &Session::finished, this, [this, session]() {
            removeSession(session);
        });
    }
}

void ClusterManager::removeSession(Session *session)
{
    m_sessions.removeAll(session);
}

void ClusterManager::clear()
{
    m_sessions.clear();
}

void ClusterManager::sendToAll(const QString &text)
{
    for (Session *s : m_sessions) {
        if (s->isActive())
            s->sendText(text);
    }
}
