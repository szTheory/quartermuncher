#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
if [ "$#" -ne 4 ] && [ "$#" -ne 5 ]; then
    printf '%s\n' 'usage: tools/mame-reference.sh MAME ROM_DIRECTORY NEW_OUTPUT_DIRECTORY FRAMES [ROUTE]' >&2
    exit 2
fi
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)

# A route holds "press CONTROL FIRST LAST" and "mark NAME FRAME FIRST LAST"
# lines, blank lines and # comments. It is read before any directory change.
# The recipe still runs its fixed 3,600-frame reference. The validator admits
# the declared long-play press bound, while marks stay inside the run.
route=
press_limit=10800
run_frames=3600    # the fixed reference run (mame-reference.lua FRAME_LIMIT)
frames=$4          # extra frames to dump, as documented
if [ "$#" -eq 5 ]; then
    if ! { [ -f "$5" ] && [ -r "$5" ] && route=$(LC_ALL=C awk -v press_limit="$press_limit" -v mark_limit=3600 '
        function bounded(s, limit) { return s ~ /^[0-9]+$/ && s + 0 >= 1 && s + 0 <= limit }
        /^#/ || NF == 0 { next }
        $1 == "press" && NF == 4 && $2 ~ /^(coin|start|up|down|left|right|b1|b2)$/ &&
            bounded($3, press_limit) && bounded($4, press_limit) && $3 + 0 <= $4 + 0 {
            print "press", $2, $3 + 0, $4 + 0
            next
        }
        $1 == "mark" && NF == 5 && $2 ~ /^[a-z0-9-]+$/ && !($2 in names) &&
            bounded($3, mark_limit) && bounded($4, mark_limit) && bounded($5, mark_limit) &&
            $4 + 0 <= $3 + 0 && $3 + 0 <= $5 + 0 {
            names[$2] = 1
            marks++
            print "mark", $2, $3 + 0, $4 + 0, $5 + 0
            next
        }
        { bad = 1; exit }
        END { if (bad || !marks) exit 1 }
    ' < "$5"); }; then
        printf '%s\n' 'Refused: bad route file.' >&2
        exit 2
    fi
fi
# The presses are filtered by the fixed run bound, never by the dump-frame
# argument: every press that starts inside the 3,600-frame reference is applied
# and counted. QM_REF_FILTER_ONLY=1 prints this filter's result for the gate,
# which exercises it without the pinned MAME.
presses=
expected_inputs=0
if [ -n "$route" ]; then
    presses=$(printf '%s\n' "$route" | awk -v run_frames="$run_frames" '$1 == "press" && $3 + 0 <= run_frames { printf "%s:%s-%s,", $2, $3, $4 }')
    frames=$frames$(printf '%s\n' "$route" | awk '$1 == "mark" { printf ",%s", $3 }')
    expected_inputs=$(printf '%s\n' "$route" | awk -v run_frames="$run_frames" '$1 == "press" && $3 + 0 <= run_frames { n++ } END { print n + 0 }')
fi
if [ "${QM_REF_FILTER_ONLY:-0}" = 1 ]; then
    printf 'presses=%s\n' "$presses"
    printf 'expected_inputs=%s\n' "$expected_inputs"
    exit 0
fi
if [ -d "$3" ] && [ -n "$(ls -A -- "$3")" ]; then
    printf '%s\n' 'Refused: the output directory is not empty.' >&2
    exit 2
fi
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

status=0
QM_REF_ROUTE=$presses QM_REF_FRAMES=$frames SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout -k 1s 220s "$mame" ffight -rompath "$roms" \
    -noreadconfig -nowriteconfig -noautosave -nocheat -noplugins \
    -video none -sound none -nothrottle -seconds_to_run 62 \
    -keyboardprovider none -joystickprovider none -mouseprovider none -lightgunprovider none \
    -autoboot_delay 0 -autoboot_script "$root/tools/mame-reference.lua" \
    > mame.log 2>&1 || status=$?
if [ "$status" -ne 0 ] || grep -q 'LUA ERROR' mame.log || ! grep -qx 'reference complete' mame.log ||
    [ ! -f frames.txt ] || [ ! -f sound.txt ] ||
    [ "$(wc -l < frames.txt)" -ne 3600 ] || [ "$(wc -l < sound.txt)" -ne 3600 ]; then
    printf '%s\n' 'Reference run failed. See mame.log in the output directory.' >&2
    exit 1
fi
# The run must be the exact set at the reference settings. The S224B PLD dump is
# the one expected checksum warning.
if ! grep -qx 'DSWA/B/C=ff f4 9f IN0=ff IN1=ffff' mame.log; then
    printf '%s\n' 'Refused: unexpected DIP or input state.' >&2
    exit 1
fi
if grep -E ' (WRONG CHECKSUMS|WRONG LENGTH|NOT FOUND)' mame.log | grep -qv '^s224b\.1a '; then
    printf '%s\n' 'Refused: unexpected ROM warning. See mame.log in the output directory.' >&2
    exit 1
fi
grep '^DSWA' mame.log
if [ -n "$presses" ]; then
    if [ ! -f inputs.txt ] || [ "$(wc -l < inputs.txt)" -ne "$expected_inputs" ]; then
        printf '%s\n' 'Reference run failed. See mame.log in the output directory.' >&2
        exit 1
    fi
    if grep -q '^unseen ' inputs.txt; then
        awk '$1 == "unseen" { print "input unseen: " $2 " " $3 }' inputs.txt
        exit 1
    fi
fi
if [ -n "$route" ]; then
    printf '%s\n' "$route" | while read -r kind name frame first last; do
        [ "$kind" = mark ] || continue
        cp "frame-$frame.bgra" "$name.bgra"
        printf '%s %s\n' "$first" "$last" > "$name.window"
    done
fi
printf '%s\n' 'reference complete'
