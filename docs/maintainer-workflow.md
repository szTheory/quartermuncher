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

## Release

The `Public history` run qualifies the Linux x86-64 preview on Ubuntu. Only a
manual or release run retains the bundle. It runs the canonical gate, then builds and extracts the explicit release
bundle, checks the installed module and runs RetroArch against that exact
module. On an x86-64 Linux system with RetroArch, Xvfb and xauth installed,
use `QM_CHECK_PREVIEW_DIR=dist tools/check.sh` for the same gate. A checkout
with uncommitted changes can run the local package checks. Its build receipt
records that the revision identifies the base checkout.

To release, set `display_version`, then dispatch the `Release` workflow from
`main` with the tag `v<display_version>`. The publish job refuses any other
ref. The workflow runs that Linux qualification and
both platform gates at the dispatched revision, and its publish job fails if
any of them failed, was skipped or ran another revision. It attaches the
retained archive and detached checksum to a draft release. Set `publish` to
publish at once. The canonical gate fails if the publish job stops depending on
these gates or if a gate workflow uses `continue-on-error`. Do not create
releases by hand.
