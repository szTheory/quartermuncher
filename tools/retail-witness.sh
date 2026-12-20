#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

usage()
{
    printf '%s\n' 'usage: tools/retail-witness.sh --authored' \
        '       tools/retail-witness.sh [--route FILE] BUNDLE REFDIR NAME FRAMES MIN_DISTINCT' \
        '       tools/retail-witness.sh --sweep ROUTE BUNDLE REFDIR' \
        '       tools/retail-witness.sh --state BUNDLE REFFILE' \
        '       tools/retail-witness.sh --trace BUNDLE FRAME OUT' \
        '       tools/retail-witness.sh --state-selftest BUNDLE' \
        '       tools/retail-witness.sh --frontend BUNDLE FRAMES OUTDIR' \
        '       tools/retail-witness.sh [--route FILE] --probe BUNDLE FRAMES' \
        '       tools/retail-witness.sh [--route FILE] --probe-retail BUNDLE FRAMES' \
        '       tools/retail-witness.sh [--route FILE] --probe-long BUNDLE FRAMES' \
        '       tools/retail-witness.sh [--route FILE] --oki-trace BUNDLE OUT FRAMES' \
        '       tools/retail-witness.sh --witness-negatives BUNDLE REFDIR' >&2
    exit 2
}

route=
if [ "${1:-}" = --route ]; then
    # A route prefix is admitted only by the default match mode and the probe
    # modes; every other mode refuses it instead of silently ignoring it.
    [ -n "${2:-}" ] || usage
    route=$2
    shift 2
    case ${1:-} in
        --probe | --probe-retail | --probe-long) [ "$#" -eq 3 ] || usage ;;
        --oki-trace) [ "$#" -eq 4 ] || usage ;;
        --* | '') usage ;;
        *) [ "$#" -eq 5 ] || usage ;;
    esac
fi

# Every harness process gets 120 host seconds at the 3,600-frame modes. The
# long-play probe scales this with its declared frame count (see --probe-long).
timeout_seconds=120

case "${1:-}" in
    --authored) [ "$#" -eq 1 ] || usage ;;
    --sweep) [ "$#" -eq 4 ] && [ -n "$2" ] || usage ;;
    --state) [ "$#" -eq 3 ] || usage ;;
    --trace) [ "$#" -eq 4 ] || usage ;;
    --state-selftest) [ "$#" -eq 2 ] || usage ;;
    --witness-negatives) [ "$#" -eq 3 ] || usage ;;
    --frontend)
        [ "$#" -eq 4 ] || usage
        case $3 in '' | *[!0-9]* | 0*) usage ;; esac
        if [ "${#3}" -gt 4 ] || [ "$3" -gt 1789 ]; then
            printf '%s\n' 'frame cap refused' >&2
            exit 2
        fi
        ;;
    --probe)
        [ "$#" -eq 3 ] || usage
        case $3 in '' | *[!0-9]* | 0*) usage ;; esac
        if [ "${#3}" -gt 4 ] || [ "$3" -gt 3600 ]; then
            printf '%s\n' 'probe frame cap refused' >&2
            exit 2
        fi
        ;;
    --probe-retail)
        [ "$#" -eq 3 ] || usage
        case $3 in '' | *[!0-9]* | 0*) usage ;; esac
        if [ "${#3}" -gt 4 ] || [ "$3" -gt 3600 ]; then
            printf '%s\n' 'probe frame cap refused' >&2
            exit 2
        fi
        ;;
    --probe-long)
        [ "$#" -eq 3 ] || usage
        case $3 in '' | *[!0-9]* | 0*) usage ;; esac
        if [ "${#3}" -gt 5 ] || [ "$3" -gt 10800 ]; then
            printf '%s\n' 'long probe frame cap refused' >&2
            exit 2
        fi
        # The long mode may run three times the bounded modes' frames, so its
        # host bound scales with the count at the same 120 s per 3,600 frames
        # (360 s at the 10,800-frame bound). A slower host cannot kill a run the
        # mode is declared to support.
        timeout_seconds=$(( $3 / 30 ))
        if [ "$timeout_seconds" -lt 120 ]; then
            timeout_seconds=120
        fi
        ;;
    --oki-trace)
        [ "$#" -eq 4 ] || usage
        case $4 in '' | *[!0-9]* | 0*) usage ;; esac
        if [ "${#4}" -gt 4 ] || [ "$4" -gt 3600 ]; then
            printf '%s\n' 'probe frame cap refused' >&2
            exit 2
        fi
        if [ -z "$route" ]; then
            printf '%s\n' 'OKI trace needs a route' >&2
            exit 2
        fi
        ;;
    --* | '') usage ;;
    *) [ "$#" -eq 5 ] || usage ;;
esac

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-witness.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
compiler=${CC:-cc}

