#include "DesktopBridge.h"
#include "Endpoint.h"
#include "core/ConnectionManager.h"
#include "core/SessionManager.h"
#include "core/Session.h"
#include <QCryptographicHash>
#include <QFileInfo>
#include <QSettings>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QMetaEnum>
#include <sys/socket.h>
#include <utility>

using Object = QJsonObject;

class DesktopBridge::Peer final : public QObject
{
public:
    Peer(DesktopBridge *host, QLocalSocket *socket, int pid)
        : QObject(host), host(host), socket(socket),
          label(QStringLiteral("Local MCP (PID %1)").arg(pid))
    {
        socket->setParent(this);
        socket->setReadBufferSize(Mcp::frameLimit + 1);
        connect(socket, &QLocalSocket::disconnected, this, [this] {
            stop();
            this->host->m_peers.remove(this);
            deleteLater();
        });
        connect(socket, &QLocalSocket::readyRead, this, &Peer::receive);
        QMetaObject::invokeMethod(this, &Peer::receive, Qt::QueuedConnection);
    }

    void stop()
    {
        if (stopped) return;
        stopped = true;
        if (agent) agent->release();
        buffer.clear();
        socket->abort();
    }

private:
    DesktopBridge *host;
    QLocalSocket *socket;
    const QString label;
    std::unique_ptr<AgentSession> agent;
    SessionLifecycle::State state = SessionLifecycle::State::Created;
    QString buffer;
    bool truncated = false;
    bool stopped = false;
    QUuid pending;
    int waiting = 0;

    void receive()
    {
        while (!stopped && socket->canReadLine()) {
            const auto request = QJsonDocument::fromJson(socket->readLine()).object();
            const int id = request.value("id").toInt();
            if (id <= 0) return stop();
            call(id, request.value("tool").toString(), request.value("args").toObject());
        }
        if (socket->bytesAvailable() >= Mcp::frameLimit) stop();
    }

    void reply(int id, Object result, bool error = false)
    {
        if (stopped) return;
        const auto line = QJsonDocument(Object{{"id", id}, {"error", error}, {"result", result}})
                              .toJson(QJsonDocument::Compact) + '\n';
        if (line.size() > Mcp::frameLimit || socket->bytesToWrite() + line.size() > Mcp::queueLimit)
            return stop();
        socket->write(line);
    }

    void reject(int id)
    {
        reply(id, {{"message", "Unavailable, denied, expired or no longer shared."}}, true);
    }

    static Object status(QUuid sessionId, SessionLifecycle::State state)
    {
        const auto states = QMetaEnum::fromType<SessionLifecycle::State>();
        return {{"session_id", sessionId.toString(QUuid::WithoutBraces)},
                {"state", QString::fromLatin1(states.valueToKey(int(state)))}};
    }

    void newAgent()
    {
        agent = host->m_sessions->createAgent(label, AgentSession::Review::McpPreferences);
        state = SessionLifecycle::State::Created;
        connect(agent.get(), &AgentSession::stateChanged, this, [this](auto next) { state = next; });
        connect(agent.get(), &AgentSession::output, this, [this](const QString &text) {
            buffer.append(text);
            if (buffer.size() > 32768) {
                buffer.remove(0, buffer.size() - 32768);
                if (buffer.front().isLowSurrogate()) buffer.remove(0, 1);
                truncated = true;
            }
        });
        connect(agent.get(), &AgentSession::released, this, [this] {
            buffer.clear();
            truncated = false;
        });
        connect(agent.get(), &AgentSession::decided, this, [this](QUuid key, bool accepted) {
            if (key != pending || !waiting) return;
            const auto id = std::exchange(waiting, 0);
            pending = {};
            if (accepted && !agent->sessionId().isNull()) reply(id, status(agent->sessionId(), state));
            else reject(id);
        });
    }

    void call(int id, const QString &name, const Object &args)
    {
        if (name == "cancel") {
            if (waiting == id && !pending.isNull()) {
                waiting = 0;
                host->m_sessions->decide(std::exchange(pending, QUuid{}), false);
            }
            return;
        }
        if (name == "list_connections") {
            QJsonArray profiles;
            for (const auto &profile : host->m_profiles->connections()) {
                if (host->m_shared.contains(profile.uuid) && SessionManager::agentEligible(profile))
                    profiles.append(Object{{"connection_id", profile.uuid}, {"name", profile.name}});
            }
            return reply(id, {{"connections", profiles}});
        }
        if (name == "list_sessions") {
            QJsonArray sessions;
            for (const auto *session : host->m_sessions->sessions()) {
                const auto &connection = session->connection();
                if (!session->isActive() || connection.method != "ssh"
                    || !host->m_shared.contains(connection.uuid)) continue;
                // A tab can outlive an edit to the saved SSH target.
                const auto profile = host->m_profiles->connectionByUuid(connection.uuid);
                if (!SessionManager::agentEligible(profile) || profile.host != connection.host
                    || profile.port != connection.port || profile.username != connection.username) continue;
                auto entry = status(session->id(), session->state());
                entry.insert("connection_id", profile.uuid);
                entry.insert("name", profile.name);
                entry.insert("controlled_by_client", agent && agent->sessionId() == session->id());
                sessions.append(entry);
            }
            return reply(id, {{"sessions", sessions}});
        }
        if (name == "attach_session") {
            const QUuid sessionId(args.value("session_id").toString());
            const auto *session = host->m_sessions->sessionById(sessionId);
            if (waiting || (agent && !agent->sessionId().isNull()) || !session
                || !host->m_shared.contains(session->connection().uuid)) return reject(id);
            newAgent();
            pending = agent->requestAttach(sessionId);
        } else if (name == "request_session") {
            const auto profile = args.value("connection_id").toString();
            if (waiting || (agent && !agent->sessionId().isNull()) || !host->m_shared.contains(profile))
                return reject(id);
            newAgent();
            pending = agent->requestOpen(profile);
        } else {
            if (!agent || agent->sessionId().isNull()
                || args.value("session_id").toString() != agent->sessionId().toString(QUuid::WithoutBraces))
                return reject(id);
            if (name == "session_status") return reply(id, status(agent->sessionId(), state));
            if (name == "read_output") {
                reply(id, {{"text", buffer}, {"truncated", truncated}});
                buffer.clear();
                truncated = false;
                return;
            }
            if (name == "release_session") {
                agent->release();
                return reply(id, {{"released", true}});
            }
            if (name != "send_input" || waiting) return reject(id);
            pending = agent->requestLine(args.value("line").toString());
        }
        if (pending.isNull()) return reject(id);
        waiting = id;
    }
};

