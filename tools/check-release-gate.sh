#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The release publish job must depend on the Linux, macOS and Windows gates and
# refuse other refs than main, and no gate workflow may ignore a failure.
# This reads the committed layout of release.yml, not arbitrary YAML.
set -eu
# Numeric parsing and formatting must not follow a comma-decimal locale.
export LC_ALL=C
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

for name in release platform public-history fast actionlint pr-title release-please; do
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

# pr_title_types_ok FILE: the title check re-runs when the title is edited.
pr_title_types_ok()
{
    grep -qx '    types: \[opened, edited, synchronize, reopened\]' "$1"
}

# required_guard_ok FILE: the aggregate job keeps exactly one if: always(),
# depends on the Linux job, and turns a failed Linux result into a failure.
required_guard_ok()
{
    job required "$1" > "$work/required"
    test "$(grep -c '^    if:' "$work/required")" -eq 1 &&
        grep -qx '    if: always()' "$work/required" &&
        ! grep -qE '^    name:' "$work/required" &&
        grep -qx '    needs: \[private-paths\]' "$work/required" &&
        grep -qxF '          RESULT: ${{ needs.private-paths.result }}' "$work/required" &&
        grep -qx '        run: test "$RESULT" = success' "$work/required"
}

# workflow_permissions FILE: the lines nested under the top-level permissions key.
workflow_permissions()
{
    awk '
        /^permissions:/ { on = 1; next }
        on && /^[^ ]/ { on = 0 }
        on && NF { print }
    ' "$1"
}

# linux_gate_ok FILE: the Linux job still runs the sanitizer, analyzer and
# packaged-smoke forms of the canonical gate.
linux_gate_ok()
{
    job private-paths "$1" > "$work/private-paths"
    grep -qx '      - name: Run canonical source gate under sanitizers' "$work/private-paths" &&
        grep -qxF '          QM_CHECK_SANITIZE: "1"' "$work/private-paths" &&
        grep -qx '      - name: Analyze the canonical source gate with clang' "$work/private-paths" &&
        grep -qx '          CC: clang' "$work/private-paths" &&
        grep -qxF '          QM_CHECK_ANALYZE: "1"' "$work/private-paths" &&
        grep -qx '      - name: Run canonical source gate and packaged smoke' "$work/private-paths" &&
        grep -qx '          QM_CHECK_PREVIEW_DIR: dist' "$work/private-paths"
}

# context_names_ok ACTIONLINT PRTITLE: the required check names are unchanged.
context_names_ok()
{
    job actionlint "$1" | grep -qx '    name: actionlint' &&
        job conventional-pr-title "$2" | grep -qx '    name: Conventional PR Title'
}

