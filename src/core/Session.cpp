#include "Session.h"
#include "platform/Process.h"
#include "ExpectEngine.h"
#include "SessionKeyAgent.h"
#include "LibsshSession.h"
#include "SshProxy.h"
#include "methods/BaseMethod.h"
#include "methods/SshMethod.h"
#include "methods/SshOptions.h"
#include "methods/TelnetMethod.h"

#include "ui/TerminalWidget.h"
#include "ui/SftpBrowser.h"
#include <QCoreApplication>
#include "ui/PasswordField.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QVBoxLayout>
#include <QLabel>
#include <QTimer>
#include <QMessageBox>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

// ---------------------------------------------------------------------------
// Simple method registry — extend as more methods are added
// ---------------------------------------------------------------------------
static const BaseMethod *methodForId(const QString &id)
{
    static SshMethod    ssh;
    static TelnetMethod telnet;

    if (id == "ssh")    return &ssh;
    if (id == "telnet") return &telnet;
    return &ssh; // fallback
}

// ---------------------------------------------------------------------------

Session::Session(const Connection &conn, QObject *parent, SessionKeyAgent *keyAgent, QByteArray privateKey,
                 SessionOwner owner)
    : QObject(parent), m_connection(conn), m_keyAgent(keyAgent), m_privateKey(std::move(privateKey)),
      m_lifecycle(std::move(owner))
{
    if (m_keyAgent)
        m_keyAgent->setParent(this);
    if (conn.method == "sftp") {
        m_browser = new SftpBrowser;
        connect(m_browser, &QObject::destroyed, this, [this] { m_browser = nullptr; });
        return;
    }
    m_terminal = new TerminalWidget(conn);
    connect(m_terminal, &QObject::destroyed, this, [this] { m_terminal = nullptr; });

    m_expect = new ExpectEngine(this);
    m_expect->setRules(conn.expectRules);

    connect(m_terminal, &TerminalWidget::receivedData,
            m_expect,   &ExpectEngine::feedData);
    connect(m_expect,   &ExpectEngine::sendInput,
            this, &Session::sendText);
    connect(m_terminal, &TerminalWidget::finished, this, [this] {
        // The native worker owns its lifecycle, including the final output flush.
        if (!m_libssh)
            onTerminalFinished();
    });
}

Session::~Session()
{
    if (m_libssh)
        m_libssh->cancel();
    m_privateKey.fill('\0');
    delete m_browser;
    delete m_terminal;
}

QWidget *Session::terminalWidget() const { return m_browser ? static_cast<QWidget *>(m_browser) : m_terminal; }

void Session::sendText(const QString &text)
{
    if (m_terminal && isActive())
        m_terminal->sendText(text);
}

bool Session::sendShellInput(const QByteArray &bytes)
{
    if (!m_libssh || state() != State::Connected || !m_terminal
        || SshOptions::parse(m_connection.extraSshOptions).tunnelOnly)
        return false;
    m_libssh->writeInput(bytes);
    return true;
}

bool Session::advance(State next)
{
    if (!m_lifecycle.advance(next))
        return false;
    emit stateChanged(next);
    // A listener can close the session synchronously.
    return state() == next;
}

void Session::start()
{
    if (!advance(State::Connecting))
        return;
    if (m_browser && (m_keyAgent || !LibsshSession::supports(m_connection))) {
        fail(Error::Route, tr("This profile uses unsupported SFTP routing or SSH options."));
        return;
    }
    if (m_connection.method == "ssh" && m_connection.proxyType.startsWith("asbru-")) {
        const QString message = m_connection.proxyType == "asbru-pseudo-jump"
            ? tr("This profile uses Ásbrú’s interactive pseudo-jump. Edit its SSH route before connecting.")
            : tr("This profile has an invalid imported SSH route. Edit its SSH route before connecting.");
        fail(Error::Route, message, tr("SSH route"));
        return;
    }
    if (m_connection.method == "ssh" && SshOptions::parse(m_connection.extraSshOptions).randomSocks) {
        m_socksReservation = Platform::Socket::reserveLoopback();
        m_socksPort = m_socksReservation.localPort();
        if (!m_socksPort) {
            fail(Error::Forwarding, tr("Could not reserve a local port for the SSH SOCKS proxy."), tr("SOCKS proxy"));
            return;
        }
    }
    runPreCommands();
}

