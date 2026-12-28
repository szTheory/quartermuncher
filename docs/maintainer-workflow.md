# Maintainer workflow

After cloning, run `git config core.hooksPath .githooks` once. Run
`tools/check.sh` locally. GitHub Actions runs the same gate from a full
source checkout. Add the implementation's checks to this entry point when
they become available.

The hooks and CI reject reserved private paths in the source index and
reachable history. Hooks can be bypassed. Require the Actions job when
configuring branch protection (its aggregate check is `required`). The index
check also rejects `/Users/<name>` and `/home/<name>` paths in tracked text
files. Review staged content and package contents as
well, since a path check cannot recognize private material copied to an
ordinary source file or log. Use explicit package inputs.

Keep machine-specific assets in ignored local directories or external storage.
The source-only clone contains everything needed to run the source gate.
For a separately provisioned Final Fight set, see
[retail admission](retail-admission.md) for the local verification command.

## Platforms

Pull requests and pushes to `main` run on Linux only, including the packaged
RetroArch smoke. A passing pull request says nothing about macOS or Windows.

The `Platforms` workflow runs the gate on macOS (arm64 Apple clang: normal,
sanitizer and analyzer) and on Windows (MSYS2 UCRT64 GCC: normal only, since
that toolchain has no AddressSanitizer). It runs every Monday, skipping a
revision that already passed, by manual dispatch and as part of a release.
Dispatch it when a change touches platform-specific code or the gate script.
Neither job builds a package or runs a frontend, and neither has owner media,
so preparing a bundle from a real set is unchecked on Windows.

The fast job runs on every pull request and on pushes to `main` and covers the
static checks, strict compile and unit tests only. It installs no frontend, runs
no sanitizer or analyzer, and stops before the speed floor, mutation controls,
long digest, witness and recipes, and bundle, so it is an early red signal
beside the full gate rather than a replacement for it.

## Gate cost

Measured 2026-12-18 on Linux x86_64 in a project-named Ubuntu 24.04
container, compiler `cc (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0`. The three
steps run sequentially in the `Public history` Linux job. The container ran on
an arm64 maintainer host under emulation, so the numbers are conservative for a
native x86-64 runner.

- sanitizer form: 404 s
- analyzer form: 151 s
- packaged smoke form: 159 s
- Linux job sequence total: 714 s
- job limit 900 s

The first measurement of the same steps totalled 818 s (sanitizer 478 s,
analyzer 198 s, packaged smoke 142 s), so the sanitizer and analyzer forms now
run the long authored digest once. The default form keeps its two-process
determinism check.

On the maintainer's macOS arm64 host (Apple clang 21.0.0):

- default form (maintainer host): 59 s
- sanitizer form (maintainer host): 209 s
- analyzer form (maintainer host): 71 s

decision: long digest run once in the correctness forms
long-digest bound decision: cpu-seconds, wall informational, job timeout is the hang guard
fast job scope: static, compile and unit only; excludes the speed floor, mutation controls, long digest, witness and recipes, analyzer and bundle

The static step installs `libxml2-utils` for `xmllint` and runs
`tools/check-es-de.sh`, which validates the shipped ES-DE fragment, the
append-config, both archive member lists and the guide identity. It also runs
`tools/check-tempo-record.sh`, which keeps the music-tempo record honest: the
dated declaration, the failing positive control before the comparison, the
comparison and pitch/balance figures, the closed no-change verdict and the
sensitivity runs, with a planted refusal for each rule, and a path-free,
claim-free result.

The `Release Please` job runs only on `main` and does not sit in front of the
Linux gate. `actionlint` and `Conventional PR Title` are separate pull-request
jobs; neither extends the Linux job's critical path. The release publish job
adds no platform work: it consumes the Linux bundle retained by the
qualification and waits for the two platform gates.

## Baseline (Phase 34)

Measured 2026-12-20 from three `workflow_dispatch` runs of each workflow at one
revision, dispatched from `main` with `-f ref=<sha>` and no cache, matrix or
parallel-job change. The Linux rows are the default form of `Public history`
(the third gate form, `Run canonical source gate and packaged smoke`); the
macOS and Windows rows are the default form of `Platforms`. Each row carries
the gate's `step <name> seconds=` marks, the gate wall time, the long-digest
CPU delta from `long authored digest cpu-seconds=` (`times` user plus system)
and the job duration. The compiler versions are the ones the runs report or
their runner image manifests name.

baseline SHA=eaaa0da0135cfcbda407ebf5a2961fd072909dd0
baseline date=2026-12-20
baseline dispatch=main
baseline compiler ubuntu-24.04=cc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0
baseline compiler macos-15=Apple clang 16.0.0 (Xcode 16.4 default)
baseline compiler windows-2025=gcc 16.2.0 (MSYS2 UCRT64)

