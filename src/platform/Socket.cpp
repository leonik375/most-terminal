#include "Socket.h"

#include <cstring>
#include <memory>
#include <utility>
#ifdef _WIN32
#include <ws2tcpip.h>
#include <afunix.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace Platform {
namespace {
#ifdef _WIN32
using Length = int;
bool initialized()
{
    struct Winsock {
        WSADATA data{};
        bool ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
        ~Winsock() { if (ok) WSACleanup(); }
    };
    static Winsock winsock;
    return winsock.ok;
}
bool transient()
{
    const int error = WSAGetLastError();
    return error == WSAEWOULDBLOCK || error == WSAEINTR;
}
#else
using Length = socklen_t;
bool initialized() { return true; }
bool transient() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
#endif

bool configure(Socket::Handle fd, bool nonblocking)
{
#ifdef _WIN32
    u_long mode = nonblocking;
    return SetHandleInformation(reinterpret_cast<HANDLE>(fd), HANDLE_FLAG_INHERIT, 0)
        && ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
#ifdef SO_NOSIGPIPE
    const int enabled = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) != 0)
        return false;
#endif
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)
        return false;
    const int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && (!nonblocking || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0);
#endif
}
}

Socket::Socket(Socket &&other) noexcept : m_handle(std::exchange(other.m_handle, invalid)) {}
Socket &Socket::operator=(Socket &&other) noexcept
{
    Socket old(std::move(other));
    std::swap(m_handle, old.m_handle);
    return *this;
}

Socket::~Socket()
{
    if (!*this)
        return;
#ifdef _WIN32
    closesocket(m_handle);
#else
    ::close(m_handle);
#endif
}

std::vector<Address> tcpAddresses(const std::string &host, int port, bool passive)
{
    if (!initialized() || port < 0 || port > 65535 || host.find('\0') != std::string::npos)
        return {};
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    const bool wildcard = passive && (host.empty() || host == "*");
    hints.ai_flags = wildcard ? AI_PASSIVE : 0;
    addrinfo *raw = nullptr;
    if (getaddrinfo(wildcard ? nullptr : host.c_str(), std::to_string(port).c_str(), &hints, &raw))
        return {};
    std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> list(raw, freeaddrinfo);
    std::vector<Address> result;
    for (auto *entry = raw; entry; entry = entry->ai_next) {
        Address item;
        if (entry->ai_addrlen <= sizeof(item.storage)) {
            item.size = static_cast<int>(entry->ai_addrlen);
            std::memcpy(&item.storage, entry->ai_addr, item.size);
            result.push_back(item);
        }
    }
    return result;
}

Address localAddress(const std::string &path)
{
    sockaddr_un local{};
    static_assert(sizeof(local) <= sizeof(sockaddr_storage));
    if (path.empty() || path.size() >= sizeof(local.sun_path) || path.find('\0') != std::string::npos)
        return {};
    local.sun_family = AF_UNIX;
    std::memcpy(local.sun_path, path.data(), path.size());
    Address result;
    result.size = sizeof(local);
    std::memcpy(&result.storage, &local, result.size);
    return result;
}

std::string ipText(const char *bytes, bool ipv6)
{
    char address[INET6_ADDRSTRLEN];
    if (!initialized() || !inet_ntop(ipv6 ? AF_INET6 : AF_INET, bytes, address, sizeof(address)))
        return {};
    return address;
}

Socket Socket::create(int family, bool nonblocking)
{
    if (!initialized())
        return {};
#ifdef _WIN32
    Socket socket(WSASocketW(family, SOCK_STREAM, 0, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT | WSA_FLAG_OVERLAPPED));
#elif defined(SOCK_CLOEXEC)
    Socket socket(::socket(family, SOCK_STREAM | SOCK_CLOEXEC, 0));
#else
    Socket socket(::socket(family, SOCK_STREAM, 0));
#endif
    if (!socket || !configure(socket.handle(), nonblocking))
        return {};
    return socket;
}

Socket Socket::listen(const Address &address)
{
    auto socket = create(address.storage.ss_family, true);
    if (!socket)
        return {};
    const int enabled = 1;
    auto option = [&](int level, int name) {
        return setsockopt(socket.handle(), level, name,
                          reinterpret_cast<const char *>(&enabled), sizeof(enabled)) == 0;
    };
#ifdef _WIN32
    if (!option(SOL_SOCKET, SO_EXCLUSIVEADDRUSE))
        return {};
#else
    option(SOL_SOCKET, SO_REUSEADDR);
#endif
    if (address.storage.ss_family == AF_INET6)
        option(IPPROTO_IPV6, IPV6_V6ONLY);
    if (::bind(socket.handle(), reinterpret_cast<const sockaddr *>(&address.storage), address.size)
        || ::listen(socket.handle(), SOMAXCONN))
        return {};
    return socket;
}

