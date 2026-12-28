#pragma once

#include <QStandardPaths>
#include <QFile>
#include <sys/stat.h>
#include <unistd.h>

namespace Mcp {
inline QString endpoint()
{
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    struct stat info{};
    if (dir.isEmpty() || ::lstat(QFile::encodeName(dir).constData(), &info) != 0
        || !S_ISDIR(info.st_mode) || info.st_uid != geteuid() || (info.st_mode & 0077))
        return {};
    return dir + "/most-mcp.sock";
}

constexpr int frameLimit = 256 * 1024;
constexpr int queueLimit = 1024 * 1024;
}
