#include "methods/SshOptions.h"
#include "AsbruImporter.h"
#include "AsbruDecrypt.h"
#include "core/Connection.h"
#include "core/ConnectionManager.h"

#include <yaml-cpp/yaml.h>
#include <QDateTime>
#include <QHostAddress>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

QString AsbruImporter::name()        const { return "Ásbrú Connection Manager"; }
QString AsbruImporter::fileFilter()  const { return "YAML files (*.yml *.yaml);;All files (*)"; }
QString AsbruImporter::description() const {
    return "Import groups and connections from an Ásbrú Connection Manager "
           "configuration file (asbru.yml), including SSH jump hosts and SOCKS proxies.";
}
QString AsbruImporter::defaultSearchPath() const {
    return QStandardPaths::writableLocation(QStandardPaths::HomeLocation)
           + "/.config/asbru";
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static QString qs(const YAML::Node &node, const char *key, const QString &def = {})
{
    if (node && node.IsMap() && node[key] && node[key].IsScalar())
        return QString::fromStdString(node[key].as<std::string>());
    return def;
}

static int qi(const YAML::Node &node, const char *key, int def = 0)
{
    if (node && node.IsMap() && node[key] && node[key].IsScalar())
        return node[key].as<int>(def);
    return def;
}

static void importSshRoute(const YAML::Node &node, const YAML::Node &defaults,
                           const Connection &existing, bool includePasswords, Connection &conn)
{
    const auto selection = node["use proxy"];
    int route = selection && !selection.IsNull() ? qi(node, "use proxy", -1) : 0;
    const YAML::Node &settings = route == 0 ? defaults : node;
    const QString defaultRoute = qs(defaults, "proxy").trimmed().toLower();
    if (route == 0)
        route = defaultRoute == "proxy" ? 1 : defaultRoute == "jump" ? 3 : 2;

    if (route == 1) {
        conn.proxyType = "socks5";
        conn.proxyHost = qs(settings, "proxy ip").trimmed();
        if (conn.proxyHost.startsWith('[') && conn.proxyHost.endsWith(']'))
            conn.proxyHost = conn.proxyHost.mid(1, conn.proxyHost.size() - 2);
        conn.proxyPort = qi(settings, "proxy port", 8080);
        conn.proxyUser = qs(settings, "proxy user");
        if (conn.proxyHost.isEmpty() || conn.proxyPort < 1 || conn.proxyPort > 65535) {
            conn.proxyType = "asbru-invalid-route";
        } else if (includePasswords && !conn.proxyUser.isEmpty()) {
            conn.proxyPassword = qs(settings, "proxy pass");
        } else if (existing.proxyType == conn.proxyType && existing.proxyHost == conn.proxyHost
                   && existing.proxyPort == conn.proxyPort && existing.proxyUser == conn.proxyUser) {
            conn.proxyPassword = existing.proxyPassword;
        }
    } else if (route == 3) {
        const QString user = qs(settings, "jump user").trimmed();
        QString host = qs(settings, "jump ip").trimmed();
        if (host.startsWith('[') && host.endsWith(']'))
            host = host.mid(1, host.size() - 2);
        const int port = qi(settings, "jump port", 22);
        const QHostAddress address(host);
        static const QRegularExpression safeUser(R"(\A[\w.+-]*\z)");
        static const QRegularExpression safeHost(R"(\A[\w.-]+\z)");
        if (address.protocol() == QAbstractSocket::IPv6Protocol && address.scopeId().isEmpty())
            host = '[' + host + ']';
        else
            host = QString::fromLatin1(QUrl::toAce(host));
        if (host.isEmpty() || host.startsWith('-') || port < 0 || port > 65535
            || (!host.startsWith('[') && !safeHost.match(host).hasMatch())
            || !safeUser.match(user).hasMatch()) {
            conn.proxyType = "asbru-invalid-route";
            return;
        }

        conn.jumpHost = user.isEmpty() ? host : user + '@' + host;
        if (port != 0 && port != 22)
            conn.jumpHost += ':' + QString::number(port);
        conn.jumpKeyPath = qs(settings, "jump key");
        const auto pseudo = qs(node, "pseudo jump").trimmed().toLower();
        if (pseudo == "1" || pseudo == "true")
            conn.proxyType = "asbru-pseudo-jump";
    } else if (route != 2) {
        conn.proxyType = "asbru-invalid-route";
    }
}

// ---------------------------------------------------------------------------
// Import
// ---------------------------------------------------------------------------

int AsbruImporter::importFile(const QString &path, ConnectionManager *manager,
                              bool includePasswords, ProgressCallback progress)
{
    YAML::Node root;
    try {
        root = YAML::LoadFile(path.toStdString());
    } catch (const YAML::Exception &e) {
        m_lastError = QString::fromStdString(e.what());
        return -1;
    }

    if (!root.IsMap() || !root["environments"] || !root["environments"].IsMap()) {
        m_lastError = "Not a valid asbru.yml — 'environments' key not found.";
        return -1;
    }

    const YAML::Node envs = root["environments"];
    const YAML::Node defaults = static_cast<const YAML::Node &>(root)["defaults"];

    // Helper: true if the entry is a group.
    // Use _is_group (reliable), fall back to checking for a non-empty children
    // sequence.  Do NOT rely on the absence of "ip" — connections also carry
    // "children: []" which makes node["children"] truthy even when empty.
    auto isGroup = [](const YAML::Node &node) -> bool {
        if (node["_is_group"] && node["_is_group"].IsScalar())
            return node["_is_group"].as<int>(0) != 0;
        return node["children"] && node["children"].IsSequence()
               && node["children"].size() > 0;
    };

    // Helper: map asbru parent uuid → our parent uuid (empty = root)
    auto parentUuid = [](const YAML::Node &node) -> QString {
        const QString parent = qs(node, "parent");
        return parent == "__PAC__ROOT__" ? QString() : parent;
    };

    // Count total work items for progress reporting (excluding root sentinel)
    int total = 0;
    for (const auto &kv : envs) {
        if (!kv.first.IsScalar() || !kv.second.IsMap()) {
            m_lastError = "An Ásbrú connection or group has an invalid YAML structure.";
            return -1;
        }
        if (kv.first.as<std::string>() != "__PAC__ROOT__") ++total;
    }
    // Two passes, so total work = 2 * entries
    total *= 2;
    int done = 0;

    int count = 0;
    manager->beginBatch();

    // asbru stores a flat map of uuid → connection-or-group.
    // Two-pass: groups first (so FK constraints are satisfied), then connections.

    // Pass 1 — groups
    for (const auto &kv : envs) {
        const std::string uuid = kv.first.as<std::string>();
        const YAML::Node  node = kv.second;
        if (uuid == "__PAC__ROOT__") continue;

        if (isGroup(node)) {
            Group g;
            g.uuid       = QString::fromStdString(uuid);
            g.name       = qs(node, "name", g.uuid);
            g.parentUuid = parentUuid(node);
            manager->addGroup(g);
        }
        if (progress) progress(++done, total);
    }

    // Pass 2 — connections
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    for (const auto &kv : envs) {
        const std::string uuid = kv.first.as<std::string>();
        const YAML::Node  node = kv.second;
        if (uuid == "__PAC__ROOT__") continue;
        if (isGroup(node)) { if (progress) progress(++done, total); continue; }

        // Existing external references also bind credentials to a specific target.
        const QString connectionId = QString::fromStdString(uuid);
        const Connection existing = manager->connectionByUuid(connectionId);
        if (!existing.credentialProviderId.isEmpty()) {
            if (progress) progress(++done, total);
            continue;
        }

        const QString rawAuthType = qs(node, "auth type", "userpass");

        Connection c;
        c.uuid            = connectionId;
        c.name            = qs(node, "name", c.uuid);
        c.method          = qs(node, "method", "ssh").toLower();
        c.host            = qs(node, "ip");
        c.port            = qi(node, "port", 22);
        c.username        = qs(node, "user");
        c.description     = qs(node, "description");
        c.parentGroupUuid = parentUuid(node);
        c.createdAt       = c.updatedAt = now;

        if (c.method == "ssh") {
            importSshRoute(node, defaults, existing, includePasswords, c);
            auto options = SshOptions::parse(qs(node, "options"));
            const auto methodOptions = node["ssh options"];
            if (methodOptions && methodOptions.IsMap()) {
                const auto randomSocks = methodOptions["randomSocksTunnel"];
                if (randomSocks && randomSocks.IsScalar()) {
                    const auto value = randomSocks.as<std::string>();
                    options.randomSocks = value == "1" || value == "true";
                }
            }
            c.useAgent = options.advanced.removeAll("-A") > 0;
            c.extraSshOptions = options.serialize();
        }

        if (rawAuthType == "publickey") {
            c.authType       = "key";
            // For publickey auth, asbru stores the username in "passphrase user"
            // and clears the "user" field. "public key" holds the key path.
            c.username       = qs(node, "passphrase user");
            c.privateKeyPath = qs(node, "public key");
        } else {
            // With fallback enabled Ásbrú lets OpenSSH try default identities
            // even when a user/password profile contains a saved password.
            const auto fallback = qs(node, "auth fallback").trimmed().toLower();
            const bool tryKeys = c.method == "ssh" && rawAuthType == "userpass"
                && (fallback == "1" || fallback == "true" || fallback == "yes");
            c.authType = tryKeys ? "auto" : "password";
            c.password = includePasswords ? decryptAsbru(qs(node, "pass")) : existing.password;
        }

        if (manager->addConnection(c))
            ++count;
        if (progress) progress(++done, total);
    }

    if (!manager->endBatch()) {
        m_lastError = manager->lastBatchError();
        return -1;
    }
    return count;
}
