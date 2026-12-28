#include "Process.h"

#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <unistd.h>
#endif
#ifdef Q_OS_LINUX
#include <csignal>
#include <sys/prctl.h>
#endif

namespace Platform {
void configureHook(QProcess &process, const QString &command, quint16 socksPort)
{
#ifdef Q_OS_WIN
    wchar_t systemDir[MAX_PATH + 1];
    const auto length = GetSystemDirectoryW(systemDir, MAX_PATH + 1);
    // Never resolve the command interpreter through a profile's working directory.
    if (!length || length > MAX_PATH) {
        process.setProgram({});
        return;
    }
    process.setProgram(QString::fromWCharArray(systemDir, length) + "\\cmd.exe");
    process.setNativeArguments("/d /s /c \"" + command + "\"");
#else
    process.setProgram("/bin/sh");
    process.setArguments({"-c", command});
#endif
    if (socksPort) {
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("SOCKS5_PORT", QString::number(socksPort));
        process.setProcessEnvironment(environment);
    }
}

void stopWithParent(QProcess &process)
{
#ifdef Q_OS_LINUX
    const auto parentPid = getpid();
    process.setChildProcessModifier([parentPid] {
        if (prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 || getppid() != parentPid)
            _exit(1);
    });
#else
    Q_UNUSED(process);
#endif
}

bool parentExited()
{
#ifdef Q_OS_UNIX
    static const auto parent = getppid();
    return parent == 1 || getppid() != parent;
#else
    return false;
#endif
}
}
