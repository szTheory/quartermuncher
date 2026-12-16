#!/bin/sh
set -eu
cd "$(git rev-parse --show-toplevel)"
tools/check-public-tree.sh --index
tools/check-public-tree.sh --history HEAD

source_root=$PWD
preview_output=${QM_CHECK_PREVIEW_DIR:-}
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-check.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
cd "$work"

compiler=${CC:-cc}
set -- -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror
if [ "${QM_CHECK_SANITIZE:-0}" = 1 ]; then
    set -- "$@" -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
fi
set -- "$@" -I"$source_root/include"
"$compiler" "$@" -I"$source_root/vendor/libretro" -fsyntax-only "$source_root/src/qm_libretro.c"
"$compiler" "$@" -I"$source_root/tests" -fsyntax-only "$source_root/tools/write-preview-fixture.c"
"$compiler" "$@" -I"$source_root/vendor/libretro" -fsyntax-only "$source_root/tests/test_installed_core.c"
"$compiler" "$@" -c "$source_root/src/qm_machine.c" "$source_root/src/qm_media.c" "$source_root/src/qm_video.c" "$source_root/src/qm_sound.c"
"$compiler" "$@" -I"$source_root/src" qm_machine.o qm_media.o qm_video.o qm_sound.o "$source_root/tests/test_phase1.c" -o test-phase1
"$compiler" "$@" qm_machine.o qm_media.o qm_video.o qm_sound.o "$source_root/tests/test_phase1_consumer.c" -o test-consumer
./test-phase1
./test-consumer
"$compiler" "$@" qm_machine.o qm_media.o qm_video.o qm_sound.o "$source_root/tests/test_phase2.c" -o test-interactive
./test-interactive

if [ "${QM_CHECK_ANALYZE:-0}" = 1 ]; then
    "$compiler" "$@" --analyze -Xanalyzer -analyzer-werror \
        "$source_root/src/qm_machine.c" "$source_root/src/qm_media.c" "$source_root/src/qm_video.c" "$source_root/src/qm_sound.c"
fi

if [ -n "$preview_output" ]; then
    cd "$source_root"
    tools/preview-linux.sh "$preview_output"
fi
