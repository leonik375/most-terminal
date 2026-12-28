#pragma once

#include <QLocalServer>
#include <QLockFile>
#include <QSet>
#include <memory>

class ConnectionManager;
class SessionManager;

class DesktopBridge final : public QObject
{
    Q_OBJECT
public:
    DesktopBridge(ConnectionManager *profiles, SessionManager *sessions, QObject *parent);
    ~DesktopBridge() override;
    bool restore(const QString &databasePath);
    bool configure(const QSet<QString> &profiles, const QSet<QString> &permanent = {});
    QSet<QString> permanent() const { return m_permanent; }
    QSet<QString> shared() const { return m_shared; }

signals:
    void sharingChanged();

private:
    void stop();
    bool apply(const QSet<QString> &profiles);
    QString m_accessKey;
    QSet<QString> m_permanent;
    ConnectionManager *m_profiles;
    SessionManager *m_sessions;
    QLocalServer m_server;
    std::unique_ptr<QLockFile> m_lock;
    QSet<QString> m_shared;
    class Peer;
    QSet<Peer *> m_peers;
};
