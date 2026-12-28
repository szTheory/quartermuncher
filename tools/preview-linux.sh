#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
if [ "$#" -ne 1 ] || [ "$(uname -s)" != Linux ] || [ "$(uname -m)" != x86_64 ]; then
    printf '%s\n' 'Usage on Linux x86-64: tools/preview-linux.sh OUTPUT_DIRECTORY' >&2
    exit 2
fi

mkdir -p -- "$1"
output=$(CDPATH='' cd -- "$1" && pwd -P)
root=$(git rev-parse --show-toplevel)
cd "$root"
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-preview.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
stage="$work/stage"
installed="$work/installed preview"
mkdir -p "$stage" "$installed" "$work/config" "$work/home"
compiler=${CC:-cc}
archive=quartermuncher-linux-x86_64-preview.tar.gz

set -- -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror
# Clang and GCC name the vendored Z80's implicit conversion warning differently,
# so the vendor-only exception follows the compiler that is running.
conversion_exceptions='-Wno-conversion -Wno-sign-conversion'
if "$compiler" --version 2>/dev/null | grep -q clang; then
    conversion_exceptions='-Wno-implicit-int-conversion -Wno-sign-conversion'
fi
# -fPIC lets the object join the shared module; GCC's default PIE is not enough
# for an external data reference in a shared object.
# shellcheck disable=SC2086 # conversion_exceptions is two fixed flags.
"$compiler" "$@" -O2 -fPIC -fvisibility=hidden -Ivendor/z80 $conversion_exceptions \
    -c vendor/z80/z80.c -o "$work/z80.o"
"$compiler" "$@" -O2 -fPIC -fvisibility=hidden -shared -Wl,--no-undefined \
    -Iinclude -Ivendor/libretro -Ivendor/z80 src/qm_cpu.c src/qm_machine.c src/qm_media.c src/qm_video.c \
    src/qm_sound.c src/qm_sound_bus.c src/qm_ym2151.c src/qm_oki.c src/qm_resampler.c src/qm_ffight.c src/qm_libretro.c "$work/z80.o" \
    -o "$stage/quartermuncher_libretro.so"
tools/check-licenses.sh --module "$stage/quartermuncher_libretro.so"
"$compiler" "$@" -O2 -Iinclude -Itests tools/write-preview-fixture.c -o "$work/write-fixture"
"$work/write-fixture" "$stage/quartermuncher-diagnostic.qmd"
"$compiler" "$@" -O2 -Ivendor/libretro tests/test_installed_core.c -ldl -o "$work/test-installed"
cp packaging/quartermuncher_libretro.info "$stage/"
version=$(sed -n 's/^display_version = "\(.*\)"$/\1/p' "$stage/quartermuncher_libretro.info")
test -n "$version"
cp packaging/es_systems.xml packaging/quartermuncher.cfg "$stage/"
cp docs/preview-install.md "$stage/INSTALL.md"
cp LICENSE THIRD-PARTY-NOTICES.md vendor/libretro/libretro.h "$stage/"
cp vendor/z80/LICENSE "$stage/z80-LICENSE"
source_state=clean
if [ -n "$(git status --porcelain --untracked-files=normal)" ]; then
    source_state='modified; revision identifies the base checkout only'
fi
retroarch_version=$(retroarch --version 2>&1 | grep -Eo '[0-9]+\.[0-9]+\.[0-9]+' | sed -n 1p)
if [ -z "$retroarch_version" ]; then
    printf '%s\n' 'RetroArch version not found' >&2
    exit 1
fi
{
    printf 'Source revision %s\n' "$(git rev-parse HEAD)"
    printf 'Source tree %s\n' "$source_state"
    printf 'Version %s\n' "$version"
    printf 'Environment %s\n' "$(uname -sm)"
    printf 'Compiler '
    "$compiler" --version | sed -n '1p'
    printf 'RetroArch version: %s\n' "$retroarch_version"
    printf '%s\n' \
        'Scope: authored diagnostic on Linux x86-64 RetroArch' \
        'Scope: Final Fight (World, set 1) with locally prepared owner media: coin, Start, fighter selection, then movement and attack in the first section; the game'"'"'s own music and effects play' \
        'Scope: the game'"'"'s own music and effects were measured against pinned MAME at matched frontend gain' \
        'Play is qualified to at least three emulated minutes with no fault' \
        'Scope: this preview is published' \
        'Scope: Final Fight retail sprites compared with the reference only at the declared checkpoints' \
        'Scope: Final Fight selection, then movement and attack in the first section, checked by a libretro harness at the declared checkpoints; real PCM recorded' \
        'Unqualified: play beyond three emulated minutes, tile priority, rowscroll, flip screen, stars' \
        'Scope: The QuarterMuncher ES-DE entry is verified only by an owner session on the exact release archive. The release notes record that session with the archive SHA-256. If they record none for your archive, treat the entry as unverified. Earlier Deck play used the separate CPS-1 route.' \
        'Scope: es_systems.xml is the shipped ES-DE custom system and quartermuncher.cfg is its launch settings' \
        'No scroll layer is deferred; scroll3 is not compared separately with retail reference pixels'
} > "$stage/BUILD.txt"

