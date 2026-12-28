# Win10 build and test

The launcher builds the Qt desktop application, plugins, SSH backend and tests using
MSYS2 UCRT64. Windows 10 version 1809 or newer is required for ConPTY. The native SSH
renderer uses libvterm 0.3.3. The Windows build supports the Linux and Light color
schemes, mouse wheel scrollback, drag selection, Ctrl+Shift+C and Ctrl+Shift+V.

## Interactive setup

While signed in to Windows, run `tools\windows\build.cmd` from the project folder.
On the Win10 VM the existing VirtualBox share provides this path.

```text
\\VBOXSVR\data\projects\ssh-connector\bifrost-cm\tools\windows\build.cmd
```

The launcher checks the SHA-256 digest of the pinned MSYS2 archive, then extracts it
under `E:\MOST-dev-mostbuild` for the `mostbuild` account when E: is present, and
under `%LOCALAPPDATA%\MOST-dev` otherwise. It reuses the archive in `build\windows-setup` if valid.
Otherwise it downloads a fresh copy. The first run needs internet access to install the
UCRT64 GCC, CMake, Ninja, Qt 6 Base, libssh, libvterm, yaml-cpp and MSYS2 OpenSSH.
CTest uses MSYS2 OpenSSH for the offline `ssh -G` check. The desktop launcher leaves
external SSH client selection to the user's PATH. No system PATH changes are made. Repeated builds copy source files from the share and use the guest's local build cache.

The launcher writes `build/windows-setup/windows-build.log` and `build/windows-setup/status.txt`
on the share. Exit code 0 means the build and CTest completed successfully. The Qt
tests use the offscreen platform so they can run under Guest Control. To check the
native Windows platform, also launch the application and verify that the main
window appears.

Run `tools\windows\run.cmd` to launch `desktop-build\most-terminal.exe` with the
development DLLs on PATH. The launcher prefers the current user's build and can also
use the VM build on E:. The executable alone is not a distributable package.

## Automated runs from the Linux host

The helper assumes a running VirtualBox VM named Win10, Guest Additions, the project share
above and a standard local Windows account named `mostbuild` with a nonempty password.
Keep the interactive account's automatic sign-in settings unchanged.
Run these commands from the repository root in your Linux desktop session.

```bash
bash tools/windows/guest-control.sh authorize
bash tools/windows/guest-control.sh check
bash tools/windows/guest-control.sh build
bash tools/windows/guest-control.sh forget
```

The first command prompts privately and verifies the account with `whoami`. After a successful
login it saves the password in plaintext in a mode-600 file at
`/run/user/<uid>/most-win10.password`, outside the VM shares. Programs running as your Linux
user can read that file. Use `forget` when done. The helper uses VirtualBox's password-file
option and never passes the password as a command argument.
