#include "SshProxy.h"
#include "Connection.h"

#include <QLocalSocket>
#include <QNetworkProxy>

namespace {
constexpr qint64 bufferSize = 64 * 1024;

void forward(QIODevice &source, QIODevice &destination)
{
    const qint64 capacity = bufferSize - destination.bytesToWrite();
    if (capacity > 0 && source.bytesAvailable() > 0)
        destination.write(source.read(capacity));
}
}

SshProxy::~SshProxy()
{
    if (m_client)
        m_client->disconnect(this);
    m_upstream.disconnect(this);
}

bool SshProxy::start(const Connection &connection)
{
    if (!m_directory.isValid() || connection.proxyHost.isEmpty() || connection.proxyPort < 1
        || connection.proxyPort > 65535 || connection.port < 1 || connection.port > 65535
        || connection.host.isEmpty())
        return false;

    const auto type = connection.proxyType == "http" ? QNetworkProxy::HttpProxy : QNetworkProxy::Socks5Proxy;
    m_upstream.setProxy(QNetworkProxy(type, connection.proxyHost, connection.proxyPort,
                                     connection.proxyUser, connection.proxyPassword));
    m_upstream.setReadBufferSize(bufferSize);
    QString host = connection.host;
    if (host.startsWith('[') && host.endsWith(']'))
        host = host.mid(1, host.size() - 2);

    connect(&m_server, &QLocalServer::newConnection, this, [this, host, port = connection.port] {
        m_client = m_server.nextPendingConnection();
        m_server.close();
        if (!m_client)
            return;
        m_client->setReadBufferSize(bufferSize);

        const auto sendToProxy = [this] {
            if (m_upstream.state() == QAbstractSocket::ConnectedState)
                forward(*m_client, m_upstream);
        };
        const auto sendToSsh = [this] {
            if (m_client->state() != QLocalSocket::ConnectedState)
                return;
            forward(m_upstream, *m_client);
            if (m_upstream.state() == QAbstractSocket::UnconnectedState && !m_upstream.bytesAvailable())
                m_client->disconnectFromServer();
        };
        connect(m_client, &QLocalSocket::readyRead, this, sendToProxy);
        connect(&m_upstream, &QTcpSocket::connected, this, sendToProxy);
        connect(&m_upstream, &QTcpSocket::bytesWritten, this, sendToProxy);
        connect(&m_upstream, &QTcpSocket::readyRead, this, sendToSsh);
        connect(m_client, &QLocalSocket::bytesWritten, this, sendToSsh);
        connect(m_client, &QLocalSocket::disconnected, this, [this] {
            m_upstream.abort();
        });
        connect(&m_upstream, &QTcpSocket::disconnected, this, sendToSsh);
        connect(&m_upstream, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
            if (error == QAbstractSocket::RemoteHostClosedError)
                return;
            qWarning("SSH proxy connection failed: %s", qPrintable(m_upstream.errorString()));
            m_client->disconnectFromServer();
        });
        m_upstream.connectToHost(host, port);
    });

    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    return m_server.listen(m_directory.filePath("ssh"));
}

QString SshProxy::socketPath() const
{
    return m_server.fullServerName();
}
