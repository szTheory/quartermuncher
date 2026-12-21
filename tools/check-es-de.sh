#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The shipped ES-DE custom-system fragment and RetroArch append-config must
# describe exactly one quartermuncher system with the locked tokens, and the
# archive and guide wiring must carry them. Every rule has a planted defect the
# matching predicate must refuse, so a rule that never ran cannot pass silently.
set -eu
# Numeric parsing and formatting must not follow a comma-decimal locale.
export LC_ALL=C
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-es-de.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

fragment=$root/packaging/es_systems.xml
config=$root/packaging/quartermuncher.cfg
info=$root/packaging/quartermuncher_libretro.info
guide=$root/docs/preview-install.md
build=$root/tools/preview-linux.sh
qualify=$root/tools/qualify-preview.sh

# extension_ok FILE: the extension text holds exactly the two allowed tokens.
extension_ok()
{
    ext=$(sed -n 's:.*<extension>\(.*\)</extension>.*:\1:p' "$1")
    [ -n "$ext" ] || return 1
    # shellcheck disable=SC2086 # The extension text is one token per extension.
    set -- $ext
    [ "$#" -eq 2 ] || return 1
    for e in "$@"; do
        case $e in
            .qmd|.qmff) ;;
            *) return 1 ;;
        esac
    done
}

# well_formed_ok FILE: xmllint accepts the document when it is installed.
well_formed_ok()
{
    command -v xmllint >/dev/null 2>&1 || return 0
    xmllint --nonet --noout "$1" 2>/dev/null
}

# fragment_ok FILE: one quartermuncher system with the locked tokens and no
# cps1 override or loadExclusive, matching the core's extension set.
fragment_ok()
{
    test "$(grep -c '<system>' "$1")" -eq 1 &&
        grep -qx '    <name>quartermuncher</name>' "$1" &&
        grep -qx '    <fullname>QuarterMuncher</fullname>' "$1" &&
        grep -qx '    <path>%ROMPATH%/quartermuncher</path>' "$1" &&
        grep -qx '    <theme>quartermuncher</theme>' "$1" &&
        grep -qF '%EMULATOR_RETROARCH%' "$1" &&
        grep -qF -- '--appendconfig "@PACKAGE_DIR@/quartermuncher.cfg"' "$1" &&
        grep -qF '%CORE_RETROARCH%/quartermuncher_libretro.so' "$1" &&
        grep -qF '%ROM%' "$1" &&
        extension_ok "$1" &&
        ! grep -q '<name>cps1</name>' "$1" &&
        ! grep -q '<loadExclusive' "$1" &&
        well_formed_ok "$1" &&
        grep -qx 'supported_extensions = "qmd|qmff"' "$info"
}

# cfg_ok FILE: exactly the five locked key lines and no other non-empty line.
cfg_ok()
{
    test "$(grep -c . "$1")" -eq 5 &&
        grep -qx 'input_max_users = "1"' "$1" &&
        grep -qx 'config_save_on_exit = "false"' "$1" &&
        grep -qx 'input_quit_gamepad_combo = "6"' "$1" &&
        grep -qx 'confirm_quit = "false"' "$1" &&
        grep -qx 'quit_press_twice = "false"' "$1"
}

# members_ok BUILD QUALIFY: both member lists and the BUILD.txt scope name the
# two shipped files.
members_ok()
{
    grep -q 'es_systems\.xml' "$1" &&
        grep -q 'quartermuncher\.cfg' "$1" &&
        grep -q 'es_systems\.xml' "$2" &&
        grep -q 'quartermuncher\.cfg' "$2" &&
        grep -q 'Scope:.*es_systems\.xml' "$1" &&
        grep -q 'Scope:.*quartermuncher\.cfg' "$1"
}

# guide_ok GUIDE BUILD QUALIFY: the guide is copied verbatim, nothing else
# writes INSTALL.md, and the qualifier compares the extracted copy.
# shellcheck disable=SC2016 # The compared lines are literal source text.
guide_ok()
{
    test -f "$1" &&
        grep -qxF 'cp docs/preview-install.md "$stage/INSTALL.md"' "$2" &&
        test "$(grep -c 'INSTALL\.md' "$2")" -eq 2 &&
        grep -qxF 'cmp -s "$installed/INSTALL.md" "$root/docs/preview-install.md"' "$3"
}

if command -v xmllint >/dev/null 2>&1; then
    xmllint --nonet --noout "$fragment" 2>/dev/null
    printf '%s\n' 'es-de fragment well-formed'
else
    printf '%s\n' 'es-de fragment well-formedness skipped: xmllint absent'
fi
fragment_ok "$fragment" || {
    printf '%s\n' 'es-de fragment rejected' >&2
    exit 1
}
printf '%s\n' 'es-de fragment tokens'
cfg_ok "$config" || {
    printf '%s\n' 'es-de launch settings rejected' >&2
    exit 1
}
printf '%s\n' 'es-de launch settings'
printf '%s\n' 'es-de core metadata'
members_ok "$build" "$qualify" || {
    printf '%s\n' 'es-de member lists rejected' >&2
    exit 1
}
printf '%s\n' 'es-de member lists'
guide_ok "$guide" "$build" "$qualify" || {
    printf '%s\n' 'es-de guide identity rejected' >&2
    exit 1
}
printf '%s\n' 'es-de guide identity'

