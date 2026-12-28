#pragma once
#include "BaseMethod.h"

class SshMethod : public BaseMethod
{
public:
    QString     name()        const override { return "SSH"; }
    QString     id()          const override { return "ssh"; }
    int         defaultPort() const override { return 22; }

    QStringList buildArgv(const Connection &conn) const override;
    QStringList buildArgv(const Connection &conn, const QString &proxyCommand) const;
    static QString proxyCommand(const QStringList &arguments);
    QWidget    *optionsWidget(QWidget *parent = nullptr) const override;
    void        writeToWidget(const Connection &conn, QWidget *widget) const override;
    void        readFromWidget(QWidget *widget, Connection &conn) const override;
};
