#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)

if ! command -v python3 >/dev/null 2>&1; then
    for argument in "$@"; do
        if [ "$argument" = "--self-test" ]; then
            printf '%s\n' 'validate-set skipped: python3 absent'
            exit 0
        fi
    done
    printf '%s\n' 'validate-set refused: python3 absent' >&2
    exit 2
fi

exec python3 "$root/tools/validate-set.py" "$@"
