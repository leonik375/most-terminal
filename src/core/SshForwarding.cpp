#include "SshForwarding.h"
#include "methods/SshOptions.h"

#include <QDeadlineTimer>
#include <QFile>
#include <QRandomGenerator>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>
#include <libssh/callbacks.h>

#include <algorithm>
#include <cstring>
#include <list>
#include <utility>
#include <vector>

namespace {
constexpr int bufferSize = 32 * 1024;
constexpr std::size_t channelLimit = 64;
constexpr int handshakeTimeout = 15000;
constexpr int x11Timeout = 1200;

using Platform::Socket;
using Platform::Address;
using Channel = std::unique_ptr<ssh_channel_struct, decltype(&ssh_channel_free)>;

struct Endpoint {
    QByteArray host;
    int port = -1;
};

struct Rule {
    Endpoint listen;
    Endpoint target;
    QString text;
};

QList<Rule> parseRules(const QStringList &rules, bool dynamic, bool remote = false)
{
    static const QString address = QStringLiteral(R"((\[[^]]+\]|[^:]*))");
    static const QRegularExpression fixed(
        QStringLiteral("^(?:") + address + QStringLiteral(R"(:)?(\d+):)") + address + QStringLiteral(R"(:(\d+)$)"));
    static const QRegularExpression socks(
        QStringLiteral("^(?:") + address + QStringLiteral(R"(:)?(\d+)$)"));
    QList<Rule> result;
    for (const auto &text : rules) {
        const auto match = (dynamic ? socks : fixed).match(text.trimmed());
        if (!match.hasMatch())
            return {};
        auto endpoint = [&](int addressIndex) {
            QByteArray host = match.captured(addressIndex).toUtf8();
            if (host.startsWith('['))
                host = host.mid(1, host.size() - 2);
            bool validPort = false;
            const int port = match.captured(addressIndex + 1).toInt(&validPort);
            return Endpoint{host, validPort ? port : -1};
        };
        Rule rule{endpoint(1), dynamic ? Endpoint{} : endpoint(3), text};
        if (rule.listen.port < (remote ? 0 : 1) || rule.listen.port > 65535
            || (!dynamic && (rule.target.host.isEmpty() || rule.target.port < 1 || rule.target.port > 65535)))
            return {};
        if (remote && match.capturedStart(1) < 0)
            rule.listen.host = "localhost";
        else if (match.capturedStart(1) >= 0 && rule.listen.host.isEmpty())
            rule.listen.host = "*";
        result.append(rule);
    }
    return result;
}

std::vector<Address> tcpAddresses(const Endpoint &endpoint, bool listening)
{
    return Platform::tcpAddresses(endpoint.host.toStdString(), endpoint.port, listening);
}

struct Listener {
    Socket socket;
    Endpoint target;
};

std::vector<Socket> openListeners(const Rule &rule, bool gateway)
{
    auto endpoint = rule.listen;
    if (endpoint.host.isEmpty() && !gateway)
        endpoint.host = "localhost";
    std::vector<Socket> result;
    for (const auto &address : tcpAddresses(endpoint, true)) {
        auto socket = Socket::listen(address);
        if (socket)
            result.push_back(std::move(socket));
    }
    return result;
}

QByteArray xauth(const QStringList &arguments)
{
    QProcess process;
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start("xauth", arguments);
    if (!process.waitForFinished(4000)) {
        process.kill();
        process.waitForFinished(1000);
        return {};
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return {};
    return process.readAllStandardOutput();
}

struct X11Display {
    Address localSocket;
    Endpoint tcp;
    int screen = 0;
    QByteArray localCookie;
    QByteArray forwardedCookie;
    QDeadlineTimer expires{QDeadlineTimer::Forever};

    bool prepare(bool trusted)
    {
        const QString display = qEnvironmentVariable("DISPLAY");
        static const QRegularExpression displaySyntax(R"(^(.*):(\d+)(?:\.(\d+))?$)");
        const auto match = displaySyntax.match(display);
        if (!match.hasMatch())
            return false;
        const QString host = match.captured(1);
        const int number = match.captured(2).toInt();
        screen = match.captured(3).toInt();
        if (host.isEmpty() || host == "unix" || host.endsWith("/unix")) {
            localSocket = Platform::localAddress("/tmp/.X11-unix/X" + std::to_string(number));
        } else if (number <= 59535) {
            const QString tcpHost = host.startsWith('[') && host.endsWith(']')
                ? host.mid(1, host.size() - 2) : host;
            tcp = {tcpHost.toUtf8(), 6000 + number};
        } else {
            return false;
        }

        QStringList authority;
        QTemporaryDir temporary;
        if (!trusted) {
            if (!temporary.isValid())
                return false;
            authority << "-f" << temporary.filePath("authority");
            xauth(authority + QStringList{"generate", display, "MIT-MAGIC-COOKIE-1", "untrusted",
                                          "timeout", QString::number(x11Timeout)});
            expires = QDeadlineTimer(x11Timeout * 1000);
        }
        const QByteArray records = xauth(authority + QStringList{"list", display});
        for (const auto &record : records.split('\n')) {
            const auto fields = record.simplified().split(' ');
            if (fields.size() == 3 && fields[1] == "MIT-MAGIC-COOKIE-1" && fields[2].size() == 32)
                localCookie = QByteArray::fromHex(fields[2]);
        }
        if (localCookie.size() != 16)
            return false;
        forwardedCookie.resize(16);
        for (int i = 0; i < forwardedCookie.size(); i += 4) {
            const quint32 random = QRandomGenerator::system()->generate();
            std::memcpy(forwardedCookie.data() + i, &random, sizeof(random));
        }
        return true;
    }

    // Wait for the complete X11 setup packet before opening the local display.
    int replaceCookie(QByteArray &packet) const
    {
        if (packet.size() < 12)
            return 0;
        const bool littleEndian = packet[0] == 'l';
        if (!littleEndian && packet[0] != 'B')
            return -1;
        auto number = [&](int offset) {
            const auto *bytes = packet.constData() + offset;
            return littleEndian ? qFromLittleEndian<quint16>(bytes) : qFromBigEndian<quint16>(bytes);
        };
        const QByteArray protocol("MIT-MAGIC-COOKIE-1");
        if (number(2) != 11 || number(6) != protocol.size() || number(8) != forwardedCookie.size())
            return -1;
        const int cookieOffset = 12 + ((protocol.size() + 3) & ~3);
        if (packet.size() < cookieOffset + forwardedCookie.size())
            return 0;
        if (QByteArrayView(packet).sliced(12, protocol.size()) != protocol)
            return -1;
        unsigned char different = 0;
        for (int i = 0; i < forwardedCookie.size(); ++i)
            different |= static_cast<unsigned char>(packet[cookieOffset + i] ^ forwardedCookie[i]);
        if (different)
            return -1;
        packet.replace(cookieOffset, forwardedCookie.size(), localCookie);
        return 1;
    }
};

enum class Phase { SocksGreeting, SocksRequest, OpenSsh, X11Setup, ConnectLocal, Relay, Flush };

struct Stream {
    Socket socket;
    Channel channel{nullptr, ssh_channel_free};
    Endpoint target;
    std::vector<Address> addresses;
    std::size_t nextAddress = 0;
    Phase phase = Phase::Relay;
    int socks = 0;
    QDeadlineTimer deadline{handshakeTimeout};
    QByteArray toSocket;
    QByteArray toChannel;
    bool connecting = false;
    bool socketEof = false;
    bool channelEof = false;
    bool sentEof = false;
    bool shutWrite = false;
    bool progressed = false;
};

bool readSocket(Stream &stream)
{
    if (stream.socketEof || stream.toChannel.size() >= bufferSize)
        return true;
    char data[bufferSize];
    const auto count = stream.socket.receive(data, bufferSize - stream.toChannel.size());
    if (count > 0) {
        stream.toChannel.append(data, count);
        stream.progressed = true;
    } else if (count == 0)
        stream.socketEof = true;
    else if (count != Socket::retry)
        return false;
    return true;
}

bool flushSocket(Stream &stream)
{
    if (stream.toSocket.isEmpty())
        return true;
    const auto count = stream.socket.send(stream.toSocket.constData(), stream.toSocket.size());
    if (count > 0) {
        stream.toSocket.remove(0, count);
        stream.progressed = true;
    }
    return count >= 0 || count == Socket::retry;
}

bool readChannel(Stream &stream)
{
    if (stream.channelEof || stream.toSocket.size() >= bufferSize)
        return true;
    char data[bufferSize];
    const int count = ssh_channel_read_nonblocking(stream.channel.get(), data,
                                                    bufferSize - stream.toSocket.size(), 0);
    if (count > 0) {
        stream.toSocket.append(data, count);
        stream.progressed = true;
    } else if (ssh_channel_is_eof(stream.channel.get()) || ssh_channel_is_closed(stream.channel.get()))
        stream.channelEof = true;
    else if (count == SSH_ERROR)
        return false;
    return true;
}

bool relay(Stream &stream)
{
    if (!readSocket(stream) || !readChannel(stream) || !flushSocket(stream))
        return false;
    if (!stream.toChannel.isEmpty()) {
        const int count = ssh_channel_write(stream.channel.get(), stream.toChannel.constData(), stream.toChannel.size());
        if (count > 0) {
            stream.toChannel.remove(0, count);
            stream.progressed = true;
        } else if (count == SSH_ERROR)
            return false;
    }
    if (stream.socketEof && stream.toChannel.isEmpty() && !stream.sentEof) {
        const int result = ssh_channel_send_eof(stream.channel.get());
        if (result == SSH_ERROR)
            return false;
        stream.sentEof = result == SSH_OK;
    }
    if (stream.channelEof && stream.toSocket.isEmpty() && !stream.shutWrite) {
        stream.shutWrite = true;
        stream.socket.shutdownWrite();
    }
    return !(stream.shutWrite && (stream.sentEof || ssh_channel_is_closed(stream.channel.get())));
}

QByteArray socksReply(int version, bool success)
{
    if (version == 4)
        return QByteArray(1, '\0') + QByteArray(1, success ? 90 : 91) + QByteArray(6, '\0');
    return QByteArray(1, '\5') + QByteArray(1, success ? 0 : 5) + QByteArray("\0\1", 2) + QByteArray(6, '\0');
}

bool readSocks4(Stream &stream)
{
    auto &data = stream.toChannel;
    if (data.size() < 9)
        return true;
    if (data[1] != 1)
        return false;
    const auto userEnd = data.indexOf('\0', 8);
    if (userEnd < 0)
        return data.size() < bufferSize;
    const bool domain = data[4] == 0 && data[5] == 0 && data[6] == 0 && data[7] != 0;
    auto end = userEnd;
    QByteArray host;
    if (domain) {
        end = data.indexOf('\0', userEnd + 1);
        if (end < 0)
            return data.size() < bufferSize;
        host = data.mid(userEnd + 1, end - userEnd - 1);
    } else {
        for (int i = 4; i < 8; ++i) {
            if (i != 4)
                host += '.';
            host += QByteArray::number(static_cast<unsigned char>(data[i]));
        }
    }
    stream.target = {host, qFromBigEndian<quint16>(data.constData() + 2)};
    data.remove(0, end + 1);
    stream.phase = Phase::OpenSsh;
    return !host.isEmpty() && stream.target.port > 0;
}

bool readSocks5(Stream &stream)
{
    auto &data = stream.toChannel;
    if (data.size() < 4)
        return true;
    if (data[0] != 5 || data[1] != 1 || data[2] != 0)
        return false;
    const int kind = static_cast<unsigned char>(data[3]);
    const int prefix = kind == 3 ? 5 : 4;
    if (data.size() < prefix)
        return true;
    const int length = kind == 1 ? 4 : kind == 4 ? 16 : kind == 3 ? static_cast<unsigned char>(data[4]) : 0;
    if (!length)
        return false;
    if (data.size() < prefix + length + 2)
        return true;
    QByteArray host;
    if (kind == 3) {
        host = data.mid(prefix, length);
    } else {
        host = QByteArray::fromStdString(Platform::ipText(data.constData() + prefix, kind == 4));
        if (host.isEmpty())
            return false;
    }
    stream.target = {host, qFromBigEndian<quint16>(data.constData() + prefix + length)};
    data.remove(0, prefix + length + 2);
    stream.phase = Phase::OpenSsh;
    return !host.contains('\0') && stream.target.port > 0;
}

bool socksHandshake(Stream &stream)
{
    if (!readSocket(stream) || stream.socketEof)
        return false;
    auto &data = stream.toChannel;
    if (data.isEmpty())
        return true;
    if (data[0] == 4 && stream.phase == Phase::SocksGreeting) {
        stream.socks = 4;
        return readSocks4(stream);
    }
    if (stream.phase == Phase::SocksGreeting) {
        if (data[0] != 5)
            return false;
        if (data.size() < 2)
            return true;
        const auto count = static_cast<unsigned char>(data[1]);
        if (data.size() < count + 2)
            return true;
        const bool anonymous = data.mid(2, count).contains('\0');
        stream.toSocket.append(anonymous ? QByteArray("\5\0", 2) : QByteArray("\5\377", 2));
        if (!anonymous) {
            stream.phase = Phase::Flush;
            return true;
        }
        stream.socks = 5;
        stream.phase = Phase::SocksRequest;
        data.remove(0, count + 2);
    }
    return readSocks5(stream);
}

bool connectNext(Stream &stream)
{
    while (stream.nextAddress < stream.addresses.size()) {
        const Address &address = stream.addresses[stream.nextAddress++];
        auto socket = Socket::connect(address, stream.connecting);
        if (socket) {
            stream.socket = std::move(socket);
            return true;
        }
    }
    return false;
}

bool connectLocal(Stream &stream)
{
    if (stream.connecting) {
        const auto status = stream.socket.connectionStatus();
        if (status == Socket::Status::Pending)
            return true;
        stream.connecting = false;
        if (status == Socket::Status::Failed)
            stream.socket = Socket();
    }
    if (!stream.socket && !connectNext(stream))
        return false;
    if (!stream.connecting)
        stream.phase = Phase::Relay;
    return true;
}
}

struct SshForwarding::State {
    ssh_session session;
    ssh_callbacks_struct callbacks{};
    std::unique_ptr<ssh_event_struct, decltype(&ssh_event_free)> event{nullptr, ssh_event_free};
    std::vector<Listener> listeners;
    QList<Rule> remoteRules;
    std::list<Stream> streams;
    Address agent;
    X11Display display;
    bool x11Enabled = false;
    bool agentEnabled = false;
    ssh_channel shell = nullptr;