# fast_job_ok FILE: the fast context cannot skip, rename itself, widen its
# token, attach an environment, change its runner or read a secret.
fast_job_ok()
{
    job fast "$1" > "$work/fast"
    test "$(workflow_permissions "$1")" = '  contents: read' &&
        grep -qx '    name: fast' "$work/fast" &&
        grep -qx '    runs-on: ubuntu-24.04' "$work/fast" &&
        ! grep -qE '^    (environment|permissions):' "$work/fast" &&
        ! grep -qE '^[[:space:]]+if:' "$work/fast" &&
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
pr_title_types_ok "$pr_title_workflow" || {
    printf '%s\n' 'the PR title check must re-run on opened, edited, synchronize and reopened' >&2
    exit 1
}
fast_job_ok "$fast_workflow" || {
    printf '%s\n' 'the fast job must keep name: fast and carry no if:, matrix or secret' >&2
    exit 1
}
linux_gate_ok "$public_history_workflow" || {
    printf '%s\n' 'the Linux job no longer runs the sanitizer, analyzer and packaged-smoke forms' >&2
    exit 1
}
context_names_ok "$actionlint_workflow" "$pr_title_workflow" || {
    printf '%s\n' 'the required check context names changed' >&2
    exit 1
}
printf '%s\n' 'no pull_request filters'
printf '%s\n' 'required keeps always()'
printf '%s\n' 'pr-title types'
printf '%s\n' 'fast has no if/matrix/secrets'
printf '%s\n' 'linux gate forms'
printf '%s\n' 'required context names'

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
awk '{ if ($0 == "    types: [opened, edited, synchronize, reopened]") $0 = "    types: [opened, synchronize, reopened]"; print }' \
    "$pr_title_workflow" > "$work/broken.yml"
if pr_title_types_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a PR title trigger without edited' >&2
    exit 1
fi
printf '%s\n' 'refused pr-title-without-edited'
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
awk '{ if ($0 == "        run: test \"$RESULT\" = success") $0 = "        run: true"; print }' \
    "$public_history_workflow" > "$work/broken.yml"
if required_guard_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a required job that ignores the Linux result' >&2
    exit 1
fi
printf '%s\n' 'refused required-ignores-result'
sed '/^    needs: \[private-paths\]$/d' "$public_history_workflow" > "$work/broken.yml"
if required_guard_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a required job with no Linux dependency' >&2
    exit 1
fi
printf '%s\n' 'refused required-without-needs'
plant_after "$public_history_workflow" '  required:' '    name: linux-gate'
if required_guard_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a name: on the required job' >&2
    exit 1
fi
printf '%s\n' 'refused named-required-job'
plant_after "$fast_workflow" '    name: fast' '    if: success()'
if fast_job_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted an if: on the fast job' >&2
    exit 1
fi
printf '%s\n' 'refused fast-job-if'
plant_after "$fast_workflow" '      - name: Run the fast source gate' '        if: false'
if fast_job_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted an if: on the fast step' >&2
    exit 1
fi
printf '%s\n' 'refused fast-step-if'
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
sed 's/^  contents: read$/  contents: write/' "$fast_workflow" > "$work/broken.yml"
if fast_job_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a writable token on the fast job' >&2
    exit 1
fi
printf '%s\n' 'refused fast-job-write-token'
plant_after "$fast_workflow" '    runs-on: ubuntu-24.04' '    environment: production'
if fast_job_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted an environment on the fast job' >&2
    exit 1
fi
printf '%s\n' 'refused fast-job-environment'
sed 's/^    runs-on: ubuntu-24.04$/    runs-on: self-hosted/' "$fast_workflow" > "$work/broken.yml"
if fast_job_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a self-hosted fast runner' >&2
    exit 1
fi
printf '%s\n' 'refused fast-job-runner'
awk '
    /^      - name: Analyze the canonical source gate with clang$/ { skip = 1 }
    skip && /^        run: tools\/check.sh$/ { skip = 0; next }
    !skip { print }
' "$public_history_workflow" > "$work/broken.yml"
if linux_gate_ok "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a deleted analyzer step' >&2
    exit 1
fi
printf '%s\n' 'refused deleted-analyzer-step'
awk '{ if ($0 == "    name: actionlint") $0 = "    name: lint"; print }' \
    "$actionlint_workflow" > "$work/broken.yml"
if context_names_ok "$work/broken.yml" "$pr_title_workflow"; then
    printf '%s\n' 'the control accepted a renamed actionlint context' >&2
    exit 1
fi
printf '%s\n' 'refused renamed-actionlint-context'

# draft_safe_ok RELEASE RELEASE_PLEASE: neither workflow looks a release up by
# its tag, which omits drafts; both go through release-draft.sh; neither can
# overwrite an attached asset; and neither can publish. Comments are dropped, so
# a commented-out call does not count as one.
draft_safe_ok()
{
    grep -v '^[[:space:]]*#' "$1" > "$work/draft-release"
    grep -v '^[[:space:]]*#' "$2" > "$work/draft-please"
    ! grep -qE 'releases/tags/|gh release (create|view|edit|upload|download|delete)' \
        "$work/draft-release" "$work/draft-please" &&
        job publish "$work/draft-release" | grep -qF 'tools/release-draft.sh attach ' &&
        grep -qF 'tools/release-draft.sh find ' "$work/draft-please" &&
        ! grep -qE -e '--clobber' "$work/draft-release" "$work/draft-please" &&
        ! grep -qE 'draft=false|release-draft\.sh publish' "$work/draft-release" "$work/draft-please"
}

release_please=$root/.github/workflows/release-please.yml
draft_safe_ok "$release" "$release_please" || {
    printf '%s\n' 'a release workflow can miss a draft, replace its asset or publish it' >&2
    exit 1
}
printf '%s\n' 'release workflows are draft-safe'
# One planted line or removal per rule; each must be refused.
# shellcheck disable=SC2016 # The planted lines are literal source text.
for line in 'gh api "repos/$GITHUB_REPOSITORY/releases/tags/$TAG"' 'gh release view "$TAG"' \
    'upload-asset --clobber "$archive"' 'gh api --method PATCH "$url" -F draft=false'; do
    plant_after "$release" '          set -eu' "          $line"
    if draft_safe_ok "$work/broken.yml" "$release_please"; then
        printf 'release gate check accepted: %s\n' "$line" >&2
        exit 1
    fi
done
sed 's|^          tools/release-draft\.sh attach |          # tools/release-draft.sh attach |' \
    "$release" > "$work/broken.yml"
if draft_safe_ok "$work/broken.yml" "$release_please"; then
    printf '%s\n' 'the control accepted a release workflow that does not attach by ID' >&2
    exit 1
fi
sed '/release-draft\.sh find/d' "$release_please" > "$work/broken.yml"
if draft_safe_ok "$release" "$work/broken.yml"; then
    printf '%s\n' 'the control accepted a preflight that does not list releases' >&2
    exit 1
fi
printf '%s\n' 'refused draft-blind release edits'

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
        /^step witness-recipes / { if (!w) w = NR }
        /^step analyzer / { if (!a) a = NR }
        /^step bundle / { if (!g) g = NR }
        END {
            exit !(s && c && u && p && m && l && w && a && g &&
                s < c && c < u && u < p && p < m && m < l && l < w && w < a && a < g)
        }
    ' "$1"
}

