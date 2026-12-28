#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The five public claim surfaces must carry one claim story: the game's own
# music and effects play; the level was measured against pinned MAME at matched
# frontend gain; play is qualified to at least three emulated minutes with no
# fault; this preview is published; the QuarterMuncher ES-DE entry counts as
# verified only as the release notes record. A stale "no game sound", "past 30
# emulated seconds", recorded-listen, retail-only-gain or not-published line
# fails, and a missing required fact fails. The version is the core info's
# display_version: a stale or second preview version on a surface, or a version
# line Release Please cannot rewrite, fails. tools/check.sh runs this beside the
# public-tree, release-gate and licence checks.
set -eu
# Matching must not follow the caller's locale.
export LC_ALL=C

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
cd "$root"
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-claims.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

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
published
QuarterMuncher ES-DE entry'
# The markdown surfaces Release Please rewrites line by line.
marked='README.md docs/retail-admission.md docs/preview-install.md'
config=release-please-config.json
builder=tools/preview-linux.sh
# The two DOC-03 procedures are maintainer work, so they are recorded in the
# maintainer workflow and not in the guide that ships as INSTALL.md.
procedures=docs/maintainer-workflow.md
preview_token='[0-9]+\.[0-9]+\.[0-9]+-preview\.[0-9]+'
version=$(sed -n 's/^display_version = "\(.*\)"$/\1/p' packaging/quartermuncher_libretro.info)
if [ -z "$version" ]; then
    printf '%s\n' 'claim check: the core info has no display_version' >&2
    exit 1
fi
version_re=$(printf '%s' "$version" | sed 's/\./\\./g')

failed=0

# normalized FILE: one whitespace-collapsed line, so a phrase split across a
# line break is still found.
normalized()
{
    tr '\n' ' ' < "$1" | tr -s '[:space:]' ' '
}

# has_fact TEXT FACT: the normalized surface text carries the fact.
has_fact()
{
    case $1 in
        *"$2"*) return 0 ;;
    esac
    return 1
}

# require FILE TEXT FACT: report a missing fact once.
require()
{
    has_fact "$2" "$3" || {
        printf '%s\n' "claim check: $1 is missing \"$3\"" >&2
        failed=1
    }
}

# version_ok FILE: the surface names the current version.
version_ok()
{
    grep -qF -- "$version" "$1"
}

# other_version_ok FILE: no preview version other than the current one.
other_version_ok()
{
    ! grep -oE "$preview_token" "$1" | grep -qvxF -- "$version"
}

# annotation_ok FILE: Release Please rewrites the first version on an annotated
# line, so a line naming a preview version is annotated, holds that one version
# only, and does not run it into a character the updater would consume.
annotation_ok()
{
    grep -E "$preview_token" "$1" > "$work/lines" || return 0
    while IFS= read -r line; do
        case $line in
            *x-release-please-version*) ;;
            *) return 1 ;;
        esac
        [ "$(printf '%s\n' "$line" | grep -oE '[0-9]+\.[0-9]+\.[0-9]+' | grep -c .)" -eq 1 ] ||
            return 1
        if printf '%s\n' "$line" | grep -qE "${version_re}[.A-Za-z0-9_]"; then
            return 1
        fi
    done < "$work/lines"
}

# extra_files_ok CONFIG: Release Please is told to rewrite each of them.
extra_files_ok()
{
    for marked_file in $marked; do
        grep -qF "{\"type\": \"generic\", \"path\": \"$marked_file\"}" "$1" || return 1
    done
}

# build_version_ok BUILDER: the packaged BUILD.txt records the version.
build_version_ok()
{
    grep -qxF "    printf 'Version %s\\n' \"\$version\"" "$1"
}

# procedures_ok FILE: both DOC-03 procedures are documented.
procedures_ok()
{
    grep -qx '### Matched-gain re-listen' "$1" && grep -qx '### Owner hand-play' "$1"
}

# report RULE SUBJECT: one failed rule.
report()
{
    printf '%s\n' "claim check: $2 fails the $1 rule for $version" >&2
    failed=1
}

# control RULE PREDICATE FILE: the planted copy must be refused.
control()
{
    if "$2" "$3"; then
        printf '%s\n' "claim check: the $1 rule accepted a planted defect" >&2
        exit 1
    fi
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
    other_version_ok "$file" || report other-version "$file"
done

for file in $marked; do
    [ -f "$file" ] || continue
    version_ok "$file" || report version "$file"
    annotation_ok "$file" || report annotation "$file"
done
extra_files_ok "$config" || report extra-files "$config"
build_version_ok "$builder" || report build-version "$builder"

# README carries the source release status as well as the shared facts.
if [ -f README.md ]; then
    require README.md "$(normalized README.md)" 'published prereleases'
fi

procedures_ok "$procedures" || report procedures "$procedures"

if [ "$failed" -ne 0 ]; then
    exit 1
fi

# Planted controls: each new rule refuses a copy that passed with one defect.
sed "s/$version_re/removed/g" README.md > "$work/version.md"
control version version_ok "$work/version.md"
printf '%s\n' 'refused version'
{ cat docs/preview-install.md; printf '%s\n' 'Also 9.9.9-preview.9 here'; } > "$work/other.md"
control other-version other_version_ok "$work/other.md"
printf '%s\n' 'refused other-version'
sed 's/x-release-please-version//' README.md > "$work/unmarked.md"
control annotation annotation_ok "$work/unmarked.md"
sed 's/x-release-please-version/x-release-please-version 1.2.3/' README.md > "$work/two.md"
control annotation annotation_ok "$work/two.md"
sed "s/$version_re/$version./" README.md > "$work/period.md"
control annotation annotation_ok "$work/period.md"
printf '%s\n' 'refused annotation'
grep -vF '"path": "docs/preview-install.md"' "$config" > "$work/config.json"
control extra-files extra_files_ok "$work/config.json"
printf '%s\n' 'refused extra-files'
grep -vF "printf 'Version" "$builder" > "$work/builder.sh"
control build-version build_version_ok "$work/builder.sh"
printf '%s\n' 'refused build-version'
grep -vx '### Owner hand-play' "$procedures" > "$work/procedures.md"
control procedures procedures_ok "$work/procedures.md"
printf '%s\n' 'refused procedures'
text=$(normalized README.md | sed 's/QuarterMuncher ES-DE entry/QuarterMuncher entry/g')
if has_fact "$text" 'QuarterMuncher ES-DE entry'; then
    printf '%s\n' 'claim check: the shipped-route rule accepted a planted defect' >&2
    exit 1
fi
printf '%s\n' 'refused shipped-route'
printf '%s\n' 'claim story consistent'
