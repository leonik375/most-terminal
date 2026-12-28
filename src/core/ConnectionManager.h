#pragma once

#include <QObject>
#include "Connection.h"
#include "sync/ProfileSyncPlugin.h"

class Database;

// ---------------------------------------------------------------------------
// ConnectionManager — single owner of the Database, coordinates all CRUD.
// All UI code goes through this class; nothing talks to Database directly.
// ---------------------------------------------------------------------------

class ConnectionManager : public QObject, public ProfileSyncContext
{
    Q_OBJECT
public:
    explicit ConnectionManager(Database *db, QObject *parent = nullptr);

    // Groups
    QList<Group>  groups()                        const;
    bool          addGroup(Group &group);           // fills uuid if empty
    bool          updateGroup(const Group &group);
    bool          deleteGroup(const QString &uuid);

    // Connections
    QList<Connection> connections()               const;
    QList<Connection> connectionsInGroup(const QString &groupUuid) const;
    Connection        connectionByUuid(const QString &uuid) const;
    bool              addConnection(Connection &conn);   // fills uuid/timestamps
    bool              updateConnection(Connection &conn);
    bool              deleteConnection(const QString &uuid);

    bool              moveConnection(const QString &uuid, const QString &newGroupUuid);

    QByteArray readProfiles(QString &error) override;
    QByteArray readSyncState(const QString &target, QString &error) override;
    bool applyProfiles(const QString &target, const QByteArray &expectedLocal,
                       const QByteArray &profiles, const QByteArray &state,
                       bool validateOnly, QString &error) override;

    // Batch import: wraps writes in one SQLite transaction and suppresses
    // per-item signals. endBatch() returns false if the commit failed.
    void beginBatch();
    bool endBatch();
    QString lastBatchError() const { return m_lastBatchError; }

signals:
    void connectionAdded(const QString &uuid);
    void connectionUpdated(const QString &uuid);
    void connectionDeleted(const QString &uuid);
    void groupAdded(const QString &uuid);
    void groupUpdated(const QString &uuid);
    void groupDeleted(const QString &uuid);
    void batchImportDone();

private:
    Database *m_db;
    bool      m_batching = false;
    QString   m_lastBatchError;
};
