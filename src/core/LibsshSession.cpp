#include "LibsshSession.h"
#include "SshForwarding.h"
#include "methods/SshOptions.h"

#include <QDir>
#include <QDeadlineTimer>
#include <QFile>
#include <QMutexLocker>
#include <QUrl>
#include <libssh/callbacks.h>
#include <libssh/libssh.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

namespace {
constexpr int blockSize = 16 * 1024;
QMutex knownHostsWrite;

using Platform::Socket;
using SshHandle = std::unique_ptr<ssh_session_struct, decltype(&ssh_free)>;
using SshChannel = std::unique_ptr<ssh_channel_struct, decltype(&ssh_channel_free)>;
using SshKey = std::unique_ptr<ssh_key_struct, decltype(&ssh_key_free)>;

struct SshClientOptions {
    QByteArray config;
    QByteArray knownHosts;
    bool batch = false;
    bool strict = false;
    bool exitOnForwardFailure = false;
    long timeout = 10;
};

QList<QUrl> jumpEndpoints(const QString &spec)
{
    QList<QUrl> endpoints;
    for (const auto &hop : spec.split(',')) {
        const QUrl endpoint("ssh://" + hop.trimmed(), QUrl::StrictMode);
        if (!endpoint.isValid() || endpoint.host().isEmpty() || !endpoint.path().isEmpty()
            || !endpoint.password().isEmpty() || endpoint.hasFragment() || endpoint.hasQuery()
            || endpoint.port() == 0)
            return {};
        endpoints.append(endpoint);
    }
    return endpoints;
}

bool configureClient(ssh_session ssh, const Connection &profile, const SshClientOptions &client,
                     const SshOptions &settings)
{
    const auto host = profile.host.toUtf8();
    const auto user = profile.username.toUtf8();
    const auto port = static_cast<unsigned>(profile.port);
    const bool processConfig = false;
    return !host.isEmpty() && port <= 65535
        && ssh_options_set(ssh, SSH_OPTIONS_HOST, host.constData()) == SSH_OK
        && (client.config == "none"
            || ssh_options_parse_config(ssh, client.config.isEmpty() ? nullptr : client.config.constData()) == SSH_OK)
        && ssh_options_set(ssh, SSH_OPTIONS_PROCESS_CONFIG, &processConfig) == SSH_OK
        && (port == 0 || ssh_options_set(ssh, SSH_OPTIONS_PORT, &port) == SSH_OK)
        && ssh_options_set(ssh, SSH_OPTIONS_TIMEOUT, &client.timeout) == SSH_OK
        && (user.isEmpty() || ssh_options_set(ssh, SSH_OPTIONS_USER, user.constData()) == SSH_OK)
        && (client.knownHosts.isEmpty()
            || ssh_options_set(ssh, SSH_OPTIONS_KNOWNHOSTS, client.knownHosts.constData()) == SSH_OK)
        && (!settings.compression || ssh_options_set(ssh, SSH_OPTIONS_COMPRESSION, "yes") == SSH_OK)
        // A wildcard bind selects the socket family on libssh versions before SSH_OPTIONS_ADDRESS_FAMILY.
        && (settings.addressFamily.isEmpty() || ssh_options_set(ssh, SSH_OPTIONS_BINDADDR,
            settings.addressFamily == "-4" ? "0.0.0.0" : "::") == SSH_OK);
}

bool attachSocket(ssh_session ssh, const Socket &socket)
{
    const socket_t fd = socket.handle();
    return ssh_options_set(ssh, SSH_OPTIONS_PROXYCOMMAND, "none") == SSH_OK
        && ssh_options_set(ssh, SSH_OPTIONS_PROXYJUMP, "none") == SSH_OK
        && ssh_options_set(ssh, SSH_OPTIONS_FD, &fd) == SSH_OK;
}

struct JumpChannel {
    Socket peer;
    Socket upstream;
    SshHandle session{nullptr, ssh_free};
    SshChannel channel{nullptr, ssh_channel_free};
};

void relayJump(std::stop_token stop, std::unique_ptr<JumpChannel> tunnel)
{
    auto *session = tunnel->session.get();
    auto *channel = tunnel->channel.get();
    const auto &peer = tunnel->peer;
    ssh_set_blocking(session, 0);

    QByteArray toServer;
    QByteArray toClient;
    while (!stop.stop_requested()) {
        char buffer[blockSize];
        if (toServer.isEmpty()) {
            const auto count = peer.receive(buffer, sizeof(buffer));
            if (count > 0)
                toServer = QByteArray(buffer, count);
            else if (count != Socket::retry)
                break;
        }
        if (toClient.isEmpty()) {
            const int count = ssh_channel_read_nonblocking(channel, buffer, sizeof(buffer), 0);
            if (count > 0)
                toClient = QByteArray(buffer, count);
            else if (count == SSH_ERROR || ssh_channel_is_eof(channel) || ssh_channel_is_closed(channel))
                break;
        }

        bool progress = false;
        if (!toServer.isEmpty()) {
            const int count = ssh_channel_write(channel, toServer.constData(), toServer.size());
            if (count > 0) {
                toServer.remove(0, count);
                progress = true;
            } else if (count == SSH_ERROR) {
                break;
            }
        }
        if (!toClient.isEmpty()) {
            const auto count = peer.send(toClient.constData(), toClient.size());
            if (count > 0) {
                toClient.remove(0, count);
                progress = true;
            } else if (count < 0 && count != Socket::retry) {
                break;
            }
        }
        if (!progress)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    peer.shutdown();
    tunnel->channel.reset();
    ssh_disconnect(session);
}

bool readClientOptions(const SshOptions &options, SshClientOptions &client)
{
    for (qsizetype i = 0; i < options.advanced.size(); ++i) {
        const QString argument = options.advanced.at(i);
        if (argument == "-F" && i + 1 < options.advanced.size()) {
            client.config = QFile::encodeName(options.advanced.at(++i));
            if (client.config.isEmpty())
                return false;
            continue;
        }
        if (!argument.startsWith("-o"))
            return false;
        const QString option = argument == "-o" && i + 1 < options.advanced.size()
            ? options.advanced.at(++i) : argument.mid(2);
        const auto equals = option.indexOf('=');
        if (equals < 1)
            return false;
        const auto key = option.left(equals).trimmed().toLower();
        const auto value = option.mid(equals + 1).trimmed();
        if (key == "userknownhostsfile" && !value.isEmpty() && value != "none" && !value.contains(' ')) {
            client.knownHosts = QFile::encodeName(value);
        } else if (key == "batchmode" && (value == "yes" || value == "no")) {
            client.batch = value == "yes";
        } else if (key == "stricthostkeychecking" && (value == "yes" || value == "ask")) {
            client.strict = value == "yes";
        } else if (key == "exitonforwardfailure" && (value == "yes" || value == "no")) {
            client.exitOnForwardFailure = value == "yes";
        } else if (key == "connecttimeout") {
            bool valid = false;
            const long timeout = value.toLong(&valid);
            if (!valid || timeout < 1 || timeout > std::numeric_limits<int>::max() / 1000)
                return false;
            client.timeout = timeout;
        } else {
            return false;
        }
    }
    return true;
}

QString fingerprint(ssh_session session)
{
    ssh_key rawKey = nullptr;
    if (ssh_get_server_publickey(session, &rawKey) != SSH_OK)
        return {};
    SshKey key(rawKey, ssh_key_free);
    unsigned char *hash = nullptr;
    size_t length = 0;
    if (ssh_get_publickey_hash(key.get(), SSH_PUBLICKEY_HASH_SHA256, &hash, &length) != SSH_OK)
        return {};
    char *text = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, hash, length);
    const auto result = QString::fromLatin1(text);
    ssh_string_free_char(text);
    ssh_clean_pubkey_hash(&hash);
    return result;
}
}

