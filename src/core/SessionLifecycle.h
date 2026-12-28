#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <QUuid>
#include <QObject>

struct SessionOwner {
    enum class Kind { Human, Agent };
    Kind kind = Kind::Human;
    QString id = QStringLiteral("local");
};

// One attempt, independent of the saved profile and of any terminal widget.
class SessionLifecycle
{
    Q_GADGET
public:
    enum class State {
        Created, Connecting, Authenticating, Connected, ProcessRunning,
        Disconnected, Failed, Closing, Closed
    };
    Q_ENUM(State)

    enum class Error { None, Route, Forwarding, Terminal, Process, Transport, Authentication };
    Q_ENUM(Error)
    struct Failure {
        Error code = Error::None;
        QString message;
    };

    explicit SessionLifecycle(SessionOwner owner = {});
    QUuid id() const { return m_id; }
    const SessionOwner &owner() const { return m_owner; }
    State state() const { return m_state; }
    const Failure &failure() const { return m_failure; }
    QDateTime createdAt() const { return m_created; }
    QDateTime connectedAt() const { return m_connected; }
    qint64 durationMs() const { return m_timer.isValid() ? m_timer.elapsed() : m_duration; }
    bool isActive() const { return m_state == State::Connected || m_state == State::ProcessRunning; }

    bool advance(State next);
    bool fail(Error code, const QString &message);

private:
    const QUuid m_id = QUuid::createUuid();
    const SessionOwner m_owner;
    const QDateTime m_created = QDateTime::currentDateTimeUtc();
    QDateTime m_connected;
    QElapsedTimer m_timer;
    qint64 m_duration = 0;
    State m_state = State::Created;
    Failure m_failure;
};
