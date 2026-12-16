#!/bin/sh
set -eu
cd "$(git rev-parse --show-toplevel)"
tools/check-public-tree.sh --index
tools/check-public-tree.sh --history HEAD

work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-check.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
"${CC:-cc}" -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror \
    -Iinclude src/qm_machine.c src/qm_media.c tests/test_phase1.c -o "$work/test-phase1"
"$work/test-phase1"