# The sanitizer form of the gate builds the authored controls' programs, and
# every core they load, with the sanitizers tools/check.sh uses.
sanitize=
if [ "$1" = --authored ] && [ "${QM_CHECK_SANITIZE:-0}" = 1 ]; then
    sanitize='-g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer'
fi

compile()
{
    # shellcheck disable=SC2086 # sanitize is empty or four fixed flags.
    "$compiler" -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror -O2 $sanitize \
        -I"$root/include" -I"$root/src" -I"$root/vendor/libretro" -I"$root/vendor/z80" "$@"
}

# QM_WITNESS_CORE names a prebuilt core to judge instead of the checkout. The
# authored controls judge this checkout, whatever the caller's environment holds.
if [ "$1" = --authored ]; then
    unset QM_WITNESS_CORE
fi
core=${QM_WITNESS_CORE:-$work/core.so}

# The vendored Z80 core, compiled once with only its two conversion exceptions.
# Clang and GCC name the implicit conversion warning differently, so the
# exception follows the compiler that is running.
conversion_exceptions='-Wno-conversion -Wno-sign-conversion'
if "$compiler" --version 2>/dev/null | grep -q clang; then
    conversion_exceptions='-Wno-implicit-int-conversion -Wno-sign-conversion'
fi
# -fPIC lets the same object join the shared core; GCC's default PIE is not
# enough for an external data reference in a shared object.
# shellcheck disable=SC2086 # conversion_exceptions is two fixed flags.
compile -fPIC $conversion_exceptions \
    -c "$root/vendor/z80/z80.c" -o "$work/z80.o"

build_harness()
{
    if [ -z "${QM_WITNESS_CORE:-}" ]; then
        compile -fPIC -shared "$root/src/qm_cpu.c" "$root/src/qm_machine.c" \
            "$root/src/qm_media.c" "$root/src/qm_video.c" "$root/src/qm_sound.c" \
            "$root/src/qm_sound_bus.c" "$root/src/qm_ym2151.c" "$root/src/qm_oki.c" "$root/src/qm_resampler.c" "$root/src/qm_ffight.c" "$root/src/qm_libretro.c" \
            "$work/z80.o" -o "$core"
    else
        printf '%s\n' 'judging the prebuilt core named by QM_WITNESS_CORE' >&2
    fi
    compile "$root/tools/qm-witness.c" -ldl -o "$work/qm-witness"
}

build_checkpoint()
{
    compile "$root/src/qm_cpu.c" "$root/src/qm_machine.c" "$root/src/qm_media.c" "$root/src/qm_video.c" \
        "$root/src/qm_sound.c" "$root/src/qm_sound_bus.c" "$root/src/qm_ym2151.c" "$root/src/qm_oki.c" "$root/src/qm_resampler.c" "$root/src/qm_ffight.c" "$root/tools/qm-checkpoint.c" \
        "$work/z80.o" -o "$work/qm-checkpoint"
}

checkpoint()
{
    timeout 120s "$work/qm-checkpoint" "$@"
}

# witness CONTENT MODE...: every harness process has the same host limit, which
# the long-play mode raises in proportion to its frame count.
witness()
{
    content=$1
    shift
    timeout "${timeout_seconds}s" "$work/qm-witness" "$core" "$content" "$@"
}

# expect STATUS LINE CONTENT MODE...: print LINE only for the expected status.
expect()
{
    expected=$1
    line=$2
    shift 2
    status=0
    witness "$@" > "$work/control.log" 2>&1 || status=$?
    if [ "$status" -ne "$expected" ]; then
        cat "$work/control.log" >&2
        printf 'control "%s" exited %s\n' "$line" "$status" >&2
        exit 1
    fi
    printf '%s\n' "$line"
}

# swept STATUS PATTERN LINE CONTENT ROUTE REFDIR: one sweep control. It prints
# LINE only for the expected status and a whole output line equal to PATTERN.
swept()
{
    pattern=$2
    expected=$1
    line=$3
    shift 3
    expect "$expected" "$line" "$1" --route "$2" --sweep "$3" > "$work/swept.txt"
    if ! grep -qx "$pattern" "$work/control.log"; then
        cat "$work/control.log" >&2
        printf 'control "%s" lacks its line\n' "$line" >&2
        exit 1
    fi
    cat "$work/swept.txt"
}