LibsshSession::LibsshSession(Connection connection, std::unique_ptr<SessionOutput> output,
                             Socket randomSocket, QString proxySocket, QByteArray privateKey,
                             QObject *parent)
    : QThread(parent), m_connection(std::move(connection)), m_output(std::move(output)),
      m_randomSocket(std::move(randomSocket)), m_proxySocket(std::move(proxySocket)), m_privateKey(std::move(privateKey))
{
}

LibsshSession::~LibsshSession()
{
    cancel();
    wait();
}

bool LibsshSession::supports(const Connection &connection)
{
    const auto options = SshOptions::parse(connection.extraSshOptions);
    SshClientOptions client;
    const bool managedKey = connection.authType == "key" && !connection.credentialProviderId.isEmpty();
    const bool files = connection.method == "sftp" && !options.tunnelOnly && !options.randomSocks
        && options.localForwards.isEmpty() && options.remoteForwards.isEmpty()
        && options.socksForwards.isEmpty();
    return (connection.method == "ssh" || files)
        && (connection.jumpHost.isEmpty() || !jumpEndpoints(connection.jumpHost).isEmpty())
        && !connection.proxyType.startsWith("asbru-")
        && SshForwarding::supports(options, connection.useAgent && !managedKey)
        && readClientOptions(options, client);
}