set -- BUILD.txt INSTALL.md LICENSE THIRD-PARTY-NOTICES.md libretro.h z80-LICENSE \
    es_systems.xml quartermuncher-diagnostic.qmd quartermuncher.cfg quartermuncher_libretro.info quartermuncher_libretro.so
(
    cd "$stage"
    sha256sum "$@" > PAYLOAD.SHA256
    tar --sort=name --mtime='@0' --owner=0 --group=0 --numeric-owner \
        -czf "$work/$archive" "$@" PAYLOAD.SHA256
)
(
    cd "$work"
    sha256sum "$archive" > "$archive.sha256"
    sha256sum -c "$archive.sha256"
    printf '%s\n' "$@" PAYLOAD.SHA256 | LC_ALL=C sort > expected-members
    tar -tzf "$archive" | LC_ALL=C sort > actual-members
    cmp expected-members actual-members
)
tar -xzf "$work/$archive" -C "$installed"
(
    cd "$installed"
    sha256sum -c PAYLOAD.SHA256
)
core="$installed/quartermuncher_libretro.so"
fixture="$installed/quartermuncher-diagnostic.qmd"
grep -Fx 'supported_extensions = "qmd|qmff"' "$installed/quartermuncher_libretro.info"
grep -Fx 'display_name = "QuarterMuncher"' "$installed/quartermuncher_libretro.info"
grep -Fx '    <name>quartermuncher</name>' "$installed/es_systems.xml"
grep -Fx 'input_max_users = "1"' "$installed/quartermuncher.cfg"
"$work/test-installed" "$core" "$fixture" "$version"
if "$work/test-installed" "$core" "$fixture" 0.0.0 > "$work/mismatch.log" 2>&1 ||
    ! grep -q 'library_version' "$work/mismatch.log"; then
    cat "$work/mismatch.log" >&2
    exit 1
fi
printf '%s\n' 'version mismatch refused'

{
    printf 'libretro_directory = "%s"\n' "$installed"
    printf 'libretro_info_path = "%s"\n' "$installed"
    printf 'savefile_directory = "%s"\n' "$work/config"
    printf 'savestate_directory = "%s"\n' "$work/config"
    printf 'system_directory = "%s"\n' "$work/config"
    printf '%s\n' 'config_save_on_exit = "false"' 'history_list_enable = "false"' \
        'audio_enable = "false"' 'video_driver = "gl"' 'video_vsync = "false"'
} > "$work/config/retroarch.cfg"
# RetroArch 1.18 probes GameMode over D-Bus and aborts without a session bus.
session=
if command -v dbus-run-session > /dev/null 2>&1; then
    session='dbus-run-session --'
fi
# The launches, including the qualification below, must not read the caller's
# RetroArch configuration.
unset XDG_CONFIG_HOME
for trial in 1 2; do
    # shellcheck disable=SC2086 # session is empty or two fixed words.
    if ! HOME=$work/home timeout 30s xvfb-run -a $session retroarch --config "$work/config/retroarch.cfg" \
        -L "$core" "$fixture" --max-frames=4 --verbose > "$work/retroarch.log" 2>&1; then
        tail -80 "$work/retroarch.log" >&2
        exit 1
    fi
    if ! grep -F 'QuarterMuncher completed guest frame at cycle 167680' "$work/retroarch.log" ||
        grep -F 'QuarterMuncher guest stopped' "$work/retroarch.log"; then
        tail -80 "$work/retroarch.log" >&2
        exit 1
    fi
    printf 'RetroArch installed launch %s exited cleanly\n' "$trial"
done

# The same checks a tester can run later on this exact archive.
"$root/tools/qualify-preview.sh" --authored "$work/$archive"
# A modified tree cannot be a release candidate, so it is not judged as one.
if [ "$source_state" = clean ]; then
    "$root/tools/check-release-asset.sh" candidate "$work/$archive" "$(git rev-parse HEAD)"
else
    printf '%s\n' 'release asset check skipped: source tree modified'
fi

cat "$installed/BUILD.txt"
cat "$work/$archive.sha256"
cp "$work/$archive" "$work/$archive.sha256" "$output/"
