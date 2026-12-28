#include "ConnectionManager.h"
#include "db/Database.h"

#include <QDateTime>
#include <QUuid>

ConnectionManager::ConnectionManager(Database *db, QObject *parent)
    : QObject(parent), m_db(db)
{
    // Only forward saved-signals when not in a batch (avoids O(n²) reloads
    // and keeps reads out of the active write transaction).
    connect(m_db, &Database::connectionSaved, this, [this](const QString &uuid) {
        if (!m_batching) emit connectionUpdated(uuid);
    });
    connect(m_db, &Database::connectionDeleted,this, &ConnectionManager::connectionDeleted);
    connect(m_db, &Database::groupSaved, this, [this](const QString &uuid) {
        if (!m_batching) emit groupUpdated(uuid);
    });
    connect(m_db, &Database::groupDeleted,     this, &ConnectionManager::groupDeleted);
}

// ---------------------------------------------------------------------------
// Groups
// ---------------------------------------------------------------------------

QList<Group> ConnectionManager::groups() const
{
    return m_db->allGroups();
}

bool ConnectionManager::addGroup(Group &group)
{
    if (group.uuid.isEmpty())
        group.uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!m_db->saveGroup(group)) return false;
    if (!m_batching)
        emit groupAdded(group.uuid);
    return true;
}

bool ConnectionManager::updateGroup(const Group &group)
{
    return m_db->saveGroup(group);
}

bool ConnectionManager::deleteGroup(const QString &uuid)
{
    return m_db->deleteGroup(uuid);
}

// ---------------------------------------------------------------------------
// Connections
// ---------------------------------------------------------------------------

QList<Connection> ConnectionManager::connections() const
{
    return m_db->allConnections();
}

QList<Connection> ConnectionManager::connectionsInGroup(const QString &groupUuid) const
{
    QList<Connection> result;
    for (const Connection &c : m_db->allConnections()) {
        if (c.parentGroupUuid == groupUuid)
            result.append(c);
    }
    return result;
}

Connection ConnectionManager::connectionByUuid(const QString &uuid) const
{
    return m_db->connectionByUuid(uuid);
}

bool ConnectionManager::addConnection(Connection &conn)
{
    if (conn.uuid.isEmpty())
        conn.uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    conn.createdAt = conn.updatedAt = now;
    if (!m_db->saveConnection(conn)) return false;
    if (!m_batching)
        emit connectionAdded(conn.uuid);
    return true;
}

QByteArray ConnectionManager::readProfiles(QString &error)
{
    const QByteArray profiles = m_db->exportConnectionProfiles();
    error = profiles.isEmpty() ? m_db->lastError() : QString();
    return profiles;
}

QByteArray ConnectionManager::readSyncState(const QString &target, QString &error)
{
    const QByteArray state = m_db->profileSyncState(target);
    error = state.isEmpty() ? m_db->lastError() : QString();
    return state;
}

bool ConnectionManager::applyProfiles(const QString &target, const QByteArray &expectedLocal,
                                      const QByteArray &profiles, const QByteArray &state,
                                      bool validateOnly, QString &error)
{
    const bool ok = m_db->applyProfileSync(target, expectedLocal, profiles, state, validateOnly);
    error = ok ? QString() : m_db->lastError();
    if (ok && !validateOnly)
        emit batchImportDone();
    return ok;
}

void ConnectionManager::beginBatch()
{
    m_batching = true;
    m_db->beginTransaction();
}

bool ConnectionManager::endBatch()
{
    const bool ok = m_db->commit();
    if (!ok) {
        m_lastBatchError = m_db->lastError();
        m_db->rollback();
    }
    m_batching = false;
    if (ok)
        emit batchImportDone();
    return ok;
}

bool ConnectionManager::updateConnection(Connection &conn)
{
    conn.updatedAt = QDateTime::currentSecsSinceEpoch();
    return m_db->saveConnection(conn);
}

bool ConnectionManager::deleteConnection(const QString &uuid)
{
    return m_db->deleteConnection(uuid);
}

bool ConnectionManager::moveConnection(const QString &uuid, const QString &newGroupUuid)
{
    Connection c = m_db->connectionByUuid(uuid);
    if (c.uuid.isEmpty()) return false;
    c.parentGroupUuid = newGroupUuid;
    return updateConnection(c);
}
