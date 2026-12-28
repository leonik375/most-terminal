#pragma once

#include <QStringList>

struct SshOptions {
    static constexpr auto randomSocksFlag = "--bifrost-random-socks";

    QString addressFamily;
    QString x11;
    bool tunnelOnly = false;
    bool compression = false;
    bool allowRemoteForwardClients = false;
    bool randomSocks = false;
    QStringList localForwards;
    QStringList remoteForwards;
    QStringList socksForwards;
    QStringList advanced;

    static SshOptions parse(const QString &text);
    QStringList arguments() const;
    QString serialize() const;
};