# subset_ok CHECK FASTYML: the fast exit keeps its exact condition, sits after
# the unit block and before the speed floor, the workflow selects it, and the
# workflow asserts the unit block ran and the excluded steps did not.
subset_ok()
{
    grep -qF 'if [ "${QM_CHECK_FAST:-0}" = 1 ]; then' "$1" &&
        grep -qF "'fast subset complete'" "$1" &&
        awk '
            /^step compile / { if (!c) c = NR }
            /^step unit / { if (!u) u = NR }
            /fast subset complete/ { if (!x) x = NR }
            /^step speed / { speed = NR }
            /^step witness-recipes / { wr = NR }
            /^step analyzer / { an = NR }
            /^step bundle / { bundle = NR }
            END {
                exit !(c && u && x && speed && wr && an && bundle &&
                    c < u && u < x && x < speed && speed < wr && wr < an && an < bundle)
            }
        ' "$1" &&
        grep -qF 'QM_CHECK_FAST: "1"' "$2" &&
        grep -qF '^step unit seconds=' "$2" &&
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
# The fast mode must fail closed when combined with a form it cannot run.
for mode in QM_CHECK_SANITIZE=1 QM_CHECK_ANALYZE=1 QM_CHECK_PREVIEW_DIR=dist; do
    if env QM_CHECK_FAST=1 "$mode" sh "$check_sh" > "$work/contradiction" 2>&1; then
        printf 'the fast mode accepted %s\n' "$mode" >&2
        exit 1
    fi
    grep -q 'QM_CHECK_FAST cannot combine' "$work/contradiction" || {
        printf 'the fast mode did not refuse %s with its diagnostic\n' "$mode" >&2
        exit 1
    }
done
printf '%s\n' 'refused fast-with-other-modes'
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
    /^step analyzer / { saved = $0; next }
    /^step mutation / { print; print saved; next }
    { print }
' "$check_sh" > "$work/broken.sh"
if order_ok "$work/broken.sh"; then
    printf '%s\n' 'the control accepted an analyzer mark before the mutation controls' >&2
    exit 1
fi
printf '%s\n' 'refused analyzer-before-mutation'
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
awk '{ if ($0 == "if [ \"${QM_CHECK_FAST:-0}\" = 1 ]; then") $0 = "if [ \"${QM_CHECK_FAST:-0}\" = 0 ]; then"; print }' \
    "$check_sh" > "$work/broken.sh"
if subset_ok "$work/broken.sh" "$fast_workflow"; then
    printf '%s\n' 'the control accepted an inverted fast-exit condition' >&2
    exit 1
fi
printf '%s\n' 'refused fast-exit-inverted'
awk '{ print } $0 == "step compile \"$step_start\"" { print "if [ \"${QM_CHECK_FAST:-0}\" = 1 ]; then printf \"%s\\n\" \"fast subset complete\"; exit 0; fi" }' \
    "$check_sh" > "$work/broken.sh"
if subset_ok "$work/broken.sh" "$fast_workflow"; then
    printf '%s\n' 'the control accepted a fast exit before the unit block' >&2
    exit 1
fi
printf '%s\n' 'refused fast-exit-before-unit'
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
sed '/check_cpu_bound "\$long_cpu" "\$long_cpu_bound"/d' "$check_sh" > "$work/broken.sh"
if cpu_ok "$work/broken.sh"; then
    printf '%s\n' 'the control accepted an unconsulted cpu bound' >&2
    exit 1
fi
printf '%s\n' 'refused unenforced-cpu-bound'

# baseline_ok DOCS SCRIPT: the Phase 34 baseline is recorded and honest.
# The docs carry the exact heading, all three runner names, a CPU line per
# platform, a provenance CPU line per platform, and one long-digest bound line
# per platform. Each declared measured-cpu must equal both the maximum of that
# platform's three table cells and its provenance line; the baseline SHA must
# equal every table SHA; each bound must equal the executable case bound in the
# gate and the derived ceil(1.5 * maximum) (the documented Windows sentinel
# excepted); and each recorded headroom must equal bound/measured-cpu at the
# recorded precision. The script bound is read only from a column-0 case label,
# so a comment naming long_cpu_bound= cannot override it.
baseline_ok()
{
    docs=$1
    script=$2
    grep -qx '## Baseline (Phase 34)' "$docs" &&
        grep -q '^| ubuntu-24.04 |' "$docs" &&
        grep -q '^| macos-15 |' "$docs" &&
        grep -q '^| windows-2025 |' "$docs" &&
        grep -qE '^long authored digest cpu-seconds=[0-9]+([.][0-9]+)? \(' "$docs" &&
        awk '
            FNR == NR {
                if ($0 ~ /^baseline SHA=/) {
                    split($0, a, "=")
                    sha = a[2]
                    next
                }
                if ($0 ~ /^long authored digest cpu-seconds=/) {
                    v = $4
                    sub(/^cpu-seconds=/, "", v)
                    p = $5
                    gsub(/[()]/, "", p)
                    if (p == "ubuntu-24.04") k = "Linux"
                    else if (p == "macos-15") k = "Darwin"
                    else if (p == "windows-2025") k = "Windows"
                    else bad = 1
                    if (v !~ /^[0-9]+([.][0-9]+)?$/) bad = 1
                    else prov[k] = v + 0
                    pn++
                    next
                }
                if ($0 ~ /^long-digest bound: /) {
                    lbl = $3
                    sub(/:$/, "", lbl)
                    for (i = 4; i <= NF; i++) {
                        if ($i ~ /^measured-cpu=/) { split($i, a, "="); decl[lbl] = a[2] + 0 }
                        if ($i ~ /^bound=/) { split($i, a, "="); bd[lbl] = a[2] + 0 }
                        if ($i ~ /^headroom=/) { split($i, a, "="); hr[lbl] = a[2] + 0 }
                    }
                    bn++
                    next
                }
                if ($0 ~ /^\| (ubuntu-24\.04|macos-15|windows-2025) \|/) {
                    split($0, f, "|")
                    lbl = f[2]
                    gsub(/^[[:space:]]+|[[:space:]]+$/, "", lbl)
                    if (lbl == "ubuntu-24.04") k = "Linux"
                    else if (lbl == "macos-15") k = "Darwin"
                    else k = "Windows"
                    rowsha = f[3]
                    gsub(/^[[:space:]]+|[[:space:]]+$/, "", rowsha)
                    if (rowsha != sha) bad = 1
                    cpu = f[11]
                    gsub(/[[:space:]]/, "", cpu)
                    if (cpu !~ /^[0-9]+([.][0-9]+)?$/) bad = 1
                    else if (!(k in mx) || cpu + 0 > mx[k]) mx[k] = cpu + 0
                    rows[k]++
                    next
                }
                next
            }
            /^Darwin\) long_cpu_bound=/ {
                match($0, /long_cpu_bound=[0-9]+/)
                b["Darwin"] = substr($0, RSTART + 15, RLENGTH - 15) + 0
            }
            /^Linux\) long_cpu_bound=/ {
                match($0, /long_cpu_bound=[0-9]+/)
                b["Linux"] = substr($0, RSTART + 15, RLENGTH - 15) + 0
            }
            /^MINGW\*\|MSYS\*\) long_cpu_bound=/ {
                match($0, /long_cpu_bound=[0-9]+/)
                b["Windows"] = substr($0, RSTART + 15, RLENGTH - 15) + 0
            }
            END {
                if (bad || bn != 3 || pn != 3) exit 1
                split("Darwin Linux Windows", L, " ")
                for (i = 1; i <= 3; i++) {
                    k = L[i]
                    if (rows[k] < 3 || !(k in mx) || !(k in b) || !(k in decl) ||
                        !(k in bd) || !(k in prov) || !(k in hr)) exit 1
                    need = mx[k] * 1.5
                    need = (need > int(need)) ? int(need) + 1 : int(need)
                    expected = (k == "Windows") ? 86400 : need
                    if (b[k] != expected) exit 1
                    if (decl[k] != mx[k]) exit 1
                    if (prov[k] != mx[k]) exit 1
                    if (bd[k] != b[k]) exit 1
                    ratio = bd[k] / decl[k]
                    if (ratio >= 1000) eratio = int(ratio + 0.5)
                    else eratio = int(ratio * 1000 + 0.5) / 1000
                    diff = hr[k] - eratio
                    if (diff < 0) diff = -diff
                    if (diff > 0.0005) exit 1
                }
                exit 0
            }
        ' "$docs" "$script"
}

