#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Act on one GitHub release by its ID. A lookup by tag omits drafts, so this
# lists every release, matches tag_name exactly and refuses two matches. A draft
# that holds an archive is never rebuilt or re-uploaded. Publication flips that
# draft only with the hand-played SHA-256, a session record that names it and
# the owner's verbatim answer, and deletion also needs the owner's answer.
set -eu
# Sorting and matching must not follow the caller's locale.
export LC_ALL=C
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
self=$root/tools/release-draft.sh
check=$root/tools/check-release-asset.sh
archive_name=quartermuncher-linux-x86_64-preview.tar.gz
tab=$(printf '\t')
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-release.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

usage()
{
    printf '%s\n' 'Usage: tools/release-draft.sh find TAG' \
        '       tools/release-draft.sh attach TAG REVISION ARCHIVE' \
        '       tools/release-draft.sh download ID DIRECTORY' \
        '       tools/release-draft.sh publish ID TAG REVISION SHA256 RECORD_FILE --owner OWNER_FILE' \
        '       tools/release-draft.sh delete ID TAG --owner OWNER_FILE' \
        '       tools/release-draft.sh --self-test' >&2
    exit 2
}

die()
{
    printf 'release draft refused: %s\n' "$*" >&2
    exit 1
}

# The arguments reach API paths and request fields, so their shapes are fixed.
tag_ok()
{
    case $1 in
        *[!0-9A-Za-z.-]*) return 1 ;;
        v[0-9]*) ;;
        *) return 1 ;;
    esac
}

id_ok()
{
    case $1 in
        '' | *[!0-9]*) return 1 ;;
    esac
}

# hex_ok TEXT LENGTH
hex_ok()
{
    [ "${#1}" -eq "$2" ] || return 1
    case $1 in
        *[!0-9a-f]*) return 1 ;;
    esac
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

repository()
{
    repo=${GITHUB_REPOSITORY:-}
    if [ -z "$repo" ]; then
        repo=$(gh repo view --json nameWithOwner --jq .nameWithOwner) ||
            die 'the repository could not be read'
    fi
    [ -n "$repo" ] || die 'no repository'
}

# find_release TAG: sets found to the one release with exactly this tag_name.
# Returns 3 when there is none. Two matches or a failed query end the script.
find_release()
{
    gh api --paginate "repos/$repo/releases?per_page=100" \
        --jq '.[] | [.id, .tag_name] | @tsv' > "$work/releases" ||
        die 'the release list could not be read'
    found=$(tag_name=$1 awk -F '\t' '$2 == ENVIRON["tag_name"] { print $1 }' "$work/releases") ||
        die 'the release list could not be matched'
    [ -n "$found" ] || return 3
    id_ok "$found" ||
        die "more than one release is named $1: $(printf '%s' "$found" | tr '\n' ' ')"
}

# load ID: the release's tag, draft flag, target and upload address.
load()
{
    gh api "repos/$repo/releases/$1" \
        --jq '[.tag_name, (.draft | tostring), .target_commitish, .upload_url] | @tsv' \
        > "$work/release" || die "release $1 could not be read"
    IFS=$tab read -r r_tag r_draft r_target r_upload < "$work/release" ||
        die "release $1 could not be read"
}

# list_assets ID: one "id name digest url" line per asset.
list_assets()
{
    gh api "repos/$repo/releases/$1" \
        --jq '.assets[] | [.id, .name, (.digest // "none"), .browser_download_url] | @tsv' \
        > "$work/assets" || die "the assets of release $1 could not be read"
}

# asset_field NAME COLUMN: one column of the listed asset with this name.
asset_field()
{
    asset_name=$1 awk -F '\t' -v column="$2" \
        '$2 == ENVIRON["asset_name"] { print $column }' "$work/assets"
}

# digest_matches NAME SHA256: the server's own digest of the stored asset.
digest_matches()
{
    [ "$(asset_field "$1" 3)" = "sha256:$2" ] ||
        die "the server digest of $1 is not sha256:$2"
}

# asset_name_ok NAME: a plain file name, so it cannot leave its directory.
asset_name_ok()
{
    case $1 in
        '' | .* | *[!0-9A-Za-z._-]*) return 1 ;;
    esac
}