    explicit State(ssh_session value) : session(value)
    {
#if BIFROST_LIBSSH_SERVER_CALLBACKS
        ssh_callbacks_init(&callbacks);
        callbacks.userdata = this;
        callbacks.channel_open_request_x11_function = &State::incomingX11;
        callbacks.channel_open_request_auth_agent_function = &State::incomingAgent;
        callbacks.channel_open_request_forwarded_tcpip_function = &State::incomingForward;
#endif
    }

#if BIFROST_LIBSSH_SERVER_CALLBACKS
    ssh_channel incoming(Phase phase, std::vector<Address> addresses = {})
    {
        if (streams.size() >= channelLimit)
            return nullptr;
        Channel channel(ssh_channel_new(session), ssh_channel_free);
        if (!channel)
            return nullptr;
        Stream &stream = streams.emplace_back();
        stream.phase = phase;
        stream.addresses = std::move(addresses);
        stream.channel = std::move(channel);
        return stream.channel.get();
    }

    static ssh_channel incomingX11(ssh_session, const char *, int, void *data)
    {
        auto &state = *static_cast<State *>(data);
        return state.x11Enabled && !state.display.expires.hasExpired() ? state.incoming(Phase::X11Setup) : nullptr;
    }

    static ssh_channel incomingAgent(ssh_session, void *data)
    {
        auto &state = *static_cast<State *>(data);
        return state.agentEnabled ? state.incoming(Phase::ConnectLocal, {state.agent}) : nullptr;
    }