baseline_docs=$root/docs/maintainer-workflow.md
baseline_ok "$baseline_docs" "$check_sh" || {
    printf '%s\n' 'the Phase 34 baseline is missing, stale or inconsistent with its bounds' >&2
    exit 1
}
printf '%s\n' 'baseline recorded with 1.5x headroom'

# Negative controls: each planted baseline defect must be refused.
sed 's/headroom=[0-9.]*$/headroom=1.20/' "$baseline_docs" > "$work/baseline-broken.md"
if baseline_ok "$work/baseline-broken.md" "$check_sh"; then
    printf '%s\n' 'the control accepted a headroom below 1.5' >&2
    exit 1
fi
printf '%s\n' 'refused headroom-below-1.5'
sed '/^## Baseline (Phase 34)$/d' "$baseline_docs" > "$work/baseline-broken.md"
if baseline_ok "$work/baseline-broken.md" "$check_sh"; then
    printf '%s\n' 'the control accepted a baseline with no heading' >&2
    exit 1
fi
printf '%s\n' 'refused missing-baseline-heading'
sed 's/^Linux) long_cpu_bound=.*/Linux) long_cpu_bound=1 ;;/' "$check_sh" > "$work/check-lowered.sh"
if baseline_ok "$baseline_docs" "$work/check-lowered.sh"; then
    printf '%s\n' 'the control accepted a script bound below 1.5x' >&2
    exit 1
