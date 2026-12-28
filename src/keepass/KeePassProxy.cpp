#include "KeePassProxy.h"

#include <QLocalSocket>
#include <QJsonDocument>
#include <QJsonArray>
#include <QStandardPaths>
#include <QDir>
#include <QCryptographicHash>

// The keepassxc-proxy socket is at $XDG_RUNTIME_DIR/org.keepassxc.KeePassXC.BrowserServer
// or a fallback under /tmp.

static QString socketPath()
{
    const QString runtimeDir =
        QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (!runtimeDir.isEmpty()) {
        const QString p = runtimeDir + "/org.keepassxc.KeePassXC.BrowserServer";
        if (QFile::exists(p)) return p;
    }
    return "/tmp/org.keepassxc.KeePassXC.BrowserServer";
}

KeePassProxy::KeePassProxy(QObject *parent) : QObject(parent)
{
    m_socket = new QLocalSocket(this);
    connect(m_socket, &QLocalSocket::readyRead,
            this,     &KeePassProxy::onReadyRead);
    connect(m_socket, &QLocalSocket::disconnected,
            this,     &KeePassProxy::onDisconnected);
}

bool KeePassProxy::connectToKeePass()
{
    const QString path = socketPath();
    if (!QFile::exists(path)) {
        emit error("KeePassXC socket not found: " + path);
        return false;
    }
    m_socket->connectToServer(path);
    if (!m_socket->waitForConnected(2000)) {
        emit error("Could not connect to KeePassXC: " + m_socket->errorString());
        return false;
    }
    emit connected();
    return true;
}

void KeePassProxy::disconnect()
{
    m_socket->disconnectFromServer();
}

bool KeePassProxy::isConnected() const
{
    return m_socket->state() == QLocalSocket::ConnectedState;
}

void KeePassProxy::getCredentials(const QString &url, CredentialCallback callback)
{
    if (!isConnected()) {
        callback({}, {});
        return;
    }
    m_pendingCallbacks.append(callback);

    QJsonObject req;
    req["action"]    = "get-logins";
    req["url"]       = url;
    req["submitUrl"] = url;
    sendRequest(req);
}

void KeePassProxy::sendRequest(const QJsonObject &request)
{
    const QByteArray data = QJsonDocument(request).toJson(QJsonDocument::Compact);
    // keepassxc-proxy protocol: 4-byte little-endian length prefix
    const quint32 len = static_cast<quint32>(data.size());
    QByteArray msg;
    msg.append(reinterpret_cast<const char*>(&len), 4);
    msg.append(data);
    m_socket->write(msg);
}

void KeePassProxy::onReadyRead()
{
    m_readBuffer += m_socket->readAll();

    while (m_readBuffer.size() >= 4) {
        quint32 len = 0;
        memcpy(&len, m_readBuffer.constData(), 4);
        if (m_readBuffer.size() < static_cast<int>(4 + len))
            break;

        const QByteArray payload = m_readBuffer.mid(4, len);
        m_readBuffer.remove(0, 4 + len);

        const QJsonObject resp = QJsonDocument::fromJson(payload).object();

        if (!m_pendingCallbacks.isEmpty()) {
            auto cb = m_pendingCallbacks.takeFirst();
            const QJsonArray entries = resp["entries"].toArray();
            if (!entries.isEmpty()) {
                const QJsonObject entry = entries.first().toObject();
                cb(entry["login"].toString(), entry["password"].toString());
            } else {
                cb({}, {});
            }
        }
    }
}

void KeePassProxy::onDisconnected()
{
    m_associated = false;
    // Drain pending callbacks
    for (auto &cb : m_pendingCallbacks) cb({}, {});
    m_pendingCallbacks.clear();
    emit disconnected();
}
