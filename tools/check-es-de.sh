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

# normalize FILE: one whitespace-collapsed line, so a claim split across a
# line break is still found.
normalize()
{
    tr '\n' ' ' < "$1" | tr -s '[:space:]' ' '
}

# removed_claim ANCHOR: the sentence beginning at ANCHOR in the pre-rewrite
# guide, recovered from revision 89bacb7 so the planted control text is not
# retyped here.
removed_claim()
{
    git -C "$root" show 89bacb7:docs/preview-install.md |
        tr '\n' ' ' | tr -s '[:space:]' ' ' |
        grep -o "$1[^.]*\." |
        head -n 1
}

deferral=$(removed_claim 'Creating that entry is outside this guide')
launcher_claim=$(removed_claim 'The one-user cap is set by the launcher')
cps1_scope=$(removed_claim 'ES-DE integration beyond the documented CPS-1 route')
for claim in "$deferral" "$launcher_claim" "$cps1_scope"; do
    if [ -z "$claim" ]; then
        printf '%s\n' 'es-de removed-claim text unavailable from revision 89bacb7' >&2
        exit 1
    fi
done

# guide_has_claim FILE CLAIM: the normalized guide still carries CLAIM.
guide_has_claim()
{
    if normalize "$1" | grep -qF -- "$2"; then
        return 0
    fi
    return 1
}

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

# guide_quit_ok FILE: the control table binds quit to L1 + R1 and no longer
# lists the previous View + Menu quit row.
guide_quit_ok()
{
    grep -qE '^\| *L1 *\+ *R1 *\|' "$1" &&
        ! grep -qE '^\| *View \+ Menu *\|' "$1"
}

# guide_ok GUIDE BUILD QUALIFY: the guide is copied verbatim, nothing else
# writes INSTALL.md, the qualifier compares the extracted copy, and the guide
# carries the entry-creation route with none of the three removed claims.
# shellcheck disable=SC2016 # The compared lines are literal source text.
guide_ok()
{
    test -f "$1" &&
        grep -qxF 'cp docs/preview-install.md "$stage/INSTALL.md"' "$2" &&
        test "$(grep -c 'INSTALL\.md' "$2")" -eq 2 &&
        grep -qxF 'cmp -s "$installed/INSTALL.md" "$root/docs/preview-install.md"' "$3" &&
        grep -qF 'ES-DE/custom_systems' "$1" &&
        grep -qF 'xmllint --nonet --noout' "$1" &&
        grep -qF 'libxml2-utils' "$1" &&
        grep -qF '</systemList>' "$1" &&
        grep -qF 'ROMs/quartermuncher' "$1" &&
        grep -qF -- '--appendconfig' "$1" &&
        grep -qF 'input_quit_gamepad_combo = "6"' "$1" &&
        grep -qF 'input_max_users = "1"' "$1" &&
        grep -qF 'case "$package_dir" in' "$1" &&
        grep -qF 'package path cannot be carried into the entry' "$1" &&
        grep -qE 'L1 *\+ *R1' "$1" &&
        guide_quit_ok "$1" &&
        ! guide_has_claim "$1" "$deferral" &&
        ! guide_has_claim "$1" "$launcher_claim" &&
        ! guide_has_claim "$1" "$cps1_scope"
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
printf '%s\n' 'es-de guide steps'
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
grep -vF 'package path cannot be carried into the entry' "$guide" \
    > "$work/guide-path.md"
if guide_ok "$work/guide-path.md" "$build" "$qualify"; then
    printf '%s\n' 'the es-de check accepted a guide without the path refusal' >&2
    exit 1
fi
printf '%s\n' 'refused guide-path'
grep -vF 'xmllint --nonet --noout' "$guide" > "$work/guide-merge.md"
if guide_ok "$work/guide-merge.md" "$build" "$qualify"; then
    printf '%s\n' 'the es-de check accepted a guide without the merge check' >&2
    exit 1
fi
printf '%s\n' 'refused guide-merge'
sed 's|ROMs/quartermuncher|ROMs/removed|g' "$guide" > "$work/guide-rom-dir.md"
if guide_ok "$work/guide-rom-dir.md" "$build" "$qualify"; then
    printf '%s\n' 'the es-de check accepted a guide without the ROM directory' >&2
    exit 1
fi
printf '%s\n' 'refused guide-rom-dir'
sed 's@^| L1 + R1 | Quit to ES-DE |$@| View + Menu | Quit to ES-DE |@' \
    "$guide" > "$work/guide-quit.md"
if guide_ok "$work/guide-quit.md" "$build" "$qualify"; then
    printf '%s\n' 'the es-de check accepted the previous quit row' >&2
    exit 1
fi
printf '%s\n' 'refused guide-quit'
{ cat "$guide"; printf '%s\n' "$deferral"; } > "$work/guide-disclaimer.md"
if guide_ok "$work/guide-disclaimer.md" "$build" "$qualify"; then
    printf '%s\n' 'the es-de check accepted the deferral claim' >&2
    exit 1
fi
printf '%s\n' 'refused guide-disclaimer'
{ cat "$guide"; printf '%s\n' "$launcher_claim"; } > "$work/guide-launcher.md"
if guide_ok "$work/guide-launcher.md" "$build" "$qualify"; then
    printf '%s\n' 'the es-de check accepted the launcher claim' >&2
    exit 1
fi
printf '%s\n' 'refused guide-launcher'
{ cat "$guide"; printf '%s\n' "$cps1_scope"; } > "$work/guide-cps1-scope.md"
if guide_ok "$work/guide-cps1-scope.md" "$build" "$qualify"; then
    printf '%s\n' 'the es-de check accepted the CPS-1 scope claim' >&2
    exit 1
fi
printf '%s\n' 'refused guide-cps1-scope'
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
