#pragma once

#include <QObject>
#include <QList>

class Session;

// ---------------------------------------------------------------------------
// ClusterManager — fans out keyboard input to a group of Sessions.
//
// Usage:
//   1. addSession() for every terminal in the cluster.
//   2. sendToAll() to broadcast a string to all active sessions.
//   3. Call removeSession() or clear() when done.
// ---------------------------------------------------------------------------

class ClusterManager : public QObject
{
    Q_OBJECT
public:
    explicit ClusterManager(QObject *parent = nullptr);

    void addSession(Session *session);
    void removeSession(Session *session);
    void clear();

    bool isActive() const { return !m_sessions.isEmpty(); }
    int  count()    const { return m_sessions.size(); }

public slots:
    void sendToAll(const QString &text);

private:
    QList<Session *> m_sessions;
};
