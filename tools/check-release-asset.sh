#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Check one release archive offline: as a candidate before it is hand-played,
# and as a published asset after it. Every failed rule is named, so one run
# reports them all. The expected version is the checkout's display_version.
# The archive is untrusted, so its member list is judged before anything is
# extracted. Output holds no host path.
set -eu
# Sorting and matching must not follow the caller's locale.
export LC_ALL=C
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
self=$root/tools/check-release-asset.sh
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-asset.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

payload='BUILD.txt INSTALL.md LICENSE THIRD-PARTY-NOTICES.md libretro.h z80-LICENSE
es_systems.xml quartermuncher-diagnostic.qmd quartermuncher.cfg quartermuncher_libretro.info quartermuncher_libretro.so'
version=$(sed -n 's/^display_version = "\(.*\)"$/\1/p' "$root/packaging/quartermuncher_libretro.info")

# bsdtar on macOS folds "._" members into file attributes and lists neither
# them nor their bytes, so it is told to treat them as the members they are.
literal=
if tar --version 2> /dev/null | grep -q bsdtar; then
    literal='--options=!mac-ext'
fi

# read_tar ARGS...: tar, reading every member as stored.
read_tar()
{
    tar ${literal:+"$literal"} "$@"
}

usage()
{
    printf '%s\n' 'Usage: tools/check-release-asset.sh candidate ARCHIVE REVISION' \
        '       tools/check-release-asset.sh published ARCHIVE REVISION SHA256' \
        '       tools/check-release-asset.sh --self-test' \
        '       tools/check-release-asset.sh fixture DIRECTORY REVISION' >&2
    exit 2
}

# sha256: the hex digest of standard input.
sha256()
{
    if command -v sha256sum > /dev/null 2>&1; then
        sha256sum | cut -d' ' -f1
    else
        shasum -a 256 | cut -d' ' -f1
    fi
}

# hash_members DIR: one "digest  name" manifest line per payload member, from
# one process. Windows builds mark binary input with "*", which is dropped.
hash_members()
{
    (
        cd "$1"
        if command -v sha256sum > /dev/null 2>&1; then
            # shellcheck disable=SC2086 # One word per member name.
            sha256sum $payload
        else
            # shellcheck disable=SC2086 # One word per member name.
            shasum -a 256 $payload
        fi
    ) | sed 's/ \*/  /'
}

refuse()
{
    printf 'asset check refused: %s\n' "$1" >&2
    failed=1
}

# member_path_ok LISTING: no member is absolute or climbs out with "..".
member_path_ok()
{
    ! grep -qE '^/|(^|/)\.\.(/|$)' "$1"
}

# member_type_ok VERBOSE_LISTING: regular files only. A link member could reach
# outside the directory it is extracted into.
member_type_ok()
{
    ! grep -qv '^-' "$1"
}

# payload_ok DIR: PAYLOAD.SHA256 lists the payload names and nothing else, and
# every digest matches the extracted bytes.
payload_ok()
{
    for member in $payload; do
        [ -f "$1/$member" ] || return 1
    done
    hash_members "$1" | sort -k 2 > "$1.manifest"
    [ -f "$1/PAYLOAD.SHA256" ] && sort -k 2 "$1/PAYLOAD.SHA256" | cmp -s - "$1.manifest"
}

info_published_ok()
{
    grep -qF 'This preview is published.' "$1/quartermuncher_libretro.info" 2> /dev/null &&
        ! grep -qF 'not published' "$1/quartermuncher_libretro.info"
}

# version_ok DIR: the core info, the shipped guide and the build receipt all
# name the expected version, and the guide names no other preview.
version_ok()
{
    [ -n "$version" ] &&
        grep -qxF "display_version = \"$version\"" "$1/quartermuncher_libretro.info" 2> /dev/null &&
        grep -qF -- "$version" "$1/INSTALL.md" 2> /dev/null &&
        ! grep -oE '[0-9]+\.[0-9]+\.[0-9]+-preview\.[0-9]+' "$1/INSTALL.md" |
            grep -qvxF -- "$version" &&
        grep -qxF "Version $version" "$1/BUILD.txt" 2> /dev/null
}

# build_line_ok DIR LINE: BUILD.txt carries exactly this line.
build_line_ok()
{
    grep -qxF -- "$2" "$1/BUILD.txt" 2> /dev/null
}