DesktopBridge::DesktopBridge(ConnectionManager *profiles, SessionManager *sessions, QObject *parent)
    : QObject(parent), m_profiles(profiles), m_sessions(sessions)
{
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (auto *socket = m_server.nextPendingConnection()) {
            ucred peer{};
            socklen_t size = sizeof(peer);
            if (m_peers.size() >= 16 || getsockopt(socket->socketDescriptor(), SOL_SOCKET,
                    SO_PEERCRED, &peer, &size) != 0 || peer.uid != geteuid()) {
                socket->abort();
                socket->deleteLater();
                continue;
            }
            m_peers.insert(new Peer(this, socket, peer.pid));
        }
    });
    auto invalidate = [this](const QString &id) {
        if (m_shared.contains(id) || m_permanent.contains(id))
            configure(m_shared - QSet<QString>{id}, m_permanent - QSet<QString>{id});
    };
    connect(profiles, &ConnectionManager::connectionDeleted, this, invalidate);
    connect(profiles, &ConnectionManager::connectionUpdated, this, invalidate);
    connect(profiles, &ConnectionManager::batchImportDone, this, [this] { configure({}); });
}

DesktopBridge::~DesktopBridge() { stop(); }

void DesktopBridge::stop()
{
    m_server.close();
    const auto peers = std::exchange(m_peers, {});
    for (auto *peer : peers) {
        peer->stop();
        peer->deleteLater();
    }
    m_lock.reset();
    m_shared.clear();
}

namespace {
QString digest(const QByteArray &data)
{
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

// A synced or replaced profile must not inherit access just by reusing an ID.
QString grantFor(const Connection &profile)
{
    const QJsonArray identity{profile.uuid, profile.host, profile.port, profile.username,
                              profile.authType, profile.privateKeyPath, profile.extraSshOptions,
                              profile.updatedAt};
    return digest(QJsonDocument(identity).toJson(QJsonDocument::Compact));
}
}

bool DesktopBridge::restore(const QString &databasePath)
{
    m_accessKey = "mcp/access/" + digest(QFileInfo(databasePath).absoluteFilePath().toUtf8());
    const auto saved = QSettings().value(m_accessKey).toStringList();
    if (saved.isEmpty()) return true;
    QSet<QString> restored;
    for (const auto &profile : m_profiles->connections()) {
        if (SessionManager::agentEligible(profile) && saved.contains(grantFor(profile)))
            restored.insert(profile.uuid);
    }
    return configure(restored, restored);
}

bool DesktopBridge::configure(const QSet<QString> &profiles, const QSet<QString> &permanent)
{
    if (!profiles.contains(permanent) || (!permanent.isEmpty() && m_accessKey.isEmpty()))
        return false;
    QStringList grants;
    for (const auto &id : profiles) {
        const auto profile = m_profiles->connectionByUuid(id);
        if (!SessionManager::agentEligible(profile)) return false;
        if (permanent.contains(id)) grants.append(grantFor(profile));
    }
    if (!apply(profiles)) return false;
    m_permanent = permanent;
    if (m_accessKey.isEmpty()) return true;
    QSettings settings;
    if (grants.isEmpty()) settings.remove(m_accessKey);
    else settings.setValue(m_accessKey, grants);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

bool DesktopBridge::apply(const QSet<QString> &profiles)
{
    if (profiles == m_shared) return true;
    stop();
    if (!profiles.isEmpty()) {
        const auto path = Mcp::endpoint();
        if (!path.isEmpty()) {
            auto lock = std::make_unique<QLockFile>(path + ".lock");
            lock->setStaleLockTime(0);
            if (lock->tryLock()) {
                struct stat existing{};
                if (::lstat(QFile::encodeName(path).constData(), &existing) == 0) {
                    if (!S_ISSOCK(existing.st_mode) || existing.st_uid != geteuid()) {
                        emit sharingChanged();
                        return false;
                    }
                    QLocalServer::removeServer(path);
                }
                if (m_server.listen(path)) {
                    m_lock = std::move(lock);
                    m_shared = profiles;
                }
            }
        }
    }
    emit sharingChanged();
    return m_shared == profiles;
}
