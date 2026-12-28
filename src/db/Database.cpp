#include "Database.h"

#include <QSqlQuery>
#include <QSqlError>
#include <QSqlRecord>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDateTime>


// ---------------------------------------------------------------------------
// JSON blob helpers — defined early so saveConnection/rowToConnection can use them
// ---------------------------------------------------------------------------

static QByteArray encodeExpectRules(const QList<ExpectRule> &rules)
{
    QJsonArray arr;
    for (const auto &r : rules) {
        arr.append(QJsonObject{
            {"pattern",  r.pattern},
            {"response", r.response},
            {"delayMs",  r.delayMs},
            {"isRegex",  r.isRegex},
            {"enabled",  r.enabled},
        });
    }
    return QJsonDocument(arr).toJson(QJsonDocument::Compact);
}

static QList<ExpectRule> decodeExpectRules(const QByteArray &data)
{
    QList<ExpectRule> result;
    if (data.isEmpty()) return result;
    const QJsonArray arr = QJsonDocument::fromJson(data).array();
    for (const auto &v : arr) {
        const QJsonObject o = v.toObject();
        ExpectRule r;
        r.pattern  = o["pattern"].toString();
        r.response = o["response"].toString();
        r.delayMs  = o["delayMs"].toInt();
        r.isRegex  = o["isRegex"].toBool();
        r.enabled  = o["enabled"].toBool(true);
        result.append(r);
    }
    return result;
}

static QByteArray encodePrePostCommands(const QList<PrePostCommand> &cmds)
{
    QJsonArray arr;
    for (const auto &c : cmds)
        arr.append(QJsonObject{{"command", c.command}, {"enabled", c.enabled}});
    return QJsonDocument(arr).toJson(QJsonDocument::Compact);
}

static QList<PrePostCommand> decodePrePostCommands(const QByteArray &data)
{
    QList<PrePostCommand> result;
    if (data.isEmpty()) return result;
    for (const auto &v : QJsonDocument::fromJson(data).array()) {
        const QJsonObject o = v.toObject();
        result.append({o["command"].toString(), o["enabled"].toBool(true)});
    }
    return result;
}

static QByteArray encodeVariables(const QList<ConnectionVariable> &vars)
{
    QJsonArray arr;
    for (const auto &v : vars)
        arr.append(QJsonObject{{"name", v.name}, {"value", v.value}});
    return QJsonDocument(arr).toJson(QJsonDocument::Compact);
}

static QList<ConnectionVariable> decodeVariables(const QByteArray &data)
{
    QList<ConnectionVariable> result;
    if (data.isEmpty()) return result;
    for (const auto &v : QJsonDocument::fromJson(data).array()) {
        const QJsonObject o = v.toObject();
        result.append({o["name"].toString(), o["value"].toString()});
    }
    return result;
}

Database::Database(QObject *parent) : QObject(parent) {}

Database::~Database()
{
    close();
    if (m_db.isValid()) {
        const QString name = m_db.connectionName();
        m_db = QSqlDatabase();
        QSqlDatabase::removeDatabase(name);
    }
}

bool Database::open(const QString &path)
{
    close();
    if (!m_db.isValid())
        m_db = QSqlDatabase::addDatabase("QSQLITE", QUuid::createUuid().toString());
    m_db.setDatabaseName(path);
    if (!m_db.open()) {
        m_lastError = m_db.lastError().text();
        return false;
    }

    QSqlQuery q(m_db);
    q.exec("PRAGMA journal_mode=WAL");
    q.exec("PRAGMA foreign_keys=ON");

    return initSchema();
}

void Database::close()
{
    if (m_db.isOpen())
        m_db.close();
}

bool Database::isOpen() const
{
    return m_db.isOpen();
}

QString Database::lastError() const
{
    return m_lastError;
}

// ---------------------------------------------------------------------------
// Schema
// ---------------------------------------------------------------------------

