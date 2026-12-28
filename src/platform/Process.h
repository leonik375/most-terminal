#pragma once

#include <QProcess>

namespace Platform {
// Configure either a supervised pre-command or a detached post-command.
void configureHook(QProcess &process, const QString &command, quint16 socksPort);
void stopWithParent(QProcess &process);
bool parentExited();
}
