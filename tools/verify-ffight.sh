#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-ffight.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

"${CC:-cc}" -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror \
    -I"$root/include" -I"$root/src" -I"$root/vendor/z80" \
    -Wno-implicit-int-conversion -Wno-sign-conversion -c "$root/vendor/z80/z80.c" -o "$work/z80.o"
"${CC:-cc}" -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror \
    -I"$root/include" -I"$root/src" -I"$root/vendor/z80" "$root/tools/qm-ffight.c" \
    "$root/src/qm_ffight.c" "$root/src/qm_cpu.c" "$root/src/qm_machine.c" "$root/src/qm_media.c" \
    "$root/src/qm_video.c" "$root/src/qm_sound.c" "$root/src/qm_sound_bus.c" \
    "$root/src/qm_ym2151.c" "$root/src/qm_oki.c" "$root/src/qm_resampler.c" \
    "$work/z80.o" -o "$work/verify-ffight"
"$work/verify-ffight" "$@"
