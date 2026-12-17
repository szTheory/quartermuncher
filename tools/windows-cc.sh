#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# MinGW GCC for the source gate on Windows: use it as CC.
exec gcc -include "$(dirname -- "$0")/windows-binmode.h" "$@"