# edit ID FIELD...: every edit names the tag and target again, because GitHub
# drops the tag of a draft that is edited without one. Uses tag and revision.
edit()
{
    edit_id=$1
    shift
    gh api --method PATCH "repos/$repo/releases/$edit_id" --silent \
        -f "tag_name=$tag" -f "target_commitish=$revision" "$@" ||
        die "release $edit_id could not be edited"
}

# download ID DIRECTORY: every asset, fetched by asset ID under its own name.
download()
{
    list_assets "$1"
    [ -s "$work/assets" ] || die "release $1 has no assets"
    mkdir -p -- "$2"
    while IFS=$tab read -r a_id a_name _rest; do
        asset_name_ok "$a_name" || die 'an asset name is not a plain file name'
        [ ! -e "$2/$a_name" ] || die "$a_name is already in the destination"
        gh api -H 'Accept: application/octet-stream' \
            "repos/$repo/releases/assets/$a_id" < /dev/null > "$2/$a_name" ||
            die "$a_name could not be downloaded"
    done < "$work/assets"
}

# owner_says FILE ANSWER: the file holds the owner's ANSWER on its own line and
# does not also answer the same question with no.
owner_says()
{
    [ -f "$1" ] || die 'the owner answer file is missing'
    tr -d '\r' < "$1" > "$work/owner"
    grep -qxF -- "$2" "$work/owner" || die "the owner answer file has no line \"$2\""
    if grep -qxF -- "${2%yes}no" "$work/owner"; then
        die 'the owner answer file also says no'
    fi
}

# upload FILE: by the release's own upload address. The same name twice is an
# error at GitHub, and nothing here removes an asset to make room.
upload()
{
    upload_base=${r_upload%%'{'*}
    case $upload_base in
        https://*) ;;
        *) die 'the release has no upload address' ;;
    esac
    gh api --method POST -H 'Content-Type: application/octet-stream' \
        "$upload_base?name=$(basename -- "$1")" --input "$1" --silent ||
        die "$(basename -- "$1") could not be uploaded"
}

# attach TAG REVISION ARCHIVE
attach()
{
    tag=$1
    revision=$2
    archive=$3
    tag_ok "$tag" || die 'the tag is not a version tag'
    hex_ok "$revision" 40 || die 'the revision is not a full commit SHA'
    [ "$(basename -- "$archive")" = "$archive_name" ] || die "the archive must be $archive_name"
    [ -f "$archive" ] && [ -f "$archive.sha256" ] || die 'the archive or its checksum is missing'
    digest=$(sha256 < "$archive")
    checksum=$(cat "$archive.sha256")
    [ "$checksum" = "$digest  $archive_name" ] || die 'the checksum does not describe the archive'
    checksum_digest=$(sha256 < "$archive.sha256")
    repository

    status=0
    find_release "$tag" || status=$?
    if [ "$status" -eq 3 ]; then
        prerelease=false
        case $tag in *-*) prerelease=true ;; esac
        found=$(gh api --method POST "repos/$repo/releases" \
            -f "tag_name=$tag" -f "target_commitish=$revision" \
            -f "name=QuarterMuncher $tag" \
            -F draft=true -F "prerelease=$prerelease" --jq .id) ||
            die 'the draft could not be created'
        id_ok "$found" || die 'the new draft has no ID'
    fi

    load "$found"
    [ "$r_draft" = true ] || die "release $found is not a draft"
    [ "$r_target" = "$revision" ] || die "release $found targets $r_target, not $revision"
    list_assets "$found"
    [ ! -s "$work/assets" ] ||
        die "release $found already has assets; the draft under test is never replaced"

    gh api "repos/$repo/releases/$found" --jq '.body // ""' > "$work/body" ||
        die "release $found could not be read"
    printf '\nBuilt from %s. Linux x86-64 preview. %s\n' "$revision" "$checksum" >> "$work/body"
    edit "$found" -F "body=@$work/body" -F draft=true

    upload "$archive"
    upload "$archive.sha256"
    list_assets "$found"
    digest_matches "$archive_name" "$digest"
    digest_matches "$archive_name.sha256" "$checksum_digest"
    printf 'attached to draft %s: tag=%s revision=%s archive-sha256=%s\n' \
        "$found" "$tag" "$revision" "$digest"
}

