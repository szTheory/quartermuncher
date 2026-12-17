#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

usage()
{
    printf '%s\n' 'usage: tools/retail-witness.sh --authored' \
        '       tools/retail-witness.sh BUNDLE REFDIR NAME FRAMES MIN_DISTINCT' >&2
    exit 2
}

case "${1:-}" in
    --authored) [ "$#" -eq 1 ] || usage ;;
    --* | '') usage ;;
    *) [ "$#" -eq 5 ] || usage ;;
esac

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-witness.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
compiler=${CC:-cc}

compile()
{
    "$compiler" -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror -O2 \
        -I"$root/include" -I"$root/src" -I"$root/vendor/libretro" "$@"
}

build_harness()
{
    compile -fPIC -shared "$root/src/qm_machine.c" "$root/src/qm_media.c" \
        "$root/src/qm_video.c" "$root/src/qm_sound.c" "$root/src/qm_ffight.c" \
        "$root/src/qm_libretro.c" -o "$work/core.so"
    compile "$root/tools/qm-witness.c" -ldl -o "$work/qm-witness"
}

# witness CONTENT MODE...: every harness process has the same host limit.
witness()
{
    content=$1
    shift
    timeout 120s "$work/qm-witness" "$work/core.so" "$content" "$@"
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

build_harness
case $1 in
--authored)
    compile -I"$root/tests" "$root/tools/write-preview-fixture.c" -o "$work/write-fixture"
    content=$work/diagnostic.qmd
    ref=$work/reference.bgra
    "$work/write-fixture" "$content"
    witness "$content" --capture 5 "$ref"
    expect 0 'authored positive matched' "$content" --match "$ref" 5 5 8 0

    cp "$ref" "$work/perturbed.bgra"
    byte=$(od -An -tu1 -N1 "$ref" | tr -d ' ')
    printf '%b' "\\0$(printf '%o' $((byte ^ 1)))" |
        dd of="$work/perturbed.bgra" bs=1 count=1 conv=notrunc 2>/dev/null
    expect 1 'perturbed reference refused' "$content" --match "$work/perturbed.bgra" 5 5 8 0
    expect 2 'frame cap refused' "$content" --match "$ref" 5 5 1790 0
    expect 2 'window refused' "$content" --match "$ref" 5 9 8 0
    dd if="$ref" of="$work/short.bgra" bs=1024 count=1 2>/dev/null
    expect 2 'short reference refused' "$content" --match "$work/short.bgra" 5 5 8 0
    dd if=/dev/zero of="$work/blank.bgra" bs=1024 count=336 2>/dev/null
    expect 2 'single-colour reference refused' "$content" --match "$work/blank.bgra" 5 5 8 0
    ;;
*)
    read -r first last < "$2/$3.window"
    status=0
    witness "$1" --match "$2/$3.bgra" "$first" "$last" "$4" "$5" || status=$?
    exit "$status"
    ;;
esac
