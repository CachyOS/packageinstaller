#!/bin/sh
if [ "${0##*/}" = pacman-conf ]; then
    [ "$*" = HookDir ] || exit 1
    printf '%s\n' "${0%/*}/my hooks" "${0%/*}/missing"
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
