#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The manifest lists every tracked file under vendor/ except vendor/SPDX.txt
# itself, exactly once; an entry naming the manifest is refused. This audit
# checks that set equality, the allowed identifiers and every source SPDX
# header. tools/check.sh calls it after tools/check-release-gate.sh. It also
# requires the shipped notices to attribute what qm_oki.c reproduces from MAME.
# The --module mode checks a built Linux module's dynamic dependencies and
# exports. no GPL or LGPL is a property of the input set and the link line;
# a search of the built binary for licence strings is not the proof.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-licenses.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

usage()
{
    printf '%s\n' "Usage: $0 [--manifest FILE] [--module PATH]" >&2
    exit 2
}

manifest=$root/vendor/SPDX.txt
mode=audit
module=
case "${1:-}" in
    '') ;;
    --manifest)
        [ "$#" -eq 2 ] || usage
        manifest=$2
        ;;
    --module)
        [ "$#" -eq 2 ] || usage
        mode=module
        module=$2
        ;;
    *) usage ;;
esac

# On a non-Linux host there is no built module to inspect.
if [ "$mode" = module ]; then
    if [ "$(uname -s)" != Linux ]; then
        printf '%s\n' 'module check skipped: not Linux'
        exit 0
    fi
    if [ ! -f "$module" ]; then
        printf '%s\n' 'The module path is not a regular file.' >&2
        exit 1
    fi
    if ! ldd "$module" > "$work/ldd" 2>&1; then
        printf '%s\n' 'The module dependencies could not be read.' >&2
        exit 1
    fi
    awk '{ name=$1; if ($2 == "=>") name=$3; sub(/.*\//, "", name); print name }' "$work/ldd" |
        LC_ALL=C sort -u > "$work/deps"
    while IFS= read -r dep; do
        [ -n "$dep" ] || continue
        case "$dep" in
            libc.so.6 | libm.so.6 | libgcc_s.so.1 | ld-linux-x86-64.so.2 | linux-vdso.so.1) ;;
            *)
                printf 'The module depends on %s, which is not an allowed system library.\n' "$dep" >&2
                exit 1
                ;;
        esac
    done < "$work/deps"
    if ! nm -D --defined-only "$module" > "$work/nm" 2>&1; then
        printf '%s\n' 'The module symbols could not be read.' >&2
        exit 1
    fi
    awk '{ print $3 }' "$work/nm" | LC_ALL=C sort -u > "$work/symbols"
    while IFS= read -r symbol; do
        [ -n "$symbol" ] || continue
        case "$symbol" in
            retro_* | _init | _fini) ;;
            *)
                printf 'The module exports %s, which is outside the retro_ set.\n' "$symbol" >&2
                exit 1
                ;;
        esac
    done < "$work/symbols"
    printf '%s\n' 'module license check passed'
    exit 0
fi

# The tracked vendor set, without the manifest itself.
git -C "$root" ls-files -- vendor | grep -vx 'vendor/SPDX.txt' | LC_ALL=C sort > "$work/tracked"

# Manifest data lines skip comments and blank lines.
awk '!/^[[:space:]]*#/ && NF > 0 { print $1 }' "$manifest" | LC_ALL=C sort > "$work/manifest-paths"
awk '!/^[[:space:]]*#/ && NF > 0 && $1 ~ /^vendor\// { print $1 }' "$manifest" | LC_ALL=C sort > "$work/manifest-vendor"

# Every data line must carry exactly three non-empty columns before any value is
# read: a path-only or two-column line would make the scans below read an empty
# field and stop checking the lines after it. This runs before the set checks so
# a malformed line is reported as malformed, not as a duplicate or a stray path.
bad_shape=$(awk '!/^[[:space:]]*#/ && NF > 0 && NF != 3 { print NR; exit }' "$manifest")
if [ -n "$bad_shape" ]; then
    printf 'The manifest line %s does not carry a path, an identifier and a notice.\n' "$bad_shape" >&2
    exit 1
fi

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

# notices_ok FILE: both MAME files and the BSD redistribution clause are there.
notices_ok()
{
    grep -qF 'okim6295.cpp' "$1" && grep -qF 'okiadpcm.cpp' "$1" &&
        grep -qF 'Redistribution and use in source and binary forms' "$1"
}
notices_ok "$root/THIRD-PARTY-NOTICES.md" || {
    printf '%s\n' 'The notices do not attribute what qm_oki.c reproduces from MAME.' >&2
    exit 1
}
grep -vF 'Redistribution and use in source and binary forms' "$root/THIRD-PARTY-NOTICES.md" \
    > "$work/notices-without-licence"
if notices_ok "$work/notices-without-licence"; then
    printf '%s\n' 'The notices rule accepted notices with no licence text.' >&2
    exit 1
fi

printf '%s\n' 'license audit passed'