void LibsshSession::writeInput(const QByteArray &input)
{
    QMutexLocker lock(&m_mutex);
    m_input.append(input.constData(), input.size());
}

void LibsshSession::setTerminalSize(QSize size)
{
    QMutexLocker lock(&m_mutex);
    m_size = size.expandedTo(QSize(1, 1));
}

void LibsshSession::answer(const QString &value, bool accepted)
{
    QMutexLocker lock(&m_mutex);
    m_answer = value;
    m_accepted = accepted;
    m_answered = true;
    m_response.wakeOne();
}

void LibsshSession::cancel()
{
    requestInterruption();
    QMutexLocker lock(&m_mutex);
    m_response.wakeAll();
}

QString LibsshSession::waitForAnswer()
{
    QMutexLocker lock(&m_mutex);
    while (!m_answered && !isInterruptionRequested())
        m_response.wait(&m_mutex);
    QString value;
    if (m_answered && m_accepted && !isInterruptionRequested())
        value = m_answer.isNull() ? QStringLiteral("") : m_answer;
    m_answer.clear();
    m_answered = false;
    return value;
}

QString LibsshSession::prompt(const QString &text, bool echo)
{
    if (isInterruptionRequested())
        return {};
    emit authenticationQuestion(text, echo);
    return waitForAnswer();
}

int LibsshSession::keyPassphrase(const char *text, char *buffer, size_t length, int echo, int,
                                void *userdata)
{
    auto *session = static_cast<LibsshSession *>(userdata);
    const auto value = session->prompt(QString::fromUtf8(text), echo);
    auto utf8 = value.toUtf8();
    if (value.isNull() || static_cast<size_t>(utf8.size()) >= length) {
        utf8.fill('\0');
        return -1;
    }
    std::memcpy(buffer, utf8.constData(), utf8.size() + 1);
    utf8.fill('\0');
    return 0;
}

bool LibsshSession::output(QByteArrayView data)
{
    while (!data.isEmpty() && !isInterruptionRequested()) {
        const auto written = m_output->writeSome(data);
        if (written < 0 || written > data.size()) {
            emit failed(SessionLifecycle::Error::Terminal, tr("Could not write SSH session output."));
            requestInterruption();
            return false;
        }
        if (written == 0)
            msleep(10);
        else
            data = data.sliced(written);
    }
    return data.isEmpty();
}

void LibsshSession::run()
{
    if ((m_output || m_connection.method == "sftp") && !runSession() && !isInterruptionRequested()) {
        const QString message = m_error.isEmpty() ? tr("The SSH session could not be established.") : m_error;
        if (!m_output || output(QString("\r\n%1\r\n").arg(message).toUtf8()))
            emit failed(m_errorCode, message);
    }
    m_connection.password.fill(QChar());
    m_connection.proxyPassword.fill(QChar());
    m_privateKey.fill('\0');
    m_randomSocket = Socket();
}

