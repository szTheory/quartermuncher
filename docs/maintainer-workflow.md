# Maintainer workflow

After cloning, run `git config core.hooksPath .githooks` once. Run
`tools/check.sh` locally. GitHub Actions runs the same gate from a full
source checkout. Add the implementation's checks to this entry point when
they become available.

The hooks and CI reject reserved private paths in the source index and
reachable history. Hooks can be bypassed. Require the Actions job when
configuring branch protection. Review staged content and package contents as
well, since a path check cannot recognize private material copied to an
ordinary source file or log. Use explicit package inputs.

Keep machine-specific assets in ignored local directories or external storage.
The source-only clone contains everything needed to run the source gate.
For a separately provisioned Final Fight set, see
[retail admission](retail-admission.md) for the local verification command.

The manual GitHub Actions run qualifies the Linux x86-64 preview on Ubuntu.
It runs the canonical gate, then builds and extracts the explicit release
bundle, checks the installed module and runs RetroArch against that exact
module. Publish the retained archive and detached checksum from the
successful run. On an x86-64 Linux system with RetroArch, Xvfb and xauth
installed, use `QM_CHECK_PREVIEW_DIR=dist tools/check.sh` for the same gate.
A checkout with uncommitted changes can run the local package checks.
Its build receipt records that the revision identifies the base checkout.
