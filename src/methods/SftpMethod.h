#pragma once
#include "BaseMethod.h"

// Native SFTP file browser.
class SftpMethod : public BaseMethod
{
public:
    QString     name()        const override { return "SFTP"; }
    QString     id()          const override { return "sftp"; }
    int         defaultPort() const override { return 22; }

    QStringList buildArgv(const Connection &conn) const override;
    QWidget    *optionsWidget(QWidget *parent = nullptr) const override;
    void        writeToWidget(const Connection &conn, QWidget *widget) const override;
    void        readFromWidget(QWidget *widget, Connection &conn) const override;
};