# The checkpoint sweep's controls, on the diagnostic content at CONTENT. Each
# refusal differs from an accepted case by one fault.
sweep_controls()
{
    content=$1
    refs=$work/sweep
    both='checkpoints matched=2 declared=2'
    bad='Refused: bad route file.'
    length='Refused: reference has the wrong length.'
    mkdir -p "$refs/sub" "$work/sweep-perturbed" "$work/sweep-missing" \
        "$work/sweep-short" "$work/sweep-blank"
    printf '%s\n' 'press coin 1 1' 'mark a 5 5 5' 'mark b 8 8 8' > "$work/two.route"
    witness "$content" --route "$work/two.route" --capture 5 "$refs/a.bgra" > /dev/null
    witness "$content" --route "$work/two.route" --capture 8 "$refs/b.bgra" > /dev/null
    swept 0 "$both" 'sweep all marks matched' "$content" "$work/two.route" "$refs"

    # A press past the sweep's run bound is inert, so a shared long-play route
    # still judges its marks instead of being refused as a whole.
    printf '%s\n' 'press coin 1 1' 'press coin 2000 2000' \
        'mark a 5 5 5' 'mark b 8 8 8' > "$work/late-sweep.route"
    swept 0 "$both" 'sweep late press is inert' \
        "$content" "$work/late-sweep.route" "$refs"

    cp "$refs/a.bgra" "$refs/b.bgra" "$work/sweep-perturbed/"
    perturb "$work/sweep-perturbed/b.bgra"
    swept 1 'checkpoints matched=1 declared=2' 'sweep perturbed reference counted' \
        "$content" "$work/two.route" "$work/sweep-perturbed"

    printf '  press coin 1 1\n  mark a 5 5 5\n\tmark b 8 8 8\n' > "$work/indented.route"
    swept 0 "$both" 'sweep indented mark accepted' "$content" "$work/indented.route" "$refs"

    long=abcdefghijklmnopqrstuvwxyz01234
    : > "$work/sixteen.route"
    for name in n01 n02 n03 n04 n05 n06 n07 n08 n09 n10 n11 n12 n13 n14 n15 "$long"; do
        cp "$refs/a.bgra" "$refs/$name.bgra"
        printf 'mark %s 5 5 5\n' "$name" >> "$work/sixteen.route"
    done
    swept 0 'checkpoints matched=16 declared=16' 'sweep sixteen marks matched' \
        "$content" "$work/sixteen.route" "$refs"

    printf '%s\n' 'press coin 1 1' > "$work/unmarked.route"
    swept 2 'Refused: the route has no mark.' 'sweep no mark refused' \
        "$content" "$work/unmarked.route" "$refs"

    cp "$refs/a.bgra" "$work/sweep-missing/"
    swept 2 "$length" 'sweep missing reference refused' \
        "$content" "$work/two.route" "$work/sweep-missing"
    cp "$refs/a.bgra" "$work/sweep-short/"
    dd if="$refs/b.bgra" of="$work/sweep-short/b.bgra" bs=1024 count=1 2>/dev/null
    swept 2 "$length" 'sweep short reference refused' \
        "$content" "$work/two.route" "$work/sweep-short"
    cp "$refs/a.bgra" "$work/sweep-blank/"
    dd if=/dev/zero of="$work/sweep-blank/b.bgra" bs=1024 count=336 2>/dev/null
    swept 2 'Refused: reference has a single colour.' 'sweep single-colour reference refused' \
        "$content" "$work/two.route" "$work/sweep-blank"

    cp "$refs/b.bgra" "$refs/sub/b.bgra"
    printf '%s\n' 'mark a 5 5 5' 'mark sub/b 8 8 8' > "$work/slash.route"
    swept 2 "$bad" 'sweep slash name refused' "$content" "$work/slash.route" "$refs"
    printf '%s\n' 'mark a 5 5 5' 'mark b 8 9 7' > "$work/inverted.route"
    swept 2 "$bad" 'sweep inverted window refused' "$content" "$work/inverted.route" "$refs"
    cp "$work/sixteen.route" "$work/seventeen.route"
    printf '%s\n' 'mark a 5 5 5' >> "$work/seventeen.route"
    swept 2 "$bad" 'sweep seventeenth mark refused' "$content" "$work/seventeen.route" "$refs"
    printf '%s\n' 'mark a 5 5 5' 'mark a 5 5 5' > "$work/twice.route"
    swept 2 "$bad" 'sweep duplicate name refused' "$content" "$work/twice.route" "$refs"
    cp "$refs/a.bgra" "$refs/${long}5.bgra"
    printf 'mark %s 5 5 5\n' "${long}5" > "$work/long-name.route"
    swept 2 "$bad" 'sweep long name refused' "$content" "$work/long-name.route" "$refs"

    # The length is checked before any file is opened, so the padding need not
    # exist. MSYS would shorten "./" segments, so they are not used.
    padded=$refs/
    while [ "${#padded}" -le 1024 ]; do
        padded=${padded}p/
    done
    swept 2 'Refused: reference path is too long.' 'sweep long path refused' \
        "$content" "$work/two.route" "$padded"
}

# refused LINE CONTENT MODE...: the match must run to the end and find no equal
# frame. A guest stop or a harness refusal does not count.
refused()
{
    reason=$1
    shift
    expect 1 "$reason" "$@" > "$work/refused.txt"
    if ! grep -q '^witness not matched ' "$work/control.log" ||
        grep -q 'guest stopped' "$work/control.log"; then
        cat "$work/control.log" >&2
        printf 'control "%s" failed for another reason\n' "$reason" >&2
        exit 1
    fi
    cat "$work/refused.txt"
}

