#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Verify an existing preview archive and qualify the core inside it. The core is
# never built here. Standard output holds only path-free record lines.
set -eu

usage()
{
    printf '%s\n' 'Usage on Linux x86-64: tools/qualify-preview.sh --authored ARCHIVE' \
        '                      tools/qualify-preview.sh ARCHIVE BUNDLE REFDIR' >&2
    exit 2
}

absolute()
{
    printf '%s/%s\n' "$(CDPATH='' cd -- "$(dirname -- "$1")" 2>/dev/null && pwd -P)" \
        "$(basename -- "$1")"
}

case "${1:-}" in
    --authored)
        [ "$#" -eq 2 ] || usage
        mode=authored
        archive=$(absolute "$2")
        ;;
    -* | '') usage ;;
    *)
        [ "$#" -eq 3 ] || usage
        mode=private
        archive=$(absolute "$1")
        bundle=$(absolute "$2")
        refdir=$(absolute "$3")
        ;;
esac
[ "$(uname -s)" = Linux ] && [ "$(uname -m)" = x86_64 ] || usage

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-qualify.XXXXXXXX")
step=setup
finish()
{
    status=$?
    rm -rf "$work"
    if [ "$status" -ne 0 ]; then
        printf 'qualification failed: %s\n' "$step"
        exit 1
    fi
}
trap finish EXIT
trap 'exit 1' HUP INT TERM

# digest_matches ARCHIVE: the detached checksum names this file and these bytes.
digest_matches()
{
    [ -f "$1" ] && [ -f "$1.sha256" ] &&
        [ "$(cat "$1.sha256")" = "$(sha256sum < "$1" | cut -d' ' -f1)  $(basename -- "$1")" ]
}

# flip FILE OFFSET: change one bit of one byte.
flip()
{
    byte=$(od -An -tu1 -j"$2" -N1 "$1" | tr -d ' ')
    printf '%b' "\\0$(printf '%o' $((byte ^ 1)))" |
        dd of="$1" bs=1 seek="$2" count=1 conv=notrunc 2>/dev/null
}

# Work on a private copy, so the bytes that were checked are the bytes used.
step=checksum
name=$(basename -- "$archive")
mkdir "$work/archive" "$work/installed" "$work/config" "$work/home"
cp -- "$archive" "$archive.sha256" "$work/archive/" 2>/dev/null
copy=$work/archive/$name
digest_matches "$copy"
digest=$(sha256sum < "$copy" | cut -d' ' -f1)

step=members
payload='BUILD.txt INSTALL.md LICENSE THIRD-PARTY-NOTICES.md libretro.h z80-LICENSE
es_systems.xml quartermuncher-diagnostic.qmd quartermuncher.cfg quartermuncher_libretro.info quartermuncher_libretro.so'
# shellcheck disable=SC2086 # One word per member name.
printf '%s\n' $payload | LC_ALL=C sort > "$work/expected-payload"
{ cat "$work/expected-payload"; printf '%s\n' PAYLOAD.SHA256; } |
    LC_ALL=C sort > "$work/expected-members"
tar -tzf "$copy" | LC_ALL=C sort > "$work/actual-members"
cmp -s "$work/expected-members" "$work/actual-members"
# Regular files only: a link member could reach outside the new directory.
tar -tvzf "$copy" > "$work/member-modes"
if grep -qv '^-' "$work/member-modes"; then
    exit 1
fi

step=payload
installed=$work/installed
tar -xzf "$copy" -C "$installed"
awk '{ print $2 }' "$installed/PAYLOAD.SHA256" | LC_ALL=C sort > "$work/listed-payload"
cmp -s "$work/expected-payload" "$work/listed-payload"
(cd "$installed" && sha256sum -c PAYLOAD.SHA256 > /dev/null)

step=guide
cmp -s "$installed/INSTALL.md" "$root/docs/preview-install.md"

step=revision
revision=$(sed -n 's/^Source revision //p' "$installed/BUILD.txt")
[ "$revision" = "$(git -C "$root" rev-parse HEAD)" ]
tree=$(sed -n 's/^Source tree //p' "$installed/BUILD.txt")
case $tree in
    clean | 'modified; revision identifies the base checkout only') ;;
    *) exit 1 ;;
esac

step=environment
retroarch_version=$(retroarch --version 2>&1 | grep -Eo '[0-9]+\.[0-9]+\.[0-9]+' | sed -n 1p)
[ -n "$retroarch_version" ]
printf '%s\n' "archive SHA-256: $digest" "revision: $revision" "source tree: $tree" \
    "kernel and machine: $(uname -sr) $(uname -m)" "RetroArch version: $retroarch_version"

