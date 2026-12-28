#pragma once

#include "platform/Socket.h"
#include "Connection.h"
#include "SessionOutput.h"
#include "Sftp.h"
#include <optional>
#include "SessionLifecycle.h"
#include <memory>

#include <QByteArray>
#include <QMutex>
#include <QSize>
#include <QThread>
#include <QWaitCondition>
#include <libssh/libssh.h>

class LibsshSession final : public QThread
{
    Q_OBJECT

public:
    LibsshSession(Connection connection, std::unique_ptr<SessionOutput> output,
                  Platform::Socket randomSocket, QString proxySocket, QByteArray privateKey,
                  QObject *parent = nullptr);
    ~LibsshSession() override;

    static bool supports(const Connection &connection);

    void writeInput(const QByteArray &input);
    void setTerminalSize(QSize size);
    void answer(const QString &value, bool accepted);
    void cancel();
    void requestFiles(SftpRequest request);

signals:
    void directoryReady(const QString &path, const SftpEntries &entries);
    void fileOperationFinished(const QString &error);
    void authenticating();
    void channelReady();
    void failed(SessionLifecycle::Error code, const QString &message);
    void hostKeyQuestion(const QString &message);
    void authenticationQuestion(const QString &prompt, bool echo);

protected:
    void run() override;

private:
    bool runSession();
    bool runSftp(ssh_session ssh);
    std::optional<SftpRequest> m_request;
    bool connectSsh(ssh_session ssh, long timeout);
    bool verifyHost(ssh_session ssh, const Connection &profile, bool requireKnown);
    bool authenticate(ssh_session ssh, const Connection &profile, bool batch);
    bool fail(ssh_session ssh, const QString &message);
    bool output(QByteArrayView data);
    QString waitForAnswer();
    QString prompt(const QString &text, bool echo);
    static int keyPassphrase(const char *text, char *buffer, size_t length, int echo, int verify,
                             void *userdata);

    Connection m_connection;
    std::unique_ptr<SessionOutput> m_output;
    Platform::Socket m_randomSocket;
    QString m_proxySocket;
    QByteArray m_privateKey;
    QMutex m_mutex;
    QWaitCondition m_response;
    QString m_answer;
    bool m_answered = false;
    bool m_accepted = false;
    QByteArray m_input;
    QSize m_size{80, 24};
    SessionLifecycle::Error m_errorCode = SessionLifecycle::Error::Transport;
    QString m_error;
};