# perturb FILE: change the blue value of the first pixel of a BGRA frame.
perturb()
{
    byte=$(od -An -tu1 -N1 "$1" | tr -d ' ')
    printf '%b' "\\0$(printf '%o' $((byte ^ 1)))" |
        dd of="$1" bs=1 count=1 conv=notrunc 2>/dev/null
}

# frontend BUNDLE FRAMES OUTDIR: one real RetroArch launch of the current core.
# The raw log holds host paths, so it stays in the temporary directory.
frontend()
{
    bundle=$(CDPATH='' cd -- "$(dirname -- "$1")" && pwd)/$(basename -- "$1")
    mkdir -p -- "$3"
    rm -f -- "$3/frontend.png" "$3/frontend.txt"
    mkdir -p "$work/core" "$work/config" "$work/home"
    compile -fPIC -fvisibility=hidden -shared -Wl,--no-undefined \
        "$root/src/qm_cpu.c" "$root/src/qm_machine.c" "$root/src/qm_media.c" "$root/src/qm_video.c" \
        "$root/src/qm_sound.c" "$root/src/qm_sound_bus.c" "$root/src/qm_ym2151.c" "$root/src/qm_oki.c" "$root/src/qm_resampler.c" "$root/src/qm_ffight.c" "$root/src/qm_libretro.c" \
        "$work/z80.o" -o "$work/core/quartermuncher_libretro.so"
    cp "$root/packaging/quartermuncher_libretro.info" "$work/core/"
    version=$(retroarch --version 2>&1 | grep -Eo '[0-9]+\.[0-9]+\.[0-9]+' | sed -n 1p)
    retroarch --help > "$work/help.txt" 2>&1 || true
    for flag in '--max-frames=' '--max-frames-ss' '--max-frames-ss-path'; do
        if ! grep -qF -- "$flag" "$work/help.txt"; then
            printf '%s\n' 'screenshot flags missing' >&2
            exit 1
        fi
    done
    {
        printf 'libretro_directory = "%s"\n' "$work/core"
        printf 'libretro_info_path = "%s"\n' "$work/core"
        printf 'savefile_directory = "%s"\n' "$work/config"
        printf 'savestate_directory = "%s"\n' "$work/config"
        printf 'system_directory = "%s"\n' "$work/config"
        printf 'screenshot_directory = "%s"\n' "$work/config"
        printf '%s\n' 'video_driver = "gl"' 'video_gpu_screenshot = "false"' \
            'audio_enable = "false"' 'video_vsync = "false"' \
            'config_save_on_exit = "false"' 'history_list_enable = "false"'
    } > "$work/config/retroarch.cfg"
    # RetroArch 1.18 probes GameMode over D-Bus and aborts without a session
    # bus, so give it a private one where the tool exists.
    session=
    if command -v dbus-run-session > /dev/null 2>&1; then
        session='dbus-run-session --'
    fi
    start=$(date +%s)
    status=0
    # shellcheck disable=SC2086 # session is empty or two fixed words.
    HOME=$work/home timeout 120s xvfb-run -a $session retroarch \
        --config "$work/config/retroarch.cfg" \
        -L "$work/core/quartermuncher_libretro.so" "$bundle" --max-frames="$2" \
        --max-frames-ss --max-frames-ss-path="$work/frontend.png" --verbose \
        > "$work/retroarch.log" 2>&1 || status=$?
    seconds=$(($(date +%s) - start))
    admitted='QuarterMuncher admitted Final Fight (World, set 1) for startup diagnostics'
    if [ "$status" -ne 0 ] || ! grep -qF "$admitted" "$work/retroarch.log"; then
        grep -o 'QuarterMuncher .*' "$work/retroarch.log" >&2 || true
        printf 'frontend launch failed: status %s after %s host seconds\n' "$status" "$seconds" >&2
        exit 1
    fi
    # PNG width and height are big-endian words at offsets 16 and 20.
    size=
    if [ -f "$work/frontend.png" ]; then
        size=$(od -An -tu1 -j16 -N8 "$work/frontend.png" | awk '{
            printf "%dx%d", $1 * 16777216 + $2 * 65536 + $3 * 256 + $4,
                   $5 * 16777216 + $6 * 65536 + $7 * 256 + $8 }')
    fi
    if [ "$size" != 384x224 ]; then
        printf 'frontend screenshot refused: size %s\n' "${size:-absent}" >&2
        exit 1
    fi
    cp "$work/frontend.png" "$3/frontend.png"
    {
        printf 'RetroArch version: %s\n' "$version"
        printf '%s\n' 'screenshot flags present' "screenshot size $size" "$admitted"
        printf 'host seconds: %s\n' "$seconds"
        grep -o 'QuarterMuncher guest stopped .*' "$work/retroarch.log" || true
        printf '%s\n' 'frontend observation passed'
    } > "$3/frontend.txt"
    cat "$3/frontend.txt"
}

