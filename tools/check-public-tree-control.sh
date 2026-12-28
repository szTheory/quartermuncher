#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Negative control for check-public-tree.sh in throwaway repositories under
# DIRECTORY, which must not exist yet. The caller removes it.
set -eu
[ "$#" -eq 1 ]
check=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)/check-public-tree.sh
mkdir "$1"
cd "$1"
unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_COMMON_DIR

commit()
{
    git -c user.name=control -c user.email=control@example.invalid \
        -c commit.gpgsign=false -c core.hooksPath=no-hooks commit -q -m control
}

accepts()
{
    "$check" "$@" > diagnostic 2>&1 || {
        cat diagnostic >&2
        printf 'public tree check refused a clean repository: %s\n' "$*" >&2
        exit 1
    }
}

# refuses MESSAGE ARGUMENT...: refused, and for this reason.
refuses()
{
    message=$1
    shift
    status=0
    "$check" "$@" > diagnostic 2>&1 || status=$?
    if [ "$status" -ne 1 ] || ! grep -q "$message" diagnostic; then
        cat diagnostic >&2
        printf 'public tree check did not refuse: %s\n' "$*" >&2
        exit 1
    fi
}

git init -q private-path
cd private-path
# The diagnostic file stays untracked. URLs and placeholders are not accounts.
# shellcheck disable=SC2016 # The placeholder is literal.
printf '%s\n' 'https://example.org/home/page' '/Users/<name> /home/$USER' > notes
git add notes
commit
accepts --index
accepts --history HEAD
mkdir .planning
: > .planning/state
git add -f .planning/state
commit
refuses 'reserved private path' --index
refuses 'reserved private path' --history HEAD
git rm -q -r .planning
commit
accepts --index
refuses 'reserved private path' --history HEAD

cd ..
git init -q home-path
cd home-path
# Assembled here so that this script holds no such path itself.
for parent in Users home; do
    printf 'root = "/%s/%s/project"\n' "$parent" someone > settings
    git add settings
    refuses 'home directory path' --index
    printf '/%s/%s\n' "$parent" someone > settings
    git add settings
    refuses 'home directory path' --index
done

cd ..
git init -q media
cd media
printf 'authored\n' > notes
git add notes
commit
accepts --index
accepts --history HEAD
: > set.QMFF
git add -f set.QMFF
refuses 'prepared set or ROM archive' --index
commit
refuses 'prepared set or ROM archive' --history HEAD
git rm -q set.QMFF
commit
accepts --index
refuses 'prepared set or ROM archive' --history HEAD
printf '%s\n' 'public tree check refuses private paths, home directory paths and prepared sets'