long authored digest cpu-seconds=46.980 (ubuntu-24.04)
long authored digest cpu-seconds=38.073 (macos-15)
long authored digest cpu-seconds=0.030 (windows-2025)

| Runner | SHA | Static | Compile | Unit | Speed | Mutation | Long digest | Wall | CPU | Job | Run |
|--------|-----|--------|---------|------|-------|----------|-------------|------|-----|-----|-----|
| ubuntu-24.04 | eaaa0da0135cfcbda407ebf5a2961fd072909dd0 | 0 | 1 | 22 | 20 | 24 | 47 | 144 | 46.950 | 505 | https://github.com/szTheory/quartermuncher/actions/runs/50695867069 |
| ubuntu-24.04 | eaaa0da0135cfcbda407ebf5a2961fd072909dd0 | 0 | 1 | 21 | 19 | 23 | 37 | 130 | 36.670 | 477 | https://github.com/szTheory/quartermuncher/actions/runs/50696764085 |
| ubuntu-24.04 | eaaa0da0135cfcbda407ebf5a2961fd072909dd0 | 0 | 0 | 23 | 19 | 25 | 47 | 148 | 46.980 | 524 | https://github.com/szTheory/quartermuncher/actions/runs/50697563081 |
| macos-15 | eaaa0da0135cfcbda407ebf5a2961fd072909dd0 | 3 | 0 | 22 | 18 | 18 | 35 | 112 | 34.278 | 503 | https://github.com/szTheory/quartermuncher/actions/runs/50702880404 |
| macos-15 | eaaa0da0135cfcbda407ebf5a2961fd072909dd0 | 2 | 0 | 21 | 19 | 18 | 38 | 115 | 38.073 | 511 | https://github.com/szTheory/quartermuncher/actions/runs/50703820785 |
| macos-15 | eaaa0da0135cfcbda407ebf5a2961fd072909dd0 | 1 | 1 | 20 | 18 | 18 | 36 | 110 | 35.082 | 519 | https://github.com/szTheory/quartermuncher/actions/runs/50704785968 |
| windows-2025 | eaaa0da0135cfcbda407ebf5a2961fd072909dd0 | 6 | 1 | 23 | 21 | 23 | 34 | 129 | 0.015 | 159 | https://github.com/szTheory/quartermuncher/actions/runs/50702880404 |
| windows-2025 | eaaa0da0135cfcbda407ebf5a2961fd072909dd0 | 9 | 2 | 36 | 26 | 37 | 61 | 204 | 0.030 | 242 | https://github.com/szTheory/quartermuncher/actions/runs/50703820785 |
| windows-2025 | eaaa0da0135cfcbda407ebf5a2961fd072909dd0 | 11 | 2 | 43 | 27 | 39 | 60 | 218 | 0.015 | 261 | https://github.com/szTheory/quartermuncher/actions/runs/50704785968 |

The long-digest CPU bound is each platform's maximum measured CPU with 1.5x
headroom, rounded up to a whole CPU-second. The wall time stays printed for
information; the job timeout is the hang guard.

long-digest bound: Linux measured-cpu=46.980 bound=71 headroom=1.511
long-digest bound: Darwin measured-cpu=38.073 bound=58 headroom=1.523
long-digest bound: Windows measured-cpu=0.030 bound=86400 headroom=2880000

The Windows measurement is the MSYS2 shell's own CPU, not the digest's: MSYS2
`times` does not account for a native Windows child process, so the digest
reports 0.015-0.030 CPU-seconds against 34-61 s wall. A one-second bound from
that value would fail a correct change as soon as child accounting works, so
the Windows case keeps the non-restrictive 86400-second sentinel and the job
timeout remains the hang guard.

## Observation window (Phase 34)

