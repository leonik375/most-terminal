#include "SessionManager.h"
#include "mcp/Approvals.h"
#include "Session.h"
#include "ConnectionManager.h"
#include "DiagnosticLog.h"
#include "LibsshSession.h"
#include "methods/SshOptions.h"
#include "ui/TerminalWidget.h"
#include <QTimer>
#include <algorithm>
#include <utility>

namespace {
const QString dedicatedOptions = QStringLiteral("-F none ");

bool visibleText(const QString &value, int limit)
{
    return !value.trimmed().isEmpty() && value.size() <= limit
        && std::all_of(value.begin(), value.end(), [](QChar c) {
            return c.isPrint() && c.category() != QChar::Other_Format
                && c.category() != QChar::Separator_Line && c.category() != QChar::Separator_Paragraph;
        });
}
}

// Restrict agent requests to dedicated native shells. Never silently launch
// an external client, local hook, forwarding rule or interactive automation.
bool SessionManager::agentEligible(const Connection &profile)
{
    const auto options = SshOptions::parse(profile.extraSshOptions);
    return !profile.uuid.isEmpty() && profile.method == "ssh" && LibsshSession::supports(profile)
        && visibleText(profile.host, 255) && visibleText(profile.username, 128)
        && profile.port > 0 && profile.port <= 65535
        && profile.credentialProviderId.isEmpty() && profile.proxyType.isEmpty()
        && profile.jumpHost.isEmpty() && !profile.useAgent
        && profile.preCommands.isEmpty() && profile.postCommands.isEmpty()
        && profile.expectRules.isEmpty() && options.x11.isEmpty()
        && !options.tunnelOnly && !options.randomSocks && options.localForwards.isEmpty()
        && options.remoteForwards.isEmpty() && options.socksForwards.isEmpty()
        && !options.advanced.contains("-F");
}

namespace {
QString target(const Connection &profile)
{
    return QStringLiteral("%1@%2 (port %3)").arg(profile.username, profile.host).arg(profile.port);
}
}

AgentSession::AgentSession(SessionManager *manager, QString label, Review review)
    : m_review(review), m_manager(manager), m_label(std::move(label)) {}

AgentSession::~AgentSession()
{
    blockSignals(true);
    release();
}

QUuid AgentSession::requestOpen(const QString &profileId)
{
    if (!m_manager || !m_session.isNull() || profileId.isEmpty()) return {};
    return m_manager->request(this, profileId, {});
}

QUuid AgentSession::requestAttach(const QUuid &id)
{
    if (!m_manager || !m_session.isNull() || id.isNull()) return {};
    return m_manager->request(this, {}, {}, id);
}

QUuid AgentSession::requestLine(const QString &line)
{
    if (!m_manager || m_session.isNull() || !visibleText(line, 1024)) return {};
    return m_manager->request(this, {}, line);
}

void AgentSession::release()
{
    if (m_manager) m_manager->release(this);
}

SessionManager::SessionManager(QObject *parent, DiagnosticLog *log, ConnectionManager *profiles)
    : QObject(parent), m_log(log), m_profiles(profiles)
{
    if (!profiles) return;
    connect(profiles, &ConnectionManager::connectionUpdated, this, &SessionManager::invalidateProfile);
    connect(profiles, &ConnectionManager::connectionDeleted, this, [this](const QString &id) {
        invalidateProfile(id);
        if (!id.isEmpty()) McpApprovals{}.save(id);
    });
    connect(profiles, &ConnectionManager::batchImportDone, this, [this] { invalidateProfile({}); });
}

void SessionManager::invalidateProfile(const QString &id)
{
    const auto requests = m_pending.keys();
    for (const auto &key : requests) {
        const auto pending = m_pending.value(key);
        if ((pending.review.sessionId.isNull() || pending.review.attaching)
            && (id.isEmpty() || pending.profileId == id))
            decide(key, false);
    }
}

Session *SessionManager::sessionById(const QUuid &id) const
{
    for (auto *session : m_sessions)
        if (session->id() == id)
            return session;
    return nullptr;
}

QList<SessionInfo> SessionManager::inspect() const
{
    QList<SessionInfo> result;
    for (const auto *session : m_sessions) {
        const auto &life = session->lifecycle();
        result.append({life.id(), life.owner(), life.state(), life.failure().code,
                       isAgentControlled(life.id()), life.durationMs()});
    }
    return result;
}

QUuid SessionManager::openSession(const Connection &connection, SessionKeyAgent *agent,
                                  QByteArray privateKey, SessionOwner owner)
{
    return attach(new Session(connection, this, agent, std::move(privateKey), std::move(owner)), nullptr);
}