bool Database::initSchema()
{
    QSqlQuery q(m_db);
    const QStringList ddl = {
        R"(CREATE TABLE IF NOT EXISTS groups (
            uuid        TEXT PRIMARY KEY,
            parent_uuid TEXT,
            name        TEXT NOT NULL,
            description TEXT,
            expanded    INTEGER NOT NULL DEFAULT 0,
            sort_order  INTEGER NOT NULL DEFAULT 0
        ))",
        R"(CREATE TABLE IF NOT EXISTS connections (
            uuid              TEXT PRIMARY KEY,
            group_uuid        TEXT,
            name              TEXT NOT NULL,
            description       TEXT,
            method            TEXT NOT NULL DEFAULT 'ssh',
            host              TEXT,
            port              INTEGER NOT NULL DEFAULT 22,
            username          TEXT,
            auth_type         TEXT NOT NULL DEFAULT 'password',
            password          TEXT,
            credential_provider TEXT,
            credential_reference TEXT,
            private_key_path  TEXT,
            use_agent         INTEGER NOT NULL DEFAULT 0,
            proxy_type        TEXT,
            proxy_host        TEXT,
            proxy_port        INTEGER NOT NULL DEFAULT 0,
            proxy_user        TEXT,
            proxy_password    TEXT,
            extra_ssh_options TEXT,
            jump_host         TEXT,
            jump_key_path     TEXT,
            color_scheme      TEXT,
            font_family       TEXT,
            font_size         INTEGER NOT NULL DEFAULT 12,
            terminal_type     TEXT NOT NULL DEFAULT 'xterm-256color',
            unlimited_scrollback INTEGER NOT NULL DEFAULT 0,
            scrollback_lines  INTEGER NOT NULL DEFAULT 5000,
            expect_rules      BLOB,
            pre_commands      BLOB,
            post_commands     BLOB,
            variables         BLOB,
            favourite         INTEGER NOT NULL DEFAULT 0,
            notes             TEXT,
            created_at        INTEGER NOT NULL DEFAULT 0,
            updated_at        INTEGER NOT NULL DEFAULT 0,
            FOREIGN KEY(group_uuid) REFERENCES groups(uuid) ON DELETE SET NULL
        ))",
        R"(CREATE TABLE IF NOT EXISTS global_variables (
            name  TEXT PRIMARY KEY,
            value TEXT
        ))",
        R"(CREATE TABLE IF NOT EXISTS profile_sync_state (
            target TEXT PRIMARY KEY,
            state  BLOB NOT NULL
        ))",
    };

    for (const QString &sql : ddl) {
        if (!q.exec(sql)) {
            m_lastError = q.lastError().text();
            return false;
        }
    }
    const auto columns = m_db.record("connections");
    const QStringList addedColumns{"credential_provider", "credential_reference", "jump_key_path"};
    for (const QString &column : addedColumns) {
        if (!columns.contains(column) && !q.exec("ALTER TABLE connections ADD COLUMN " + column + " TEXT")) {
            m_lastError = q.lastError().text();
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Groups
// ---------------------------------------------------------------------------

bool Database::saveGroup(const Group &g)
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO groups (uuid, parent_uuid, name, description, expanded)
        VALUES (:uuid, :parent, :name, :desc, :expanded)
        ON CONFLICT(uuid) DO UPDATE SET
            parent_uuid = excluded.parent_uuid,
            name        = excluded.name,
            description = excluded.description,
            expanded    = excluded.expanded
    )");
    q.bindValue(":uuid",     g.uuid);
    q.bindValue(":parent",   g.parentUuid.isEmpty() ? QVariant() : g.parentUuid);
    q.bindValue(":name",     g.name);
    q.bindValue(":desc",     g.description);
    q.bindValue(":expanded", g.expanded ? 1 : 0);

    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    emit groupSaved(g.uuid);
    return true;
}

bool Database::deleteGroup(const QString &uuid)
{
    QSqlQuery q(m_db);
    q.prepare("DELETE FROM groups WHERE uuid = ?");
    q.addBindValue(uuid);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    emit groupDeleted(uuid);
    return true;
}

QList<Group> Database::allGroups() const
{
    QList<Group> result;
    QSqlQuery q(m_db);
    q.exec("SELECT uuid, parent_uuid, name, description, expanded FROM groups ORDER BY sort_order, name");
    while (q.next()) {
        Group g;
        g.uuid        = q.value(0).toString();
        g.parentUuid  = q.value(1).toString();
        g.name        = q.value(2).toString();
        g.description = q.value(3).toString();
        g.expanded    = q.value(4).toInt() != 0;
        result.append(g);
    }
    return result;
}

// ---------------------------------------------------------------------------
// Connections
// ---------------------------------------------------------------------------