bool LibsshSession::verifyHost(ssh_session ssh, const Connection &profile, bool requireKnown)
{
    const auto known = ssh_session_is_known_server(ssh);
    if (known == SSH_KNOWN_HOSTS_CHANGED || known == SSH_KNOWN_HOSTS_OTHER) {
        m_error = tr("The SSH host key for %1 has changed. Check the server and your known_hosts file.")
                      .arg(profile.host);
        return false;
    }
    if (known == SSH_KNOWN_HOSTS_ERROR)
        return fail(ssh, tr("Could not verify the SSH host key."));
    if (known != SSH_KNOWN_HOSTS_OK) {
        const auto key = fingerprint(ssh);
        if (key.isEmpty() || requireKnown) {
            m_error = tr("The SSH host key for %1 is unknown.").arg(profile.host);
            return false;
        }
        if (isInterruptionRequested())
            return false;
        emit hostKeyQuestion(tr("Trust the SSH host key for %1 on port %2?\n\n%3")
                                 .arg(profile.host).arg(profile.port).arg(key));
        if (waitForAnswer().isNull()) {
            m_error = tr("The SSH host key was declined.");
            return false;
        }
        const QMutexLocker lock(&knownHostsWrite);
        const auto current = ssh_session_is_known_server(ssh);
        if (current == SSH_KNOWN_HOSTS_OK)
            return true;
        if (current != SSH_KNOWN_HOSTS_UNKNOWN && current != SSH_KNOWN_HOSTS_NOT_FOUND) {
            m_error = tr("The known SSH host key for %1 changed while you were connecting.").arg(profile.host);
            return false;
        }
        if (ssh_session_update_known_hosts(ssh) != SSH_OK)
            return fail(ssh, tr("Could not save the SSH host key."));
    }

    return true;
}

bool LibsshSession::authenticate(ssh_session ssh, const Connection &profile, bool batch)
{
    const bool externalPassword = profile.authType == "password" && !profile.credentialProviderId.isEmpty();
    const bool externalKey = profile.authType == "key" && !profile.credentialProviderId.isEmpty();
    const bool automaticKey = profile.authType == "auto"
        || (!externalPassword && profile.authType == "password" && profile.password.isEmpty());
    const bool tryKey = automaticKey || profile.authType == "key" || profile.authType == "agent";
    if (externalKey && m_privateKey.isEmpty()) {
        m_error = tr("The SSH private key is unavailable.");
        return false;
    }
    if (isInterruptionRequested())
        return false;
    int auth = ssh_userauth_none(ssh, nullptr);
    if (auth == SSH_AUTH_SUCCESS && (externalPassword || externalKey)) {
        m_error = tr("The server did not request the configured SSH authentication.");
        return false;
    }
    if (auth == SSH_AUTH_ERROR)
        return fail(ssh, tr("SSH authentication failed."));

    if (auth != SSH_AUTH_SUCCESS && tryKey
        && (ssh_userauth_list(ssh, nullptr) & SSH_AUTH_METHOD_PUBLICKEY)) {
        if (profile.authType == "agent") {
            auth = ssh_userauth_agent(ssh, nullptr);
        } else if (externalKey || (profile.authType != "auto" && !profile.privateKeyPath.isEmpty())) {
            const auto keyFile = profile.privateKeyPath.startsWith("~/")
                ? QDir::homePath() + profile.privateKeyPath.mid(1) : profile.privateKeyPath;
            const auto keyPath = QFile::encodeName(keyFile);
            ssh_key rawKey = nullptr;
            const auto callback = batch ? nullptr : &LibsshSession::keyPassphrase;
            if (externalKey) {
                m_privateKey.replace("\r\n", "\n");
                if (!m_privateKey.endsWith('\n'))
                    m_privateKey.append('\n');
            }
            const int imported = externalKey
                ? ssh_pki_import_privkey_base64(m_privateKey.constData(), nullptr, callback, this, &rawKey)
                : ssh_pki_import_privkey_file(keyPath.constData(), nullptr, callback, this, &rawKey);
            if (externalKey) {
                m_privateKey.fill('\0');
                m_privateKey.clear();
            }
            if (imported != SSH_OK)
                return fail(ssh, tr("Could not load the SSH private key."));
            SshKey key(rawKey, ssh_key_free);
            auth = ssh_userauth_publickey(ssh, nullptr, key.get());
        } else {
            auth = ssh_userauth_publickey_auto(ssh, nullptr, nullptr);
        }
    }

    bool sentSavedPassword = false;
    if (auth != SSH_AUTH_SUCCESS && !externalKey && auth != SSH_AUTH_ERROR) {
        const int methods = ssh_userauth_list(ssh, nullptr);
        if (methods & SSH_AUTH_METHOD_PASSWORD) {
            QString password = profile.password;
            const int attempts = externalPassword || batch ? 1 : 3;
            for (int attempt = 0; attempt < attempts && !isInterruptionRequested(); ++attempt) {
                if (password.isEmpty() && !externalPassword && !batch) {
                    char *user = nullptr;
                    const auto login = ssh_options_get(ssh, SSH_OPTIONS_USER, &user) == SSH_OK
                        ? QString::fromUtf8(user) : profile.username;
                    ssh_string_free_char(user);
                    const auto target = login.isEmpty() ? profile.host : login + "@" + profile.host;
                    password = prompt(attempt == 0 ? tr("SSH password for %1").arg(target)
                        : tr("Password rejected for %1. Try again.").arg(target), false);
                    if (password.isNull())
                        return false;
                } else if (!password.isEmpty() && attempt == 0) {
                    sentSavedPassword = true;
                }
                if (password.isNull() || (password.isEmpty() && (externalPassword || batch)))
                    break;
                auto bytes = password.toUtf8();
                auth = ssh_userauth_password(ssh, nullptr, bytes.constData());
                bytes.fill('\0');
                password.fill(QChar());
                password.clear();
                if (auth != SSH_AUTH_DENIED)
                    break;
            }
        }
        if (auth != SSH_AUTH_SUCCESS && auth != SSH_AUTH_ERROR && !batch && !externalPassword
            && !isInterruptionRequested() && (ssh_userauth_list(ssh, nullptr) & SSH_AUTH_METHOD_INTERACTIVE)) {
            auth = ssh_userauth_kbdint(ssh, nullptr, nullptr);
            while (auth == SSH_AUTH_INFO && !isInterruptionRequested()) {
                const int count = ssh_userauth_kbdint_getnprompts(ssh);
                if (count < 0)
                    return fail(ssh, tr("Could not read the SSH authentication prompts."));
                for (int i = 0; i < count; ++i) {
                    char echo = 0;
                    const char *request = ssh_userauth_kbdint_getprompt(ssh, i, &echo);
                    const QString label = QString::fromUtf8(request);
                    QString value;
                    if (!sentSavedPassword && !profile.password.isEmpty() && !echo
                        && label.trimmed().compare("Password:", Qt::CaseInsensitive) == 0) {
                        value = profile.password;
                        sentSavedPassword = true;
                    } else {
                        value = prompt(QStringLiteral("%1\n%2").arg(profile.host, label), echo != 0);
                    }
                    if (value.isNull())
                        return false;
                    auto answer = value.toUtf8();
                    value.fill(QChar());
                    const int rc = ssh_userauth_kbdint_setanswer(ssh, i, answer.constData());
                    answer.fill('\0');
                    if (rc < 0)
                        return fail(ssh, tr("Could not answer the SSH authentication prompt."));
                }
                auth = ssh_userauth_kbdint(ssh, nullptr, nullptr);
            }
        }
    }
    if (auth != SSH_AUTH_SUCCESS)
        return fail(ssh, tr("SSH authentication failed."));

    return true;
}