QUuid SessionManager::attach(Session *session, AgentSession *client, bool automatic)
{
    const auto id = session->id();
    if (client) {
        client->m_session = id;
        m_control.insert(id, client);
    }
    connect(session, &Session::localInput, this, [this, id] {
        cancelAttachment(id);
        takeOver(id);
    });
    if (auto *term = qobject_cast<TerminalWidget *>(session->terminalWidget())) {
        connect(term, &TerminalWidget::receivedData, this, [this, id](const QString &text) {
            auto client = m_control.value(id);
            auto *session = sessionById(id);
            if (client && session && session->state() == Session::State::Connected)
                emit client->output(text);
        });
    }
    connect(session, &Session::stateChanged, this, [this, session, id](Session::State state) {
        if (state != Session::State::Connected) cancelAttachment(id);
        if (m_log) m_log->record(session->lifecycle());
        if (auto client = m_control.value(id)) {
            emit client->stateChanged(state);
            if (state == Session::State::Failed || state == Session::State::Disconnected
                || state == Session::State::Closing)
                takeOver(id);
        }
        emit sessionStateChanged(id, state);
    });
    const auto &groupId = session->connection().parentGroupUuid;
    if (m_profiles && !groupId.isEmpty()) {
        for (const auto &group : m_profiles->groups()) {
            if (group.uuid == groupId) {
                session->setGroupName(group.name);
                break;
            }
        }
    }
    m_sessions.append(session);
    if (m_log) {
        m_log->record(session->lifecycle());
        if (client) m_log->record(automatic ? DiagnosticLog::Control::OpenAutoApproved
                                            : DiagnosticLog::Control::OpenApproved, id);
    }
    emit sessionAdded(session);
    if (m_sessions.contains(session)) session->start();
    return id;
}

std::unique_ptr<AgentSession> SessionManager::createAgent(const QString &label, AgentSession::Review review)
{
    if (!visibleText(label, 64)) return {};
    return std::unique_ptr<AgentSession>(new AgentSession(this, label, review));
}

QString SessionManager::controllerLabel(const QUuid &id) const
{
    const auto client = m_control.value(id);
    return client ? client->m_label : QString();
}

void SessionManager::cancelAttachment(const QUuid &id)
{
    for (const auto &key : m_pending.keys()) {
        const auto review = m_pending.value(key).review;
        if (review.attaching && review.sessionId == id) decide(key, false);
    }
}

bool SessionManager::canAttach(Session *session) const
{
    if (!session || !m_profiles || session->state() != Session::State::Connected
        || isAgentControlled(session->id())) return false;
    const auto &live = session->connection();
    const auto saved = m_profiles->connectionByUuid(live.uuid);
    if (!agentEligible(saved) || live.method != saved.method || live.host != saved.host
        || live.port != saved.port || live.username != saved.username
        || live.authType != saved.authType || live.privateKeyPath != saved.privateKeyPath) return false;
    // The host adds this prefix when opening a dedicated MCP shell.
    auto original = live;
    if (session->lifecycle().owner().kind == SessionOwner::Kind::Agent
        && original.extraSshOptions.startsWith(dedicatedOptions))
        original.extraSshOptions.remove(0, dedicatedOptions.size());
    return original.extraSshOptions == saved.extraSshOptions && agentEligible(original);
}

QUuid SessionManager::request(AgentSession *client, const QString &profileId, const QString &line,
                              const QUuid &attachId)
{
    if (!client->m_pending.isNull()) return {};
    const bool attaching = !attachId.isNull();
    const auto id = attaching ? attachId : client->m_session;
    QString destination;
    QString profileKey = profileId;
    if (attaching) {
        auto *session = sessionById(id);
        if (!canAttach(session)) return {};
        for (const auto &pending : std::as_const(m_pending))
            if (pending.review.sessionId == id) return {};
        destination = target(session->connection());
        profileKey = session->connection().uuid;
    } else if (id.isNull()) {
        if (!m_profiles) return {};
        const auto profile = m_profiles->connectionByUuid(profileId);
        if (!agentEligible(profile)) return {};
        destination = target(profile);
    } else {
        auto *session = sessionById(id);
        if (m_control.value(id) != client || !session || session->state() != Session::State::Connected)
            return {};
        destination = target(session->connection());
        profileKey = session->connection().uuid;
    }

    const auto key = QUuid::createUuid();
    const auto policy = client->m_review == AgentSession::Review::McpPreferences
        ? McpApprovals::effective(profileKey) : McpApprovals{McpApprovals::Ask, McpApprovals::Ask};
    const bool automatic = !attaching && (id.isNull() ? policy.connection : policy.command) == McpApprovals::Automatic;
    const SessionApproval review{key, id, client->m_label, destination, line,
                                 policy.command == McpApprovals::Automatic, attaching};
    client->m_pending = key;
    m_pending.insert(key, {client, review, profileKey, QDeadlineTimer(60000), automatic});
    if (automatic) {
        // Return the request ID before notifying the bridge, even without a dialog.
        QTimer::singleShot(0, this, [this, key] { decide(key, true); });
    } else {
        QTimer::singleShot(60000, Qt::PreciseTimer, this, [this, key] { decide(key, false); });
        emit approvalRequested(review);
    }
    return key;
}