# publish ID TAG REVISION SHA256 RECORD_FILE OWNER_FILE
publish()
{
    id=$1
    tag=$2
    revision=$3
    digest=$4
    record=$5
    id_ok "$id" || die 'the release ID is not a number'
    tag_ok "$tag" || die 'the tag is not a version tag'
    hex_ok "$revision" 40 || die 'the revision is not a full commit SHA'
    hex_ok "$digest" 64 || die 'the SHA-256 is not 64 hexadecimal digits'
    owner_says "$6" 'publish: yes'
    [ -f "$record" ] || die 'the session record is missing'
    grep -qF -- "$digest" "$record" || die 'the session record does not name the hand-played SHA-256'
    if grep -qE '/home/|/Users/' "$record"; then
        die 'the session record holds a home directory path'
    fi
    repository

    find_release "$tag" || die "no release is named $tag"
    [ "$found" = "$id" ] || die "the release named $tag is $found, not $id"
    load "$id"
    [ "$r_draft" = true ] || die "release $id is not a draft"
    [ "$r_target" = "$revision" ] || die "release $id targets $r_target, not $revision"
    list_assets "$id"
    digest_matches "$archive_name" "$digest"
    # The draft's own bytes, judged by every rule before anything changes.
    download "$id" "$work/draft"
    "$check" published "$work/draft/$archive_name" "$revision" "$digest" ||
        die 'the draft archive failed the asset check'

    prerelease=false
    case $tag in *-*) prerelease=true ;; esac
    gh api "repos/$repo/releases/$id" --jq '.body // ""' > "$work/body" ||
        die "release $id could not be read"
    # Fenced, or the release page would run the record's lines together.
    { printf '\nOwner session record:\n\n```text\n'; cat "$record"; printf '```\n'; } >> "$work/body"
    edit "$id" -F "body=@$work/body" -F draft=false -F "prerelease=$prerelease"

    # From here the release is public. A failure is reported, never undone.
    list_assets "$id"
    mkdir "$work/public"
    for a_name in "$archive_name" "$archive_name.sha256"; do
        a_url=$(asset_field "$a_name" 4)
        curl -fsSL --retry 5 --retry-delay 3 --retry-all-errors \
            -o "$work/public/$a_name" "$a_url" ||
            die "PUBLISHED, but the public $a_name could not be downloaded"
    done
    "$check" published "$work/public/$archive_name" "$revision" "$digest" ||
        die 'PUBLISHED, but the public asset failed the check'
    tag_revision=$(gh api "repos/$repo/commits/tags/$tag" --jq .sha) ||
        die "PUBLISHED, but the tag $tag could not be read"
    [ "$tag_revision" = "$revision" ] ||
        die "PUBLISHED, but the tag $tag is at $tag_revision, not $revision"
    printf 'published release %s: tag=%s revision=%s archive-sha256=%s\n' \
        "$id" "$tag" "$revision" "$digest"
}

# delete ID TAG OWNER_FILE: a draft only, by the owner's answer for that tag.
delete()
{
    id=$1
    tag=$2
    id_ok "$id" || die 'the release ID is not a number'
    tag_ok "$tag" || die 'the tag is not a version tag'
    case $tag in
        v0.1.0-preview.4) answer='delete preview.4 drafts: yes' ;;
        *) answer='delete candidate: yes' ;;
    esac
    owner_says "$3" "$answer"
    repository
    load "$id"
    [ "$r_draft" = true ] || die "release $id is published and is not deleted here"
    [ "$r_tag" = "$tag" ] || die "release $id is named $r_tag, not $tag"
    gh api --method DELETE "repos/$repo/releases/$id" --silent ||
        die "release $id could not be deleted"
    printf 'deleted draft %s: tag=%s\n' "$id" "$tag"
}

# The self-test runs this script against stand-ins for gh and curl that keep
# releases in a directory and apply the real --jq filters. Publication runs the
# real asset check on an authored archive.

write_stubs()
{
    mkdir "$work/bin"
    cat > "$work/bin/gh" <<'STUB'
#!/bin/sh
set -eu
s=$QM_STUB
method=GET filter='.' input='' endpoint='' tag_name='' target='' draft='' prerelease='' body=''
field()
{
    value=${2#*=}
    case $1:$value in
        -F:@*) value=${value#@} ;;
    esac
    case ${2%%=*} in
        tag_name) tag_name=$value ;;
        target_commitish) target=$value ;;
        draft) draft=$value ;;
        prerelease) prerelease=$value ;;
        body) body=$value ;;
    esac
}
[ "$1" = api ] || exit 9
shift
while [ "$#" -gt 0 ]; do
    case $1 in
        --method) method=$2; shift 2 ;;
        --jq) filter=$2; shift 2 ;;
        --input) input=$2; shift 2 ;;
        -H) shift 2 ;;
        -f | -F) field "$1" "$2"; shift 2 ;;
        --paginate | --silent) shift ;;
        *) endpoint=$1; shift ;;
    esac
