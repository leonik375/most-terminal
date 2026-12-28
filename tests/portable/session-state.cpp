#include "core/SessionLifecycle.h"
#include <QThread>

int main()
{
    using State = SessionLifecycle::State;
    using Error = SessionLifecycle::Error;
    SessionLifecycle native({SessionOwner::Kind::Agent, "fixture"});
    if (native.id().isNull() || native.owner().kind != SessionOwner::Kind::Agent
        || native.owner().id != "fixture" || !native.createdAt().isValid()
        || native.connectedAt().isValid() || native.durationMs() != 0
        || native.advance(State::Connected) || native.advance(State::Closed))
        qFatal("Invalid initial state");
    if (!native.advance(State::Connecting) || native.advance(State::Connecting)
        || !native.advance(State::Authenticating) || native.isActive()
        || !native.advance(State::Connected) || !native.isActive()
        || !native.connectedAt().isValid())
        qFatal("Invalid native startup sequence");
    QThread::msleep(10);
    if (!native.advance(State::Disconnected) || native.isActive() || native.durationMs() <= 0)
        qFatal("Disconnection did not end the active interval");
    const auto duration = native.durationMs();
    QThread::msleep(10);
    if (native.advance(State::Connected) || native.fail(Error::Transport, "late")
        || !native.advance(State::Closing) || !native.advance(State::Closed)
        || native.durationMs() != duration || native.advance(State::Connecting))
        qFatal("Late signals changed a finished session");

    SessionLifecycle failed;
    if (!failed.advance(State::Connecting) || !failed.advance(State::Authenticating)
        || !failed.fail(Error::Authentication, "declined") || failed.isActive()
        || failed.advance(State::Connected) || failed.fail(Error::Transport, "late")
        || failed.failure().code != Error::Authentication || failed.failure().message != "declined")
        qFatal("Authentication failure was lost");

    SessionLifecycle external;
    if (!external.advance(State::Connecting) || !external.advance(State::ProcessRunning)
        || !external.isActive() || external.connectedAt().isValid()
        || !external.advance(State::Closing) || external.isActive()
        || !external.advance(State::Closed))
        qFatal("External process status implied a verified login");
}
