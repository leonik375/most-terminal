#pragma once

#include <QObject>
#include <QLocalSocket>
#include <QJsonObject>
#include <functional>

// ---------------------------------------------------------------------------
// KeePassProxy — speaks the keepassxc-proxy protocol over a Unix socket.
//
// Usage:
//   auto *kp = new KeePassProxy(this);
//   kp->connect();
//   kp->getCredentials("https://myhost", [](const QString& user, const QString& pass) {
//       // use credentials
//   });
//
// The protocol is documented at:
//   https://github.com/keepassxreboot/keepassxc-browser/blob/develop/keepassxc-protocol.md
// ---------------------------------------------------------------------------

class KeePassProxy : public QObject
{
    Q_OBJECT
public:
    explicit KeePassProxy(QObject *parent = nullptr);

    // Connect to the running KeePassXC instance.
    // Returns false immediately if the socket path is not found.
    bool connectToKeePass();

    void disconnect();
    bool isConnected() const;

    // Request credentials for a given URL/host.
    // callback(username, password) is invoked on success; both empty strings on failure.
    using CredentialCallback = std::function<void(const QString &user, const QString &pass)>;
    void getCredentials(const QString &url, CredentialCallback callback);

signals:
    void connected();
    void disconnected();
    void error(const QString &message);

private slots:
    void onReadyRead();
    void onDisconnected();

private:
    void sendRequest(const QJsonObject &request);
    QJsonObject makeAssociateRequest() const;

    QLocalSocket            *m_socket   = nullptr;
    bool                     m_associated = false;
    QList<CredentialCallback> m_pendingCallbacks;
    QByteArray               m_readBuffer;
};
