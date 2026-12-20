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

for name in release platform public-history fast; do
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

# trigger_block FILE EVENT: the lines nested under one event in the `on:` block.
trigger_block()
{
    awk -v ev="$2" '
        /^on:/ { on = 1; next }
        on && /^[^ ]/ { on = 0 }
        on && $0 == "  " ev ":" { pr = 1; next }
        on && /^  [a-zA-Z_]+:/ { pr = 0 }
        pr { print }
    ' "$1"
}

# pr_trigger_ok FILE: a required workflow runs on every pull request.
# A bare `pull_request:` is valid. Any path or branch filter is refused, as is
# `pull_request_target`, and push.branches: [main] stays the named exception.
pr_trigger_ok()
{
    grep -qx '  pull_request:' "$1" || return 1
    ! grep -qE '^[[:space:]]*(paths|paths-ignore):' "$1" || return 1
    ! grep -qE '^[[:space:]]*pull_request_target:' "$1" || return 1
    ! trigger_block "$1" pull_request |
        grep -qE '^[[:space:]]*(paths|paths-ignore|branches|branches-ignore):'
}

# required_guard_ok FILE: the aggregate job keeps exactly one if: always().
required_guard_ok()
{
    job required "$1" > "$work/required"
    test "$(grep -c '^    if:' "$work/required")" -eq 1 &&
        grep -qx '    if: always()' "$work/required"
}

# fast_job_ok FILE: the fast context cannot skip, rename itself or read a secret.
fast_job_ok()
{
    job fast "$1" > "$work/fast"
    grep -qx '    name: fast' "$work/fast" &&
        ! grep -qE '^    if:' "$work/fast" &&
        ! grep -qE '^[[:space:]]*(strategy|matrix|secrets):' "$1" &&
        ! grep -qE '^[[:space:]]*pull_request_target:' "$1"
}

# plant_after FILE ANCHOR LINE: a copy with LINE inserted after ANCHOR.
plant_after()
{
    awk -v anchor="$2" -v line="$3" \
        '$0 == anchor { print; print line; next } { print }' "$1" > "$work/broken.yml"
}

actionlint_workflow=$root/.github/workflows/actionlint.yml
pr_title_workflow=$root/.github/workflows/pr-title.yml
public_history_workflow=$root/.github/workflows/public-history.yml
fast_workflow=$root/.github/workflows/fast.yml

for workflow in "$actionlint_workflow" "$pr_title_workflow" "$public_history_workflow" "$fast_workflow"; do
    pr_trigger_ok "$workflow" || {
        printf '%s must run on every pull request with no path or branch filter\n' "$workflow" >&2
        exit 1
    }
done
required_guard_ok "$public_history_workflow" || {
    printf '%s\n' 'the required job must keep exactly one if: always()' >&2
    exit 1
}
fast_job_ok "$fast_workflow" || {
    printf '%s\n' 'the fast job must keep name: fast and carry no if:, matrix or secret' >&2
    exit 1
}
printf '%s\n' 'no pull_request filters'
printf '%s\n' 'required keeps always()'
printf '%s\n' 'fast has no if/matrix/secrets'

# Negative controls: each planted trigger or job edit must be refused.
plant_after "$actionlint_workflow" '  pull_request:' '    paths: [docs/**]'
if pr_trigger_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a pull_request paths filter' >&2
    exit 1
fi
printf '%s\n' 'refused pr-path-filter'
plant_after "$actionlint_workflow" '  pull_request:' '    branches: [main]'
if pr_trigger_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a pull_request branches filter' >&2
    exit 1
fi
printf '%s\n' 'refused pr-branch-filter'
plant_after "$actionlint_workflow" '  pull_request:' '    branches-ignore: [main]'
if pr_trigger_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a pull_request branches-ignore filter' >&2
    exit 1
fi
printf '%s\n' 'refused pr-branch-ignore-filter'
plant_after "$actionlint_workflow" '  pull_request:' '    paths-ignore: [docs/**]'
if pr_trigger_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a pull_request paths-ignore filter' >&2
    exit 1
fi
printf '%s\n' 'refused pr-path-ignore-filter'
sed 's/^  pull_request:$/  pull_request_target:/' "$actionlint_workflow" > "$work/broken.yml"
if pr_trigger_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted pull_request_target' >&2
    exit 1
fi
printf '%s\n' 'refused pull-request-target'
sed '/^  pull_request:$/d' "$actionlint_workflow" > "$work/broken.yml"
if pr_trigger_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a required workflow with no pull_request line' >&2
    exit 1
fi
printf '%s\n' 'refused missing-pull-request'
sed '/^    if: always()$/d' "$public_history_workflow" > "$work/broken.yml"
if required_guard_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a required job without always()' >&2
    exit 1
fi
printf '%s\n' 'refused missing-always'
sed 's/^    if: always()$/    if: success()/' "$public_history_workflow" > "$work/broken.yml"
if required_guard_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a required job with another if:' >&2
    exit 1
fi
printf '%s\n' 'refused changed-always'
plant_after "$fast_workflow" '    name: fast' '    if: success()'
if fast_job_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted an if: on the fast job' >&2
    exit 1
fi
printf '%s\n' 'refused fast-job-if'
awk '/^    name: fast$/ {
        print
        print "    strategy:"
        print "      matrix:"
        print "        os: [ubuntu-24.04]"
        next
    }
    { print }' "$fast_workflow" > "$work/broken.yml"
if fast_job_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a matrix on the fast job' >&2
    exit 1
fi
printf '%s\n' 'refused fast-job-matrix'
plant_after "$fast_workflow" '    name: fast' '    secrets: inherit'
if fast_job_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a secret on the fast job' >&2
    exit 1
fi
printf '%s\n' 'refused fast-job-secrets'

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
