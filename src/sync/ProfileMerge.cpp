#include "ProfileMerge.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSet>

namespace {
const QString format = "bifrost.connection-profiles";
const QStringList tables{"groups", "connections"};
using Rows = QMap<QString, QJsonObject>;

QJsonObject readArchive(const QByteArray &archive)
{
    const auto root = QJsonDocument::fromJson(archive).object();
    if (root.value("format").toString() != format || root.value("version").toInt() != 1
        || !root.value("groups").isArray() || !root.value("connections").isArray())
        return {};
    return root;
}

bool readRows(const QJsonArray &array, Rows &rows)
{
    for (const auto &value : array) {
        auto row = value.toObject();
        const QString uuid = row.value("uuid").toString();
        if (uuid.trimmed().isEmpty() || !row.value("name").isString() || rows.contains(uuid))
            return false;
        // Accept archives made by the previous transfer plugin. These fields
        // are host-only and never enter a newly published snapshot.
        row.remove("private_key_path");
        row.remove("expanded");
        row.remove("created_at");
        row.remove("updated_at");
        rows.insert(uuid, row);
    }
    return true;
}

QString fingerprint(const QJsonObject &row)
{
    if (row.isEmpty())
        return {};
    return QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(row).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
}

bool mergeRows(const Rows &local, const Rows &remote, const QJsonObject &base, const QString &kind,
               const ResolveProfileConflict &resolve, Rows &merged)
{
    QSet<QString> ids;
    for (auto it = local.constBegin(); it != local.constEnd(); ++it)
        ids.insert(it.key());
    for (auto it = remote.constBegin(); it != remote.constEnd(); ++it)
        ids.insert(it.key());

    auto orderedIds = ids.values();
    orderedIds.sort();
    for (const auto &id : orderedIds) {
        const auto localRow = local.value(id);
        const auto remoteRow = remote.value(id);
        const auto localHash = fingerprint(localRow);
        const auto remoteHash = fingerprint(remoteRow);
        const auto baseHash = base.value(id).toString();

        QJsonObject selected;
        if (localHash == remoteHash || remoteHash == baseHash) {
            selected = localRow;
        } else if (localHash == baseHash) {
            selected = remoteRow;
        } else {
            const auto localChoice = resolve(kind, localRow.value("name").toString(),
                                             remoteRow.value("name").toString());
            if (!localChoice.has_value())
                return false;
            selected = *localChoice ? localRow : remoteRow;
        }
        if (!selected.isEmpty())
            merged.insert(id, selected);
    }
    return true;
}

void attachOrphansToRoot(Rows &rows, const Rows &groups, const QString &parentField)
{
    for (auto &row : rows) {
        const auto parent = row.value(parentField).toString();
        if (!groups.contains(parent))
            row.insert(parentField, QJsonValue::Null);
    }
}

bool hasFolderCycle(const Rows &groups)
{
    QSet<QString> checked;
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
        QSet<QString> branch;
        for (QString id = it.key(); groups.contains(id) && !checked.contains(id);
             id = groups.value(id).value("parent_uuid").toString()) {
            if (branch.contains(id))
                return true;
            branch.insert(id);
        }
        checked.unite(branch);
    }
    return false;
}
}

ProfileMergeResult mergeProfiles(const QByteArray &local, const QByteArray &remote,
                                 const QByteArray &state, const ResolveProfileConflict &resolve)
{
    const auto localArchive = readArchive(local);
    const auto remoteArchive = readArchive(remote);
    const auto base = QJsonDocument::fromJson(state);
    if (localArchive.isEmpty() || (!remote.isEmpty() && remoteArchive.isEmpty()) || !base.isObject())
        return {{}, {}, false, "A sync archive is invalid or uses an unsupported format."};

    QMap<QString, Rows> merged;
    QMap<QString, Rows> remoteRows;
    for (const auto &table : tables) {
        Rows localRows;
        if (!readRows(localArchive.value(table).toArray(), localRows)
            || !readRows(remoteArchive.value(table).toArray(), remoteRows[table]))
            return {{}, {}, false, "A sync archive contains an invalid or duplicate profile."};

        const QString kind = table == "groups" ? QStringLiteral("folder") : QStringLiteral("connection");
        if (!mergeRows(localRows, remoteRows.value(table), base.object().value(table).toObject(),
                       kind, resolve, merged[table]))
            return {};
    }

    auto &groups = merged["groups"];
    attachOrphansToRoot(groups, groups, "parent_uuid");
    attachOrphansToRoot(merged["connections"], groups, "group_uuid");
    if (hasFolderCycle(groups))
        return {{}, {}, false, "The merged folder hierarchy has a cycle. Move one of the folders and retry."};

    QJsonObject mergedArchive{{"format", format}, {"version", 1}};
    QJsonObject manifest;
    for (const auto &table : tables) {
        QJsonArray rows;
        QJsonObject hashes;
        for (auto it = merged[table].constBegin(); it != merged[table].constEnd(); ++it) {
            rows.append(it.value());
            hashes.insert(it.key(), fingerprint(it.value()));
        }
        mergedArchive.insert(table, rows);
        manifest.insert(table, hashes);
    }
    return {QJsonDocument(mergedArchive).toJson(QJsonDocument::Compact),
            QJsonDocument(manifest).toJson(QJsonDocument::Compact),
            remote.isEmpty() || merged != remoteRows, {}};
}
