#pragma once

#include "platform/Socket.h"
#include <QObject>
#include <QPointer>
#include <memory>
#include "Connection.h"
#include "SessionLifecycle.h"

class TerminalWidget;
class SftpBrowser;
class QWidget;
class ExpectEngine;
class SessionKeyAgent;
class LibsshSession;
class SshProxy;

// ---------------------------------------------------------------------------
// Session — one live connection
//
// Owns the terminal or file browser that is handed to TabManager for display, plus the
// ExpectEngine that drives automation.  Pre/post commands are run as
// QProcess children before and after the main connection process.
// ---------------------------------------------------------------------------

class Session : public QObject
{
    Q_OBJECT
public:
    using State = SessionLifecycle::State;
    using Error = SessionLifecycle::Error;
    explicit Session(const Connection &conn, QObject *parent = nullptr,
                     SessionKeyAgent *keyAgent = nullptr, QByteArray privateKey = {},
                     SessionOwner owner = {});
    ~Session() override;

    // Start pre-commands, then the main terminal process.
    void start();

    // Close the terminal process and run post-commands.
    void close();

    QWidget *terminalWidget() const;
    void sendText(const QString &text);
    bool sendShellInput(const QByteArray &bytes);
    const Connection &connection()  const { return m_connection; }
    const SessionLifecycle &lifecycle() const { return m_lifecycle; }
    State state() const { return m_lifecycle.state(); }
    QUuid id() const { return m_lifecycle.id(); }
    bool isActive() const { return m_lifecycle.isActive(); }

    // Tab label text
    QString title() const;
    void setGroupName(const QString &name) { m_groupName = name; }

signals:
    void stateChanged(SessionLifecycle::State state);
    void titleChanged(const QString &title);
    void finished();
    void localInput();

private slots:
    void onTerminalFinished();
    void onPreCommandFinished(int exitCode);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    bool advance(State next);
    void fail(Error code, const QString &message, const QString &dialogTitle = {});
    void finish(bool runHooks);
    QString m_groupName;
    void runPreCommands();
    void runPostCommands();
    void launchTerminal();
    void startLibssh();
    void resizeLibssh();

    Connection   m_connection;
    SessionKeyAgent *m_keyAgent = nullptr;
    QByteArray m_privateKey;
    SftpBrowser *m_browser = nullptr;
    TerminalWidget *m_terminal    = nullptr;
    ExpectEngine*m_expect      = nullptr;
    SessionLifecycle m_lifecycle;
    SessionLifecycle::Failure m_pendingFailure;
    int          m_preCmdIndex = 0;
    quint16      m_socksPort = 0;
    Platform::Socket m_socksReservation;
    std::unique_ptr<SshProxy> m_sshProxy;
    QPointer<LibsshSession> m_libssh;
};
