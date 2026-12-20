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

# order_ok FILE: the gate step marks run cheapest-first in the literal order.
order_ok()
{
    awk '
        /^step static / { if (!s) s = NR }
        /^step compile / { if (!c) c = NR }
        /^step unit / { if (!u) u = NR }
        /^step speed / { if (!p) p = NR }
        /^step mutation / { if (!m) m = NR }
        /^step long-digest / { if (!l) l = NR }
        END {
            exit !(s && c && u && p && m && l &&
                s < c && c < u && u < p && p < m && m < l)
        }
    ' "$1"
}

# subset_ok CHECK FASTYML: the fast subset stops before the speed floor, the
# workflow selects it, and the workflow asserts the excluded steps did not run.
subset_ok()
{
    grep -q 'QM_CHECK_FAST' "$1" &&
        grep -q 'fast subset complete' "$1" &&
        awk '
            /^step speed / { speed = NR }
            /fast subset complete/ { if (!complete) complete = NR }
            END { exit !(complete && speed && complete < speed) }
        ' "$1" &&
        grep -qF 'QM_CHECK_FAST: "1"' "$2" &&
        grep -q 'excluded step' "$2"
}

# cpu_ok FILE: the long digest is bounded by direct `times` redirects, not by a
# subshell reading or a 60-second wall-clock comparison.
cpu_ok()
{
    grep -v '^[[:space:]]*#' "$1" > "$work/cpu-view"
    view=$work/cpu-view
    test "$(grep -cE '^[[:space:]]*times > ' "$view")" -ge 2 &&
        ! grep -qF '$(times)' "$view" &&
        ! grep -qE '(^|[^[:alnum:]_])times[[:space:]]*\|' "$view" &&
        grep -q 'long authored digest cpu-seconds=' "$view" &&
        grep -q 'QM_LONG_DIGEST_CPU_BOUND' "$view" &&
        grep -qF 'case "$(uname -s)"' "$view" &&
        grep -qF 'check_cpu_bound "$long_cpu" "$long_cpu_bound"' "$view" &&
        ! grep -qE 'long_seconds.*[[:space:]]-(le|lt|gt|ge|eq|ne)[[:space:]]+60' "$view"
}

check_sh=$root/tools/check.sh
order_ok "$check_sh" || {
    printf '%s\n' 'the gate steps are not in cheapest-first order' >&2
    exit 1
}
subset_ok "$check_sh" "$fast_workflow" || {
    printf '%s\n' 'the fast subset does not exit before the speed floor' >&2
    exit 1
}
cpu_ok "$check_sh" || {
    printf '%s\n' 'the long digest is not bounded by the direct times redirect' >&2
    exit 1
}
printf '%s\n' 'step order'
printf '%s\n' 'fast subset exit'
printf '%s\n' 'cpu bound mechanism'

# Negative controls: each planted gate regression must be refused.
awk '
    /^step static / { saved = $0; next }
    /^step compile / { print; print saved; next }
    { print }
' "$check_sh" > "$work/broken.sh"
if order_ok "$work/broken.sh"; then
    printf '%s\n' 'the control accepted a swapped step order' >&2
    exit 1
fi
printf '%s\n' 'refused step-order-swapped'
awk '
    /fast subset complete/ { saved = $0; next }
    /^step speed / { print; print saved; next }
    { print }
' "$check_sh" > "$work/broken.sh"
if subset_ok "$work/broken.sh" "$fast_workflow"; then
    printf '%s\n' 'the control accepted a fast exit moved after the speed floor' >&2
    exit 1
fi
printf '%s\n' 'refused fast-exit-moved'
sed 's|^times > "\$work/cpu-before"$|before=$(times)|' "$check_sh" > "$work/broken.sh"
if cpu_ok "$work/broken.sh"; then
    printf '%s\n' 'the control accepted a subshell times reading' >&2
    exit 1
fi
printf '%s\n' 'refused subshell-times'
awk '{ print } /^    cmp long-digest-a long-digest-b$/ { print "    test \"$long_seconds\" -le 60" }' \
    "$check_sh" > "$work/broken.sh"
if cpu_ok "$work/broken.sh"; then
    printf '%s\n' 'the control accepted a restored 60-second wall bound' >&2
    exit 1
fi
printf '%s\n' 'refused restored-wall-bound'
sed '/long authored digest cpu-seconds=/d' "$check_sh" > "$work/broken.sh"
if cpu_ok "$work/broken.sh"; then
    printf '%s\n' 'the control accepted a removed cpu-seconds print' >&2
    exit 1
fi
printf '%s\n' 'refused removed-cpu-print'
sed '/^    check_cpu_bound "\$long_cpu" "\$long_cpu_bound"/d' "$check_sh" > "$work/broken.sh"
if cpu_ok "$work/broken.sh"; then
    printf '%s\n' 'the control accepted an unconsulted cpu bound' >&2
    exit 1
fi
printf '%s\n' 'refused unenforced-cpu-bound'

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
