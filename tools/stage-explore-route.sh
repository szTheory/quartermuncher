#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Stage the private exploratory ES-DE route only after a second title has a
# dated reached-screen observation. The qualified quartermuncher entry, its
# append-config and the release archive member lists are never touched.
set -eu
# Numeric parsing and formatting must not follow a comma-decimal locale.
export LC_ALL=C
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
fragment=$root/packaging/es_systems-explore.xml
explore_cfg=$root/packaging/quartermuncher-explore.cfg
qualified_cfg=$root/packaging/quartermuncher.cfg
matrix=${MATRIX:-$root/docs/cps1-compat-matrix.md}
package_dir=${PACKAGE_DIR:-$root/packaging}
es_de_dir=${ES_DE_DIR:-$HOME/ES-DE}
rom_root=${ROM_ROOT:-$HOME/ROMs}

usage()
{
    printf '%s\n' 'usage: tools/stage-explore-route.sh | tools/stage-explore-route.sh --self-test' >&2
    exit 2
}

fail()
{
    printf 'cps1 explore route self-test failed: %s\n' "$1" >&2
    exit 1
}

refuse()
{
    printf 'refused %s\n' "$1"
    printf 'explore route refused: %s\n' "$1" >&2
    exit 1
}

# rows FILE: the four data rows of the matrix table, one per line.
rows()
{
    awk '
        /^\| *Title *\|/ { header = 1; next }
        header && /^\|[[:space:]:|-]+\|$/ { body = 1; next }
        body && /^\|/ { print; next }
        body { exit }
    ' "$1"
}

# cell FILE ROW COLUMN: one trimmed cell of the matrix table.
cell()
{
    rows "$1" | awk -F'|' -v r="$2" -v c="$(($3 + 1))" '
        NR == r {
            value = $c
            gsub(/^[[:space:]]+/, "", value)
            gsub(/[[:space:]]+$/, "", value)
            print value
            exit
        }'
}

# reached_screen_ok FILE: a candidate row is pass with no blocker and a dated
# Observed line carries the reached-screen tokens. The control row (ffight) is
# not a second title, so it never satisfies the precondition.
reached_screen_ok()
{
    file=$1
    candidate=0
    n=1
    while test "$n" -le 4; do
        set_name=$(cell "$file" "$n" 2)
        validation=$(cell "$file" "$n" 6)
        blocker=$(cell "$file" "$n" 7)
        if test "$set_name" != ffight && test "$validation" = pass && test "$blocker" = none; then
            candidate=1
        fi
        n=$((n + 1))
    done
    test "$candidate" -eq 1 || return 1
    grep '^Observed: ' "$file" |
        grep 'validation=pass' |
        grep 'blocker=none' |
        grep 'screen=yes' |
        grep -E 'route=(deferred|staged)' > /dev/null
}

# well_formed_ok FILE: xmllint accepts the document when it is installed.
well_formed_ok()
{
    command -v xmllint >/dev/null 2>&1 || return 0
    xmllint --nonet --noout "$1" 2>/dev/null
}

# fragment_ok FILE: one exploratory system with all seven tags and the locked
# tokens, matching the exploratory cfg reference and ROM path.
fragment_ok()
{
    file=$1
    test "$(grep -c '<system>' "$file")" -eq 1 &&
        grep -q '<command ' "$file" &&
        grep -qx '    <name>quartermuncher-explore</name>' "$file" &&
        grep -qx '    <fullname>QuarterMuncher (exploratory)</fullname>' "$file" &&
        grep -qx '    <path>%ROMPATH%/quartermuncher-explore</path>' "$file" &&
        grep -qx '    <extension>.zip .ZIP</extension>' "$file" &&
        grep -qF -- '--appendconfig "@PACKAGE_DIR@/quartermuncher-explore.cfg"' "$file" &&
        grep -qx '    <platform>arcade</platform>' "$file" &&
        grep -qx '    <theme>quartermuncher</theme>' "$file" &&
        well_formed_ok "$file"
}

