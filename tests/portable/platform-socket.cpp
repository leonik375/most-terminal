#include "platform/Socket.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <utility>
#ifndef _WIN32
#include <fcntl.h>
#endif

using Platform::Socket;

static void check(bool passed, const char *description)
{
    if (!passed) {
        std::fprintf(stderr, "FAILED: %s\n", description);
        std::exit(1);
    }
}

template<typename F>
bool eventually(F predicate)
{
    using namespace std::chrono;
    const auto deadline = steady_clock::now() + seconds(3);
    do {
        if (predicate())
            return true;
        std::this_thread::sleep_for(milliseconds(2));
    } while (steady_clock::now() < deadline);
    return false;
}

static void checkNonInheritable(const Socket &socket)
{
#ifdef _WIN32
    DWORD flags = 0;
    check(GetHandleInformation(reinterpret_cast<HANDLE>(socket.handle()), &flags)
          && !(flags & HANDLE_FLAG_INHERIT), "socket handle inheritance");
#else
    check(fcntl(socket.handle(), F_GETFD) == FD_CLOEXEC, "close on exec");
#endif
}

static void exchangeBytes(Socket &client, Socket &server)
{
    checkNonInheritable(client);
    checkNonInheritable(server);
    char byte = 0;
    check(server.receive(&byte, 1) == Socket::retry, "nonblocking receive");
    check(client.send("x", 1) == 1, "client write");
    check(eventually([&] { return server.receive(&byte, 1) == 1; }) && byte == 'x', "server read");
    client.shutdownWrite();
    check(eventually([&] { return server.receive(&byte, 1) == 0; }), "half close");
    check(server.send("y", 1) == 1, "reverse write");
    check(eventually([&] { return client.receive(&byte, 1) == 1; }) && byte == 'y', "reverse read");
    server.shutdown();
}

int main()
{
    auto reservation = Socket::reserveLoopback();
    const auto port = reservation.localPort();
    check(port != 0, "loopback reservation");
    auto listener = std::move(reservation);
    check(!reservation && listener.localPort() == port, "move ownership");
    checkNonInheritable(listener);
    check(!listener.accept(), "nonblocking accept");
    const auto addresses = Platform::tcpAddresses("127.0.0.1", port);
    check(!addresses.empty() && !Socket::listen(addresses.front()), "exclusive listener");
    bool pending = false;
    auto client = Socket::connect(addresses.front(), pending);
    check(bool(client), "TCP connection");
    if (pending) {
        Socket::Status status;
        check(eventually([&] {
            status = client.connectionStatus();
            return status != Socket::Status::Pending;
        }) && status == Socket::Status::Connected, "TCP handshake");
    }
    Socket server;
    check(eventually([&] { server = listener.accept(); return bool(server); }), "TCP accept");
    exchangeBytes(client, server);
    // Repeat to exercise the asynchronous accept notification on Winsock.
    for (int attempt = 0; attempt < 16; ++attempt) {
        check(Socket::pair(client, server), "jump relay pair");
        exchangeBytes(client, server);
    }
    check(!Platform::localAddress(std::string(512, 'x')), "local path validation");
    check(Platform::ipText("\x7f\0\0\1", false) == "127.0.0.1", "IPv4 formatting");
    char ipv6[16]{};
    ipv6[15] = 1;
    check(Platform::ipText(ipv6, true) == "::1", "IPv6 formatting");
    std::puts("PASS: loopback, socket ownership, nonblocking I/O, half-close, jump relay and IP formatting");
}
