#pragma once

#include "core/SessionOutput.h"
#include <QWidget>
#include <memory>

struct Connection;
#ifdef Q_OS_WIN
class WindowsTerminal;
#else
class QTermWidget;
#endif

// Keep terminal backend types and PTY setup inside this adapter.
class TerminalWidget : public QWidget
{
    Q_OBJECT
public:
    explicit TerminalWidget(const Connection &profile);
    static QStringList availableColorSchemes();
    QString title() const;
    QSize gridSize() const;
    void sendText(const QString &text);
    bool startProcess(const QString &program, const QStringList &args, const QStringList &env);
    std::unique_ptr<SessionOutput> openOutput();

signals:
    void receivedData(const QString &text);
    void input(const QByteArray &bytes);
    void finished();
    void titleChanged();

private:
#ifdef Q_OS_WIN
    WindowsTerminal *m_term;
#else
    QTermWidget *m_term;
#endif
};
