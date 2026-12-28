#pragma once

#include "SessionLifecycle.h"
#include <QPointer>

class SessionManager;

// One in-process client, one session. Only the trusted host creates these
// objects. Adapters keep the object private and forward requests on the GUI thread.
class AgentSession final : public QObject
{
    Q_OBJECT
public:
    enum class Review { Always, McpPreferences };
    ~AgentSession() override;
    QUuid requestOpen(const QString &profileId);
    QUuid requestAttach(const QUuid &id);
    QUuid requestLine(const QString &line);
    QUuid sessionId() const { return m_session; }
    void release();

signals:
    void decided(QUuid request, bool accepted);
    void stateChanged(SessionLifecycle::State state);
    void output(const QString &text);
    void released();

private:
    friend class SessionManager;
    AgentSession(SessionManager *manager, QString label, Review review);
    const Review m_review;
    QPointer<SessionManager> m_manager;
    const QString m_label;
    QUuid m_session;
    QUuid m_pending;
};
