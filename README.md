# MOST Terminal

MOST Terminal is a Qt 6 desktop connection manager in early development.
Settings, file formats and interfaces may change without migration support.
It supports SSH shells and tunnels, SFTP and Telnet clients, and Ásbrú profile imports.
The desktop build targets Linux and Windows 10 version 1809 or newer. Linux supports supervised SSH sessions through a local MCP server.

**Before importing profiles**, review [credential storage and agent access](SECURITY.md).
Saved passwords are stored in plaintext locally and included in profile sync.

## Build and test

For Gentoo, see the [local Portage package](packaging/gentoo/README.md).
For Windows, follow the [MSYS2 build instructions](tools/windows/README.md).
On Linux, install CMake 3.21 or newer, Ninja, a C++20 compiler, Qt 6.4 or newer with Widgets, Network,
SQL and the SQLite driver, QTermWidget6, libssh 0.11 or newer, and yaml-cpp.

```sh
cmake --preset debug
cmake --build --preset debug
ctest --test-dir build/debug --output-on-failure
./build/debug/src/most-terminal
```

If the existing cache points to another checkout, configure with
`cmake --preset debug -B build/most-debug` and use `cmake --build build/most-debug`.
Use the same directory for CTest and the executable.

For the portable profile, lifecycle, diagnostics, socket and process tests on Linux, Windows or macOS, configure with
`cmake -S . -B build/portable -DMOST_PORTABLE_TESTS_ONLY=ON`, then build and run CTest in that directory.

## Native SFTP

Select **SFTP** in a connection profile to open a file browser. Double-click a folder
or enter a remote path to navigate. Double-click a regular file to download it.
**Upload** adds a local file to the current directory and refuses to replace an
existing remote file. Downloads commit only after the transfer succeeds.

The browser uses libssh with the same host verification and authentication as native
SSH. It runs one transfer at a time. Closing the tab requests cancellation.
SFTP profiles do not start a shell or the system `sftp` program. Terminal Expect
rules and SSH forwarding are unavailable in these tabs. Configured pre- and
post-connection commands still run.

The Linux `sftp-loopback` test starts a temporary SFTP-only OpenSSH server on
127.0.0.1 with disposable keys. It skips when running as root or when `sshd`
or `ssh-keygen` is missing.

## Standalone SSH build

To build the SSH worker and forwarding library without Qt Widgets, QTermWidget,
SQLite or yaml-cpp, use Qt Core 6.4 or newer and libssh 0.11 or newer.

```sh
cmake -S . -B build/ssh -G Ninja -DMOST_BUILD_DESKTOP=OFF
cmake --build build/ssh
ctest --test-dir build/ssh --output-on-failure
```

This includes the portable tests and `ssh-output`. With a server-enabled libssh,
`ssh-loopback` creates a temporary Ed25519 host key and an IPv4 loopback listener.
It checks strict host verification, a fixture login, PTY and shell requests, two-way
channel data and rejection of an unknown host. The fixture accepts the SSH none
authentication method for a test identity and never launches a shell. It uses
a temporary known_hosts file and ignores the user's SSH configuration.

## Settings and data

On Linux the default directory is `~/.config/most-terminal/`
(or `$XDG_CONFIG_HOME/most-terminal/` if set). Preferences are in `most-terminal.ini`
and connection profiles are in `most.db`. Change the database path in
**File → Preferences → Main Options**. Only open a database in one instance at a time.

See [credential providers](docs/credential-providers.md),
[profile sync](docs/profile-sync.md), and [SSH support](docs/ssh-parity.md).

## Session control

The [session control API](docs/session-control.md) lets a trusted adapter request a
dedicated SSH tab for an agent. Agents can also request access to a running
SSH tab using `attach_session`. This always requires your approval. By default, MOST asks before connecting and sending each
line. Change the two defaults in **File → Preferences → MCP** or override them
in a connection's **MCP** tab. Shared tabs carry an **[Agent]** label. **Interrupt** sends Ctrl+C,
**Take over** stops sharing and keeps the tab, and **Revoke and close** ends the
session. On Linux, open **Edit Connection → MCP** or **File → Preferences → MCP** and choose **Share** for
one run or **Permanent** to restore sharing at startup. Configure your MCP client
to launch `most-mcp`. See the [MCP guide](docs/mcp.md) for setup,
available tools and sharing limits.

## Session lifecycle

