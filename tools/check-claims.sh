#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The five public claim surfaces must carry one claim story: the game's own
# music and effects play; the level was measured against pinned MAME at matched
# frontend gain; play is qualified to at least three emulated minutes with no
# fault; this preview is published. A stale "no game sound", "past 30
# emulated seconds", recorded-listen, retail-only-gain or not-published line
# fails, and a missing required fact fails. tools/check.sh runs this beside the
# public-tree, release-gate and licence checks.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
cd "$root"

surfaces='README.md docs/retail-admission.md docs/preview-install.md packaging/quartermuncher_libretro.info tools/preview-linux.sh'
stale_phrases='no game sound
past 30 emulated seconds
listen has been recorded
retail-only gain
not published'
required_facts='at least three emulated minutes
with no fault
music and effects
matched frontend gain
against pinned MAME
published'

failed=0

# normalized FILE: one whitespace-collapsed line, so a phrase split across a
# line break is still found.
normalized()
{
    tr '\n' ' ' < "$1" | tr -s '[:space:]' ' '
}

# require FILE FACT: report a missing fact once.
require()
{
    case $2 in
        *"$3"*) ;;
        *)
            printf '%s\n' "claim check: $1 is missing \"$3\"" >&2
            failed=1
            ;;
    esac
}

# shellcheck disable=SC2086 # the surface list is intentionally word-split.
for file in $surfaces; do
    if [ ! -f "$file" ]; then
        printf '%s\n' "claim check: missing surface $file" >&2
        failed=1
        continue
    fi
    text=$(normalized "$file")
    old_ifs=$IFS
    IFS='
'
    for phrase in $stale_phrases; do
        case $text in
            *"$phrase"*)
                printf '%s\n' "claim check: $file still says \"$phrase\"" >&2
                failed=1
                ;;
        esac
    done
    for fact in $required_facts; do
        require "$file" "$text" "$fact"
    done
    IFS=$old_ifs
done

# README carries the source release status as well as the shared facts.
if [ -f README.md ]; then
    require README.md "$(normalized README.md)" 'published prereleases'
fi

# The install guide names both DOC-03 procedures.
if [ -f docs/preview-install.md ]; then
    text=$(normalized docs/preview-install.md)
    require docs/preview-install.md "$text" 'Matched-gain re-listen'
    require docs/preview-install.md "$text" 'Owner hand-play'
fi

if [ "$failed" -ne 0 ]; then
    exit 1
fi
printf '%s\n' 'claim story consistent'