bool Database::saveConnection(const Connection &c)
{
    QSqlQuery q(m_db);
    q.prepare(R"(
        INSERT INTO connections (
            uuid, group_uuid, name, description, method,
            host, port, username, auth_type, password, credential_provider, credential_reference,
            private_key_path, use_agent,
            proxy_type, proxy_host, proxy_port, proxy_user, proxy_password,
            extra_ssh_options, jump_host, jump_key_path,
            color_scheme, font_family, font_size, terminal_type,
            unlimited_scrollback, scrollback_lines,
            expect_rules, pre_commands, post_commands, variables,
            favourite, notes, created_at, updated_at
        ) VALUES (
            :uuid, :group_uuid, :name, :description, :method,
            :host, :port, :username, :auth_type, :password, :credential_provider, :credential_reference,
            :private_key_path, :use_agent,
            :proxy_type, :proxy_host, :proxy_port, :proxy_user, :proxy_password,
            :extra_ssh_options, :jump_host, :jump_key_path,
            :color_scheme, :font_family, :font_size, :terminal_type,
            :unlimited_scrollback, :scrollback_lines,
            :expect_rules, :pre_commands, :post_commands, :variables,
            :favourite, :notes, :created_at, :updated_at
        )
        ON CONFLICT(uuid) DO UPDATE SET
            group_uuid           = excluded.group_uuid,
            name                 = excluded.name,
            description          = excluded.description,
            method               = excluded.method,
            host                 = excluded.host,
            port                 = excluded.port,
            username             = excluded.username,
            auth_type            = excluded.auth_type,
            password             = excluded.password,
            credential_provider  = excluded.credential_provider,
            credential_reference = excluded.credential_reference,
            private_key_path     = excluded.private_key_path,
            use_agent            = excluded.use_agent,
            proxy_type           = excluded.proxy_type,
            proxy_host           = excluded.proxy_host,
            proxy_port           = excluded.proxy_port,
            proxy_user           = excluded.proxy_user,
            proxy_password       = excluded.proxy_password,
            extra_ssh_options    = excluded.extra_ssh_options,
            jump_host            = excluded.jump_host,
            jump_key_path        = excluded.jump_key_path,
            color_scheme         = excluded.color_scheme,
            font_family          = excluded.font_family,
            font_size            = excluded.font_size,
            terminal_type        = excluded.terminal_type,
            unlimited_scrollback = excluded.unlimited_scrollback,
            scrollback_lines     = excluded.scrollback_lines,
            expect_rules         = excluded.expect_rules,
            pre_commands         = excluded.pre_commands,
            post_commands        = excluded.post_commands,
            variables            = excluded.variables,
            favourite            = excluded.favourite,
            notes                = excluded.notes,
            updated_at           = excluded.updated_at
    )");

    q.bindValue(":uuid",                c.uuid);
    q.bindValue(":group_uuid",          c.parentGroupUuid.isEmpty() ? QVariant() : c.parentGroupUuid);
    q.bindValue(":name",                c.name);
    q.bindValue(":description",         c.description);
    q.bindValue(":method",              c.method);
    q.bindValue(":host",                c.host.trimmed());
    q.bindValue(":port",                c.port);
    q.bindValue(":username",            c.username);
    q.bindValue(":auth_type",           c.authType.isEmpty() ? "password" : c.authType);
    q.bindValue(":password", c.credentialProviderId.isEmpty() ? c.password : QString());
    q.bindValue(":credential_provider",  c.credentialProviderId);
    q.bindValue(":credential_reference", c.credentialReference);
    q.bindValue(":private_key_path",    c.privateKeyPath);
    q.bindValue(":use_agent",           c.useAgent ? 1 : 0);
    q.bindValue(":proxy_type",          c.proxyType);
    q.bindValue(":proxy_host",          c.proxyHost);
    q.bindValue(":proxy_port",          c.proxyPort);
    q.bindValue(":proxy_user",          c.proxyUser);
    q.bindValue(":proxy_password",      c.proxyPassword);
    q.bindValue(":extra_ssh_options",   c.extraSshOptions);
    q.bindValue(":jump_host",           c.jumpHost);
    q.bindValue(":jump_key_path",       c.jumpKeyPath);
    q.bindValue(":color_scheme",        c.colorScheme);
    q.bindValue(":font_family",         c.fontFamily);
    q.bindValue(":font_size",           c.fontSize);
    q.bindValue(":terminal_type",       c.terminalType);
    q.bindValue(":unlimited_scrollback",c.unlimitedScrollback ? 1 : 0);
    q.bindValue(":scrollback_lines",    c.scrollbackLines);
    q.bindValue(":expect_rules",        encodeExpectRules(c.expectRules));
    q.bindValue(":pre_commands",        encodePrePostCommands(c.preCommands));
    q.bindValue(":post_commands",       encodePrePostCommands(c.postCommands));
    q.bindValue(":variables",           encodeVariables(c.variables));
    q.bindValue(":favourite",           c.favourite ? 1 : 0);
    q.bindValue(":notes",               c.notes);
    q.bindValue(":created_at",          c.createdAt);
    q.bindValue(":updated_at",          c.updatedAt);

    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    emit connectionSaved(c.uuid);
    return true;
}

