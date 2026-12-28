#include "Database.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QSqlDriver>
#include <QSqlError>
#include <QSqlField>
#include <QSqlQuery>
#include <QSqlRecord>

namespace {
const QString profileFormat = "bifrost.connection-profiles";
const QStringList profileTables{"groups", "connections"};
const QSet<QString> arrayColumns{"expect_rules", "pre_commands", "post_commands", "variables"};

bool hostField(const QString &field)
{
    return field == "private_key_path" || field == "jump_key_path" || field == "expanded"
        || field == "created_at" || field == "updated_at";
}
}

QByteArray Database::readConnectionProfiles()
{
    QJsonObject archive{{"format", profileFormat}, {"version", 1}};
    for (const QString &table : profileTables) {
        QJsonArray rows;
        QSqlQuery query(m_db);
        const bool ok = query.exec("SELECT * FROM " + table + " ORDER BY uuid");
        const auto record = query.record();
        while (query.next()) {
            QJsonObject row;
            for (int i = 0; i < record.count(); ++i) {
                const QString field = record.fieldName(i);
                if (hostField(field))
                    continue;
                const QVariant value = query.value(i);
                if (value.isNull()) {
                    row.insert(field, QJsonValue::Null);
                } else if (arrayColumns.contains(field)) {
                    const QByteArray json = value.toByteArray();
                    const auto document = QJsonDocument::fromJson(json);
                    if (!json.isEmpty() && !document.isArray()) {
                        m_lastError = "A connection contains invalid data in " + field + ".";
                        query.finish();
                        return {};
                    }
                    row.insert(field, document.array());
                } else {
                    row.insert(field, QJsonValue::fromVariant(value));
                }
            }
            rows.append(row);
        }
        if (!ok || query.lastError().isValid()) {
            m_lastError = "Could not read " + table + " from the SQLite database.";
            query.finish();
            return {};
        }
        archive.insert(table, rows);
    }

    return QJsonDocument(archive).toJson(QJsonDocument::Compact);
}

QByteArray Database::exportConnectionProfiles()
{
    if (!m_db.transaction()) {
        m_lastError = m_db.lastError().text();
        return {};
    }
    const QByteArray profiles = readConnectionProfiles();
    if (profiles.isEmpty()) {
        m_db.rollback();
        return {};
    }
    if (!m_db.commit()) {
        m_lastError = m_db.lastError().text();
        m_db.rollback();
        return {};
    }
    return profiles;
}

QByteArray Database::profileSyncState(const QString &target)
{
    QSqlQuery query(m_db);
    query.prepare("SELECT state FROM profile_sync_state WHERE target = ?");
    query.addBindValue(target);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return {};
    }
    return query.next() ? query.value(0).toByteArray() : QByteArray("{}");
}

bool Database::applyProfileSync(const QString &target, const QByteArray &expectedLocal,
                                const QByteArray &profiles, const QByteArray &state, bool validateOnly)
{
    const auto root = QJsonDocument::fromJson(profiles).object();
    if (target.isEmpty() || state.isEmpty() || root.value("format").toString() != profileFormat
        || root.value("version").toInt() != 1 || !root.value("groups").isArray()
        || !root.value("connections").isArray()) {
        m_lastError = "The selected plugin returned an invalid profile update.";
        return false;
    }

    if (!m_db.transaction()) {
        m_lastError = m_db.lastError().text();
        return false;
    }
    const auto fail = [this](const QString &error) {
        m_lastError = error;
        m_db.rollback();
        return false;
    };
    const QByteArray current = readConnectionProfiles();
    if (current.isEmpty())
        return fail(m_lastError);
    if (current != expectedLocal)
        return fail("Local profiles changed during sync. Run sync again.");

    for (const QString &table : profileTables) {
        const auto schema = m_db.record(table);
        QStringList fields;
        QStringList placeholders;
        QStringList updates;
        for (int i = 0; i < schema.count(); ++i) {
            const QString field = schema.fieldName(i);
            if (hostField(field))
                continue;
            const QString escaped = m_db.driver()->escapeIdentifier(field, QSqlDriver::FieldName);
            fields.append(escaped);
            placeholders.append("?");
            if (field != "uuid")
                updates.append(escaped + " = excluded." + escaped);
        }
        QSqlQuery upsert(m_db);
        if (!upsert.prepare("INSERT INTO " + table + " (" + fields.join(",")
                            + ") VALUES (" + placeholders.join(",") + ") ON CONFLICT(uuid) DO UPDATE SET "
                            + updates.join(",")))
            return fail("Could not prepare to update " + table + ".");

        QSet<QString> retained;
        for (const auto &record : root.value(table).toArray()) {
            const auto row = record.toObject();
            const QString uuid = row.value("uuid").toString();
            if (uuid.trimmed().isEmpty() || retained.contains(uuid)
                || !row.value("name").isString() || row.size() != fields.size())
                return fail("The profile contains an invalid or duplicate record in " + table + ".");
            retained.insert(uuid);

            int bindingIndex = 0;
            for (int i = 0; i < schema.count(); ++i) {
                const QString field = schema.fieldName(i);
                if (hostField(field))
                    continue;
                const auto value = row.value(field);
                QVariant binding;
                if (value.isNull()) {
                    // SQL NULL for optional columns.
                } else if (arrayColumns.contains(field) && value.isArray()) {
                    binding = QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact);
                } else if (schema.field(i).metaType().id() == QMetaType::QString && value.isString()) {
                    binding = value.toString();
                } else if (schema.field(i).metaType().id() != QMetaType::QString
                           && !arrayColumns.contains(field) && value.isDouble()
                           && value.toInteger(0) == value.toInteger(1)) {
                    binding = value.toInteger();
                } else {
                    return fail("The profile contains an invalid value for " + field + ".");
                }
                upsert.bindValue(bindingIndex++, binding);
            }
            if (!upsert.exec())
                return fail("Could not apply a profile in " + table + ". " + upsert.lastError().databaseText());
        }

        // All destination rows are present before removing stale rows. Removing
        // a group clears any remaining references to it through SQLite's FK.
        const auto previous = QJsonDocument::fromJson(current).object().value(table).toArray();
        QSqlQuery remove(m_db);
        if (!remove.prepare("DELETE FROM " + table + " WHERE uuid = ?"))
            return fail("Could not prepare to remove records in " + table + ".");
        for (const auto &record : previous) {
            const QString uuid = record.toObject().value("uuid").toString();
            if (retained.contains(uuid))
                continue;
            remove.bindValue(0, uuid);
            if (!remove.exec())
                return fail("Could not remove a record in " + table + ".");
        }
    }

    QSqlQuery save(m_db);
    save.prepare("INSERT INTO profile_sync_state (target, state) VALUES (?, ?) "
                 "ON CONFLICT(target) DO UPDATE SET state = excluded.state");
    save.addBindValue(target);
    save.addBindValue(state);
    if (!save.exec())
        return fail(save.lastError().text());

    if (validateOnly)
        return m_db.rollback();
    if (!m_db.commit())
        return fail(m_db.lastError().text());
    return true;
}