    static ssh_channel incomingForward(ssh_session, const char *address, int port, const char *, int, void *data)
    {
        auto &state = *static_cast<State *>(data);
        const QByteArray requested(address);
        const Rule *match = nullptr;
        for (const auto &rule : state.remoteRules) {
            if (rule.listen.port != port)
                continue;
            const auto &listen = rule.listen.host;
            if (listen == requested || (listen == "localhost" && (requested == "127.0.0.1" || requested == "::1"))) {
                match = &rule;
                break;
            }
            if (listen.isEmpty() || listen == "*")
                match = &rule;
        }
        if (!match)
            return nullptr;
        auto addresses = tcpAddresses(match->target, false);
        return addresses.empty() ? nullptr : state.incoming(Phase::ConnectLocal, std::move(addresses));
    }
#else
    // Client-only libssh queues channel opens instead of dispatching callbacks.
    void acceptIncoming()
    {
        auto receive = [&](Channel channel, Phase phase, std::vector<Address> addresses = {}) {
            if (streams.size() >= channelLimit || (phase == Phase::ConnectLocal && addresses.empty())) {
                ssh_channel_close(channel.get());
                return;
            }
            auto &stream = streams.emplace_back();
            stream.channel = std::move(channel);
            stream.phase = phase;
            stream.addresses = std::move(addresses);
        };
        if (!remoteRules.isEmpty()) {
            for (int i = 0; i < 16; ++i) {
                int port = -1;
                Channel channel(ssh_channel_open_forward_port(session, 0, &port, nullptr, nullptr), ssh_channel_free);
                if (!channel)
                    break;
                const auto rule = std::find_if(remoteRules.cbegin(), remoteRules.cend(),
                                               [port](const Rule &candidate) { return candidate.listen.port == port; });
                receive(std::move(channel), Phase::ConnectLocal,
                        rule == remoteRules.cend() ? std::vector<Address>() : tcpAddresses(rule->target, false));
            }
            if (x11Enabled) {
                for (int i = 0; i < 16; ++i) {
                    Channel channel(ssh_channel_accept_x11(shell, 0), ssh_channel_free);
                    if (!channel)
                        break;
                    if (display.expires.hasExpired())
                        ssh_channel_close(channel.get());
                    else
                        receive(std::move(channel), Phase::X11Setup);
                }
            }
            return;
        }

        using Message = std::unique_ptr<ssh_message_struct, decltype(&ssh_message_free)>;
        for (int i = 0; i < 16; ++i) {
            Message message(ssh_message_get(session), ssh_message_free);
            if (!message)
                break;
            if (ssh_message_type(message.get()) != SSH_REQUEST_CHANNEL_OPEN)
                continue;
            const int type = ssh_message_subtype(message.get());
            Channel channel(ssh_message_channel_request_open_reply_accept(message.get()), ssh_channel_free);
            if (!channel)
                continue;
            if (type == SSH_CHANNEL_AUTH_AGENT && agentEnabled)
                receive(std::move(channel), Phase::ConnectLocal, {agent});
            else if (type == SSH_CHANNEL_X11 && x11Enabled && !display.expires.hasExpired())
                receive(std::move(channel), Phase::X11Setup);
            else
                ssh_channel_close(channel.get());
        }
    }
#endif