bool SessionManager::decide(QUuid key, bool approve)
{
    if (!m_pending.contains(key)) return false;
    const auto pending = m_pending.take(key);
    auto client = pending.client;
    const auto id = pending.review.sessionId;
    bool accepted = false;
    if (client) client->m_pending = QUuid{};
    if (pending.automatic && approve) {
        const auto policy = McpApprovals::effective(pending.profileId);
        approve = (id.isNull() ? policy.connection : policy.command) == McpApprovals::Automatic;
    }
    if (client && approve && !pending.deadline.hasExpired()) {
        if (id.isNull() && m_profiles && client->m_session.isNull()) {
            auto profile = m_profiles->connectionByUuid(pending.profileId);
            if (agentEligible(profile) && target(profile) == pending.review.target) {
                profile.extraSshOptions.prepend(dedicatedOptions);
                auto *session = new Session(profile, this, nullptr, {},
                                            {SessionOwner::Kind::Agent, client->m_label});
                attach(session, client, pending.automatic);
                accepted = true;
            }
        } else if (pending.review.attaching && client->m_session.isNull()) {
            auto *session = sessionById(id);
            if (canAttach(session) && session->connection().uuid == pending.profileId) {
                client->m_session = id;
                m_control.insert(id, client);
                if (m_log) m_log->record(DiagnosticLog::Control::AttachApproved, id);
                emit client->stateChanged(session->state());
                emit controlChanged(id);
                accepted = true;
            }
        } else if (!id.isNull() && m_control.value(id) == client) {
            if (auto *session = sessionById(id))
                accepted = session->sendShellInput(pending.review.line.toUtf8() + '\r');
            if (accepted && m_log)
                m_log->record(pending.automatic ? DiagnosticLog::Control::InputAutoApproved
                                                : DiagnosticLog::Control::InputApproved, id);
        }
    }
    if (!accepted && m_log) m_log->record(DiagnosticLog::Control::RequestDenied, id);
    emit approvalEnded(key);
    if (client) emit client->decided(key, accepted);
    return true;
}

bool SessionManager::isAgentControlled(const QUuid &id) const
{
    return !m_control.value(id).isNull();
}

void SessionManager::release(AgentSession *client)
{
    const auto id = client->m_session;
    const auto pending = client->m_pending;
    client->m_manager = nullptr;
    client->m_session = QUuid{};
    m_control.remove(id);
    QPointer<AgentSession> alive(client);
    if (!pending.isNull()) decide(pending, false);
    if (!id.isNull()) {
        if (m_log) m_log->record(DiagnosticLog::Control::Released, id);
        emit controlChanged(id);
    }
    if (alive) emit alive->released();
}

bool SessionManager::takeOver(const QUuid &id)
{
    auto client = m_control.value(id);
    if (!client) return false;
    release(client);
    return true;
}

bool SessionManager::interrupt(const QUuid &id)
{
    auto *session = sessionById(id);
    if (!session || !session->sendShellInput(QByteArray(1, '\x03'))) return false;
    if (m_log) m_log->record(DiagnosticLog::Control::Interrupted, id);
    if (auto client = m_control.value(id); client && !client->m_pending.isNull())
        decide(client->m_pending, false);
    return true;
}

bool SessionManager::closeById(const QUuid &id)
{
    auto *session = sessionById(id);
    if (!session) return false;
    closeSession(session);
    return true;
}

void SessionManager::closeSession(Session *session)
{
    if (!m_sessions.removeOne(session)) return;
    cancelAttachment(session->id());
    takeOver(session->id());
    emit sessionRemoved(session);
    if (session->state() == Session::State::Closed) {
        session->deleteLater();
        return;
    }
    connect(session, &Session::stateChanged, session, [session](Session::State state) {
        if (state == Session::State::Closed) session->deleteLater();
    });
    session->close();
}
