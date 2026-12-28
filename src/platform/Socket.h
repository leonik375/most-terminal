#pragma once

#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

namespace Platform {
struct Address {
    sockaddr_storage storage{};
    int size = 0;
    explicit operator bool() const { return size != 0; }
};

std::vector<Address> tcpAddresses(const std::string &host, int port, bool passive = false);
Address localAddress(const std::string &path);
std::string ipText(const char *bytes, bool ipv6);

class Socket {
public:
#ifdef _WIN32
    using Handle = SOCKET;
    static constexpr Handle invalid = INVALID_SOCKET;
#else
    using Handle = int;
    static constexpr Handle invalid = -1;
#endif
    enum class Status { Pending, Connected, Failed };
    static constexpr int retry = -2;

    Socket() = default;
    Socket(Socket &&other) noexcept;
    Socket &operator=(Socket &&other) noexcept;
    ~Socket();
    explicit operator bool() const { return m_handle != invalid; }
    Handle handle() const { return m_handle; }

    static Socket listen(const Address &address);
    static Socket reserveLoopback();
    static Socket connect(const Address &address, bool &pending);
    static Socket connectLocal(const std::string &path);
    static bool pair(Socket &client, Socket &relay);
    Socket accept() const;
    Status connectionStatus() const;
    std::uint16_t localPort() const;
    // Return a byte count, retry for transient errors, or -1 on failure.
    int receive(char *data, int size) const;
    int send(const char *data, int size) const;
    void shutdownWrite() const;
    void shutdown() const;

private:
    explicit Socket(Handle handle) : m_handle(handle) {}
    static Socket create(int family, bool nonblocking);
    Handle m_handle = invalid;
};
}
