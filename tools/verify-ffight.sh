#!/bin/sh
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-ffight.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

"${CC:-cc}" -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror \
    -I"$root/include" -I"$root/src" "$root/tools/qm-ffight.c" \
    "$root/src/qm_ffight.c" "$root/src/qm_cpu.c" "$root/src/qm_machine.c" "$root/src/qm_media.c" \
    "$root/src/qm_video.c" "$root/src/qm_sound.c" -o "$work/verify-ffight"
"$work/verify-ffight" "$@"
