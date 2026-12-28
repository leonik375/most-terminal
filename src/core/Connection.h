#pragma once

#include <QString>
#include <QList>
#include <QUuid>
#include <QDateTime>

// ---------------------------------------------------------------------------
// Sub-structures stored per-connection
// ---------------------------------------------------------------------------

struct ExpectRule {
    QString pattern;
    QString response;
    int     delayMs  = 0;
    bool    isRegex  = false;
    bool    enabled  = true;
    bool    oneShot  = false;  // remove rule after it fires once
};

struct PrePostCommand {
    QString command;
    bool    enabled = true;
};

struct ConnectionVariable {
    QString name;
    QString value;
};

// ---------------------------------------------------------------------------
// Group (folder in the tree)
// ---------------------------------------------------------------------------

struct Group {
    QString uuid;
    QString parentUuid;   // empty = root
    QString name;
    QString description;
    bool    expanded = false;
};

// ---------------------------------------------------------------------------
// Connection
// ---------------------------------------------------------------------------

struct Connection {
    QString uuid;
    QString parentGroupUuid;  // empty = root

    QString name;
    QString description;
    QString method;           // "ssh" | "sftp" | "telnet" | "mosh" | ...

    // Target
    QString host;
    int     port     = 22;
    QString username;
    QString authType = "password"; // "password" | "auto" (default keys, then password) | "key" | "agent"
    QString password;
    QString credentialProviderId;
    QString credentialReference;
    QString privateKeyPath;
    bool    useAgent = false;

    // Proxy
    QString proxyType;        // "" | "http" | "socks5" | "asbru-pseudo-jump" | "asbru-invalid-route"
    QString proxyHost;
    int     proxyPort = 0;
    QString proxyUser;
    QString proxyPassword;

    // SSH extras
    QString extraSshOptions;  // Quoted SSH arguments and Bifrost options
    QString jumpHost;         // ProxyJump
    QString jumpKeyPath;      // Local identity for the jump host

    // Terminal appearance
    QString colorScheme;
    QString fontFamily;
    int     fontSize      = 12;
    QString terminalType  = "xterm-256color";
    bool    unlimitedScrollback = false;
    int     scrollbackLines     = 5000;

    // Automation
    QList<ExpectRule>          expectRules;
    QList<PrePostCommand>      preCommands;
    QList<PrePostCommand>      postCommands;
    QList<ConnectionVariable>  variables;

    bool    favourite = false;
    QString notes;

    qint64  createdAt = 0;
    qint64  updatedAt = 0;

    // Convenience factory
    static Connection makeNew() {
        Connection c;
        c.uuid        = QUuid::createUuid().toString(QUuid::WithoutBraces);
        c.method      = "ssh";
        c.port        = 22;
        c.colorScheme = "Linux";
        c.createdAt   = c.updatedAt = QDateTime::currentSecsSinceEpoch();
        return c;
    }
};