`SessionManager` owns sessions. `TabManager` displays each session and forwards close requests.
Tabs show `name-group` immediately, using the direct parent group. Ungrouped
connections show only the saved name. Shell titles cannot rename a tab.
Failed and disconnected tabs retain their scrollback until closed or retried.
**Retry** replaces that tab with a new attempt using the latest saved settings.
The new session starts under local control.

Use **Show password** in the connection editor or native SSH prompt to check
the entered value. Pasting a single line removes its final line break and
preserves spaces. A password entered at the SSH prompt applies to that attempt
only. Edit the connection to update the saved password.

For a password profile that also uses local SSH identities, enable **Try
default SSH keys first** under **Edit Connection → General → Password**.
MOST tries default keys, including identities available through the local
SSH agent, before using the saved password. This setting does not enable
agent forwarding. The Ásbrú importer enables it for SSH user/password
profiles with authentication fallback enabled. Existing profiles can be
edited individually without reimporting.

`TerminalWidget` uses QTermWidget
on Linux. Windows uses libvterm for rendering and ConPTY to run external clients. The separate `most-ssh` library uses Qt Core and libssh.
It accepts input and resize requests and writes bytes to a caller-supplied `SessionOutput`.
The worker can run without a GUI or local PTY. Interactive SSH still requests a remote PTY.
On Windows, native SSH writes directly to a bounded queue drained by the GUI thread.


A session UUID identifies one attempt, even when several tabs share a profile.
The default owner is the local human. Owner metadata describes the caller and grants no permissions.
Use `SessionManager::sessionById()` to find an open session and `sessionStateChanged` to follow it.
The tab tooltip shows the current state.

Native SSH moves through Connecting and Authenticating to Connected once the shell or tunnel
is ready. External clients report ProcessRunning because the application cannot verify their login.
Elapsed time covers the active interval and stops at disconnect, failure, or close.
Only verified native sessions have a connection timestamp. Failed sessions retain a structured
error code and message. Closing a native tab removes it immediately and reports Closed after
the worker exits. Automatic reconnection is still planned.

## Diagnostics

Open **File → Preferences → Diagnostics** to copy the local log path or change the level.
Changes apply on OK. Hover over a session tab to find its UUID in the log.
The file contains one JSON object per line with a UTC timestamp and level.

| Level | Events |
|---|---|
| Off | No new entries |
| Error | Database open failures, unavailable credentials and failed sessions |
| Info (default) | Errors, application startup and shutdown, major session transitions and control decisions |
| Debug | All of the above plus Created, Authenticating and Closing |

Session records include the session UUID, state, human or agent owner type, active duration
in milliseconds and a failure code when applicable. The logger excludes owner IDs, profile names,
addresses, credentials, command text, terminal contents and free-form error messages.

MOST rotates `most.jsonl` before it exceeds 1 MiB and retains three backups, newest first
(`.1` through `.3`). Turning logging off preserves existing files. Unix log files use owner-only
read and write permissions. A write failure or lock conflict skips the record and displays a
status bar warning. These local diagnostics can be incomplete and are unsuitable for compliance auditing.

## Platform adapters

`src/platform/Socket` owns native sockets and implements nonblocking TCP forwarding,
loopback SOCKS reservations and jump-host relay pairs. Unix uses a local socket pair.
Windows uses Winsock and a loopback connection with peer verification.
`src/platform/Process` configures pre- and post-connection commands with the system shell.
Unix uses `/bin/sh -c` and Windows uses `cmd.exe /d /s /c`. Shell syntax is platform-specific.
The Linux private SSH agent still receives a termination signal if its parent dies.

The portable suite requires Qt Core and permission to bind a local loopback socket.
The Windows socket test can also be built on Linux without Qt using MinGW.

```sh
x86_64-w64-mingw32-g++ -std=c++20 -O2 -static -s -Isrc tests/portable/platform-socket.cpp src/platform/Socket.cpp -lws2_32 -o most-socket-test.exe
```

Run `most-socket-test.exe` in a Windows console. It uses only local connections.
A passing result covers the socket adapter. Windows named-pipe integration for SSH agents
and local proxies and connections to real hosts require separate validation.

See [Windows VM setup](tools/windows/README.md) for the Guest Control helper and desktop build and test launcher.

## License

MOST Terminal is free software distributed under the [GNU General Public License](LICENSE),
version 3 or any later version (SPDX `GPL-3.0-or-later`). It comes without warranty.
Third-party dependencies retain their own licenses.
