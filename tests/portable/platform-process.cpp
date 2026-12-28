#include "platform/Process.h"
#include <QCoreApplication>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QProcess hook;
#ifdef Q_OS_WIN
    const auto command = QStringLiteral("echo hook %SOCKS5_PORT%");
#else
    const auto command = QStringLiteral("echo \"hook $SOCKS5_PORT\"");
#endif
    Platform::configureHook(hook, command, 31234);
    hook.start();
    if (!hook.waitForFinished(5000) || hook.exitStatus() != QProcess::NormalExit
        || hook.exitCode() != 0 || hook.readAllStandardOutput().trimmed() != "hook 31234")
        qFatal("Shell command or SOCKS environment failed");

    QProcess failure;
    Platform::configureHook(failure, "exit 7", 0);
    failure.start();
    if (!failure.waitForFinished(5000) || failure.exitCode() != 7)
        qFatal("Command exit code was lost");
}
