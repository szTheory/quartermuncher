#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The release publish job must depend on the Linux, macOS and Windows gates and
# refuse other refs than main, and no gate workflow may ignore a failure.
# This reads the committed layout of release.yml, not arbitrary YAML.
set -eu
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-release-gate.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

# job NAME FILE: the lines of one job.
job()
{
    awk -v name="  $1:" '$0 == name { on = 1; next } /^  [^ ]/ { on = 0 } on' "$2"
}

# unmasked FILE: no job or step may turn a failure into a pass.
unmasked()
{
    ! grep -q 'continue-on-error' "$1"
}

# gated FILE: every dependency the publish job needs is present.
# shellcheck disable=SC2016 # Actions expressions are literal.
gated()
{
    job publish "$1" > "$work/publish"
    grep -qx '    needs: \[linux, platforms\]' "$work/publish" &&
        grep -qx '        run: tools/release-verify.sh' "$work/publish" &&
        grep -qxF '          RELEASE_REF: ${{ github.ref }}' "$work/publish" &&
        grep -qF 'needs.linux.result' "$work/publish" &&
        grep -qF 'needs.platforms.result' "$work/publish" &&
        grep -qF 'needs.linux.outputs.linux_sha' "$work/publish" &&
        grep -qF 'needs.platforms.outputs.macos_sha' "$work/publish" &&
        grep -qF 'needs.platforms.outputs.windows_sha' "$work/publish" &&
        unmasked "$1" &&
        job linux "$1" | grep -qx '    uses: ./.github/workflows/public-history.yml' &&
        job platforms "$1" | grep -qx '    uses: ./.github/workflows/platform.yml'
}

release=$root/.github/workflows/release.yml
gated "$release" || {
    printf '%s\n' 'the release publish job no longer depends on every platform gate' >&2
    exit 1
}
# Negative controls: each removal must be rejected.
for edit in 's/needs: \[linux, platforms\]/needs: [linux]/' '/release-verify.sh/d' \
    '/outputs.macos_sha/d' '/outputs.windows_sha/d' '/uses:.*platform.yml/d' \
    '/RELEASE_REF:/d' 's/github\.ref }}/github.event.repository.default_branch }}/'; do
    sed "$edit" "$release" > "$work/broken.yml"
    if gated "$work/broken.yml"; then
        printf 'release gate check accepted: %s\n' "$edit" >&2
        exit 1
    fi
done

for name in release platform public-history; do
    workflow=$root/.github/workflows/$name.yml
    unmasked "$workflow" || {
        printf '%s.yml must not use continue-on-error\n' "$name" >&2
        exit 1
    }
    # Planted case: one added under a job's time limit must be rejected.
    awk '{ print } /timeout-minutes:/ { print "    continue-on-error: true" }' \
        "$workflow" > "$work/broken.yml"
    if unmasked "$work/broken.yml"; then
        printf 'release gate check accepted continue-on-error in %s.yml\n' "$name" >&2
        exit 1
    fi
done

# verify MACOS_SHA WINDOWS_SHA [REF]
verify()
{
    RELEASE_REF="${3-refs/heads/main}" GITHUB_SHA=a LINUX_RESULT=success PLATFORMS_RESULT=success LINUX_SHA=a \
        MACOS_SHA="$1" WINDOWS_SHA="$2" "$root/tools/release-verify.sh" 2>/dev/null
}
verify a a
if verify '' a || verify a '' || verify b a; then
    printf '%s\n' 'release verification accepted a skipped or other-revision gate' >&2
    exit 1
fi
for ref in refs/heads/other refs/heads/main-next refs/tags/main ''; do
    if verify a a "$ref"; then
        printf 'release verification accepted the ref: %s\n' "$ref" >&2
        exit 1
    fi
done
printf '%s\n' 'release publish job depends on the Linux, macOS and Windows gates and main'
