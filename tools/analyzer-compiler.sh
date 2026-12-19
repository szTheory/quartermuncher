#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Select the analyzer conversion exceptions for the running compiler. The
# vendored Z80 is the only source analyzed with these flags, and only clang
# implements --analyze, so a non-clang compiler is refused by name instead of
# silently receiving a clang-only flag pair.
set -eu
if [ "$#" -ne 1 ]; then
    printf '%s\n' 'usage: analyzer-compiler.sh COMPILER' >&2
    exit 2
fi
if "$1" --version 2>/dev/null | grep -q clang; then
    printf '%s\n' '-Wno-implicit-int-conversion -Wno-sign-conversion'
    exit 0
fi
printf '%s\n' 'analyzer refused: --analyze requires clang' >&2
exit 1