# media_ok DIR: no file is a prepared set or a ROM archive by content, and the
# one bundle that ships is the authored diagnostic.
media_ok()
{
    # QMFF, the three zip signatures and 7z.
    find "$1" -type f -exec sh -c '
        for file do
            # The six leading bytes as separate words, joined without a process.
            set -- "$file" $(od -An -tx1 -N6 "$file")
            case $2$3$4$5$6$7 in
                514d4646* | 504b0304* | 504b0506* | 504b0708* | 377abcaf271c) exit 1 ;;
            esac
        done' sh {} + &&
        [ "$(od -An -tx1 -N4 "$1/quartermuncher-diagnostic.qmd" 2> /dev/null |
            tr -d ' \n')" = 514d4430 ]
}

# check MODE ARCHIVE REVISION [SHA256]
check()
{
    mode=$1
    archive=$2
    revision=$3
    expected_digest=${4:-}
    failed=0
    [ -f "$archive" ] || {
        printf '%s\n' 'asset check: the archive is not a readable file' >&2
        exit 2
    }
    # Work on a private copy, so the bytes that were checked are the bytes used.
    copy=$work/archive
    cp -- "$archive" "$copy"
    digest=$(sha256 < "$copy")
    if [ ! -f "$archive.sha256" ] ||
        [ "$(cat "$archive.sha256")" != "$digest  $(basename -- "$archive")" ]; then
        refuse checksum
    fi
    if [ "$mode" = published ] && [ "$digest" != "$expected_digest" ]; then
        refuse digest
    fi

    unpack=1
    if read_tar -tzf - < "$copy" > "$work/names" 2> /dev/null &&
        read_tar -tvzf - < "$copy" > "$work/types" 2> /dev/null; then
        member_path_ok "$work/names" || { refuse member-path; unpack=0; }
        member_type_ok "$work/types" || { refuse member-type; unpack=0; }
        # shellcheck disable=SC2086 # One word per member name.
        printf '%s\n' $payload PAYLOAD.SHA256 | sort > "$work/expected-members"
        sort "$work/names" | cmp -s - "$work/expected-members" || refuse members
    else
        refuse members
        unpack=0
    fi

    if [ "$unpack" -eq 1 ]; then
        stage=$work/stage
        mkdir "$stage"
        if read_tar -xzf - -C "$stage" < "$copy" 2> /dev/null; then
            payload_ok "$stage" || refuse payload
            info_published_ok "$stage" || refuse info-published
            version_ok "$stage" || refuse version
            build_line_ok "$stage" "Source revision $revision" || refuse build-revision
            build_line_ok "$stage" 'Source tree clean' || refuse build-tree
            build_line_ok "$stage" 'Scope: this preview is published' || refuse build-scope
            media_ok "$stage" || refuse media
        else
            refuse payload
        fi
    fi

    [ "$failed" -eq 0 ] || return 1
    printf 'release asset check passed: mode=%s version=%s revision=%s archive-sha256=%s\n' \
        "$mode" "$version" "$revision" "$digest"
}

# plant NAME: a fresh copy of the good stage, ready to be damaged.
plant()
{
    planted=$work/$1
    cp -R "$work/good" "$planted"
}

# seal NAME: write the stage's payload manifest.
seal()
{
    hash_members "$work/$1" > "$work/$1/PAYLOAD.SHA256"
}

# pack NAME [EXTRA...]: the sealed stage as NAME.tar.gz with its checksum. Extra
# members go first, where an attribute member precedes the file it describes.
pack()
{
    packed=$1
    shift
    (
        cd "$work/$packed"
        # No attribute members of the host's own, and no path for tar to parse.
        # shellcheck disable=SC2086 # One word per member name.
        COPYFILE_DISABLE=1 tar -czf - "$@" $payload PAYLOAD.SHA256 > "$work/$packed.tar.gz"
    )
    printf '%s  %s\n' "$(sha256 < "$work/$packed.tar.gz")" "$packed.tar.gz" \
        > "$work/$packed.tar.gz.sha256"
}

# expect RULES DEFECT ARGS...: the check exits 1 and names exactly RULES.
expect()
{
    rules=$1
    defect=$2
    shift 2
    status=0
    "$self" "$@" > "$work/out" 2>&1 || status=$?
    named=$(sed -n 's/^asset check refused: //p' "$work/out" | tr '\n' ' ')
    if [ "$status" -ne 1 ] || [ "$named" != "$rules " ]; then
        cat "$work/out" >&2
        printf 'release asset self-test: %s: expected %s\n' "$defect" "$rules" >&2
        exit 1
    fi
    printf 'refused %s: %s\n' "$rules" "$defect"
}