Socket Socket::reserveLoopback()
{
    const auto addresses = tcpAddresses("127.0.0.1", 0, true);
    return addresses.empty() ? Socket() : listen(addresses.front());
}

std::uint16_t Socket::localPort() const
{
    sockaddr_storage address{};
    Length length = sizeof(address);
    if (getsockname(m_handle, reinterpret_cast<sockaddr *>(&address), &length))
        return 0;
    if (address.ss_family == AF_INET)
        return ntohs(reinterpret_cast<const sockaddr_in *>(&address)->sin_port);
    if (address.ss_family == AF_INET6)
        return ntohs(reinterpret_cast<const sockaddr_in6 *>(&address)->sin6_port);
    return 0;
}

Socket Socket::accept() const
{
#ifdef __linux__
    Socket client(::accept4(m_handle, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK));
#else
    Socket client(::accept(m_handle, nullptr, nullptr));
#endif
    if (!client || !configure(client.handle(), true))
        return {};
    return client;
}

Socket Socket::connect(const Address &address, bool &pending)
{
    pending = false;
    auto socket = create(address.storage.ss_family, true);
    if (!socket)
        return {};
    if (::connect(socket.handle(), reinterpret_cast<const sockaddr *>(&address.storage), address.size)) {
#ifdef _WIN32
        pending = WSAGetLastError() == WSAEWOULDBLOCK;
#else
        pending = errno == EINPROGRESS;
#endif
        if (!pending)
            return {};
    }
    return socket;
}

Socket::Status Socket::connectionStatus() const
{
    pollfd descriptor{m_handle, POLLOUT, 0};
#ifdef _WIN32
    const int count = WSAPoll(&descriptor, 1, 0);
#else
    const int count = ::poll(&descriptor, 1, 0);
#endif
    if (count == 0 || (count < 0 && transient()))
        return Status::Pending;
    int error = 0;
    Length length = sizeof(error);
    if (count < 0 || getsockopt(m_handle, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &length)
        || error != 0 || !(descriptor.revents & POLLOUT))
        return Status::Failed;
    return Status::Connected;
}

Socket Socket::connectLocal(const std::string &path)
{
    const auto address = localAddress(path);
    if (!address)
        return {};
    auto socket = create(AF_UNIX, false);
    if (!socket || ::connect(socket.handle(), reinterpret_cast<const sockaddr *>(&address.storage), address.size))
        return {};
    return socket;
}

bool Socket::pair(Socket &client, Socket &relay)
{
#ifdef _WIN32
    auto listener = reserveLoopback();
    Socket first = create(AF_INET, false);
    sockaddr_in local{};
    Length size = sizeof(local);
    if (!listener || !first || getsockname(listener.handle(), reinterpret_cast<sockaddr *>(&local), &size)
        || ::connect(first.handle(), reinterpret_cast<sockaddr *>(&local), size))
        return false;
    // Winsock can complete connect before the nonblocking listener is readable.
    // Wait only on this private relay listener, never on a forwarding listener.
    WSAPOLLFD incoming{listener.handle(), POLLRDNORM, 0};
    if (WSAPoll(&incoming, 1, 2000) != 1 || !(incoming.revents & POLLRDNORM))
        return false;
    Socket second = listener.accept();
    // Only hand libssh the connection made by this process.
    sockaddr_in peer{};
    size = sizeof(peer);
    if (!second || getpeername(second.handle(), reinterpret_cast<sockaddr *>(&peer), &size)
        || peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK) || ntohs(peer.sin_port) != first.localPort())
        return false;
#else
    int fds[2];
    int type = SOCK_STREAM;
#ifdef SOCK_CLOEXEC
    type |= SOCK_CLOEXEC;
#endif
    if (::socketpair(AF_UNIX, type, 0, fds))
        return false;
    Socket first(fds[0]), second(fds[1]);
    if (!configure(first.handle(), false) || !configure(second.handle(), true))
        return false;
#endif
    client = std::move(first);
    relay = std::move(second);
    return true;
}

int Socket::receive(char *data, int size) const
{
    const int count = ::recv(m_handle, data, size, 0);
    return count < 0 && transient() ? retry : count;
}

int Socket::send(const char *data, int size) const
{
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    const int count = ::send(m_handle, data, size, flags);
    return count < 0 && transient() ? retry : count;
}

void Socket::shutdownWrite() const
{
#ifdef _WIN32
    ::shutdown(m_handle, SD_SEND);
#else
    ::shutdown(m_handle, SHUT_WR);
#endif
}

void Socket::shutdown() const
{
#ifdef _WIN32
    ::shutdown(m_handle, SD_BOTH);
#else
    ::shutdown(m_handle, SHUT_RDWR);
#endif
}
}
