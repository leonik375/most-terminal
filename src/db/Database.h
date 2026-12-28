#pragma once

#include <QObject>
#include <QSqlDatabase>
#include "core/Connection.h"

class Database : public QObject
{
    Q_OBJECT
public:
    explicit Database(QObject *parent = nullptr);
    ~Database() override;

    bool open(const QString &path);
    void close();
    bool isOpen() const;
    QString lastError() const;

    // Groups
    bool           saveGroup(const Group &group);
    bool           deleteGroup(const QString &uuid);
    QList<Group>   allGroups() const;

    // Connections
    bool                saveConnection(const Connection &conn);
    bool                deleteConnection(const QString &uuid);
    QList<Connection>   allConnections() const;
    Connection          connectionByUuid(const QString &uuid) const;

    // Global variables (key/value)
    bool                setGlobalVariable(const QString &name, const QString &value);
    QString             globalVariable(const QString &name, const QString &defaultValue = {}) const;
    QMap<QString,QString> allGlobalVariables() const;

    QByteArray exportConnectionProfiles();
    QByteArray profileSyncState(const QString &target);
    bool applyProfileSync(const QString &target, const QByteArray &expectedLocal,
                          const QByteArray &profiles, const QByteArray &state, bool validateOnly);

    // Transaction control (for batch imports)
    bool beginTransaction();
    bool commit();
    bool rollback();

signals:
    void connectionSaved(const QString &uuid);
    void connectionDeleted(const QString &uuid);
    void groupSaved(const QString &uuid);
    void groupDeleted(const QString &uuid);

private:
    bool initSchema();
    QByteArray readConnectionProfiles();
    QSqlDatabase m_db;
    QString      m_lastError;
};