case $1 in
--frontend) ;;
--state | --trace | --state-selftest | --oki-trace) build_checkpoint ;;
*) build_harness ;;
esac

case $1 in
--sweep)
    status=0
    witness "$3" --route "$2" --sweep "$4" || status=$?
    revision=$(git -C "$root" rev-parse --short HEAD)
    tree=clean
    if [ -n "$(git -C "$root" status --porcelain -- src include tools)" ]; then
        tree=modified
    fi
    judged=checkout
    if [ -n "${QM_WITNESS_CORE:-}" ]; then
        judged=prebuilt
    fi
    printf 'revision %s tree=%s\ncore=%s\n' "$revision" "$tree" "$judged"
    exit "$status"
    ;;
--frontend)
    frontend "$2" "$3" "$4"
    ;;
--probe)
    if [ -n "$route" ]; then
        witness "$2" --route "$route" --probe "$3"
    else
        witness "$2" --probe "$3"
    fi
    ;;
--probe-retail)
    if [ -n "$route" ]; then
        witness "$2" --route "$route" --probe-retail "$3"
    else
        witness "$2" --probe-retail "$3"
    fi
    ;;
--probe-long)
    if [ -n "$route" ]; then
        witness "$2" --route "$route" --probe-long "$3"
    else
        witness "$2" --probe-long "$3"
    fi
    ;;
--state)
    checkpoint --compare "$2" "$3"
    ;;
--oki-trace)
    checkpoint --oki-trace "$2" "$4" "$route" > "$3"
    ;;
--trace)
    checkpoint --trace-frame "$2" "$3" > "$4"
    ;;
--state-selftest)
    checkpoint --emit "$2" > "$work/self.txt"
    checkpoint --compare "$2" "$work/self.txt" > "$work/same.log"
    for field in pixels gfx cpsa cpsb work; do
        grep -qx "first differing frame $field: none" "$work/same.log"
    done
    awk '$2 == 10 { sub(/gfx=[0-9a-f]+/, "gfx=0000000000000000") } 1' \
        "$work/self.txt" > "$work/altered.txt"
    checkpoint --compare "$2" "$work/altered.txt" > "$work/altered.log"
    grep -Eq '^first differing frame gfx: 10( |$)' "$work/altered.log"
    printf '%s\n' 'state selftest passed'
    ;;
