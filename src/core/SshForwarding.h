#pragma once

#include "platform/Socket.h"
#include <QStringList>
#include <libssh/libssh.h>
#include <memory>

struct SshOptions;

class SshForwarding
{
public:
    explicit SshForwarding(ssh_session session);
    ~SshForwarding();

    static bool supports(const SshOptions &options, bool forwardAgent);
    bool listen(const SshOptions &options, Platform::Socket randomSocket, bool exitOnFailure, QStringList &messages);
    void requestSessionForwards(ssh_channel shell, const QString &x11, bool forwardAgent, QStringList &messages);
    bool pump();
    int poll(int timeout);
    void close();

private:
    struct State;
    std::unique_ptr<State> m_state;
};
