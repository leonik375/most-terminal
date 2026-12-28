#include "TelnetMethod.h"
#include <QLabel>
#include <QVBoxLayout>

QStringList TelnetMethod::buildArgv(const Connection &conn) const
{
    return {"telnet", conn.host, QString::number(conn.port)};
}

QWidget *TelnetMethod::optionsWidget(QWidget *parent) const
{
    auto *w = new QWidget(parent);
    auto *l = new QVBoxLayout(w);
    l->addWidget(new QLabel("No additional options for Telnet."));
    return w;
}

void TelnetMethod::writeToWidget(const Connection &, QWidget *) const {}
void TelnetMethod::readFromWidget(QWidget *, Connection &) const {}