done
sha()
{
    if command -v sha256sum > /dev/null 2>&1; then
        sha256sum < "$1" | cut -d' ' -f1
    else
        shasum -a 256 < "$1" | cut -d' ' -f1
    fi
}
release_json()
{
    d=$s/releases/$1
    for a in "$d"/assets/*; do
        [ -d "$a" ] || continue
        name=$(cat "$a/name")
        jq -n --argjson id "${a##*/}" --arg name "$name" --arg digest "sha256:$(sha "$a/data")" \
            --arg url "https://public.invalid/$1/$name" \
            '{id: $id, name: $name, digest: $digest, browser_download_url: $url}'
    done | jq -s . > "$s/assets.json"
    jq -n --argjson id "$1" --arg tag "$(cat "$d/tag")" --argjson draft "$(cat "$d/draft")" \
        --arg target "$(cat "$d/target")" --rawfile body "$d/body" --slurpfile assets "$s/assets.json" \
        '{id: $id, tag_name: $tag, draft: $draft, target_commitish: $target, body: $body,
          upload_url: "https://uploads.invalid/releases/\($id)/assets{?name,label}",
          assets: $assets[0]}'
}
case $method:$endpoint in
    GET:*'/releases?per_page=100')
        [ ! -e "$s/fail-list" ] || exit 1
        # One document per release, as --paginate delivers one per page.
        for d in "$s"/releases/*; do
            [ -d "$d" ] || continue
            release_json "${d##*/}" | jq -s . | jq -r "$filter"
        done
        ;;
    GET:*/releases/assets/*)
        for a in "$s"/releases/*/assets/"${endpoint##*/}"; do cat "$a/data"; done
        ;;
    GET:*/commits/tags/*)
        jq -n --arg sha "$(cat "$s/tags/${endpoint##*/}")" '{sha: $sha}' | jq -r "$filter"
        ;;
    GET:*/releases/*) release_json "${endpoint##*/}" | jq -r "$filter" ;;
    POST:https://uploads.invalid/*)
        id=${endpoint#https://uploads.invalid/releases/}
        id=${id%%/*}
        name=${endpoint##*name=}
        for a in "$s/releases/$id/assets"/*; do
            [ ! -d "$a" ] || [ "$(cat "$a/name")" != "$name" ] || exit 1
        done
        aid=$(($(cat "$s/next") + 1))
        printf '%s\n' "$aid" > "$s/next"
        mkdir -p "$s/releases/$id/assets/$aid"
        printf '%s\n' "$name" > "$s/releases/$id/assets/$aid/name"
        cp "$input" "$s/releases/$id/assets/$aid/data"
        [ ! -e "$s/corrupt-upload" ] || printf 'x' >> "$s/releases/$id/assets/$aid/data"
        printf 'UPLOAD %s %s\n' "$id" "$name" >> "$s/log"
        ;;
    POST:*/releases)
        id=900
        mkdir -p "$s/releases/$id/assets"
        printf '%s\n' "$tag_name" > "$s/releases/$id/tag"
        printf '%s\n' "$target" > "$s/releases/$id/target"
        printf '%s\n' "$draft" > "$s/releases/$id/draft"
        : > "$s/releases/$id/body"
        printf 'POST %s prerelease=%s\n' "$id" "$prerelease" >> "$s/log"
        release_json "$id" | jq -r "$filter"
        ;;
    PATCH:*/releases/*)
        id=${endpoint##*/}
        d=$s/releases/$id
        # GitHub drops the tag of a draft that is edited without one.
        printf '%s\n' "${tag_name:-untagged-$id}" > "$d/tag"
        [ -z "$target" ] || printf '%s\n' "$target" > "$d/target"
        [ -z "$draft" ] || printf '%s\n' "$draft" > "$d/draft"
        [ -z "$body" ] || cp "$body" "$d/body"
        if [ "$draft" = false ]; then
            mkdir -p "$s/tags"
            cat "$d/target" > "$s/tags/$tag_name"
        fi
        printf 'PATCH %s draft=%s\n' "$id" "$draft" >> "$s/log"
        ;;
    DELETE:*/releases/*)
        rm -rf "$s/releases/${endpoint##*/}"
        printf 'DELETE %s\n' "${endpoint##*/}" >> "$s/log"
        ;;
    *) exit 9 ;;
