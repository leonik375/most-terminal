#pragma once

#include <QList>
#include <QMetaType>
#include <QString>

struct SftpEntry {
    QString name;
    quint64 size;
    bool directory;
    bool regular;
};
using SftpEntries = QList<SftpEntry>;
Q_DECLARE_METATYPE(SftpEntries)

struct SftpRequest {
    enum Operation { List, Upload, Download };
    Operation operation = List;
    QString remote = ".";
    QString local;
};
