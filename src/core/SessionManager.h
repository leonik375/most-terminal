#pragma once

#include "AgentSession.h"
#include "Connection.h"
#include <QHash>
#include <QDeadlineTimer>
#include <memory>

class ConnectionManager;
class DiagnosticLog;
class Session;
class SessionKeyAgent;

struct SessionInfo {
    QUuid id;
    SessionOwner openedBy;
    SessionLifecycle::State state;
    SessionLifecycle::Error error;
    bool agentControlled;
    qint64 durationMs;
};

struct SessionApproval {
    QUuid requestId;
    QUuid sessionId; // Null for a request to open a saved profile.
    QString agent;
    QString target;
    QString line;
    bool automaticCommands = false;
    bool attaching = false;
};

// Trusted desktop API. Remote adapters receive only a scoped AgentSession.
class SessionManager : public QObject
{
    Q_OBJECT
public:
    explicit SessionManager(QObject *parent = nullptr, DiagnosticLog *log = nullptr,
                            ConnectionManager *profiles = nullptr);

    QList<Session *> sessions() const { return m_sessions; }
    Session *sessionById(const QUuid &id) const;
    QList<SessionInfo> inspect() const;
    QUuid openSession(const Connection &connection, SessionKeyAgent *agent = nullptr,
                      QByteArray privateKey = {}, SessionOwner owner = {});
    void closeSession(Session *session);
    bool closeById(const QUuid &id);
    bool interrupt(const QUuid &id);
    bool takeOver(const QUuid &id);
    bool isAgentControlled(const QUuid &id) const;

    QString controllerLabel(const QUuid &id) const;
    static bool agentEligible(const Connection &profile);
    std::unique_ptr<AgentSession> createAgent(const QString &label,
        AgentSession::Review review = AgentSession::Review::Always);
    bool decide(QUuid requestId, bool approve);

signals:
    void sessionStateChanged(QUuid id, SessionLifecycle::State state);
    void sessionAdded(Session *session);
    void sessionRemoved(Session *session);
    void approvalRequested(const SessionApproval &request);
    void approvalEnded(QUuid requestId);
    void controlChanged(QUuid sessionId);

private:
    friend class AgentSession;
    struct Pending {
        QPointer<AgentSession> client;
        SessionApproval review;
        QString profileId;
        QDeadlineTimer deadline;
        bool automatic;
    };
    QUuid request(AgentSession *client, const QString &profileId, const QString &line,
                  const QUuid &attachId = {});
    bool canAttach(Session *session) const;
    void cancelAttachment(const QUuid &id);
    void release(AgentSession *client);
    QUuid attach(Session *session, AgentSession *client, bool automatic = false);
    void invalidateProfile(const QString &id);

    QPointer<DiagnosticLog> m_log;
    QPointer<ConnectionManager> m_profiles;
    QList<Session *> m_sessions;
    QHash<QUuid, Pending> m_pending;
    QHash<QUuid, QPointer<AgentSession>> m_control;
};
