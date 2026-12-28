#pragma once
#include "BaseMethod.h"

class TelnetMethod : public BaseMethod
{
public:
    QString     name()        const override { return "Telnet"; }
    QString     id()          const override { return "telnet"; }
    int         defaultPort() const override { return 23; }

    QStringList buildArgv(const Connection &conn) const override;
    QWidget    *optionsWidget(QWidget *parent = nullptr) const override;
    void        writeToWidget(const Connection &conn, QWidget *widget) const override;
    void        readFromWidget(QWidget *widget, Connection &conn) const override;
};