# explore_cfg_ok FILE: the exploratory cfg is byte-identical to the qualified
# cfg, so the exploratory route cannot drift silently.
explore_cfg_ok()
{
    cmp -s "$1" "$qualified_cfg"
}

# qualified_unchanged BEFORE AFTER: the qualified system block did not change.
qualified_unchanged()
{
    cmp -s "$1" "$2"
}

# extract_qualified FILE: the qualified quartermuncher system block.
extract_qualified()
{
    awk '
        /<system>/ { block = ""; in_block = 1 }
        in_block { block = block $0 "\n" }
        in_block && /<\/system>/ {
            if (block ~ /<name>quartermuncher<\/name>/) printf "%s", block
            in_block = 0
        }
    ' "$1"
}

# archive_lists_ok BUILD QUALIFY: neither archive member list nor the BUILD.txt
# scope names the exploratory route.
archive_lists_ok()
{
    build=$1
    qualify=$2
    ! grep -q 'quartermuncher-explore' "$build" &&
        ! grep -q 'es_systems-explore\.xml' "$build" &&
        ! grep -q 'quartermuncher-explore' "$qualify" &&
        ! grep -q 'es_systems-explore\.xml' "$qualify" &&
        ! grep '^Scope:' "$build" | grep -q 'quartermuncher-explore\|es_systems-explore\.xml'
}

# refuse_case NAME PREDICATE...: require the predicate to reject its input.
refuse_case()
{
    name=$1
    shift
    if "$@"; then
        printf 'the explore route check accepted %s\n' "$name" >&2
        exit 1
    fi
    printf 'refused %s\n' "$name"
}

# expect_refusal NAME STATUS OUTPUT: a staged run exited 1 and named the case.
expect_refusal()
{
    name=$1
    code=$2
    output=$3
    test "$code" -eq 1 || fail "$name did not refuse"
    grep -qx "refused $name" "$output" || { cat "$output" >&2; fail "$name case name"; }
    printf 'refused %s\n' "$name"
}

# stage: run the preconditioned staging.
stage()
{
    reached_screen_ok "$matrix" || refuse reached-screen
    fragment_ok "$fragment" || refuse fragment
    explore_cfg_ok "$explore_cfg" || refuse cfg
    case "$package_dir" in
        *"&"* | *"|"* | *'"'* | *"<"* | *">"*) refuse package-path ;;
    esac

    work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-explore-route.XXXXXXXX")
    trap 'rm -rf "$work"' EXIT
    trap 'exit 1' HUP INT TERM

    mkdir -p -- "$rom_root/quartermuncher-explore"
    custom_dir=$es_de_dir/custom_systems
    target=$custom_dir/es_systems.xml
    mkdir -p -- "$custom_dir"
    sed "s|@PACKAGE_DIR@|$package_dir|g" "$fragment" > "$work/fragment.xml"
    if [ -e "$target" ]; then
        command -v xmllint >/dev/null 2>&1 || refuse xmllint-absent
        xmllint --nonet --noout "$target" 2>/dev/null || refuse malformed-target
        if grep -q '<name>quartermuncher-explore</name>' "$target"; then
            refuse duplicate-entry
        fi
        extract_qualified "$target" > "$work/qualified-before"
        awk -v block="$work/fragment.xml" '
            /<\/systemList>/ {
                while ((getline line < block) > 0)
                    if (line !~ /^<\?xml/ && line !~ /<\/?systemList>/) print line
                close(block)
            }
            { print }
        ' "$target" > "$work/merged.xml"
        xmllint --nonet --noout "$work/merged.xml" 2>/dev/null || refuse malformed-merge
        mv "$work/merged.xml" "$target"
        extract_qualified "$target" > "$work/qualified-after"
        qualified_unchanged "$work/qualified-before" "$work/qualified-after" ||
            refuse qualified-changed
    else
        cp "$work/fragment.xml" "$target"
    fi
    printf 'Observed: %s quartermuncher-explore route staged, validation=pass blocker=none screen=yes route=staged.\n' \
        "$(date -u +%Y-%m-%d)"
}