void Session::close()
{
    const auto previous = state();
    if (!advance(State::Closing))
        return;
    if (auto *view = terminalWidget())
        view->close();
    if (m_libssh) {
        m_libssh->cancel();
        return; // QThread::finished completes shutdown.
    }
    if (previous != State::Disconnected && previous != State::Failed)
        finish(previous == State::Connected || previous == State::ProcessRunning);
    advance(State::Closed);
}

QString Session::title() const
{
    QString label = m_connection.name.isEmpty() ? m_connection.host : m_connection.name;
    if (!m_groupName.isEmpty())
        label += "-" + m_groupName;
    if (m_socksPort)
        label += QString(" · SOCKS %1").arg(m_socksPort);
    return label;
}

// ---------------------------------------------------------------------------
// Pre-commands
// ---------------------------------------------------------------------------

void Session::runPreCommands()
{
    m_preCmdIndex = 0;
    onPreCommandFinished(0); // kick off the chain
}

void Session::onPreCommandFinished(int /*exitCode*/)
{
    if (state() != State::Connecting)
        return;
    // Find the next enabled pre-command
    while (m_preCmdIndex < m_connection.preCommands.size()) {
        const auto &cmd = m_connection.preCommands.at(m_preCmdIndex++);
        if (!cmd.enabled) continue;

        auto *proc = new QProcess(this);
        Platform::configureHook(*proc, cmd.command, m_socksPort);
        connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                this, [this, proc](int code, QProcess::ExitStatus) {
                    proc->deleteLater();
                    onPreCommandFinished(code);
                });
        connect(proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                fail(Error::Process, tr("Could not start the pre-connection command."), tr("Session"));
        });
        proc->start();
        return; // wait for signal
    }

    // All pre-commands done — launch the terminal
    launchTerminal();
}

