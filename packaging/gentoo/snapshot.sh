#!/usr/bin/env bash
# Build a source-only distfile from the working tree, including uncommitted changes.
set -euo pipefail
cd "$(dirname "$0")/../.."
version=$(awk '$1 == "VERSION" {print $2; exit}' CMakeLists.txt)
name=most-terminal-$version
[[ -f packaging/gentoo/$name.ebuild ]] || { echo "Missing ebuild for $name" >&2; exit 1; }
mkdir -p build/gentoo
tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
    --transform="s,^,$name/," -cJf "build/gentoo/$name.tar.xz" \
    CMakeLists.txt CMakePresets.json README.md SECURITY.md LICENSE assets docs src tests tools
