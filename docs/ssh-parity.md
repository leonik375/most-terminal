# SSH parity with Ásbrú

The baseline is the local Ásbrú 6.4.0 checkout and its SSH method.
MOST Terminal uses libssh for SSH shells and tunnel-only sessions over direct
connections, SOCKS5 or HTTP proxies, and chains of jump hosts. The native
backend supports local and remote TCP forwarding, SOCKS4 and SOCKS5, agent
forwarding, and both trusted and untrusted X11 forwarding. It checks each
SSH host key before authenticating and loads vault-backed private keys in
memory.

OpenSSH still handles command-line options and forwarding syntax outside the
native backend, including Unix-socket forwards and remote dynamic SOCKS.
Client-only libssh builds use OpenSSH for profiles that combine agent
forwarding with remote TCP forwarding or reuse a remote listen port on several
bind addresses. A libssh build with `WITH_SERVER=ON` exposes the incoming
channel callbacks needed for those combinations. Point CMake at that
installation with `-Dlibssh_DIR=/path/to/libssh/cmake`.

X11 forwarding uses the local `xauth` utility. Untrusted forwarding requires
the X11 SECURITY extension and expires after 20 minutes for new X11 connections.

| Feature | MOST Terminal status |
|---|---|
| Host, user, port, password, key, and agent | Available |
| IPv4/IPv6, X11 forwarding, compression, and agent forwarding | Available in Method |
| Local TCP, remote TCP, and SOCKS forwarding | Available through libssh, with one rule per line in Method |
| Tunnel-only connections and allowing other hosts to use local forwards | Available in Method |
| Random loopback SOCKS port | Available in Method. The tab title and SOCKS5_PORT show the allocated port |
| Arbitrary OpenSSH options | Available as quoted arguments in Method |
| SSH options in Ásbrú YAML imports | Imports the method's flags and forwarding rules |
| SSH protocol 1 | Unavailable in modern OpenSSH |
| Direct, SSH jump-host and SOCKS proxy profiles | Imports per-profile and inherited routes, local jump key paths, and optional SOCKS passwords. Jump-host passwords are entered interactively. Ásbrú pseudo-jump profiles require editing the route before connecting |
| Authentication fallbacks, manual authentication modes, and multi-prompt login | Native password, key, agent, and keyboard-interactive authentication |
| Macros, variables, and pre/post/Expect automation used by SSH sessions | Session hooks available. Editing, Ásbrú import, and end-to-end coverage pending |
| Session recording, periodic actions, and reconnect | Pending |

Build the tests and run CTest in the build directory to verify the SSH option
round trip, argv, and Ásbrú migration from a synthetic profile. The local,
remote, and automatic SOCKS forwards also carried test traffic through a
loopback OpenSSH server. Separate scenarios remain for forwarding conflicts
and the OpenSSH client used in deployment.

Proxy profiles on the OpenSSH compatibility path require `nc` with Unix socket support.
Imported jump key paths stay in the local database.

References

- [Ásbrú SSH terminal](https://docs.asbru-cm.net/Manual/Connections/SSH_Terminal/)
- [Ásbrú SSH connection settings](https://docs.asbru-cm.net/Manual/Connections/SSH/)