# make_good REVISION: an authored archive of this checkout that passes every
# rule, packed as good.tar.gz.
make_good()
{
    good=$work/good
    mkdir "$good"
    cp "$root/LICENSE" "$root/THIRD-PARTY-NOTICES.md" "$root/vendor/libretro/libretro.h" \
        "$root/packaging/es_systems.xml" "$root/packaging/quartermuncher.cfg" \
        "$root/packaging/quartermuncher_libretro.info" "$good/"
    cp "$root/vendor/z80/LICENSE" "$good/z80-LICENSE"
    cp "$root/docs/preview-install.md" "$good/INSTALL.md"
    printf 'placeholder module\n' > "$good/quartermuncher_libretro.so"
    printf 'QMD0 placeholder\n' > "$good/quartermuncher-diagnostic.qmd"
    printf '%s\n' "Source revision $1" 'Source tree clean' "Version $version" \
        'Scope: this preview is published' > "$good/BUILD.txt"
    seal good
    pack good
}

# fixture DIRECTORY REVISION: the authored archive under its release name, so
# tools/release-draft.sh can test publication against the real rules.
fixture()
{
    make_good "$2"
    mkdir -p -- "$1"
    cp "$work/good.tar.gz" "$1/quartermuncher-linux-x86_64-preview.tar.gz"
    printf '%s  %s\n' "$(sha256 < "$work/good.tar.gz")" \
        quartermuncher-linux-x86_64-preview.tar.gz \
        > "$1/quartermuncher-linux-x86_64-preview.tar.gz.sha256"
}

