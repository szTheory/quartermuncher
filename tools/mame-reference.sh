#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
if [ "$#" -ne 4 ]; then
    printf '%s\n' 'usage: tools/mame-reference.sh MAME ROM_DIRECTORY NEW_OUTPUT_DIRECTORY FRAMES' >&2
    exit 2
fi
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
expected=3d0509c9a5d6c6a46b7bd03eac204f1887698c208a1ac87065c1490e40c0abfb
mame=$(CDPATH='' cd -- "$(dirname -- "$1")" && pwd)/$(basename -- "$1")
roms=$(CDPATH='' cd -- "$2" && pwd)
if command -v sha256sum >/dev/null 2>&1; then
    actual=$(sha256sum < "$mame" | cut -d' ' -f1)
else
    actual=$(shasum -a 256 < "$mame" | cut -d' ' -f1)
fi
if [ "$actual" != "$expected" ]; then
    printf '%s\n' 'Refused: not the pinned MAME executable.' >&2
    exit 2
fi
mkdir -p -- "$3"
cd -- "$3"
if [ -n "$(ls -A)" ]; then
    printf '%s\n' 'Refused: the output directory is not empty.' >&2
    exit 2
fi

status=0
QM_REF_FRAMES=$4 SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout -k 1s 110s "$mame" ffight -rompath "$roms" \
    -noreadconfig -nowriteconfig -noautosave -nocheat -noplugins \
    -video none -sound none -nothrottle -seconds_to_run 31 \
    -keyboardprovider none -joystickprovider none -mouseprovider none -lightgunprovider none \
    -autoboot_delay 0 -autoboot_script "$root/tools/mame-reference.lua" \
    > mame.log 2>&1 || status=$?
if [ "$status" -ne 0 ] || grep -q 'LUA ERROR' mame.log || ! grep -qx 'reference complete' mame.log ||
    [ "$(wc -l < frames.txt)" -ne 1789 ]; then
    printf '%s\n' 'Reference run failed. See mame.log in the output directory.' >&2
    exit 1
fi
grep '^DSWA' mame.log
printf '%s\n' 'reference complete'