bool Database::deleteConnection(const QString &uuid)
{
    QSqlQuery q(m_db);
    q.prepare("DELETE FROM connections WHERE uuid = ?");
    q.addBindValue(uuid);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    emit connectionDeleted(uuid);
    return true;
}

static Connection rowToConnection(QSqlQuery &q)
{
    Connection c;
    c.uuid                = q.value("uuid").toString();
    c.parentGroupUuid     = q.value("group_uuid").toString();
    c.name                = q.value("name").toString();
    c.description         = q.value("description").toString();
    c.method              = q.value("method").toString();
    c.host                = q.value("host").toString();
    c.port                = q.value("port").toInt();
    c.username            = q.value("username").toString();
    c.authType            = q.value("auth_type").toString();
    c.password            = q.value("password").toString();
    c.credentialProviderId = q.value("credential_provider").toString();
    c.credentialReference = q.value("credential_reference").toString();
    c.privateKeyPath      = q.value("private_key_path").toString();
    c.useAgent            = q.value("use_agent").toInt() != 0;
    c.proxyType           = q.value("proxy_type").toString();
    c.proxyHost           = q.value("proxy_host").toString();
    c.proxyPort           = q.value("proxy_port").toInt();
    c.proxyUser           = q.value("proxy_user").toString();
    c.proxyPassword       = q.value("proxy_password").toString();
    c.extraSshOptions     = q.value("extra_ssh_options").toString();
    c.jumpHost            = q.value("jump_host").toString();
    c.jumpKeyPath         = q.value("jump_key_path").toString();
    c.colorScheme         = q.value("color_scheme").toString();
    c.fontFamily          = q.value("font_family").toString();
    c.fontSize            = q.value("font_size").toInt();
    c.terminalType        = q.value("terminal_type").toString();
    c.unlimitedScrollback = q.value("unlimited_scrollback").toInt() != 0;
    c.scrollbackLines     = q.value("scrollback_lines").toInt();
    c.expectRules         = decodeExpectRules(q.value("expect_rules").toByteArray());
    c.preCommands         = decodePrePostCommands(q.value("pre_commands").toByteArray());
    c.postCommands        = decodePrePostCommands(q.value("post_commands").toByteArray());
    c.variables           = decodeVariables(q.value("variables").toByteArray());
    c.favourite           = q.value("favourite").toInt() != 0;
    c.notes               = q.value("notes").toString();
    c.createdAt           = q.value("created_at").toLongLong();
    c.updatedAt           = q.value("updated_at").toLongLong();
    return c;
}

QList<Connection> Database::allConnections() const
{
    QList<Connection> result;
    QSqlQuery q(m_db);
    q.exec("SELECT * FROM connections ORDER BY name");
    while (q.next())
        result.append(rowToConnection(q));
    return result;
}

Connection Database::connectionByUuid(const QString &uuid) const
{
    QSqlQuery q(m_db);
    q.prepare("SELECT * FROM connections WHERE uuid = ?");
    q.addBindValue(uuid);
    q.exec();
    if (q.next())
        return rowToConnection(q);
    return {};
}

// ---------------------------------------------------------------------------
// Global variables
// ---------------------------------------------------------------------------

bool Database::setGlobalVariable(const QString &name, const QString &value)
{
    QSqlQuery q(m_db);
    q.prepare("INSERT INTO global_variables (name, value) VALUES (?, ?) "
              "ON CONFLICT(name) DO UPDATE SET value = excluded.value");
    q.addBindValue(name);
    q.addBindValue(value);
    if (!q.exec()) {
        m_lastError = q.lastError().text();
        return false;
    }
    return true;
}

QString Database::globalVariable(const QString &name, const QString &defaultValue) const
{
    QSqlQuery q(m_db);
    q.prepare("SELECT value FROM global_variables WHERE name = ?");
    q.addBindValue(name);
    q.exec();
    return q.next() ? q.value(0).toString() : defaultValue;
}

QMap<QString, QString> Database::allGlobalVariables() const
{
    QMap<QString, QString> result;
    QSqlQuery q(m_db);
    q.exec("SELECT name, value FROM global_variables ORDER BY name");
    while (q.next())
        result.insert(q.value(0).toString(), q.value(1).toString());
    return result;
}


bool Database::beginTransaction() { return m_db.transaction(); }
bool Database::commit()           { return m_db.commit(); }
bool Database::rollback()         { return m_db.rollback(); }