# Negative controls: each planted fragment or cfg defect must be refused.
sed 's|<name>quartermuncher</name>|<name>other</name>|' "$fragment" > "$work/fragment-system.xml"
if fragment_ok "$work/fragment-system.xml"; then
    printf '%s\n' 'the es-de check accepted a renamed system' >&2
    exit 1
fi
printf '%s\n' 'refused fragment-system'
sed 's|<name>quartermuncher</name>|<name>cps1</name>|' "$fragment" > "$work/fragment-cps1.xml"
if fragment_ok "$work/fragment-cps1.xml"; then
    printf '%s\n' 'the es-de check accepted a cps1 override' >&2
    exit 1
fi
printf '%s\n' 'refused fragment-cps1'
sed 's|<extension>.qmd .qmff</extension>|<extension>.qmd .qmff .zip</extension>|' \
    "$fragment" > "$work/fragment-extensions.xml"
if fragment_ok "$work/fragment-extensions.xml"; then
    printf '%s\n' 'the es-de check accepted a widened extension set' >&2
    exit 1
fi
printf '%s\n' 'refused fragment-extensions'
sed 's| --appendconfig "@PACKAGE_DIR@/quartermuncher.cfg"||' \
    "$fragment" > "$work/fragment-appendconfig.xml"
if fragment_ok "$work/fragment-appendconfig.xml"; then
    printf '%s\n' 'the es-de check accepted a command without the append-config' >&2
    exit 1
fi
printf '%s\n' 'refused fragment-appendconfig'
sed 's|quartermuncher_libretro\.so|fbalpha_libretro.so|' \
    "$fragment" > "$work/fragment-core.xml"
if fragment_ok "$work/fragment-core.xml"; then
    printf '%s\n' 'the es-de check accepted another core' >&2
    exit 1
fi
printf '%s\n' 'refused fragment-core'
awk '{ if ($0 == "  </system>") print "    <loadExclusive/>"; print }' \
    "$fragment" > "$work/fragment-exclusive.xml"
if fragment_ok "$work/fragment-exclusive.xml"; then
    printf '%s\n' 'the es-de check accepted a loadExclusive element' >&2
    exit 1
fi
printf '%s\n' 'refused fragment-exclusive'
sed '/^confirm_quit = "false"$/d' "$config" > "$work/cfg-key.cfg"
if cfg_ok "$work/cfg-key.cfg"; then
    printf '%s\n' 'the es-de check accepted a missing cfg key' >&2
    exit 1
fi
printf '%s\n' 'refused cfg-key'
sed 's|^config_save_on_exit = "false"$|config_save_on_exit = "true"|' \
    "$config" > "$work/cfg-save.cfg"
if cfg_ok "$work/cfg-save.cfg"; then
    printf '%s\n' 'the es-de check accepted a changed save-on-exit value' >&2
    exit 1
fi
printf '%s\n' 'refused cfg-save'
sed 's|^input_quit_gamepad_combo = "6"$|input_quit_gamepad_combo = "5"|' \
    "$config" > "$work/cfg-quit.cfg"
if cfg_ok "$work/cfg-quit.cfg"; then
    printf '%s\n' 'the es-de check accepted a changed quit combo' >&2
    exit 1
fi
printf '%s\n' 'refused cfg-quit'
sed '/es_systems\.xml/d' "$build" > "$work/build-member.xml"
if members_ok "$work/build-member.xml" "$qualify"; then
    printf '%s\n' 'the es-de check accepted a dropped member name' >&2
    exit 1
fi
printf '%s\n' 'refused member-list'
sed '/Scope:.*quartermuncher\.cfg/d' "$build" > "$work/build-scope.xml"
if members_ok "$work/build-scope.xml" "$qualify"; then
    printf '%s\n' 'the es-de check accepted a builder without the cfg scope line' >&2
    exit 1
fi
printf '%s\n' 'refused build-scope'
# shellcheck disable=SC2016 # The compared line is literal source text.
grep -vxF 'cp docs/preview-install.md "$stage/INSTALL.md"' "$build" \
    > "$work/build-guide-copy.xml"
if guide_ok "$guide" "$work/build-guide-copy.xml" "$qualify"; then
    printf '%s\n' 'the es-de check accepted a builder without the guide copy' >&2
    exit 1
fi
printf '%s\n' 'refused guide-copy-line'
# shellcheck disable=SC2016 # The compared line is literal source text.
grep -vxF 'cmp -s "$installed/INSTALL.md" "$root/docs/preview-install.md"' "$qualify" \
    > "$work/qualify-guide.xml"
if guide_ok "$guide" "$build" "$work/qualify-guide.xml"; then
    printf '%s\n' 'the es-de check accepted a qualifier without the guide comparison' >&2
    exit 1
fi
printf '%s\n' 'refused guide-compare'
if command -v xmllint >/dev/null 2>&1; then
    sed 's|</systemList>||' "$fragment" > "$work/fragment-malformed.xml"
    if fragment_ok "$work/fragment-malformed.xml"; then
        printf '%s\n' 'the es-de check accepted a malformed fragment' >&2
        exit 1
    fi
    printf '%s\n' 'refused fragment-malformed'
else
    printf '%s\n' 'es-de malformed control skipped: xmllint absent'
fi

printf '%s\n' 'es-de fragment and launch settings passed'