step=harness-build
"${CC:-cc}" -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror -O2 \
    -I"$root/vendor/libretro" "$root/tools/qm-witness.c" -ldl -o "$work/qm-witness"
core=$installed/quartermuncher_libretro.so

{
    printf 'libretro_directory = "%s"\n' "$installed"
    printf 'libretro_info_path = "%s"\n' "$installed"
    printf 'savefile_directory = "%s"\n' "$work/config"
    printf 'savestate_directory = "%s"\n' "$work/config"
    printf 'system_directory = "%s"\n' "$work/config"
    printf 'screenshot_directory = "%s"\n' "$work/config"
    printf '%s\n' 'video_driver = "gl"' 'video_gpu_screenshot = "false"' \
        'audio_enable = "false"' 'video_vsync = "false"' \
        'config_save_on_exit = "false"' 'history_list_enable = "false"'
} > "$work/config/retroarch.cfg"
# RetroArch 1.18 probes GameMode over D-Bus and aborts without a session bus.
session=
if command -v dbus-run-session > /dev/null 2>&1; then
    session='dbus-run-session --'
fi

begin()
{
    step=$1
    started=$(date +%s)
}

passed()
{
    printf '%s host seconds: %s pass\n' "$step" "$(($(date +%s) - started))"
}

# witness CONTENT MODE...: one fresh harness process on the extracted core.
witness()
{
    content=$1
    shift
    timeout 120s "$work/qm-witness" "$core" "$content" "$@"
}

# launch CONTENT FRAMES [SCREENSHOT]: one RetroArch process. Its log holds host
# paths, so it stays in the temporary directory.
launch()
{
    content=$1
    frames=$2
    shot=${3:-}
    [ "$frames" -le 1789 ]
    set -- --config "$work/config/retroarch.cfg" -L "$core" "$content" \
        --max-frames="$frames" --verbose
    if [ -n "$shot" ]; then
        set -- "$@" --max-frames-ss --max-frames-ss-path="$shot"
    fi
    status=0
    # shellcheck disable=SC2086 # session is empty or two fixed words.
    HOME=$work/home timeout 120s xvfb-run -a $session retroarch "$@" \
        > "$work/retroarch.log" 2>&1 || status=$?
    if [ "$status" -ne 0 ] || grep -q 'QuarterMuncher guest stopped' "$work/retroarch.log"; then
        grep -o 'QuarterMuncher .*' "$work/retroarch.log" >&2 || true
        printf 'RetroArch exit status %s\n' "$status" >&2
        return 1
    fi
}

# rgb IN OUT [--bgra]: a frame as raw RGB.
rgb()
{
    timeout 120s python3 -I "$root/tools/png-rgb.py" ${3:+"$3"} "$1" "$2"
}

if [ "$mode" = authored ]; then
    content=$installed/quartermuncher-diagnostic.qmd

    begin authored-harness
    witness "$content" --capture 5 "$work/reference.bgra"
    witness "$content" --match "$work/reference.bgra" 5 5 8 0
    cp "$work/reference.bgra" "$work/perturbed.bgra"
    flip "$work/perturbed.bgra" 0
    status=0
    witness "$content" --match "$work/perturbed.bgra" 5 5 8 0 || status=$?
    [ "$status" -eq 1 ]
    printf '%s\n' 'perturbed reference refused'
    passed

    begin authored-screenshot
    launch "$content" 5 "$work/shot.png"
    rgb "$work/shot.png" "$work/shot.rgb"
    rgb "$work/reference.bgra" "$work/reference.rgb" --bgra
    cmp -s "$work/shot.rgb" "$work/reference.rgb"
    printf '%s\n' 'screenshot equals the harness frame'
    flip "$work/reference.rgb" 0
    status=0
    cmp -s "$work/shot.rgb" "$work/reference.rgb" || status=$?
    [ "$status" -eq 1 ]
    printf '%s\n' 'perturbed screenshot refused'
    passed

    step=tampered-archive
    mkdir "$work/tampered"
    cp "$copy" "$copy.sha256" "$work/tampered/"
    flip "$work/tampered/$name" $(($(wc -c < "$copy") / 2))
    if digest_matches "$work/tampered/$name"; then
        exit 1
    fi
    printf '%s\n' 'tampered archive refused' 'authored qualification passed'
