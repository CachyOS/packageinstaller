#!/bin/sh
if [ "${0##*/}" = pacman-conf ]; then
    case "$*" in
    HookDir)
        printf '%s\n' "${0%/*}/my hooks" "${0%/*}/missing"
        ;;
    --repo-list)
        printf '%s\n' core extra chaotic-aur
        ;;
    *)
        exit 1
        ;;
    esac
    exit 0
fi
ignored=$(awk '/^SigIgn:/ { print $2 }' "/proc/$$/status")
session=$(awk '{ print $6 }' "/proc/$$/stat")
pipe=default
[ $((0x$ignored >> 12 & 1)) -eq 1 ] && pipe=ignored
own=no
[ "$session" = "$$" ] && own=yes
echo "fake ${0##*/} $* sigpipe=$pipe setsid=$own"
while [ "$#" -gt 0 ]; do
    if [ "$1" = "--hookdir" ] && [ -f "$2"/00-cachyos-pi-??????.hook ]; then
        cat "$2"/00-cachyos-pi-??????.hook
    fi
    shift
done
