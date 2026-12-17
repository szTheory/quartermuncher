#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Fail unless the Linux, macOS and Windows gates each passed this revision. A
# skipped job leaves its revision empty.
set -eu
status=0
test -n "${GITHUB_SHA:-}" || { printf '%s\n' 'release refused: no revision' >&2; exit 1; }
for gate in "linux result:${LINUX_RESULT:-}:success" \
    "platforms result:${PLATFORMS_RESULT:-}:success" \
    "linux revision:${LINUX_SHA:-}:$GITHUB_SHA" \
    "macos revision:${MACOS_SHA:-}:$GITHUB_SHA" \
    "windows revision:${WINDOWS_SHA:-}:$GITHUB_SHA"; do
    name=${gate%%:*}
    rest=${gate#*:}
    if [ "${rest%%:*}" != "${rest#*:}" ]; then
        printf 'release refused: %s\n' "$name" >&2
        status=1
    fi
done
exit "$status"