esac
STUB
    cat > "$work/bin/curl" <<'STUB'
#!/bin/sh
# The public address serves a published release only.
set -eu
s=$QM_STUB
out=''
url=''
while [ "$#" -gt 0 ]; do
    case $1 in
        -o) out=$2; shift 2 ;;
        --retry | --retry-delay) shift 2 ;;
        -*) shift ;;
        *) url=$1; shift ;;
    esac
done
rest=${url#https://public.invalid/}
id=${rest%%/*}
[ "$(cat "$s/releases/$id/draft")" = false ] || exit 22
for a in "$s/releases/$id/assets"/*; do
    if [ "$(cat "$a/name")" = "${rest#*/}" ]; then
        cp "$a/data" "$out"
        printf 'CURL %s\n' "$rest" >> "$s/log"
        exit 0
    fi
done
exit 22
STUB
    chmod +x "$work/bin/gh" "$work/bin/curl"
}

# reset: an empty stub repository.
reset()
{
    rm -rf "$QM_STUB"
    mkdir -p "$QM_STUB/releases"
    printf '100\n' > "$QM_STUB/next"
    : > "$QM_STUB/log"
}

# seed ID TAG DRAFT TARGET: a release with notes and no assets.
seed()
{
    mkdir -p "$QM_STUB/releases/$1/assets"
    printf '%s\n' "$2" > "$QM_STUB/releases/$1/tag"
    printf '%s\n' "$3" > "$QM_STUB/releases/$1/draft"
    printf '%s\n' "$4" > "$QM_STUB/releases/$1/target"
    printf 'release notes\n' > "$QM_STUB/releases/$1/body"
}

# seed_bytes ID: the authored archive and checksum, as attached assets.
seed_bytes()
{
    n=$1
    for suffix in '' .sha256; do
        n=$((n + 1))
        mkdir -p "$QM_STUB/releases/$1/assets/$n"
        printf '%s\n' "$archive_name$suffix" > "$QM_STUB/releases/$1/assets/$n/name"
        cp "$work/fixture/$archive_name$suffix" "$QM_STUB/releases/$1/assets/$n/data"
    done
}

fail()
{
    cat "$work/out" "$QM_STUB/log" >&2
    printf 'release draft self-test: %s\n' "$*" >&2
    exit 1
}

# run STATUS ARGS...: the script must exit STATUS.
run()
{
    want=$1
    shift
    : > "$QM_STUB/log"
    status=0
    "$self" "$@" > "$work/out" 2>&1 || status=$?
    [ "$status" -eq "$want" ] || fail "exit $status, not $want: $*"
}

# refuses CASE REASON ARGS...: refused for this reason, with nothing changed.
refuses()
{
    case_name=$1
    reason=$2
    shift 2
    run 1 "$@"
    grep -qF -- "$reason" "$work/out" || fail "$case_name: refused for another reason"
    if grep -qE '^(POST|PATCH|UPLOAD|DELETE) ' "$QM_STUB/log"; then
        fail "$case_name: something was changed"
    fi
    printf 'refused %s\n' "$case_name"
}

# logged COUNT PREFIX: the stub saw exactly COUNT such requests.
logged()
{
    [ "$(grep -c "^$2 " "$QM_STUB/log" || true)" -eq "$1" ] || fail "expected $1 $2 requests"
}