else
    admitted='QuarterMuncher admitted Final Fight (World, set 1) for startup diagnostics'
    reference=$refdir/witness.bgra
    step=reference
    read -r first last < "$refdir/witness.window"
    printf '%s\n' 'set identity: Final Fight (World, set 1)'

    for trial in 1 2; do
        begin "witness-run-$trial"
        status=0
        witness "$bundle" --match "$reference" "$first" "$last" 1789 1 \
            > "$work/witness-$trial.txt" || status=$?
        cat "$work/witness-$trial.txt"
        [ "$status" -eq 0 ]
        passed
    done
    step=witness-repeat
    cmp -s "$work/witness-1.txt" "$work/witness-2.txt"
    matched=$(sed -n 's/^witness matched frame=\([0-9]*\) later_distinct=[0-9]*$/\1/p' \
        "$work/witness-1.txt")
    later=$(sed -n 's/^witness matched frame=[0-9]* later_distinct=\([0-9]*\)$/\1/p' \
        "$work/witness-1.txt")
    [ -n "$matched" ] && [ -n "$later" ]
    printf '%s\n' "matched frame index: $matched" "later distinct frames: $later"

    # The page holds for 10 frames, so a few frames past the match are the same.
    begin retroarch-screenshot
    launch "$bundle" $((matched + 4)) "$work/shot.png"
    rgb "$work/shot.png" "$work/shot.rgb"
    rgb "$reference" "$work/reference.rgb" --bgra
    cmp -s "$work/shot.rgb" "$work/reference.rgb"
    passed

    begin retroarch-run-1789-frames
    launch "$bundle" 1789
    grep -qF "$admitted" "$work/retroarch.log"
    grep -q 'QuarterMuncher retail guest still running' "$work/retroarch.log"
    printf '%s\n' "$admitted"
    passed

    # The installed core's own PCM record: two fresh witness processes on the
    # extracted core, judged for agreement, silence, the clip bound and the
    # declared records before one path-free line is printed.
    begin pcm
    status=0
    witness "$bundle" --route "$root/tools/ffight-play.route" --probe-retail 3600 \
        > "$work/pcm-1.txt" || status=$?
    pcm_status_1=$status
    printf 'witness 1 exit status %s\n' "$pcm_status_1" >&2
    status=0
    witness "$bundle" --route "$root/tools/ffight-play.route" --probe-retail 3600 \
        > "$work/pcm-2.txt" || status=$?
    pcm_status_2=$status
    printf 'witness 2 exit status %s\n' "$pcm_status_2" >&2
    samples=$(sed -n \
        's/^pcm samples=\([0-9][0-9]*\) nonzero=[0-9][0-9]* peak=[0-9][0-9]*$/\1/p' \
        "$work/pcm-1.txt")
    nonzero=$(sed -n \
        's/^pcm samples=[0-9][0-9]* nonzero=\([0-9][0-9]*\) peak=[0-9][0-9]*$/\1/p' \
        "$work/pcm-1.txt")
    peak=$(sed -n \
        's/^pcm samples=[0-9][0-9]* nonzero=[0-9][0-9]* peak=\([0-9][0-9]*\)$/\1/p' \
        "$work/pcm-1.txt")
    clip_run_max=$(sed -n 's/^probe .* clip_run_max=\([0-9][0-9]*\)$/\1/p' "$work/pcm-1.txt")
    for value in "$samples" "$nonzero" "$peak" "$clip_run_max"; do
        case $value in
            '' | *[!0-9]*)
                printf '%s\n' \
                    'The installed core did not print the declared PCM and probe records.' >&2
                exit 1
                ;;
        esac
    done
    if [ "$nonzero" -eq 0 ]; then
        printf 'The installed core produced silent PCM: samples=%s nonzero=%s.\n' \
            "$samples" "$nonzero" >&2
        exit 1
    fi
    if [ "$clip_run_max" -gt 4 ]; then
        printf 'The installed core exceeded the clip run bound: clip_run_max=%s.\n' \
            "$clip_run_max" >&2
        exit 1
    fi
    if ! cmp -s "$work/pcm-1.txt" "$work/pcm-2.txt"; then
        printf 'Two fresh witness processes disagreed on the installed core output: samples=%s nonzero=%s.\n' \
            "$samples" "$nonzero" >&2
        exit 1
    fi
    if [ "$pcm_status_1" -ne 0 ] || [ "$pcm_status_2" -ne 0 ]; then
        printf 'The installed core witness refused the PCM record: samples=%s nonzero=%s.\n' \
            "$samples" "$nonzero" >&2
        exit 1
    fi
    core_digest=$(sha256sum < "$core" | cut -d' ' -f1)
    printf 'pcm core=installed archive-sha256=%s core-sha256=%s revision=%s frames=3600 samples=%s nonzero=%s peak=%s clip_run_max=%s\n' \
        "$digest" "$core_digest" "$revision" "$samples" "$nonzero" "$peak" "$clip_run_max"
    passed
fi

printf '%s\n' 'qualification passed'
