#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-explore.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

compiler=${CC:-cc}
# Clang and GCC name the vendored Z80's implicit conversion warning differently,
# so the vendor-only exception follows the compiler that is running.
conversion_exceptions='-Wno-conversion -Wno-sign-conversion'
if "$compiler" --version 2>/dev/null | grep -q clang; then
    conversion_exceptions='-Wno-implicit-int-conversion -Wno-sign-conversion'
fi

build_runner()
{
    # shellcheck disable=SC2086 # conversion_exceptions is two fixed flags.
    "$compiler" -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror \
        -I"$root/include" -I"$root/src" -I"$root/vendor/z80" \
        $conversion_exceptions -c "$root/vendor/z80/z80.c" -o "$work/z80.o"
    "$compiler" -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror \
        -I"$root/include" -I"$root/src" -I"$root/vendor/z80" \
        "$root/tools/qm-explore-set.c" "$root/src/qm_ffight.c" "$root/src/qm_cpu.c" \
        "$root/src/qm_machine.c" "$root/src/qm_media.c" "$root/src/qm_video.c" \
        "$root/src/qm_sound.c" "$root/src/qm_sound_bus.c" "$root/src/qm_ym2151.c" \
        "$root/src/qm_oki.c" "$root/src/qm_resampler.c" \
        "$work/z80.o" -o "$work/qm-explore-set"
}

fail()
{
    printf 'cps1 explore self-test failed: %s\n' "$1" >&2
    exit 1
}

check_output()
{
    if grep -q '/' "$1"; then
        fail "$2 printed a path"
    fi
    if grep -Eq '^(step|mutant) ' "$1"; then
        fail "$2 printed an excluded marker"
    fi
}

usage()
{
    printf '%s\n' 'usage: explore-set.sh --set NAME --dir DIR [--manifest FILE] [--frames N] | --self-test' >&2
    exit 2
}

# Validate first, then compile and run. A failed validation never reaches a boot.
explore_set()
{
    set_name=$1
    directory=$2
    manifest=$3
    frames=$4

    if ! "$root/tools/validate-set.sh" --emit-paths "$directory" "$manifest" \
            > "$work/members" 2> "$work/validation"; then
        cat "$work/validation" >&2
        printf '%s\n' 'cps1 explore refused: set validation failed' >&2
        exit 2
    fi

    build_runner

    set -- "$work/qm-explore-set" --name "$set_name" --frames "$frames"
    tab=$(printf '\t')
    while IFS="$tab" read -r member_name member_path; do
        [ -n "$member_name" ] || continue
        set -- "$@" --member "$member_name=$member_path"
    done < "$work/members"
    "$@"
}

self_test()
{
    build_runner

    status=0
    "$work/qm-explore-set" > "$work/out" 2>&1 || status=$?
    [ "$status" -eq 2 ] || fail 'usage exit code'
    grep -q '^usage:' "$work/out" || fail 'usage line'
    check_output "$work/out" usage
    printf '%s\n' 'explore usage refused'

    status=0
    "$work/qm-explore-set" --name ffight --member "ff_36.11f=$work/absent" \
        > "$work/out" 2>&1 || status=$?
    [ "$status" -eq 2 ] || fail 'missing member exit code'
    check_output "$work/out" missing-member
    printf '%s\n' 'explore missing member refused'

    : > "$work/target"
    ln -s target "$work/link"
    status=0
    "$work/qm-explore-set" --name ffight --member "ff_36.11f=$work/link" \
        > "$work/out" 2>&1 || status=$?
    [ "$status" -eq 2 ] || fail 'symlink member exit code'
    check_output "$work/out" symlink-member
    printf '%s\n' 'explore symlink member refused'

    status=0
    "$work/qm-explore-set" --authored-control > "$work/out" 2>&1 || status=$?
    [ "$status" -eq 0 ] || fail 'authored control exit code'
    grep -q 'blocker=none' "$work/out" || fail 'authored control blocker'
    grep -q 'frames=600' "$work/out" || fail 'authored control frames'
    check_output "$work/out" authored-control
    printf '%s\n' 'explore authored control passed'

    if command -v python3 >/dev/null 2>&1; then
        "$root/tools/validate-set.sh" --write-authored-set \
            "$work/set26" "$work/set26.txt" 26
        "$root/tools/validate-set.sh" --emit-paths \
            "$work/set26" "$work/set26.txt" > "$work/members26"

        set -- "$work/qm-explore-set" --name authored
        tab=$(printf '\t')
        while IFS="$tab" read -r member_name member_path; do
            [ -n "$member_name" ] || continue
            set -- "$@" --member "$member_name=$member_path"
        done < "$work/members26"
        status=0
        "$@" > "$work/out" 2>&1 || status=$?
        [ "$status" -eq 1 ] || fail '26-member exit code'
        grep -q 'blocker=core-set-admission detail=count admitted=12' "$work/out" ||
            fail '26-member admission line'
        # An admission refusal must not borrow a boot or a screen claim.
        if grep -Eq 'blocker=none|screen=|frames=' "$work/out"; then
            fail '26-member admission claimed a boot'
        fi
        check_output "$work/out" 26-member
        printf '%s\n' 'explore 26-member admission refused'

        # A wrong-sized member is refused by the validate-then-run wrapper.
        "$root/tools/validate-set.sh" --write-authored-set \
            "$work/size" "$work/size.txt" 3
        printf 'x' >> "$work/size/authored-00.bin"
        status=0
        "$root/tools/explore-set.sh" --set authored --dir "$work/size" \
            --manifest "$work/size.txt" > "$work/out" 2>&1 || status=$?
        [ "$status" -eq 2 ] || fail 'wrong-sized set exit code'
        grep -q 'refused set-size' "$work/out" || fail 'wrong-sized case name'
        check_output "$work/out" wrong-sized-set
        printf '%s\n' 'explore wrong-sized set refused'
    else
        printf '%s\n' 'cps1 explore 26-member control skipped: python3 absent'
    fi

    printf '%s\n' 'explore self-test passed'
}

if [ $# -eq 0 ]; then
    usage
fi

case $1 in
    --self-test)
        [ $# -eq 1 ] || usage
        self_test
        ;;
    --set)
        set_name=
        directory=
        manifest=
        frames=600
        while [ $# -gt 0 ]; do
            case $1 in
                --set|--dir|--manifest|--frames)
                    option=$1
                    [ $# -ge 2 ] || usage
                    value=$2
                    case $option in
                        --set) set_name=$value ;;
                        --dir) directory=$value ;;
                        --manifest) manifest=$value ;;
                        --frames) frames=$value ;;
                    esac
                    shift 2
                    ;;
                *)
                    usage
                    ;;
            esac
        done
        [ -n "$set_name" ] && [ -n "$directory" ] || usage
        if [ -z "$manifest" ]; then
            manifest="$root/tools/cps1-sets/$set_name.txt"
        fi
        explore_set "$set_name" "$directory" "$manifest" "$frames"
        ;;
    *)
        usage
        ;;
esac