Measured 2026-12-21 on `ubuntu-24.04` from a scratch pull request
([#15](https://github.com/szTheory/quartermuncher/pull/15), closed without
merging) opened from the implementation revision `59171ae`. The fast workflow
has no `concurrency`, so the pushes were made one at a time, each waiting for
the previous `fast` run to complete. The deliberately broken claim in
`README.md` (`This candidate is not published.`) fails the fast job at the
claims step; the first failed log carries
`claim check: README.md still says "not published"`.

fast broken-claim refusal=observed
fast broken-claim runs=5

| Kind | Head SHA | Run | Seconds |
|------|----------|-----|---------|
| broken-claim | f7e0d642d58c402f72139cd08cfa28aa97fe982c | https://github.com/szTheory/quartermuncher/actions/runs/50708930576 | 6 |
| broken-claim | c302f96ec35dfd19ed640d24277f2375fda6f99e | https://github.com/szTheory/quartermuncher/actions/runs/50708999813 | 3 |
| broken-claim | 75b62f88143da7565bbc9fb5b63a33b1af0e15a8 | https://github.com/szTheory/quartermuncher/actions/runs/50709027046 | 4 |
| broken-claim | e333ec4f0e09b201a3abd7321301998007c44678 | https://github.com/szTheory/quartermuncher/actions/runs/50709070966 | 5 |
| broken-claim | e049a5389845c11b2d3b40f526ce393041c1f371 | https://github.com/szTheory/quartermuncher/actions/runs/50709116222 | 5 |

fast broken-claim run=https://github.com/szTheory/quartermuncher/actions/runs/50708930576 sha=f7e0d642d58c402f72139cd08cfa28aa97fe982c seconds=6 completed=2026-12-21T01:39:46Z
fast broken-claim run=https://github.com/szTheory/quartermuncher/actions/runs/50708999813 sha=c302f96ec35dfd19ed640d24277f2375fda6f99e seconds=3 completed=2026-12-21T01:40:19Z
fast broken-claim run=https://github.com/szTheory/quartermuncher/actions/runs/50709027046 sha=75b62f88143da7565bbc9fb5b63a33b1af0e15a8 seconds=4 completed=2026-12-21T01:40:34Z
fast broken-claim run=https://github.com/szTheory/quartermuncher/actions/runs/50709070966 sha=e333ec4f0e09b201a3abd7321301998007c44678 seconds=5 completed=2026-12-21T01:41:00Z
fast broken-claim run=https://github.com/szTheory/quartermuncher/actions/runs/50709116222 sha=e049a5389845c11b2d3b40f526ce393041c1f371 seconds=5 completed=2026-12-21T01:41:24Z

The p95 is the nearest-rank p95 over the five recorded seconds; with n=5 it is
the maximum, 6 seconds, well under the 90-second budget.

fast broken-claim p95 seconds=6
fast broken-claim full-gate=still-running
fast broken-claim full-gate run=https://github.com/szTheory/quartermuncher/actions/runs/50708788390 sha=ba01eeea50a2271e28a16c4a484ac55e58cd1811 started=2026-12-21T01:38:17Z completed=2026-12-21T01:47:35Z

The full-gate run is the `Public history` run for the scratch pull request's
correct-change head `ba01eee`. It started at 01:38:17, before the latest
broken-claim fast completion at 01:41:24, and completed at 01:47:35, after the
earliest fast completion at 01:39:46, so the full gate was still running while
the broken-claim fast runs completed.

The broken-claim runs fail at the claims step and do not exercise the full fast
subset, so the correct-change durations are recorded alongside: the scratch
pull request's correct-change head, and the two implementation pull requests
that ran the fast job on `pull_request`.

| Kind | Head SHA | Run | Seconds |
|------|----------|-----|---------|
| correct-change | ba01eeea50a2271e28a16c4a484ac55e58cd1811 | https://github.com/szTheory/quartermuncher/actions/runs/50708788314 | 33 |
| correct-change | 4ef3087072ed9923bfe7a2b90d8e5a1db84d0a94 | https://github.com/szTheory/quartermuncher/actions/runs/50694786592 | 41 |
| correct-change | 56fdf77ad9c574822156106c5ebcf69336f5c5e4 | https://github.com/szTheory/quartermuncher/actions/runs/50707105507 | 36 |

fast correct-change p95 seconds=41

The correct-change p95 is the nearest-rank p95 over the distinct head-SHA/run
pairs (n=3, so the maximum), 41 seconds, at or under the 90-second budget. No
contingency was needed and the full gate still runs every test.

scratch PR 15 closed; branch scratch/phase-34-broken-claim deleted

### Pull requests observed so far

Only two non-scratch pull requests ran the fast job on `pull_request` before
phase close. Pull request #12 predates `fast.yml`, and the Release Please pull
request #11 is held for Phase 37 and is used as the release-lane bootstrap, not
as a feature-change sample.

| PR | Head SHA | Run | Context | Event | Seconds | Conclusion |
|----|----------|-----|---------|-------|---------|------------|
| PR #13 | 4ef3087072ed9923bfe7a2b90d8e5a1db84d0a94 | https://github.com/szTheory/quartermuncher/actions/runs/50694786592 | fast | pull_request | 41 | success |
| PR #14 | 56fdf77ad9c574822156106c5ebcf69336f5c5e4 | https://github.com/szTheory/quartermuncher/actions/runs/50707105507 | fast | pull_request | 36 | success |

observation window deferred to Phase 37: 2 of 5 PRs

## Launch route fast-job impact (Phase 35)

Measured 2026-12-21 on `ubuntu-24.04` from pull request
[#18](https://github.com/szTheory/quartermuncher/pull/18) at head
`d02394d4019844d845a6105ed4f0363671ce8f0d`. The five rows are the first
`pull_request` run and four `gh run rerun` attempts of that same run, so the run
URL and head SHA repeat by construction; each attempt concluded `success` and
its fast log carries `es-de fragment well-formed`. The job also installs
`libxml2-utils` in the step named `Install the XML checker`; the static step is
the only step that runs `tools/check-es-de.sh`.

fast es-de runs=5

| Kind | Head SHA | Run | Seconds |
|------|----------|-----|---------|
| es-de | d02394d4019844d845a6105ed4f0363671ce8f0d | https://github.com/szTheory/quartermuncher/actions/runs/50739287036 | 42 |
| es-de | d02394d4019844d845a6105ed4f0363671ce8f0d | https://github.com/szTheory/quartermuncher/actions/runs/50739287036 | 53 |
| es-de | d02394d4019844d845a6105ed4f0363671ce8f0d | https://github.com/szTheory/quartermuncher/actions/runs/50739287036 | 54 |
| es-de | d02394d4019844d845a6105ed4f0363671ce8f0d | https://github.com/szTheory/quartermuncher/actions/runs/50739287036 | 52 |
| es-de | d02394d4019844d845a6105ed4f0363671ce8f0d | https://github.com/szTheory/quartermuncher/actions/runs/50739287036 | 56 |

The p95 is the nearest-rank p95 over the five recorded seconds; with n=5 it is
the maximum, 56 seconds, at or under the 90-second budget. The p95-defining
attempt (attempt 5) spent 24 seconds in `Install the XML checker` and 1 second
in `step static`; across the five attempts the install ranged 10-24 seconds and
the static step 0-1 second, so the static check itself is cheap and the
package-index install dominates the added cost. No cache, matrix, action or
check removal was introduced.

fast es-de p95 seconds=56
fast es-de install seconds=24
fast es-de static seconds=1

runner image: `Image: ubuntu-24.04`, image version `20261129.29.1`
fast es-de compiler ubuntu-24.04=cc (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0

The fast log does not print a compiler banner; the compile step uses the image's
default `cc`, and the version shown is the one the Phase 34 baseline recorded on
the same `ubuntu-24.04` runner family.

## Pull requests and branch protection

Changes land through a pull request against `main` with a Conventional Commit
title (`feat:`, `fix:`, `docs:`, `chore:`, ...). Squash merge, so the pull
request title becomes the commit on `main`; Release Please reads those commits
to choose the next version and build the changelog.

Configure `main` protection in the GitHub repository settings. A file cannot
enforce this, so check it after any repository migration:

- Require a pull request before merging, with at least one approval.
- Require the checks `required` (the aggregate Linux gate from `Public
  history`), `Conventional PR Title` and `actionlint`.
- Require branches to be up to date before merging, and require linear history.
- Do not allow force pushes or deletions.
- Do not enable auto-merge for the Release Please pull request. Merging it is
  the milestone-boundary decision; see [Release](#release).

The `fast` context is not required yet. The Phase 34 observation window closed
with 2 of 5 pull requests, so the flip is the first step of Phase 37 (see
[Observation window (Phase 34)](#observation-window-phase-34)).

fast release-lane bootstrap=observed with RELEASE_PLEASE_TOKEN configured

The bootstrap check read the open Release Please pull request #11 at head
`21d1bf253e1ee1e8f739adf68e9bac9d691ec115`; its check runs include `fast`
(run 50708384178, success, 32 s, `pull_request`), so the release lane satisfied
the context at that observation. The bootstrap job dispatches only
`public-history.yml`, and `fast.yml` has no `workflow_dispatch`, so a
`GITHUB_TOKEN` push to the Release Please branch produces no `fast` run. The
observed `fast` run therefore implies `RELEASE_PLEASE_TOKEN` was configured.
Configure it before the Phase 37 flip: without it, a Release Please pull
request can never satisfy the required `fast` context.

Required checks before the deferred flip (read 2026-12-21):

{"strict":true,"contexts":["required","actionlint","Conventional PR Title"],"checks":[{"app_id":15368,"context":"required"},{"app_id":null,"context":"actionlint"},{"app_id":null,"context":"Conventional PR Title"}]}

Proposed Phase 37 PATCH body (not sent; the owner confirms it before the
Phase 37 flip):

{"strict":true,"checks":[{"context":"required","app_id":15368},{"context":"actionlint","app_id":-1},{"context":"Conventional PR Title","app_id":-1},{"context":"fast","app_id":15368}]}

No PATCH was sent in Phase 34. The proposal preserves every existing context
and `strict: true`; `fast` is the only addition.

A repository administrator may keep a bypass for an emergency. Record the
reason on the release when it is used. The `Release` workflow remains the only
publishing path.

## Release

Releases are cut at milestone boundaries through a Release Please pull request.
Release Please updates the version in `version.txt`, `CHANGELOG.md`, its
manifest and the `extra-files` in `release-please-config.json`: the core info,
the `library_version` line in `src/qm_libretro.c`, and one annotated line each in
README, retail admission and the install guide. `tools/check-claims.sh` derives
the version from the core info and fails a surface left behind. The core info
line sits between the `x-release-please-start-version` and
`x-release-please-end` comments, which the generic updater reads; the comments
are ignored by RetroArch and by the version extraction in `tools/check.sh` and
`tools/preview-linux.sh`.

1. Merge the milestone's pull requests to `main`. Each one has a Conventional
   Commit title and the `required` Linux gate.
2. The `Release Please` workflow runs on `main` and opens or updates a pull
   request titled `chore(main): release <version>`. With the prerelease
   versioning in `release-please-config.json`, a feature or fix moves
   `0.1.0-preview.3` to `0.1.0-preview.4`; the pull request updates
   `version.txt`, the core info, `.release-please-manifest.json` and
   `CHANGELOG.md`, and carries the release notes.
3. At the milestone boundary, review that pull request and run the owner-media
   qualification: the QA-07 Deck hand-play and the matched-gain re-listen in
   the [install guide](preview-install.md). Owner media and private paths stay
   out of CI.
4. Merge the Release Please pull request. Release Please creates a **draft**
   GitHub release at the release commit. The `Release Please` workflow then
   dispatches `Release` with that tag and commit.
5. The `Release` workflow runs the Linux qualification and the macOS and
   Windows gates at the release commit, refuses unless all three passed at that
   exact revision, and attaches the Linux x86-64 archive and detached checksum
   to the draft release. It never builds or tests owner media.
6. Publication is a separate explicit owner yes. Publish the draft in the
   GitHub UI, or dispatch `Release` from `main` with the same tag and commit
   and `publish=true`; the latter re-runs the three gates before publishing.
   The tag is created at the release commit when the draft is published.

The `Release` workflow is manual (`workflow_dispatch`) and must run from
`main`. It requires the tag to be `v<display_version>` at the release commit,
refuses a tag that points at another revision, and keeps
`tools/release-verify.sh`: the Linux, macOS and Windows jobs must all have
succeeded at the release commit. A missing or skipped gate fails the publish
job, and no gate workflow may use `continue-on-error`. To recover, dispatch
`Release` from `main` with the tag and the full release commit.

`RELEASE_PLEASE_TOKEN` is optional while `fast` is not required. Set it to a
fine-grained PAT with `contents: write`, `pull-requests: write` and
`issues: write` so pushes to the Release Please branch trigger pull-request CI
natively. Without it the workflow dispatches only the Linux gate on the release
branch, and the default `GITHUB_TOKEN` creates the draft release. It becomes
required before the Phase 37 `fast` flip: `fast.yml` has no
`workflow_dispatch`, so a `GITHUB_TOKEN` push cannot produce the `fast`
context. No other repository secret is required, and no private media is used.

The first Release Please run uses the `bootstrap-sha` in
`release-please-config.json` (the v0.1.0-preview.1 tag commit) and the manifest
version `0.1.0-preview.3`, so the first changelog covers the work since the last
published preview. To cut a stable release, set `prerelease` to `false` and
`versioning` to `default` in the config in a normal pull request and review the
resulting Release Please pull request. A release that changes the publication
status must update all five claim surfaces and `tools/check-claims.sh` in the
same pull request; the claim gate is the source of truth.

The `Public history` run qualifies the Linux x86-64 preview on Ubuntu. A manual
or release run retains the bundle. It runs the canonical gate, then builds and
extracts the explicit release bundle, checks the installed module and runs
RetroArch against that exact module. On an x86-64 Linux system with RetroArch,
Xvfb and xauth installed, use `QM_CHECK_PREVIEW_DIR=dist tools/check.sh` for the
same gate. A checkout with uncommitted changes can run the local package
checks. Its build receipt records that the revision identifies the base
checkout.
