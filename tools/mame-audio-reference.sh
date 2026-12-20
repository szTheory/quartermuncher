#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
if [ "$#" -ne 4 ] && [ "$#" -ne 5 ]; then
    printf '%s\n' 'usage: tools/mame-audio-reference.sh MAME ROM_DIRECTORY NEW_OUTPUT_DIRECTORY FRAMES [ROUTE]' >&2
    exit 2
fi
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)

if [ ! -f "$1" ] || [ ! -r "$1" ] || [ ! -x "$1" ]; then
    printf '%s\n' 'Refused: the MAME executable is missing, unreadable or not executable.' >&2
    exit 2
fi
if [ ! -d "$2" ] || [ ! -r "$2" ] || [ ! -x "$2" ]; then
    printf '%s\n' 'Refused: the ROM directory is missing or unreadable.' >&2
    exit 2
fi
# Compare the token as the canonical string so no arithmetic is ever done on
# caller input: an out-of-range digit string would otherwise make `test` print
# a diagnostic naming this script and skip the guard.
case "$4" in
    3600) ;;
    ''|*[!0-9]*)
        printf '%s\n' 'Refused: frame count is not a number.' >&2
        exit 2
        ;;
    *)
        printf '%s\n' 'Refused: the capture runs the fixed 3,600-frame route.' >&2
        exit 2
        ;;
esac
count=3600
# The capture still runs the fixed 3,600-frame reference. The validator admits
# the declared long-play press bound, while marks stay inside the run.
run_frames=$count
press_limit=10800

# A route holds "press CONTROL FIRST LAST" and "mark NAME FRAME FIRST LAST"
# lines, blank lines and # comments. It is read before any directory change.
route=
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
if [ -e "$3" ] && [ ! -d "$3" ]; then
    printf '%s\n' 'Refused: the output path is not a directory.' >&2
    exit 2
fi
if [ -d "$3" ]; then
    if ! listing=$(ls -A -- "$3" 2>/dev/null); then
        printf '%s\n' 'Refused: the output directory is not readable.' >&2
        exit 2
    fi
    if [ -n "$listing" ]; then
        printf '%s\n' 'Refused: the output directory is not empty.' >&2
        exit 2
    fi
fi
expected=3d0509c9a5d6c6a46b7bd03eac204f1887698c208a1ac87065c1490e40c0abfb
# Resolve both paths through guarded subshells: a failure here (for example a
# race that removes read or search permission after the guards above) must not
# let `cd` print a host path, so its stderr is suppressed and the refusal is
# the same path-free sentence.
if ! mame_dir=$(CDPATH='' cd -- "$(dirname -- "$1")" 2>/dev/null && pwd); then
    printf '%s\n' 'Refused: the MAME executable is missing, unreadable or not executable.' >&2
    exit 2
fi
mame=$mame_dir/$(basename -- "$1")
if ! roms=$(CDPATH='' cd -- "$2" 2>/dev/null && pwd); then
    printf '%s\n' 'Refused: the ROM directory is missing or unreadable.' >&2
    exit 2
fi
if command -v sha256sum >/dev/null 2>&1; then
    if ! actual=$( { sha256sum < "$mame"; } 2>/dev/null | cut -d' ' -f1) || [ -z "$actual" ]; then
        printf '%s\n' 'Refused: not the pinned MAME executable.' >&2
        exit 2
    fi
else
    if ! actual=$( { shasum -a 256 < "$mame"; } 2>/dev/null | cut -d' ' -f1) || [ -z "$actual" ]; then
        printf '%s\n' 'Refused: not the pinned MAME executable.' >&2
        exit 2
    fi
fi
if [ "$actual" != "$expected" ]; then
    printf '%s\n' 'Refused: not the pinned MAME executable.' >&2
    exit 2
fi
if ! mkdir -p -- "$3" 2>/dev/null; then
    printf '%s\n' 'Refused: the output directory could not be created.' >&2
    exit 2
fi
if ! cd -- "$3" 2>/dev/null; then
    printf '%s\n' 'Refused: the output directory could not be entered.' >&2
    exit 2
fi