bool LibsshSession::fail(ssh_session ssh, const QString &message)
{
    if (!m_error.isEmpty())
        return false;
    const auto detail = QString::fromUtf8(ssh_get_error(ssh));
    m_error = detail.isEmpty() ? message : QStringLiteral("%1 %2").arg(message, detail);
    return false;
}

bool LibsshSession::connectSsh(ssh_session ssh, long timeout)
{
    const QDeadlineTimer deadline(timeout * 1000);
    ssh_set_blocking(ssh, 0);
    while (!isInterruptionRequested() && !deadline.hasExpired()) {
        const int result = ssh_connect(ssh);
        if (result != SSH_AGAIN) {
            ssh_set_blocking(ssh, 1);
            return result == SSH_OK;
        }
        msleep(10);
    }
    if (!isInterruptionRequested())
        m_error = tr("The SSH connection timed out.");
    return false;
}

bool LibsshSession::runSession()
{
    Socket proxy;
    ssh_callbacks_struct callbacks{};
    std::vector<std::jthread> jumpRelays;
    SshHandle handle(ssh_new(), ssh_free);
    auto *ssh = handle.get();
    if (!ssh)
        return false;
    const auto settings = SshOptions::parse(m_connection.extraSshOptions);
    SshClientOptions client;
    if (!readClientOptions(settings, client))
        return false;
    if (m_connection.port == 0 || !configureClient(ssh, m_connection, client, settings))
        return fail(ssh, tr("Invalid SSH settings."));

    ssh_callbacks_init(&callbacks);
    callbacks.userdata = this;
    if (!client.batch)
        callbacks.auth_function = &LibsshSession::keyPassphrase;
    if (ssh_set_callbacks(ssh, &callbacks) != SSH_OK)
        return fail(ssh, tr("Could not configure SSH authentication."));

    if (!m_connection.jumpHost.isEmpty()) {
        const auto endpoints = jumpEndpoints(m_connection.jumpHost);
        if (endpoints.isEmpty())
            return fail(ssh, tr("Invalid SSH jump host settings."));
        QList<Connection> jumps;
        std::vector<SshHandle> bastions;
        for (const auto &endpoint : endpoints) {
            Connection jump;
            jump.host = endpoint.host();
            jump.username = endpoint.userName();
            jump.port = endpoint.port(0);
            jump.authType = "key";
            if (jumps.isEmpty())
                jump.privateKeyPath = m_connection.jumpKeyPath;
            SshHandle bastion(ssh_new(), ssh_free);
            if (!bastion || !configureClient(bastion.get(), jump, client, settings)
                || ssh_set_callbacks(bastion.get(), &callbacks) != SSH_OK)
                return fail(ssh, tr("Invalid SSH jump host settings."));
            jumps.append(jump);
            bastions.push_back(std::move(bastion));
        }
        for (qsizetype i = 0; i < jumps.size(); ++i) {
            auto *bastion = bastions[i].get();
            auto *next = i + 1 < jumps.size() ? bastions[i + 1].get() : ssh;
            auto &jump = jumps[i];
            // Transfer each socket to the relay that owns the corresponding libssh session.
            auto tunnel = std::make_unique<JumpChannel>();
            tunnel->upstream = std::move(proxy);
            tunnel->session = std::move(bastions[i]);
            if (tunnel->upstream && !attachSocket(bastion, tunnel->upstream))
                return fail(bastion, tr("Could not configure the SSH jump transport."));
            if (!connectSsh(bastion, client.timeout))
                return fail(bastion, tr("Could not connect to SSH jump host %1.").arg(jump.host));
            unsigned jumpPort = 22;
            ssh_options_get_port(bastion, &jumpPort);
            jump.port = jumpPort;
            if (!verifyHost(bastion, jump, client.batch || client.strict)
                || !authenticate(bastion, jump, client.batch))
                return false;

            char *destination = nullptr;
            unsigned destinationPort = 22;
            if (ssh_options_get(next, SSH_OPTIONS_HOST, &destination) != SSH_OK)
                return fail(ssh, tr("Could not resolve the destination for the SSH jump host."));
            std::unique_ptr<char, decltype(&ssh_string_free_char)> target(destination, ssh_string_free_char);
            ssh_options_get_port(next, &destinationPort);
            tunnel->channel.reset(ssh_channel_new(bastion));
            if (!tunnel->channel || ssh_channel_open_forward(tunnel->channel.get(), target.get(),
                    destinationPort, "127.0.0.1", 0) != SSH_OK)
                return fail(bastion, tr("The SSH jump host could not reach the destination."));

            if (!Socket::pair(proxy, tunnel->peer)) {
                m_error = tr("Could not open the SSH jump transport.");
                return false;
            }
            try {
                jumpRelays.emplace_back(relayJump, std::move(tunnel));
            } catch (const std::system_error &) {
                m_error = tr("Could not start the SSH jump transport.");
                return false;
            }
        }
        if (!attachSocket(ssh, proxy))
            return fail(ssh, tr("Could not configure the SSH jump transport."));
    } else if (!m_proxySocket.isEmpty()) {
        proxy = Socket::connectLocal(QFile::encodeName(m_proxySocket).toStdString());
        if (!proxy || !attachSocket(ssh, proxy))
            return fail(ssh, tr("Could not open the SSH proxy transport."));
    }

    if (isInterruptionRequested())
        return false;
    if (!connectSsh(ssh, client.timeout))
        return fail(ssh, tr("SSH connection failed."));

    emit authenticating();
    m_errorCode = SessionLifecycle::Error::Authentication;
    if (!verifyHost(ssh, m_connection, client.batch || client.strict)
        || !authenticate(ssh, m_connection, client.batch))
        return false;

    m_connection.password.fill(QChar());
    m_connection.password.clear();
    if (isInterruptionRequested())
        return false;
    if (m_connection.method == "sftp") {
        m_errorCode = SessionLifecycle::Error::Transport;
        const bool ok = runSftp(ssh);
        ssh_disconnect(ssh);
        return ok;
    }
    m_errorCode = SessionLifecycle::Error::Forwarding;
    SshForwarding forwards(ssh);
    QStringList messages;
    const bool ready = forwards.listen(settings, std::move(m_randomSocket),
                                        settings.randomSocks || client.exitOnForwardFailure, messages);
    for (const auto &message : std::as_const(messages))
        if (!output(QString("\r\n%1\r\n").arg(message).toUtf8()))
            return false;
    if (!ready)
        return fail(ssh, tr("Could not set up SSH forwarding."));

    m_errorCode = SessionLifecycle::Error::Transport;
    SshChannel channel(nullptr, ssh_channel_free);
    QSize size;
    {
        QMutexLocker lock(&m_mutex);
        size = m_size;
    }
    if (!settings.tunnelOnly) {
        channel.reset(ssh_channel_new(ssh));
        if (!channel || ssh_channel_open_session(channel.get()) != SSH_OK)
            return fail(ssh, tr("Could not open the SSH channel."));
        const auto term = m_connection.terminalType.toUtf8();
        if (ssh_channel_request_pty_size(channel.get(), term.isEmpty() ? "xterm-256color" : term.constData(),
                                         size.width(), size.height()) != SSH_OK)
            return fail(ssh, tr("Could not allocate the remote terminal."));
        messages.clear();
        const bool managedKey = m_connection.authType == "key" && !m_connection.credentialProviderId.isEmpty();
        forwards.requestSessionForwards(channel.get(), settings.x11, m_connection.useAgent && !managedKey, messages);
        for (const auto &message : std::as_const(messages))
            if (!output(QString("\r\n%1\r\n").arg(message).toUtf8()))
                return false;
        if (ssh_channel_request_shell(channel.get()) != SSH_OK)
            return fail(ssh, tr("Could not start the remote shell."));
    }

    emit channelReady();
    ssh_set_blocking(ssh, 0);
    QByteArray pending;
    while (!isInterruptionRequested()) {
        const bool forwardingActivity = forwards.pump();
        if (forwards.poll(channel || forwardingActivity ? 0 : 10) == SSH_ERROR
            || (!channel && !ssh_is_connected(ssh)))
            return fail(ssh, tr("The SSH connection was lost."));
        if (!channel)
            continue;
        char buffer[blockSize];
        bool readData = false;
        for (int stream : {0, 1}) {
            const int count = ssh_channel_read_nonblocking(channel.get(), buffer, sizeof(buffer), stream);
            if (count == SSH_ERROR && !ssh_channel_is_eof(channel.get()))
                return fail(ssh, tr("Could not read the SSH channel."));
            if (count > 0) {
                readData = true;
                if (!output(QByteArrayView(buffer, count)))
                    return false;
            }
        }
        if (!readData && (ssh_channel_is_eof(channel.get()) || ssh_channel_is_closed(channel.get())))
            break;
        if (!ssh_is_connected(ssh))
            return fail(ssh, tr("The SSH connection was lost."));

        QSize requested;
        {
            QMutexLocker lock(&m_mutex);
            requested = m_size;
            if (pending.isEmpty())
                pending.swap(m_input);
        }
        if (requested != size) {
            const int result = ssh_channel_change_pty_size(channel.get(), requested.width(), requested.height());
            if (result != SSH_AGAIN)
                size = requested;
        }
        if (!pending.isEmpty()) {
            const int written = ssh_channel_write(channel.get(), pending.constData(),
                                                  std::min<qsizetype>(pending.size(), blockSize));
            if (written > 0)
                pending.remove(0, written);
            else if (written != SSH_AGAIN && written < 0)
                return fail(ssh, tr("Could not write to the SSH channel."));
        }

        if (!readData && !forwardingActivity && forwards.poll(10) == SSH_ERROR)
            return fail(ssh, tr("The SSH connection was lost."));
    }

    if (channel) {
        ssh_channel_send_eof(channel.get());
        ssh_channel_close(channel.get());
    }
    channel.reset();
    forwards.close();
    ssh_disconnect(ssh);
    return true;
}