void Session::launchTerminal()
{
    if (state() != State::Connecting || !terminalWidget())
        return;

    if (!m_keyAgent && LibsshSession::supports(m_connection)) {
        startLibssh();
        return;
    }

    Connection target = m_connection;
    if (m_keyAgent) {
        target.privateKeyPath = m_keyAgent->publicKeyPath();
        target.useAgent = false;
    }
    QStringList argv;
    const bool ssh = target.method == "ssh";
    const bool jump = ssh && !target.jumpHost.isEmpty();
    const bool proxy = ssh && !jump && (target.proxyType == "socks5" || target.proxyType == "http");
    QString routeError;
    if (proxy) {
        const auto netcat = QStandardPaths::findExecutable("nc");
        m_sshProxy = std::make_unique<SshProxy>();
        if (netcat.isEmpty()) {
            routeError = tr("Install netcat with Unix socket support to use this SSH proxy.");
        } else if (!m_sshProxy->start(target)) {
            routeError = tr("Could not start the SSH proxy transport. Check the proxy and destination addresses.");
        } else {
            const auto command = SshMethod::proxyCommand({netcat, "-U", m_sshProxy->socketPath()});
            argv = SshMethod().buildArgv(target, command);
        }
    } else {
        argv = methodForId(target.method)->buildArgv(target);
    }
    if (argv.isEmpty()) {
        if (routeError.isEmpty())
            routeError = tr("Check the SSH jump host and its key settings.");
        fail(Error::Route, routeError, tr("SSH route"));
        return;
    }

    const bool externalPassword = m_connection.authType == "password"
        && !m_connection.credentialProviderId.isEmpty();
    const QUrl jumpEndpoint("ssh://" + target.jumpHost, QUrl::StrictMode);
    const QString destinationHost = QUrl("ssh://" + target.host).host();
    const bool distinctJumpPrompt = jumpEndpoint.isValid() && !jumpEndpoint.host().isEmpty()
        && !target.username.isEmpty()
        && (jumpEndpoint.host() != destinationHost || (!jumpEndpoint.userName().isEmpty()
                                                      && jumpEndpoint.userName() != target.username));
    const QString program = argv.takeFirst();
    if (proxy)
        argv = QStringList{"-o", "ControlPath=none"} + argv;
    if (externalPassword) {
        // Set these options first so SSH configuration cannot bypass authentication
        // or host-key verification before the external password is sent.
        const QStringList passwordOptions{
            "-o", "StrictHostKeyChecking=ask", "-o", "PreferredAuthentications=password",
            "-o", "PasswordAuthentication=yes", "-o", "NumberOfPasswordPrompts=1",
            "-o", "ControlPath=none", "-o", "BatchMode=no"
        };
        argv = passwordOptions + argv;
    } else if (m_keyAgent) {
        // The socket only applies to the destination. A ProxyJump can still use
        // the user's regular SSH agent, and the managed agent cannot be forwarded.
        const QStringList keyOptions{
            "-o", "IdentityAgent=$BIFROST_SSH_AGENT_SOCKET", "-o", "IdentitiesOnly=yes",
            "-o", "ForwardAgent=no", "-o", "StrictHostKeyChecking=ask",
            "-o", "PreferredAuthentications=publickey", "-o", "ControlPath=none"
        };
        argv = keyOptions + argv;
        if (target.method == "ssh")
            argv.insert(argv.size() - 2, "-a");
        else
            argv.insert(argv.size() - 1, "--");
    }
    if (m_socksPort) {
        argv = QStringList{"-o", "ExitOnForwardFailure=yes",
                           "-D", QString("127.0.0.1:%1").arg(m_socksPort)} + argv;
    }

    // Auto-inject one-shot expect rules for the login sequence.
    // Patterns sourced from Ásbrú-CM (PACUtils.pm).
    {
        QList<ExpectRule> autoRules;

        // Confirm unknown hosts explicitly for routed sessions and vault-backed credentials.
        if (!externalPassword && !m_keyAgent && !jump && !proxy) {
            ExpectRule r;
            r.pattern  = R"(^.+ontinue connecting \([^)]+\)\?\s*$)";
            r.response = "yes";
            r.isRegex  = true;
            r.oneShot  = true;
            autoRules.append(r);
        }

        if (m_connection.authType == "password" || m_connection.authType == "auto") {
            // 2. Username prompt (some servers / telnet ask for it separately)
            if (!jump && !externalPassword && !m_connection.username.isEmpty()) {
                ExpectRule r;
                r.pattern  = R"(([lL]ogin|[uU]suario|([uU]ser-?)*[nN]ame.*|[uU]ser)\s*:\s*$)";
                r.response = m_connection.username;
                r.isRegex  = true;
                r.oneShot  = true;
                autoRules.append(r);
            }

            // 3. Password prompt (covers SSH, telnet, sudo, passphrases)
            if (!m_connection.password.isEmpty() && (!jump || distinctJumpPrompt)) {
                ExpectRule r;
                r.pattern  = R"(([pP]ass|[pP]ass[wW]or[dt](\s+for\s+|\w+@[\w\-\.]+)*|[cC]ontrase.a|Enter passphrase for key '.+')\s*:\s*$)";
                if (jump || m_connection.authType == "auto") {
                    const QString account = m_connection.username + '@' + m_connection.host;
                    r.pattern = R"((?:^|\n))" + QRegularExpression::escape(account)
                        + R"('s password:[ \t]*\r?\z)";
                } else if (externalPassword) {
                    r.pattern = R"((?:^|\n)[^\r\n]+'s password:[ \t]*\r?\z)";
                }
                r.response = m_connection.password;
                r.isRegex  = true;
                r.oneShot  = true;
                autoRules.append(r);
            }
        }

        // Append user-defined rules after the auto rules
        autoRules.append(m_connection.expectRules);
        m_expect->setRules(autoRules);
        if (externalPassword)
            m_connection.password.clear();
    }

    // Strip terminal-emulator integration vars that would cause the outer
    // terminal (e.g. Warp) to inject hook JSON into our PTY.
    QStringList env = QProcess::systemEnvironment();
    env.erase(std::remove_if(env.begin(), env.end(), [](const QString &e) {
        return e.startsWith("WARP_")
            || e.startsWith("TERM_PROGRAM=")
            || e.startsWith("ITERM_")
            || e.startsWith("KITTY_")
            || e.startsWith("VSCODE_");
    }), env.end());
    if (externalPassword || jump) {
        env.removeIf([](const QString &entry) {
            return entry.startsWith("SSH_ASKPASS=") || entry.startsWith("SSH_ASKPASS_REQUIRE=")
                || entry.startsWith("LC_ALL=");
        });
        env.append("LC_ALL=C");
    }
    if (m_keyAgent) {
        env.removeIf([](const QString &entry) { return entry.startsWith("BIFROST_SSH_AGENT_SOCKET="); });
        env.append("BIFROST_SSH_AGENT_SOCKET=" + m_keyAgent->socketPath());
    }
    if (m_socksPort) {
        env.removeIf([](const QString &entry) { return entry.startsWith("SOCKS5_PORT="); });
        env.append("SOCKS5_PORT=" + QString::number(m_socksPort));
    }
    env.append("TERM_PROGRAM=xterm");

    m_socksReservation = {};
    if (QStandardPaths::findExecutable(program).isEmpty()) {
        fail(Error::Process, tr("Could not find %1.").arg(program), tr("Session"));
        return;
    }
    if (!m_terminal->startProcess(program, argv, env)) {
        fail(Error::Process, tr("Could not start %1 in the terminal.").arg(program), tr("Session"));
        return;
    }
    if (!advance(State::ProcessRunning))
        return;
    if (m_socksPort)
        emit titleChanged(title());
}

