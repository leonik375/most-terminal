#pragma once

#include <QLocalServer>
#include <QTcpSocket>
#include <QTemporaryDir>

class QLocalSocket;
struct Connection;

class SshProxy final : public QObject
{
public:
    ~SshProxy() override;
    bool start(const Connection &connection);
    QString socketPath() const;

private:
    QTemporaryDir m_directory;
    QLocalServer m_server;
    QTcpSocket m_upstream;
    QLocalSocket *m_client = nullptr;
};