self_test()
{
    case $(uname -s) in
        MINGW* | MSYS*)
            printf '%s\n' 'release draft self-test skipped: not run on Windows'
            return 0
            ;;
    esac
    if ! command -v jq > /dev/null 2>&1; then
        printf '%s\n' 'release draft self-test skipped: jq absent'
        return 0
    fi
    write_stubs
    export QM_STUB="$work/stub" GITHUB_REPOSITORY=owner/repository
    PATH=$work/bin:$PATH
    rev=0123456789abcdef0123456789abcdef01234567
    other=fedcba9876543210fedcba9876543210fedcba98
    tag=v0.1.0-preview.5
    old=v0.1.0-preview.4
    "$check" fixture "$work/fixture" "$rev"
    digest=$(sha256 < "$work/fixture/$archive_name")
    wrong=$(printf '%064d' 0)

    reset
    seed 11 v0.1.0-preview.3 false "$rev"
    run 3 find "$tag"
    [ ! -s "$work/out" ] || fail 'find printed something for no match'
    seed 12 "$tag" true "$rev"
    run 0 find "$tag"
    [ "$(cat "$work/out")" = 12 ] || fail 'find did not print the one ID'
    seed 13 "$tag" true "$rev"
    refuses 'find with two matches' 'more than one release' find "$tag"
    : > "$QM_STUB/fail-list"
    refuses 'find with a failed query' 'could not be read' find "$tag"

    # attach: onto the draft Release Please made, then with no release at all.
    reset
    seed 12 "$tag" true "$rev"
    run 0 attach "$tag" "$rev" "$work/fixture/$archive_name"
    logged 2 UPLOAD
    logged 0 POST
    [ "$(cat "$QM_STUB/releases/12/tag")" = "$tag" ] || fail 'attach lost the draft tag'
    [ "$(cat "$QM_STUB/releases/12/draft")" = true ] || fail 'attach published'
    grep -qx 'release notes' "$QM_STUB/releases/12/body" || fail 'attach lost the notes'
    grep -qF "Built from $rev. Linux x86-64 preview. $digest" "$QM_STUB/releases/12/body" ||
        fail 'attach did not record the revision and checksum'
    printf '%s\n' 'attached to an existing draft'
    refuses 'attach onto existing assets' 'already has assets' \
        attach "$tag" "$rev" "$work/fixture/$archive_name"
    reset
    run 0 attach "$tag" "$rev" "$work/fixture/$archive_name"
    logged 1 POST
    grep -qx 'POST 900 prerelease=true' "$QM_STUB/log" || fail 'the new draft is not a prerelease'
    printf '%s\n' 'attached to a new draft'
    reset
    seed 12 "$tag" true "$other"
    refuses 'attach to another target' 'targets' attach "$tag" "$rev" "$work/fixture/$archive_name"
    reset
    seed 12 "$tag" false "$rev"
    refuses 'attach to a published release' 'is not a draft' \
        attach "$tag" "$rev" "$work/fixture/$archive_name"
    reset
    seed 12 "$tag" true "$rev"
    : > "$QM_STUB/corrupt-upload"
    run 1 attach "$tag" "$rev" "$work/fixture/$archive_name"
    grep -qF 'server digest' "$work/out" || fail 'a corrupted upload was not reported'
    printf '%s\n' 'refused attach whose stored bytes differ'

    # publish: one good draft, and one defect at a time.
    record=$work/record
    owner=$work/owner-answer
    printf 'archive sha256=%s\nresult=pass\n' "$digest" > "$record"
    printf 'publish: yes\n' > "$owner"
    draft_ready()
    {
        reset
        seed 12 "$tag" true "$rev"
        seed_bytes 12
    }
    draft_ready
    printf 'archive sha256=%s\n' "$wrong" > "$work/record-wrong"
    refuses 'publish with a digest mismatch' 'server digest' \
        publish 12 "$tag" "$rev" "$wrong" "$work/record-wrong" --owner "$owner"
    refuses 'publish of another target' 'targets' \
        publish 12 "$tag" "$other" "$digest" "$record" --owner "$owner"
    refuses 'publish of another ID' 'not 99' \
        publish 99 "$tag" "$rev" "$digest" "$record" --owner "$owner"
    refuses 'publish with a record that lacks the digest' 'does not name' \
        publish 12 "$tag" "$rev" "$digest" "$work/record-wrong" --owner "$owner"
    # Assembled here so that this script holds no such path itself.
    printf 'archive sha256=%s\ncore=/%s/%s/core\n' "$digest" home someone > "$work/record-path"
    refuses 'publish with a home path in the record' 'home directory path' \
        publish 12 "$tag" "$rev" "$digest" "$work/record-path" --owner "$owner"
    refuses 'publish with no owner file' 'owner answer file is missing' \
        publish 12 "$tag" "$rev" "$digest" "$record" --owner "$work/absent"
    printf 'looks good\n' > "$work/answer-none"
    refuses 'publish without the owner line' 'has no line' \
        publish 12 "$tag" "$rev" "$digest" "$record" --owner "$work/answer-none"
    printf 'publish: no\n' > "$work/answer-no"
    refuses 'publish after the owner said no' 'has no line' \
        publish 12 "$tag" "$rev" "$digest" "$record" --owner "$work/answer-no"
    printf 'publish: yes\npublish: no\n' > "$work/answer-both"
    refuses 'publish with both answers' 'also says no' \
        publish 12 "$tag" "$rev" "$digest" "$record" --owner "$work/answer-both"
    printf 'false\n' > "$QM_STUB/releases/12/draft"
    refuses 'publish of a non-draft' 'is not a draft' \
        publish 12 "$tag" "$rev" "$digest" "$record" --owner "$owner"
    reset
    seed 12 "$tag" true "$other"
    seed_bytes 12
    refuses 'publish of an archive the asset check refuses' 'failed the asset check' \
        publish 12 "$tag" "$other" "$digest" "$record" --owner "$owner"

    draft_ready
    run 0 publish 12 "$tag" "$rev" "$digest" "$record" --owner "$owner"
    logged 1 PATCH
    logged 0 UPLOAD
    logged 2 CURL
    [ "$(cat "$QM_STUB/releases/12/draft")" = false ] || fail 'publish left a draft'
    [ "$(cat "$QM_STUB/releases/12/tag")" = "$tag" ] || fail 'publish lost the tag'
    grep -qx 'release notes' "$QM_STUB/releases/12/body" || fail 'publish lost the notes'
    grep -qxF "archive sha256=$digest" "$QM_STUB/releases/12/body" ||
        fail 'publish did not append the record'
    grep -qx '```text' "$QM_STUB/releases/12/body" || fail 'publish did not fence the record'
    printf '%s\n' 'published the tested draft without an upload'

    draft_ready
    run 0 download 12 "$work/fetched"
    cmp "$work/fetched/$archive_name" "$work/fixture/$archive_name" || fail 'download changed the bytes'
    printf '%s\n' 'downloaded the draft assets by ID'

    # delete: drafts only, each with the answer for its own tag.
    printf 'delete candidate: yes\n' > "$work/yes-candidate"
    printf 'delete preview.4 drafts: yes\n' > "$work/yes-old"
    printf 'delete candidate: no\n' > "$work/no-candidate"
    reset
    seed 12 "$tag" false "$rev"
    seed 14 "$old" true "$rev"
    refuses 'delete of a published release' 'is published' delete 12 "$tag" --owner "$work/yes-candidate"
    refuses 'delete under another tag' 'is named' delete 14 "$tag" --owner "$work/yes-candidate"
    refuses 'delete with no owner file' 'owner answer file is missing' \
        delete 14 "$old" --owner "$work/absent"
    refuses 'delete of preview.4 with the candidate answer' 'has no line' \
        delete 14 "$old" --owner "$work/yes-candidate"
    printf 'true\n' > "$QM_STUB/releases/12/draft"
    refuses 'delete of the candidate with the preview.4 answer' 'has no line' \
        delete 12 "$tag" --owner "$work/yes-old"
    refuses 'delete after the owner said no' 'has no line' delete 12 "$tag" --owner "$work/no-candidate"
    run 0 delete 12 "$tag" --owner "$work/yes-candidate"
    logged 1 DELETE
    run 0 delete 14 "$old" --owner "$work/yes-old"
    logged 1 DELETE
    printf '%s\n' 'deleted drafts with their own answers'

    printf '%s\n' 'release draft self-test passed'
}

case ${1:-} in
    find)
        [ "$#" -eq 2 ] || usage
        tag_ok "$2" || die 'the tag is not a version tag'
        repository
        status=0
        find_release "$2" || status=$?
        [ "$status" -eq 0 ] || exit "$status"
        printf '%s\n' "$found"
        ;;
    attach)
        [ "$#" -eq 4 ] || usage
        attach "$2" "$3" "$4"
        ;;
    download)
        [ "$#" -eq 3 ] || usage
        id_ok "$2" || die 'the release ID is not a number'
        repository
        download "$2" "$3"
        ;;
    publish)
        [ "$#" -eq 8 ] && [ "$7" = --owner ] || usage
        publish "$2" "$3" "$4" "$5" "$6" "$8"
        ;;
    delete)
        [ "$#" -eq 5 ] && [ "$4" = --owner ] || usage
        delete "$2" "$3" "$5"
        ;;
    --self-test)
        [ "$#" -eq 1 ] || usage
        self_test
        ;;
    *) usage ;;
esac