void Session::startLibssh()
{
    const bool proxy = m_connection.jumpHost.isEmpty()
        && (m_connection.proxyType == "socks5" || m_connection.proxyType == "http");
    if (proxy) {
        m_sshProxy = std::make_unique<SshProxy>();
        if (!m_sshProxy->start(m_connection)) {
            fail(Error::Route, tr("Could not start the SSH proxy transport."), tr("SSH route"));
            return;
        }
    }

    auto output = m_terminal ? m_terminal->openOutput() : nullptr;
    if (m_terminal && !output) {
        fail(Error::Terminal, tr("Could not open the terminal’s data channel."), tr("SSH terminal"));
        return;
    }

    auto *worker = new LibsshSession(m_connection, std::move(output), std::move(m_socksReservation),
                                    proxy ? m_sshProxy->socketPath() : QString(),
                                    std::move(m_privateKey),
                                    QCoreApplication::instance());
    m_libssh = worker;
    if (!m_connection.credentialProviderId.isEmpty())
        m_connection.password.clear();
    if (m_browser) {
        m_browser->attach(worker);
    } else if (!SshOptions::parse(m_connection.extraSshOptions).tunnelOnly) {
        connect(m_terminal, &TerminalWidget::input, this, [this](const QByteArray &bytes) {
            emit localInput();
            if (m_libssh)
                m_libssh->writeInput(bytes);
        });
    }
    connect(worker, &LibsshSession::authenticating, this, [this] { advance(State::Authenticating); });
    connect(worker, &LibsshSession::channelReady, this, [this] { advance(State::Connected); });
    connect(worker, &LibsshSession::failed, this, [this](Error code, const QString &message) {
        m_pendingFailure = {code, message};
    });
    connect(worker, &LibsshSession::hostKeyQuestion, this, [this](const QString &message) {
        if (!m_libssh || !terminalWidget() || state() == State::Closing)
            return;
        auto *dialog = new QMessageBox(QMessageBox::Question, tr("SSH host key"), message,
                                       QMessageBox::Yes | QMessageBox::No, terminalWidget());
        dialog->setTextFormat(Qt::PlainText);
        dialog->setDefaultButton(QMessageBox::No);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &QMessageBox::finished, this, [this](int result) {
            if (m_libssh)
                m_libssh->answer(QStringLiteral(""), result == QMessageBox::Yes);
        });
        dialog->open();
    });
    connect(worker, &LibsshSession::authenticationQuestion, this, [this](const QString &prompt, bool echo) {
        if (!m_libssh || !terminalWidget() || state() == State::Closing)
            return;
        auto *dialog = new QDialog(terminalWidget());
        dialog->setWindowTitle(tr("SSH authentication"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        auto *layout = new QVBoxLayout(dialog);
        auto *label = new QLabel(prompt);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        layout->addWidget(label);
        auto *password = echo ? nullptr : new PasswordField;
        auto *plain = echo ? new QLineEdit : nullptr;
        QWidget *field = echo ? static_cast<QWidget *>(plain) : password;
        layout->addWidget(field);
        label->setBuddy(field);
        field->setFocus();
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
        connect(dialog, &QDialog::finished, this, [this, plain, password](int result) {
            if (m_libssh)
                m_libssh->answer(plain ? plain->text() : password->text(), result == QDialog::Accepted);
        });
        dialog->open();
    });
    connect(worker, &QThread::finished, this, [this] {
        m_libssh = nullptr;
        if (state() == State::Closing) {
            finish(true);
            advance(State::Closed);
        } else if (m_pendingFailure.code != Error::None) {
            fail(m_pendingFailure.code, m_pendingFailure.message);
        } else {
            onTerminalFinished();
        }
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    if (m_terminal) m_terminal->installEventFilter(this);
    resizeLibssh();
    worker->start();
    if (m_socksPort)
        emit titleChanged(title());
}

bool Session::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_terminal && event->type() == QEvent::Resize && m_libssh)
        QTimer::singleShot(0, this, &Session::resizeLibssh);
    return QObject::eventFilter(watched, event);
}

void Session::resizeLibssh()
{
    if (m_libssh && m_terminal)
        m_libssh->setTerminalSize(m_terminal->gridSize());
}

// ---------------------------------------------------------------------------
// Post-commands
// ---------------------------------------------------------------------------

void Session::onTerminalFinished()
{
    if (isActive()) {
        advance(State::Disconnected);
        finish(true);
    } else if (state() == State::Connecting || state() == State::Authenticating)
        fail(Error::Transport, tr("The session ended before it was ready."));
}

void Session::fail(Error code, const QString &message, const QString &dialogTitle)
{
    const bool runHooks = isActive() || m_pendingFailure.code != Error::None;
    if (!m_lifecycle.fail(code, message))
        return;
    emit stateChanged(State::Failed);
    finish(runHooks);
    if (!dialogTitle.isEmpty() && state() == State::Failed && m_terminal)
        QMessageBox::warning(m_terminal, dialogTitle, message);
}

void Session::finish(bool runHooks)
{
    m_libssh = nullptr;
    m_socksReservation = {};
    m_sshProxy.reset();
    if (m_keyAgent) {
        m_keyAgent->deleteLater();
        m_keyAgent = nullptr;
    }
    if (runHooks)
        runPostCommands();
    if (m_browser)
        m_browser->stop(state() == State::Failed ? m_lifecycle.failure().message : tr("Disconnected."));
    emit finished();
}

void Session::runPostCommands()
{
    for (const auto &cmd : m_connection.postCommands) {
        if (!cmd.enabled) continue;
        QProcess process;
        Platform::configureHook(process, cmd.command, m_socksPort);
        process.startDetached();
    }
}