    bool advance(Stream &stream)
    {
        if (stream.phase != Phase::Relay && stream.deadline.hasExpired())
            return false;
        if (stream.socket && stream.phase != Phase::ConnectLocal && stream.phase != Phase::Relay
            && !flushSocket(stream))
            return false;
        switch (stream.phase) {
        case Phase::SocksGreeting:
        case Phase::SocksRequest:
            if (!socksHandshake(stream)) {
                if (!stream.socks)
                    return false;
                stream.toSocket += socksReply(stream.socks, false);
                stream.phase = Phase::Flush;
            }
            return true;
        case Phase::OpenSsh: {
            if (!stream.channel)
                stream.channel.reset(ssh_channel_new(session));
            if (!stream.channel)
                return false;
            const int result = ssh_channel_open_forward(stream.channel.get(), stream.target.host.constData(),
                                                        stream.target.port, "127.0.0.1", 0);
            if (result != SSH_AGAIN) {
                if (stream.socks)
                    stream.toSocket += socksReply(stream.socks, result == SSH_OK);
                stream.phase = result == SSH_OK ? Phase::Relay : Phase::Flush;
            }
            return true;
        }
        case Phase::X11Setup: {
            if (display.expires.hasExpired() || !readChannel(stream) || stream.channelEof)
                return false;
            const int result = display.replaceCookie(stream.toSocket);
            if (result < 0)
                return false;
            if (result > 0) {
                stream.addresses = display.localSocket
                    ? std::vector<Address>{display.localSocket} : tcpAddresses(display.tcp, false);
                stream.phase = Phase::ConnectLocal;
            }
            return true;
        }
        case Phase::ConnectLocal:
            return connectLocal(stream);
        case Phase::Relay:
            return relay(stream);
        case Phase::Flush:
            return !stream.toSocket.isEmpty();
        }
        return false;
    }
};

SshForwarding::SshForwarding(ssh_session session) : m_state(std::make_unique<State>(session)) {}
SshForwarding::~SshForwarding() { close(); }

bool SshForwarding::supports(const SshOptions &options, bool forwardAgent)
{
    const auto remote = parseRules(options.remoteForwards, false, true);
#if !BIFROST_LIBSSH_SERVER_CALLBACKS
    QSet<int> ports;
    if (forwardAgent && !remote.isEmpty())
        return false;
    for (const auto &rule : remote) {
        if (rule.listen.port && ports.contains(rule.listen.port))
            return false;
        ports.insert(rule.listen.port);
    }
#else
    Q_UNUSED(forwardAgent);
#endif
    return parseRules(options.localForwards, false).size() == options.localForwards.size()
        && remote.size() == options.remoteForwards.size()
        && parseRules(options.socksForwards, true).size() == options.socksForwards.size();
}

bool SshForwarding::listen(const SshOptions &options, Socket randomSocket, bool exitOnFailure,
                           QStringList &messages)
{
    auto &state = *m_state;
#if BIFROST_LIBSSH_SERVER_CALLBACKS
    if (ssh_set_callbacks(state.session, &state.callbacks) != SSH_OK)
        return false;
#endif
    auto listen = [&](const QList<Rule> &rules) {
        for (const auto &rule : rules) {
            auto sockets = openListeners(rule, options.allowRemoteForwardClients);
            if (sockets.empty()) {
                messages << QStringLiteral("Could not listen for SSH forwarding on %1.").arg(rule.text);
                if (exitOnFailure)
                    return false;
            }
            for (auto &socket : sockets)
                state.listeners.push_back({std::move(socket), rule.target});
        }
        return true;
    };
    if (!listen(parseRules(options.localForwards, false)) || !listen(parseRules(options.socksForwards, true)))
        return false;
    if (randomSocket)
        state.listeners.push_back({std::move(randomSocket), {}});

    for (auto rule : parseRules(options.remoteForwards, false, true)) {
        int assigned = rule.listen.port;
        const auto bind = rule.listen.host == "*" ? QByteArray("") : rule.listen.host;
        if (ssh_channel_listen_forward(state.session, bind.constData(), rule.listen.port, &assigned) != SSH_OK) {
            messages << QStringLiteral("The SSH server declined remote forwarding for %1.").arg(rule.text);
            if (exitOnFailure)
                return false;
            continue;
        }
        if (!rule.listen.port) {
            rule.listen.port = assigned;
            messages << QStringLiteral("Remote forwarding listening on port %1.").arg(assigned);
        }
        state.remoteRules.append(rule);
    }
    return true;
}

void SshForwarding::requestSessionForwards(ssh_channel shell, const QString &x11, bool forwardAgent,
                                          QStringList &messages)
{
    auto &state = *m_state;
    state.shell = shell;
    if (x11 == "-X" || x11 == "-Y") {
        if (state.display.prepare(x11 == "-Y")) {
            state.x11Enabled = ssh_channel_request_x11(shell, 0, "MIT-MAGIC-COOKIE-1",
                state.display.forwardedCookie.toHex().constData(), state.display.screen) == SSH_OK;
        }
        if (!state.x11Enabled)
            messages << QStringLiteral("Could not enable %1 X11 forwarding.")
                            .arg(x11 == "-Y" ? QStringLiteral("trusted") : QStringLiteral("untrusted"));
    }
    if (forwardAgent) {
        state.agent = Platform::localAddress(qgetenv("SSH_AUTH_SOCK").toStdString());
        state.agentEnabled = state.agent && ssh_channel_request_auth_agent(shell) == SSH_OK;
        if (!state.agentEnabled)
            messages << QStringLiteral("Could not enable SSH agent forwarding.");
    }
}

bool SshForwarding::pump()
{
    auto &state = *m_state;
    bool progressed = false;
#if !BIFROST_LIBSSH_SERVER_CALLBACKS
    state.acceptIncoming();
#endif
    for (auto &listener : state.listeners) {
        if (state.streams.size() >= channelLimit)
            break;
        auto client = listener.socket.accept();
        if (client) {
            progressed = true;
            Stream &stream = state.streams.emplace_back();
            stream.socket = std::move(client);
            stream.target = listener.target;
            stream.phase = listener.target.port < 0 ? Phase::SocksGreeting : Phase::OpenSsh;
        }
    }
    // A libssh call can append a server-initiated channel through its callback.
    for (auto it = state.streams.begin(); it != state.streams.end();) {
        it->progressed = false;
        if (state.advance(*it)) {
            progressed |= it->progressed;
            ++it;
        } else {
            if (it->channel)
                ssh_channel_close(it->channel.get());
            it = state.streams.erase(it);
        }
    }
    return progressed;
}

int SshForwarding::poll(int timeout)
{
    auto &state = *m_state;
    if (!state.event) {
        state.event.reset(ssh_event_new());
        if (!state.event || ssh_event_add_session(state.event.get(), state.session) != SSH_OK)
            return SSH_ERROR;
    }
    return ssh_event_dopoll(state.event.get(), timeout);
}

void SshForwarding::close()
{
    auto &state = *m_state;
    state.x11Enabled = false;
    state.agentEnabled = false;
    state.remoteRules.clear();
    state.streams.clear();
    state.listeners.clear();
    if (state.event) {
        ssh_event_remove_session(state.event.get(), state.session);
        state.event.reset();
    }
}
