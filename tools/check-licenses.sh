#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The manifest lists every tracked file under vendor/ except vendor/SPDX.txt
# itself, exactly once; an entry naming the manifest is refused. This audit
# checks that set equality and the allowed identifiers. tools/check.sh calls it
# after tools/check-release-gate.sh.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-licenses.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

usage()
{
    printf '%s\n' "Usage: $0 [--manifest FILE]" >&2
    exit 2
}

manifest=$root/vendor/SPDX.txt
case "${1:-}" in
    '') ;;
    --manifest)
        [ "$#" -eq 2 ] || usage
        manifest=$2
        ;;
    *) usage ;;
esac

# The tracked vendor set, without the manifest itself.
git -C "$root" ls-files -- vendor | grep -vx 'vendor/SPDX.txt' | LC_ALL=C sort > "$work/tracked"

# Manifest data lines skip comments and blank lines.
awk '!/^[[:space:]]*#/ && NF > 0 { print $1 }' "$manifest" | LC_ALL=C sort > "$work/manifest-paths"
awk '!/^[[:space:]]*#/ && NF > 0 && $1 ~ /^vendor\// { print $1 }' "$manifest" | LC_ALL=C sort > "$work/manifest-vendor"

if grep -qx 'vendor/SPDX.txt' "$work/manifest-paths"; then
    printf '%s\n' 'The manifest names itself, and an entry for vendor/SPDX.txt is refused.' >&2
    exit 1
fi

duplicates=$(LC_ALL=C uniq -d "$work/manifest-paths")
if [ -n "$duplicates" ]; then
    first=$(printf '%s\n' "$duplicates" | sed -n '1p')
    printf 'The manifest lists %s more than once.\n' "$first" >&2
    exit 1
fi

missing=$(LC_ALL=C comm -23 "$work/tracked" "$work/manifest-vendor")
if [ -n "$missing" ]; then
    first=$(printf '%s\n' "$missing" | sed -n '1p')
    printf 'The manifest is missing the tracked vendored file %s.\n' "$first" >&2
    exit 1
fi

extra=$(LC_ALL=C comm -13 "$work/tracked" "$work/manifest-vendor")
if [ -n "$extra" ]; then
    first=$(printf '%s\n' "$extra" | sed -n '1p')
    printf 'The manifest lists %s, which is not a tracked vendored file.\n' "$first" >&2
    exit 1
fi

while IFS= read -r path; do
    [ -n "$path" ] || continue
    if [ ! -f "$root/$path" ]; then
        printf 'The manifest path %s is not present.\n' "$path" >&2
        exit 1
    fi
    if ! git -C "$root" ls-files --error-unmatch -- "$path" > /dev/null 2>&1; then
        printf 'The manifest path %s is not tracked.\n' "$path" >&2
        exit 1
    fi
done < "$work/manifest-paths"

bad_id=$(awk '!/^[[:space:]]*#/ && NF > 0 && $2 != "Apache-2.0" && $2 != "MIT" { print $2; exit }' "$manifest")
if [ -n "$bad_id" ]; then
    printf 'The manifest identifier %s is not allowed.\n' "$bad_id" >&2
    exit 1
fi

# Every tracked shipped source file must appear in the manifest.
git -C "$root" ls-files -- 'src/*.c' | LC_ALL=C sort > "$work/tracked-src"
awk '!/^[[:space:]]*#/ && NF > 0 && $1 ~ /^src\/.*\.c$/ { print $1 }' "$manifest" | LC_ALL=C sort > "$work/manifest-src"
missing_src=$(LC_ALL=C comm -23 "$work/tracked-src" "$work/manifest-src")
if [ -n "$missing_src" ]; then
    first=$(printf '%s\n' "$missing_src" | sed -n '1p')
    printf 'The manifest is missing the tracked source file %s.\n' "$first" >&2
    exit 1
fi

# Every project source, test and tool file carries its SPDX header: line 1 for
# C and header files, line 2 for shell scripts under their shebang.
git -C "$root" ls-files -- 'src/*.c' 'src/*.h' 'tests/*.c' 'tests/*.h' 'tools/*.c' | LC_ALL=C sort > "$work/c-files"
while IFS= read -r file; do
    [ -n "$file" ] || continue
    if ! sed -n '1p' "$root/$file" | grep -q 'SPDX-License-Identifier'; then
        printf 'The source file %s is missing its SPDX header.\n' "$file" >&2
        exit 1
    fi
done < "$work/c-files"

git -C "$root" ls-files -- 'tools/*.sh' | LC_ALL=C sort > "$work/sh-files"
while IFS= read -r file; do
    [ -n "$file" ] || continue
    if [ "$(sed -n '2p' "$root/$file")" != '# SPDX-License-Identifier: Apache-2.0' ]; then
        printf 'The script %s is missing its SPDX header.\n' "$file" >&2
        exit 1
    fi
done < "$work/sh-files"

awk '!/^[[:space:]]*#/ && NF > 0 { print $3 }' "$manifest" | LC_ALL=C sort -u > "$work/notices"
while IFS= read -r notice; do
    [ -n "$notice" ] || continue
    if [ ! -f "$root/$notice" ]; then
        printf 'The manifest notice path %s is not present.\n' "$notice" >&2
        exit 1
    fi
    if ! git -C "$root" ls-files --error-unmatch -- "$notice" > /dev/null 2>&1; then
        printf 'The manifest notice path %s is not tracked.\n' "$notice" >&2
        exit 1
    fi
done < "$work/notices"

printf '%s\n' 'license audit passed'
