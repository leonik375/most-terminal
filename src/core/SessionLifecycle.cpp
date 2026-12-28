#include "SessionLifecycle.h"

SessionLifecycle::SessionLifecycle(SessionOwner owner) : m_owner(std::move(owner)) {}

bool SessionLifecycle::advance(State next)
{
    using enum State;
    switch (next) {
    case Created:
    case Failed:
        return false;
    case Connecting:
        if (m_state != Created)
            return false;
        break;
    case Authenticating:
    case ProcessRunning:
        if (m_state != Connecting)
            return false;
        break;
    case Connected:
        if (m_state != Authenticating)
            return false;
        break;
    case Disconnected:
        if (!isActive())
            return false;
        break;
    case Closing:
        if (m_state == Closing || m_state == Closed)
            return false;
        break;
    case Closed:
        if (m_state != Closing)
            return false;
        break;
    }

    if (isActive()) {
        m_duration = m_timer.elapsed();
        m_timer.invalidate();
    }
    m_state = next;
    if (isActive()) {
        m_timer.start();
        if (next == Connected)
            m_connected = QDateTime::currentDateTimeUtc();
    }
    return true;
}

bool SessionLifecycle::fail(Error code, const QString &message)
{
    if (code == Error::None || !(isActive() || m_state == State::Connecting
                               || m_state == State::Authenticating))
        return false;
    if (isActive()) {
        m_duration = m_timer.elapsed();
        m_timer.invalidate();
    }
    m_failure = {code, message};
    m_state = State::Failed;
    return true;
}