fi
printf '%s\n' 'refused lowered-script-bound'
awk '{ if ($0 ~ /^long-digest bound: Windows measured-cpu=/) sub(/measured-cpu=[0-9.]+/, "measured-cpu=0.015"); print }' \
    "$baseline_docs" > "$work/baseline-broken.md"
if baseline_ok "$work/baseline-broken.md" "$check_sh"; then
    printf '%s\n' 'the control accepted an understated measured-cpu' >&2
    exit 1
fi
printf '%s\n' 'refused understated-measured-cpu'
awk '{ if ($0 ~ /^baseline SHA=/) $0 = "baseline SHA=deadbeefdeadbeefdeadbeefdeadbeefdeadbeef"; print }' \
    "$baseline_docs" > "$work/baseline-broken.md"
if baseline_ok "$work/baseline-broken.md" "$check_sh"; then
    printf '%s\n' 'the control accepted a stale baseline SHA' >&2
    exit 1
fi
printf '%s\n' 'refused stale-baseline-sha'
awk '
    /^long-digest bound: Linux / {
        decl = 0
        for (i = 1; i <= NF; i++) {
            if ($i ~ /^measured-cpu=/) { split($i, a, "="); decl = a[2] + 0 }
        }
        if (decl > 0) {
            ratio = 999999 / decl
            if (ratio >= 1000) hr = int(ratio + 0.5)
            else hr = int(ratio * 1000 + 0.5) / 1000
            sub(/bound=[0-9]+/, "bound=999999")
            sub(/headroom=[0-9.]+/, "headroom=" hr)
        }
    }
    { print }
' "$baseline_docs" > "$work/baseline-broken.md"
awk '{ if ($0 ~ /^Linux\) long_cpu_bound=/) sub(/long_cpu_bound=[0-9]+/, "long_cpu_bound=999999"); print }' \
    "$check_sh" > "$work/check-inflated.sh"
if baseline_ok "$work/baseline-broken.md" "$work/check-inflated.sh"; then
    printf '%s\n' 'the control accepted an inflated script bound' >&2
    exit 1
fi
printf '%s\n' 'refused inflated-bound'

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