--authored)
    compile -I"$root/tests" "$root/tools/write-preview-fixture.c" -o "$work/write-fixture"
    content=$work/diagnostic.qmd
    ref=$work/reference.bgra
    "$work/write-fixture" "$content"
    witness "$content" --capture 5 "$ref"
    expect 0 'authored positive matched' "$content" --match "$ref" 5 5 8 0

    cp "$ref" "$work/perturbed.bgra"
    perturb "$work/perturbed.bgra"
    expect 1 'perturbed reference refused' "$content" --match "$work/perturbed.bgra" 5 5 8 0
    expect 2 'frame cap refused' "$content" --match "$ref" 5 5 1790 0
    expect 2 'window refused' "$content" --match "$ref" 5 9 8 0
    dd if="$ref" of="$work/short.bgra" bs=1024 count=1 2>/dev/null
    expect 2 'short reference refused' "$content" --match "$work/short.bgra" 5 5 8 0
    dd if=/dev/zero of="$work/blank.bgra" bs=1024 count=336 2>/dev/null
    expect 2 'single-colour reference refused' "$content" --match "$work/blank.bgra" 5 5 8 0

    # A route press for frame 10 applies on call 11 and shows on call 12, so a
    # schedule shifted one call either way fails one of these comparisons.
    printf '%s\n' 'press coin 1 1' 'press start 3 3' > "$work/hold.route"
    printf '%s\n' 'press coin 1 1' 'press start 3 3' 'press right 10 10' > "$work/right.route"
    for call in 11 12; do
        witness "$content" --route "$work/hold.route" --capture "$call" \
            "$work/hold-$call.bgra" > /dev/null
        witness "$content" --route "$work/right.route" --capture "$call" \
            "$work/right-$call.bgra" > /dev/null
    done
    cmp "$work/hold-11.bgra" "$work/right-11.bgra"
    if cmp -s "$work/hold-12.bgra" "$work/right-12.bgra"; then
        printf '%s\n' 'route press had no effect' >&2
        exit 1
    fi
    printf '%s\n' 'route input applied on its call'
    printf '%s\n' 'press jump 10 20' > "$work/unknown.route"
    expect 2 'unknown route control refused' "$content" --route "$work/unknown.route" \
        --capture 5 "$work/refused.bgra"
    # A press that starts past a bounded mode's run bound parses now that the
    # probe window reaches it, but the mode can never reach it, so it is inert:
    # the bounded modes drop it as the reference recipes filter theirs.
    printf '%s\n' 'press coin 2000 2000' > "$work/probe-late.route"
    expect 0 'late route press is inert in a capture' "$content" \
        --route "$work/probe-late.route" --capture 5 "$work/late-capture.bgra"
    cmp "$work/late-capture.bgra" "$ref"
    expect 0 'late route press is inert in a match' "$content" \
        --route "$work/probe-late.route" --match "$ref" 5 5 8 0
    # A press whose window ends past the capture bound is still applied when it
    # starts in bound; a short capture that never reaches it sees the reference.
    printf '%s\n' 'press coin 10 1790' > "$work/late.route"
    expect 0 'route press past the capture bound stays inert' "$content" \
        --route "$work/late.route" --capture 5 "$work/late-window.bgra"
    cmp "$work/late-window.bgra" "$ref"
    sweep_controls "$content"

    # The retail audio rule needs retail content, so a stand-in core serves it.
    # A complete, paced batch is accepted whether silent or loud; each other
    # mode breaks exactly one part of the cadence rule.
    core=$work/audio-core.so
    compile -fPIC -shared "$root/tests/test_witness_core.c" -o "$core"
    printf 'QMFFsilent' > "$work/silent.qmff"
    witness "$work/silent.qmff" --capture 6 "$work/silent.bgra" > "$work/control.log"
    grep -qx 'audio complete samples=4829' "$work/control.log"
    witness "$work/silent.qmff" --match "$work/silent.bgra" 1 1 6 0 > "$work/control.log"
    grep -qx 'audio complete samples=4829' "$work/control.log"
    printf 'QMFFloud' > "$work/loud.qmff"
    expect 0 'retail audio accepted in a capture' "$work/loud.qmff" \
        --capture 6 "$work/loud.bgra"
    grep -qx 'audio complete samples=4829' "$work/control.log"
    expect 0 'retail audio accepted in a match' "$work/loud.qmff" \
        --match "$work/loud.bgra" 1 1 6 0
    grep -qx 'audio complete samples=4829' "$work/control.log"
    printf '%s\n' 'retail audio accepted'
    for fault in uneven bunched drift sample short long; do
        printf 'QMFF%s' "$fault" > "$work/$fault.qmff"
        expect 1 "retail audio refused: $fault" "$work/$fault.qmff" \
            --capture 6 "$work/refused.bgra"
        grep -q '^witness audio not complete and paced ' "$work/control.log"
    done

    # The probe line and its three stop classes, then a record whose waiting
    # class contradicts its counts, which the witness must refuse.
    for mode in waiting running fault; do
        printf 'QMFFprobe-%s' "$mode" > "$work/probe-$mode.qmff"
        expect 0 "probe $mode accepted" "$work/probe-$mode.qmff" --probe 4
        grep -q "^probe cpu=main stop=$mode " "$work/control.log"
    done
    # The late press that capture, match and sweep refuse is admitted by a probe
    # run: the parser bound widened with the probe window, not the other modes.
    expect 0 'probe route press past capture cap accepted' "$work/probe-waiting.qmff" \
        --route "$work/probe-late.route" --probe 4
    printf 'QMFFprobe-lying' > "$work/probe-lying.qmff"
    expect 2 'probe contradiction refused' "$work/probe-lying.qmff" --probe 4
    grep -q 'probe waiting class contradicts its counts' "$work/control.log"
    # A fault stops its frame, so the core reports fewer completed frames than
    # the calls made; that is the declared class, not a disagreement.
    printf 'QMFFprobe-short' > "$work/probe-short.qmff"
    expect 0 'probe fault with fewer completed frames accepted' \
        "$work/probe-short.qmff" --probe 4
    grep -q '^probe cpu=main stop=fault .*frames=3 ' "$work/control.log"
    # A deficit at the bound is refused, so the < 24 limit is a proven control.
    printf 'QMFFprobe-deficit' > "$work/probe-deficit.qmff"
    expect 2 'probe deficit refused' "$work/probe-deficit.qmff" --probe 4
    grep -q 'probe T-state deficit exceeds its bound' "$work/control.log"
    # Each YM field is required and bounded: a missing fold, a non-numeric
    # count, a fold that is not 16 hex digits, and a first-read frame past the
    # run are each refused path-free.
    printf 'QMFFprobe-noym' > "$work/probe-noym.qmff"
    expect 2 'probe missing YM field refused' "$work/probe-noym.qmff" --probe 4
    grep -q 'probe record lacks a declared field' "$work/control.log"
    printf 'QMFFprobe-malformed' > "$work/probe-malformed.qmff"
    expect 2 'probe malformed YM count refused' "$work/probe-malformed.qmff" --probe 4
    grep -q 'probe YM count is missing or malformed' "$work/control.log"
    printf 'QMFFprobe-order' > "$work/probe-order.qmff"
    expect 2 'probe short YM order refused' "$work/probe-order.qmff" --probe 4
    grep -q 'probe YM write order is missing or malformed' "$work/control.log"
    printf 'QMFFprobe-frame' > "$work/probe-frame.qmff"
    expect 2 'probe out-of-run timer frame refused' "$work/probe-frame.qmff" --probe 4
    grep -q 'probe timer frame is outside the run' "$work/control.log"
    # The seven OKI fields and both clip counters are required and bounded the
    # same way: a missing field, a non-numeric count, a 15-digit fold, an
    # out-of-run first-command frame and an over-bound clip run are each refused
    # path-free.
    printf 'QMFFprobe-nooki' > "$work/probe-nooki.qmff"
    expect 2 'probe missing OKI field refused' "$work/probe-nooki.qmff" --probe 4
    grep -q 'probe record lacks a declared field' "$work/control.log"
    printf 'QMFFprobe-oki-malformed' > "$work/probe-oki-malformed.qmff"
    expect 2 'probe malformed OKI count refused' "$work/probe-oki-malformed.qmff" --probe 4
    grep -q 'probe OKI count is missing or malformed' "$work/control.log"
    printf 'QMFFprobe-oki-order' > "$work/probe-oki-order.qmff"
    expect 2 'probe short OKI order refused' "$work/probe-oki-order.qmff" --probe 4
    grep -q 'probe OKI write order is missing or malformed' "$work/control.log"
    printf 'QMFFprobe-oki-frame' > "$work/probe-oki-frame.qmff"
    expect 2 'probe out-of-run OKI frame refused' "$work/probe-oki-frame.qmff" --probe 4
    grep -q 'probe OKI first command frame is outside the run' "$work/control.log"
    printf 'QMFFprobe-clip' > "$work/probe-clip.qmff"
    expect 2 'probe over-bound clip run refused' "$work/probe-clip.qmff" --probe 4
    grep -q 'probe clip run exceeds the structural bound' "$work/control.log"
    # The retail mode requires a completed, running, paced run; it prints the
    # received line before any refusal so the clip counters stay observable.
    expect 0 'probe-retail running accepted' "$work/probe-running.qmff" --probe-retail 4
    grep -q '^probe cpu=main stop=running ' "$work/control.log"
    grep -Eq '^pcm samples=[0-9]+ nonzero=[1-9][0-9]* peak=[1-9][0-9]*$' "$work/control.log"
    printf '%s\n' 'retail pcm non-silent and paced'
    # The paced silent negative is classified running, so it passes the record
    # check and reaches the silence refusal that the non-silent control passed.
    printf 'QMFFprobe-silent' > "$work/probe-silent.qmff"
    expect 2 'probe-retail silent audio refused' "$work/probe-silent.qmff" --probe-retail 4
    grep -q 'retail audio is silent' "$work/control.log"
    expect 2 'probe-retail waiting refused' "$work/probe-waiting.qmff" --probe-retail 4
    grep -q 'retail probe did not run to the declared end' "$work/control.log"
    expect 2 'probe-retail fault refused' "$work/probe-fault.qmff" --probe-retail 4
    grep -q 'retail probe did not run to the declared end' "$work/control.log"
    expect 2 'probe-retail unpaced audio refused' "$work/short.qmff" --probe-retail 4
    grep -q 'retail audio is not complete and paced' "$work/control.log"

    # The long-play mode accepts the declared bound and refuses a press past it;
    # a running or fault record is a pass, a waiting record did not hold, and a
    # count past the bound is refused by both the witness and the wrapper.
    printf '%s\n' 'press coin 10800 10800' > "$work/long.route"
    expect 0 'long route bound accepted' "$work/probe-running.qmff" \
        --route "$work/long.route" --probe-long 4
    printf '%s\n' 'press coin 10801 10801' > "$work/long-late.route"
    expect 2 'long route frame cap refused' "$work/probe-running.qmff" \
        --route "$work/long-late.route" --probe-long 4
    expect 0 'long probe fault recorded' "$work/probe-fault.qmff" --probe-long 4
    grep -q '^probe cpu=main stop=fault ' "$work/control.log"
    expect 0 'long probe running recorded' "$work/probe-running.qmff" --probe-long 4
    grep -q '^probe cpu=main stop=running ' "$work/control.log"
    expect 2 'long probe waiting refused' "$work/probe-waiting.qmff" --probe-long 4
    grep -q 'long probe did not hold through the bound' "$work/control.log"
    expect 0 'long probe short fault recorded' "$work/probe-short.qmff" --probe-long 4
    grep -q '^probe cpu=main stop=fault .*frames=3 ' "$work/control.log"
    status=0
    "$0" --probe-long "$work/probe-running.qmff" 10801 > "$work/long-cap.log" 2>&1 || status=$?
    if [ "$status" -ne 2 ] ||
        [ "$(cat "$work/long-cap.log")" != 'long probe frame cap refused' ]; then
        cat "$work/long-cap.log" >&2
        printf '%s\n' 'long probe wrapper cap did not refuse' >&2
        exit 1
    fi
    printf '%s\n' 'long probe frame cap refused'

    # The stand-in shows one picture throughout, so only its guest stop in call
    # 4 can keep the later mark from matching.
    mkdir "$work/sweep-stop"
    cp "$work/silent.bgra" "$work/sweep-stop/before.bgra"
    cp "$work/silent.bgra" "$work/sweep-stop/after.bgra"
    printf '%s\n' 'mark before 2 2 2' 'mark after 5 5 5' > "$work/stop.route"
    printf 'QMFFstop' > "$work/stop.qmff"
    swept 1 'checkpoints matched=1 declared=2' 'sweep stop keeps earlier matches' \
        "$work/stop.qmff" "$work/stop.route" "$work/sweep-stop" > "$work/stop.txt"
    grep -qx 'stand-in guest stopped' "$work/control.log"
    cat "$work/stop.txt"

    # Here the only mark matches before the fourth call, so each refusal comes
    # from one other term of the sweep's verdict.
    printf '%s\n' 'mark before 2 2 2' > "$work/early.route"
    all='checkpoints matched=1 declared=1'
    printf 'QMFFresize' > "$work/resize.qmff"
    swept 0 "$all" 'sweep stand-in accepted' \
        "$work/silent.qmff" "$work/early.route" "$work/sweep-stop"
    swept 1 "$all" 'sweep later guest stop fails' \
        "$work/stop.qmff" "$work/early.route" "$work/sweep-stop"
    swept 1 "$all" 'sweep bad audio fails' \
        "$work/short.qmff" "$work/early.route" "$work/sweep-stop"
    swept 1 "$all" 'sweep later bad video fails' \
        "$work/resize.qmff" "$work/early.route" "$work/sweep-stop"
    # The bounded OKI trace drains the authored_witness_case input sequence: its
    # first command lands on frame 4, never frame 1. Zero and oversized frame
    # counts are usage refusals.
    build_checkpoint
    "$work/qm-checkpoint" --oki-trace-authored "$work/diagnostic.qmd" 6 \
        > "$work/oki-trace.txt"
    if ! grep -Eq '^frame=4 cmd=[0-9a-f][0-9a-f]$' "$work/oki-trace.txt"; then
        cat "$work/oki-trace.txt" >&2
        printf '%s\n' 'OKI trace emitted no command line' >&2
        exit 1
    fi
    if [ "$(grep -Ec '^frame=4 cmd=' "$work/oki-trace.txt")" -lt 2 ]; then
        printf '%s\n' 'OKI trace saw fewer than two events' >&2
        exit 1
    fi
    if grep -Eq '/(Users|home)/' "$work/oki-trace.txt"; then
        printf '%s\n' 'OKI trace carries a host path' >&2
        exit 1
    fi
    if grep -Eq '^frame=1 cmd=' "$work/oki-trace.txt"; then
        printf '%s\n' 'OKI trace claimed frame 1' >&2
        exit 1
    fi
    printf '%s\n' 'authored OKI trace starts on frame 4'
    for frames in 0 3601; do
        status=0
        "$work/qm-checkpoint" --oki-trace-authored "$work/diagnostic.qmd" "$frames" \
            > /dev/null 2>&1 || status=$?
        if [ "$status" -ne 2 ]; then
            printf 'OKI trace accepted %s frames\n' "$frames" >&2
            exit 1
        fi
    done
    printf '%s\n' 'OKI trace frame counts refused'
    if [ -n "$sanitize" ]; then
        printf '%s\n' 'authored harness sanitized'
    fi
    ;;
--witness-negatives)
    cp "$3/witness.bgra" "$work/witness.bgra"
    cp "$3/witness.bgra" "$work/perturbed.bgra"
    perturb "$work/perturbed.bgra"
    read -r first last < "$3/witness.window"
    refused 'perturbed witness refused' "$2" --match "$work/perturbed.bgra" \
        "$first" "$last" 1789 1
    read -r first last < "$3/c1-warning.window"
    refused 'wrong window refused' "$2" --match "$work/witness.bgra" "$first" "$last" 1789 1
    ;;
*)
    read -r first last < "$2/$3.window"
    status=0
    content=$1
    name=$3
    refdir=$2
    total=$4
    distinct=$5
    set --
    if [ -n "$route" ]; then
        set -- --route "$route"
    fi
    witness "$content" "$@" --match "$refdir/$name.bgra" "$first" "$last" "$total" "$distinct" ||
        status=$?
    exit "$status"
    ;;
esac
