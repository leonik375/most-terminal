# Installing MOST Terminal on Gentoo

This ebuild packages a local snapshot of the working tree for amd64. It uses
the existing `localrepo` overlay and requires no Git remote. The source archive
includes uncommitted changes under the selected source directories. Inspect
the archive before installing it as root. Keep a copy of the tarball for
rebuilds because the ebuild cannot download it.

Run these commands from the project root on a machine with a writable local
overlay configured as `localrepo`.

```sh
packaging/gentoo/snapshot.sh
p=most-terminal-0.4.0
tar tf "build/gentoo/$p.tar.xz"
repo=$(portageq get_repo_path / localrepo) || exit 1
distdir=$(portageq envvar DISTDIR) || exit 1
ebuild_path="$repo/net-misc/most-terminal/$p.ebuild"
sudo install -Dm644 "packaging/gentoo/$p.ebuild" "$ebuild_path"
sudo install -m644 "build/gentoo/$p.tar.xz" "$distdir/"
cmp "build/gentoo/$p.tar.xz" "$distdir/$p.tar.xz" || exit 1
sudo ebuild --force "$ebuild_path" manifest
sudo FEATURES=test emerge --ask --verbose "=net-misc/$p::localrepo"
```

For a new snapshot of the same version, repeat the steps including Manifest
generation. They replace the previous local snapshot. Keep the version in the
ebuild filename and these commands aligned with the root CMake project.

Launch **MOST Terminal** from the desktop menu or run `most-terminal` as your
regular user. Use `/usr/bin/most-mcp` as the command in your MCP client.
[Sharing and approval settings](../../docs/mcp.md) stay under the desktop
user's control. The package installs no system service.

To preview and remove the installed package through Portage, run
`sudo emerge --ask --depclean net-misc/most-terminal`. The overlay,
source archive and user profiles remain on disk.

The ebuild excludes three tests that start a temporary OpenSSH server.
OpenSSH rejects the key path under Portage's group-writable build directory.
To run them from a checkout with OpenSSH installed, use a regular login
account with a private home directory.

```sh
cmake --preset debug -B build/login-tests
cmake --build build/login-tests
ctest --test-dir build/login-tests -R '^(sftp|control|mcp)-loopback$' --output-on-failure
```
