#!/usr/bin/env bash
# Linux host only. Keep the password out of command arguments and VM shares.
set -euo pipefail
set +x
umask 077
runtime=/run/user/$(id -u)
if [[ ! -O "$runtime" || ! -d "$runtime" ]]; then
    echo "Run from your Linux desktop account." >&2
    exit 1
fi
credential="$runtime/most-win10.password"
guest() {
    VBoxManage guestcontrol Win10 run --username=mostbuild --passwordfile="$credential" \
        --profile --wait-stdout --wait-stderr --timeout="$1" -- \
        'C:\Windows\System32\cmd.exe' /d /c "$2"
}
case "${1:-}" in
    authorize)
        read -r -s -p "Windows password for mostbuild: " secret
        echo
        [[ -n "$secret" ]] || exit 1
        tmp=$(mktemp "$runtime/most-password.XXXXXXXX")
        trap 'rm -f -- "$tmp"' EXIT
        printf '%s\n' "$secret" > "$tmp"
        unset secret
        credential="$tmp"
        guest 30000 whoami
        mv -fT -- "$tmp" "$runtime/most-win10.password"
        trap - EXIT
        echo "Authorized for this Linux login. Run this script with forget to clear the saved password."
        ;;
    check|build)
        [[ -f "$credential" && ! -L "$credential" && -O "$credential" && $(stat -c %a "$credential") == 600 ]] ||
            { echo 'Run this script with authorize first.' >&2; exit 1; }
        if [[ "$1" == check ]]; then
            guest 30000 whoami
            guest 30000 'dir \\VBOXSVR\data\projects\ssh-connector\bifrost-cm\tools\windows\build.cmd'
        else
            guest 3600000 '\\VBOXSVR\data\projects\ssh-connector\bifrost-cm\tools\windows\build.cmd --unattended'
        fi
        ;;
    forget)
        rm -f -- "$credential"
        ;;
    *) echo "Usage: $0 authorize|check|build|forget" >&2; exit 2 ;;
esac
