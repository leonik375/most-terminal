#include "SftpMethod.h"
#include <QLabel>
#include <QVBoxLayout>

QStringList SftpMethod::buildArgv(const Connection &) const
{
    // SFTP sessions have a native file browser and no external command.
    return {};
}

QWidget *SftpMethod::optionsWidget(QWidget *parent) const
{
    auto *w = new QWidget(parent);
    auto *l = new QVBoxLayout(w);
    l->addWidget(new QLabel("Browse remote files and transfer them over SSH."));
    return w;
}

void SftpMethod::writeToWidget(const Connection &, QWidget *) const {}
void SftpMethod::readFromWidget(QWidget *, Connection &) const {}
