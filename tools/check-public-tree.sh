#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

root=$(git rev-parse --show-toplevel)
cd "$root"

case "${1:-}" in
    --index) [ "$#" -eq 1 ] ;;
    --history)
        [ "$#" -eq 2 ]
        revision=$(git rev-parse --verify --end-of-options "$2^{commit}")
        if [ "$(git rev-parse --is-shallow-repository)" != false ]; then
            printf '%s\n' 'The public history check requires a full checkout.' >&2
            exit 1
        fi
        ;;
    *) printf '%s\n' "Usage: $0 --index | --history <commit>" >&2; exit 2 ;;
esac

set -- "$@" ':(top,icase).planning' ':(top,icase).local' ':(top,icase).gsd'
mode=$1
shift
if [ "$mode" = --index ]; then
    blocked=$(git ls-files -- "$@")
else
    shift
    blocked=$(git log --full-history -1 --format=%H "$revision" -- "$@")
fi

if [ -n "$blocked" ]; then
    printf '%s\n' 'Public Git contains a reserved private path (.planning, .local or .gsd).' >&2
    exit 1
fi

# Prepared sets and ROM archives are owner media. An ignore rule can be forced
# past, so both the index and history are checked for the suffixes.
set -- ':(top,icase)*.qmff' ':(top,icase)*.zip' ':(top,icase)*.7z' \
    ':(top,icase)*.rar' ':(top,icase)*.chd'
if [ "$mode" = --index ]; then
    media=$(git ls-files -- "$@")
else
    media=$(git log --full-history -1 --format=%H "$revision" -- "$@")
fi
if [ -n "$media" ]; then
    printf '%s\n' 'Public Git contains a prepared set or ROM archive (.qmff, .zip, .7z, .rar or .chd).' >&2
    exit 1
fi

# A home directory in a tracked text file names a machine account. A URL path
# such as example.org/home/ follows a name character, so it does not match.
if [ "$mode" = --index ]; then
    status=0
    named=$(git grep --cached -I -l -E '(^|[^A-Za-z0-9._-])/(Users|home)/[A-Za-z0-9_]') || status=$?
    if [ "$status" -ne 1 ]; then
        [ "$status" -eq 0 ] || exit 1
        printf '%s\n' 'Tracked files contain a home directory path:' "$named" >&2
        exit 1
    fi
else
    # A path committed and later removed still lives in history, so the added
    # lines of the revision are scanned too, not only the current tree.
    status=0
    named=$(git log --full-history -p --format= "$revision" |
        LC_ALL=C grep -E '^\+[^+].*(^|[^A-Za-z0-9._-])/(Users|home)/[A-Za-z0-9_]') || status=$?
    if [ "$status" -ne 1 ]; then
        [ "$status" -eq 0 ] || exit 1
        printf '%s\n' 'Public Git history contains a home directory path:' "$named" >&2
        exit 1
    fi
fi