# self_test: the committed fragment and cfg predicates plus one end-to-end
# staging against a synthetic reached-screen matrix.
self_test()
{
    work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-explore-test.XXXXXXXX")
    trap 'rm -rf "$work"' EXIT
    trap 'exit 1' HUP INT TERM

    fragment_ok "$fragment" || fail 'committed fragment rejected'
    explore_cfg_ok "$explore_cfg" || fail 'exploratory cfg differs from the qualified cfg'
    printf '%s\n' 'cps1 explore fragment and cfg tokens'

    synthetic=$work/matrix.md
    {
        printf '%s\n' '| Title | MAME set | Board | Expected capability | Members | Validation | First blocker | Frontend | Route |'
        printf '%s\n' '|-------|----------|-------|---------------------|---------|------------|---------------|----------|-------|'
        printf '%s\n' '| Final Fight (World, set 1) | ffight | CPS_B_04 | control | 12 / 0x350000 | pass | none | listed | qualified |'
        printf '%s\n' "| Ghouls 'n Ghosts (World, set 1) | ghouls | CPS_B_01 | candidate | 26 / 0x410000 | pass | none | listed | deferred |"
        printf '%s\n' '| Cadillacs and Dinosaurs (World 930201, set 1) | dino | CPS_B_21_QS2 | record | 16 / 0x7a0000 | not run | — | not probed | deferred |'
        printf '%s\n' '| Owner-extend slot | — | — | — | — | not run | — | not probed | deferred |'
        printf '%s\n' ''
        printf '%s\n' 'Observed: 2026-12-21 ghouls reached a screen, validation=pass blocker=none screen=yes route=deferred.'
    } > "$synthetic"

    mkdir -p "$work/esde/custom_systems" "$work/roms" "$work/package"
    cp "$root/packaging/es_systems.xml" "$work/esde/custom_systems/es_systems.xml"
    cp "$root/packaging/quartermuncher-explore.cfg" "$work/package/quartermuncher-explore.cfg"
    extract_qualified "$root/packaging/es_systems.xml" > "$work/qualified-before"

    status=0
    MATRIX="$synthetic" ES_DE_DIR="$work/esde" ROM_ROOT="$work/roms" \
        PACKAGE_DIR="$work/package" "$0" > "$work/out" 2>/dev/null || status=$?
    if test "$status" -ne 0; then
        cat "$work/out" >&2
        fail 'the synthetic reached-screen matrix was refused'
    fi
    grep -q '<name>quartermuncher-explore</name>' "$work/esde/custom_systems/es_systems.xml" ||
        fail 'the exploratory entry is missing'
    grep -q '<name>quartermuncher</name>' "$work/esde/custom_systems/es_systems.xml" ||
        fail 'the qualified entry is missing'
    test -d "$work/roms/quartermuncher-explore" || fail 'the exploratory ROM directory is missing'
    extract_qualified "$work/esde/custom_systems/es_systems.xml" > "$work/qualified-after"
    qualified_unchanged "$work/qualified-before" "$work/qualified-after" ||
        fail 'the qualified block changed'
    grep -q '^Observed: .*validation=pass blocker=none screen=yes route=staged\.$' "$work/out" ||
        fail 'the staged observation line is missing'
    printf '%s\n' 'cps1 explore route staged'

    # The real matrix has only the control's reached-screen observation, so a
    # second title has not reached a screen and the route must stay deferred.
    code=0
    MATRIX="$root/docs/cps1-compat-matrix.md" ES_DE_DIR="$work/esde-real" \
        ROM_ROOT="$work/roms-real" PACKAGE_DIR="$work/package" \
        "$0" > "$work/out" 2>/dev/null || code=$?
    expect_refusal reached-screen "$code" "$work/out"

    # A package path that cannot be carried into the XML is refused.
    code=0
    MATRIX="$synthetic" ES_DE_DIR="$work/esde-path" ROM_ROOT="$work/roms-path" \
        PACKAGE_DIR="$work/a&b" "$0" > "$work/out" 2>/dev/null || code=$?
    expect_refusal package-path "$code" "$work/out"

    # An existing exploratory entry is refused rather than duplicated.
    mkdir -p "$work/esde-dup/custom_systems" "$work/roms-dup"
    cp "$root/packaging/es_systems-explore.xml" "$work/esde-dup/custom_systems/es_systems.xml"
    code=0
    MATRIX="$synthetic" ES_DE_DIR="$work/esde-dup" ROM_ROOT="$work/roms-dup" \
        PACKAGE_DIR="$work/package" "$0" > "$work/out" 2>/dev/null || code=$?
    expect_refusal duplicate-entry "$code" "$work/out"

    # A malformed target is refused before any merge.
    if command -v xmllint >/dev/null 2>&1; then
        mkdir -p "$work/esde-bad/custom_systems" "$work/roms-bad"
        sed 's|</systemList>||' "$root/packaging/es_systems.xml" \
            > "$work/esde-bad/custom_systems/es_systems.xml"
        code=0
        MATRIX="$synthetic" ES_DE_DIR="$work/esde-bad" ROM_ROOT="$work/roms-bad" \
            PACKAGE_DIR="$work/package" "$0" > "$work/out" 2>/dev/null || code=$?
        expect_refusal malformed-target "$code" "$work/out"
    else
        printf '%s\n' 'cps1 explore malformed target control skipped: xmllint absent'
    fi

    # A changed qualified block is detected by the byte comparison.
    extract_qualified "$root/packaging/es_systems.xml" > "$work/qualified-before"
    sed 's|<theme>quartermuncher</theme>|<theme>other</theme>|' \
        "$work/qualified-before" > "$work/qualified-changed"
    refuse_case qualified-changed qualified_unchanged \
        "$work/qualified-before" "$work/qualified-changed"

    # Planted fragment defects: a missing tag and the qualified extension set.
    sed '/<theme>quartermuncher<\/theme>/d' "$fragment" > "$work/fragment-theme.xml"
    refuse_case fragment-theme fragment_ok "$work/fragment-theme.xml"
    sed 's|<extension>.zip .ZIP</extension>|<extension>.qmd .qmff</extension>|' \
        "$fragment" > "$work/fragment-extension.xml"
    refuse_case fragment-extension fragment_ok "$work/fragment-extension.xml"

    # Planted cfg drift: one changed byte is refused by the cmp.
    sed 's|input_max_users = "1"|input_max_users = "2"|' \
        "$explore_cfg" > "$work/cfg-byte.cfg"
    refuse_case cfg-byte explore_cfg_ok "$work/cfg-byte.cfg"

    # The archive member lists and the BUILD.txt scope exclude the route.
    archive_lists_ok "$root/tools/preview-linux.sh" "$root/tools/qualify-preview.sh" ||
        fail 'an archive list names the exploratory route'
    printf '%s\n' 'cps1 explore archive lists exclude the route'
    { printf '%s\n' '# quartermuncher-explore'; cat "$root/tools/preview-linux.sh"; } \
        > "$work/preview-planted.sh"
    refuse_case archive-list archive_lists_ok \
        "$work/preview-planted.sh" "$root/tools/qualify-preview.sh"

    printf '%s\n' 'cps1 explore route controls passed'
}

case "${1:-}" in
    --self-test)
        [ "$#" -eq 1 ] || usage
        self_test
        ;;
    '')
        stage
        ;;
    *)
        usage
        ;;
esac