self_test()
{
    [ -n "$version" ] || {
        printf '%s\n' 'release asset self-test: no display_version' >&2
        exit 1
    }
    rev=0123456789abcdef0123456789abcdef01234567
    zero=$(printf '%064d' 0)
    make_good "$rev"

    for mode in candidate published; do
        digest=
        [ "$mode" = candidate ] || digest=$(sha256 < "$work/good.tar.gz")
        "$self" "$mode" "$work/good.tar.gz" "$rev" ${digest:+"$digest"} > "$work/out" 2>&1 || {
            cat "$work/out" >&2
            printf 'release asset self-test: the good archive failed in %s mode\n' "$mode" >&2
            exit 1
        }
        printf 'accepted authored archive: %s\n' "$mode"
    done

    cp "$work/good.tar.gz" "$work/wrong.tar.gz"
    printf '%s  wrong.tar.gz\n' "$zero" > "$work/wrong.tar.gz.sha256"
    expect checksum 'another digest in the detached file' candidate "$work/wrong.tar.gz" "$rev"
    cp "$work/good.tar.gz" "$work/renamed.tar.gz"
    cp "$work/good.tar.gz.sha256" "$work/renamed.tar.gz.sha256"
    expect checksum 'detached file naming another archive' candidate "$work/renamed.tar.gz" "$rev"
    expect digest 'another published SHA-256' published "$work/good.tar.gz" "$rev" "$zero"

    # The path and type rules judge a listing, so no hostile archive is built.
    printf '%s\n' BUILD.txt > "$work/listing"
    member_path_ok "$work/listing" || exit 1
    for bad in /etc/passwd ../outside docs/../../outside; do
        printf '%s\n' BUILD.txt "$bad" > "$work/listing"
        if member_path_ok "$work/listing"; then
            printf 'release asset self-test: member-path accepted %s\n' "$bad" >&2
            exit 1
        fi
    done
    printf '%s\n' 'refused member-path: absolute and climbing names'
    printf '%s\n' '-rw-r--r-- 0 a' > "$work/listing"
    member_type_ok "$work/listing" || exit 1
    for bad in 'lrwxr-xr-x 0 l -> a' 'hrw-r--r-- 0 h link to a' 'drwxr-xr-x 0 d/'; do
        printf '%s\n' '-rw-r--r-- 0 a' "$bad" > "$work/listing"
        if member_type_ok "$work/listing"; then
            printf 'release asset self-test: member-type accepted %s\n' "$bad" >&2
            exit 1
        fi
    done
    printf '%s\n' 'refused member-type: symbolic link, hard link and directory lines'
    # A refused type stops before extraction: the unpublished info goes unread.
    plant type
    sed 's/This preview is published\./This preview is not published./' \
        "$good/quartermuncher_libretro.info" > "$planted/quartermuncher_libretro.info"
    mkdir "$planted/directory"
    seal type
    pack type directory
    expect 'member-type members' 'directory member, nothing extracted' \
        candidate "$work/type.tar.gz" "$rev"

    plant members
    printf 'extra\n' > "$planted/extra.txt"
    seal members
    pack members extra.txt
    expect members 'an extra member' candidate "$work/members.tar.gz" "$rev"
    plant hidden
    printf 'extra\n' > "$planted/._LICENSE"
    seal hidden
    pack hidden ._LICENSE
    expect members 'an attribute member that macOS tar would hide' \
        candidate "$work/hidden.tar.gz" "$rev"

    plant payload
    seal payload
    printf 'changed after sealing\n' >> "$planted/LICENSE"
    pack payload
    expect payload 'bytes changed after the manifest' candidate "$work/payload.tar.gz" "$rev"

    plant info
    sed 's/This preview is published\./This preview is not published./' \
        "$good/quartermuncher_libretro.info" > "$planted/quartermuncher_libretro.info"
    seal info
    pack info
    expect info-published 'unpublished core info' candidate "$work/info.tar.gz" "$rev"

    plant token
    printf 'Also 0.1.0-preview.0.\n' >> "$planted/INSTALL.md"
    seal token
    pack token
    expect version 'second preview version in the guide' candidate "$work/token.tar.gz" "$rev"
    plant receipt
    sed '/^Version /d' "$good/BUILD.txt" > "$planted/BUILD.txt"
    seal receipt
    pack receipt
    expect version 'build receipt without a version' candidate "$work/receipt.tar.gz" "$rev"
    plant stale
    sed 's/^display_version = .*/display_version = "9.9.9-preview.9"/' \
        "$good/quartermuncher_libretro.info" > "$planted/quartermuncher_libretro.info"
    seal stale
    pack stale
    expect version 'core info at another version' candidate "$work/stale.tar.gz" "$rev"

    expect build-revision 'another source revision' candidate "$work/good.tar.gz" \
        fedcba9876543210fedcba9876543210fedcba98

    plant tree
    sed 's/^Source tree clean$/Source tree modified; revision identifies the base checkout only/' \
        "$good/BUILD.txt" > "$planted/BUILD.txt"
    seal tree
    pack tree
    expect build-tree 'modified source tree' candidate "$work/tree.tar.gz" "$rev"

    plant scope
    sed '/^Scope: this preview is published$/d' "$good/BUILD.txt" > "$planted/BUILD.txt"
    seal scope
    pack scope
    expect build-scope 'no published scope' candidate "$work/scope.tar.gz" "$rev"

    plant bundle
    printf 'QMFF\001\000\000\000' > "$planted/LICENSE"
    seal bundle
    pack bundle
    expect media 'a prepared set under another name' candidate "$work/bundle.tar.gz" "$rev"
    plant zip
    printf 'PK\003\004' > "$planted/libretro.h"
    seal zip
    pack zip
    expect media 'a zip under another name' candidate "$work/zip.tar.gz" "$rev"
    plant sevenzip
    printf '\067\172\274\257\047\034' > "$planted/libretro.h"
    seal sevenzip
    pack sevenzip
    expect media 'a 7z under another name' candidate "$work/sevenzip.tar.gz" "$rev"
    plant diagnostic
    printf 'other bytes\n' > "$planted/quartermuncher-diagnostic.qmd"
    seal diagnostic
    pack diagnostic
    expect media 'a diagnostic that is not the authored format' \
        candidate "$work/diagnostic.tar.gz" "$rev"

    printf '%s\n' 'release asset self-test passed'
}

case ${1:-} in
    candidate)
        [ "$#" -eq 3 ] || usage
        check "$@"
        ;;
    published)
        [ "$#" -eq 4 ] || usage
        check "$@"
        ;;
    --self-test)
        [ "$#" -eq 1 ] || usage
        self_test
        ;;
    fixture)
        [ "$#" -eq 3 ] || usage
        fixture "$2" "$3"
        ;;
    *) usage ;;
esac