frames=$run_frames
presses=
if [ -n "$route" ]; then
    presses=$(printf '%s\n' "$route" | awk -v run_frames="$run_frames" '$1 == "press" && $3 + 0 <= run_frames { printf "%s:%s-%s,", $2, $3, $4 }')
    frames=$frames$(printf '%s\n' "$route" | awk '$1 == "mark" { printf ",%s", $3 }')
fi

status=0
QM_REF_ROUTE=$presses QM_REF_FRAMES=$frames SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
    timeout -k 1s 220s "$mame" ffight -rompath "$roms" \
    -noreadconfig -nowriteconfig -noautosave -nocheat -noplugins \
    -video none -sound none -nothrottle -seconds_to_run 62 \
    -keyboardprovider none -joystickprovider none -mouseprovider none -lightgunprovider none \
    -autoboot_delay 0 -autoboot_script "$root/tools/mame-reference.lua" \
    -samplerate 48000 -volume 0 -wavwrite reference.wav \
    > mame.log 2>&1 || status=$?
if [ "$status" -ne 0 ] || grep -q 'LUA ERROR' mame.log || ! grep -qx 'reference complete' mame.log ||
    [ ! -f frames.txt ] || [ ! -f sound.txt ] ||
    [ "$(wc -l < frames.txt)" -ne "$count" ] || [ "$(wc -l < sound.txt)" -ne "$count" ]; then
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
# Prove the route's presses reached the guest, as tools/mame-reference.sh does.
# A route whose presses silently failed would otherwise capture attract audio.
if [ -n "$presses" ]; then
    expected_inputs=$(printf '%s\n' "$route" | awk -v run_frames="$run_frames" '$1 == "press" && $3 + 0 <= run_frames { n++ } END { print n + 0 }')
    if [ ! -f inputs.txt ] || [ "$(wc -l < inputs.txt)" -ne "$expected_inputs" ]; then
        printf '%s\n' 'Reference run failed. See mame.log in the output directory.' >&2
        exit 1
    fi
    if grep -q '^unseen ' inputs.txt; then
        printf '%s\n' 'Reference run failed: an input was not seen by the guest.' >&2
        exit 1
    fi
fi

# Validate the fixed 44-byte PCM header byte by byte. Only the two little-endian
# numeric fields are read as numbers; every field is compared as its byte hex.
header_hex()
{
    od -An -tx1 -j "$1" -N "$2" reference.wav | tr -d ' \n'
}
if [ ! -f reference.wav ] || [ "$(wc -c < reference.wav | tr -d ' ')" -le 44 ]; then
    printf '%s\n' 'Reference WAV is missing or short. See the output directory.' >&2
    exit 1
fi
if [ "$(header_hex 0 4)" != '52494646' ] ||
    [ "$(header_hex 8 4)" != '57415645' ] ||
    [ "$(header_hex 36 4)" != '64617461' ] ||
    [ "$(header_hex 22 2)" != '0100' ] ||
    [ "$(header_hex 24 4)" != '80bb0000' ] ||
    [ "$(header_hex 34 2)" != '1000' ]; then
    printf '%s\n' 'Reference WAV header is not mono 16-bit 48 kHz. See the output directory.' >&2
    exit 1
fi
file_bytes=$(wc -c < reference.wav | tr -d ' ')
size=$((file_bytes - 44))
expected_le=$(printf '%08x' "$size" | sed 's/\(..\)\(..\)\(..\)\(..\)/\4\3\2\1/')
if [ "$(header_hex 40 4)" != "$expected_le" ]; then
    printf '%s\n' 'Reference WAV length does not match its data chunk. See the output directory.' >&2
    exit 1
fi
samples=$((size / 2))
if [ "$samples" -le 0 ]; then
    printf '%s\n' 'Reference WAV holds no samples. See the output directory.' >&2
    exit 1
fi
if command -v sha256sum >/dev/null 2>&1; then
    digest=$(sha256sum < reference.wav | cut -d' ' -f1)
else
    digest=$(shasum -a 256 < reference.wav | cut -d' ' -f1)
fi
printf '%s\n' "audio reference complete frames=$count channels=1 rate=48000 samples=$samples wav-bytes=$file_bytes sha256=$digest"
