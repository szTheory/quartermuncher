#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The CPS-1 compatibility record must name the fixed rows in order, keep every
# candidate unobserved until an owner record says otherwise, stay path-free and
# claim-free, and agree with the pinned set manifests. Every rule has a planted
# defect the matching predicate must refuse, so a rule that never ran cannot
# pass silently.
set -eu
# Numeric parsing and formatting must not follow a comma-decimal locale.
export LC_ALL=C
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-cps1-matrix.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

matrix=$root/docs/cps1-compat-matrix.md
sets=$root/tools/cps1-sets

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

# row_count_ok FILE: exactly three fixed rows plus the owner-extend slot.
row_count_ok()
{
    test "$(rows "$1" | awk 'END { print NR }')" -eq 4
}

# column_count_ok FILE: every data row has nine cells.
column_count_ok()
{
    rows "$1" | awk -F'|' 'NF != 11 { exit 1 }'
}

# row_order_ok FILE: ffight, ghouls, dino, owner-extend slot.
row_order_ok()
{
    test "$(cell "$1" 1 2)" = ffight &&
        test "$(cell "$1" 2 2)" = ghouls &&
        test "$(cell "$1" 3 2)" = dino &&
        test "$(cell "$1" 4 2)" = — &&
        cell "$1" 1 1 | grep -qi 'final fight' &&
        cell "$1" 2 1 | grep -qi "ghouls 'n ghosts" &&
        cell "$1" 3 1 | grep -qi 'cadillacs and dinosaurs' &&
        cell "$1" 4 1 | grep -qi 'owner-extend'
}

# vocabulary_ok FILE: the four closed columns use only their documented values,
# and a row that is not run carries no blocker.
vocabulary_ok()
{
    n=1
    while test "$n" -le 4; do
        validation=$(cell "$1" "$n" 6)
        blocker=$(cell "$1" "$n" 7)
        frontend=$(cell "$1" "$n" 8)
        route=$(cell "$1" "$n" 9)
        case $validation in
            "not run"|pass) ;;
            refused:*)
                case ${validation#refused:} in
                    ''|*[!A-Za-z0-9-]*) return 1 ;;
                esac
                ;;
            *) return 1 ;;
        esac
        case $blocker in
            —|none|set-validation|core-set-admission|cpu-opcode|cpu-bus|cpu-alignment|cpu-vector|cpu-frame|cpu-state|es-de-system|es-de-extension|frontend-content) ;;
            *) return 1 ;;
        esac
        case $frontend in
            listed|"not probed"|es-de-extension|es-de-system|frontend-content) ;;
            *) return 1 ;;
        esac
        case $route in
            qualified|deferred|staged) ;;
            *) return 1 ;;
        esac
        if test "$validation" = "not run" && test "$blocker" != —; then
            return 1
        fi
        if test "$validation" = pass && test "$blocker" = —; then
            return 1
        fi
        if test "$blocker" = none && test "$validation" != pass; then
            return 1
        fi
        n=$((n + 1))
    done
}

# path_free_ok FILE: no home directory and no absolute path token in a cell.
path_free_ok()
{
    ! grep -qE '(^|[^A-Za-z0-9._-])/(Users|home)/[A-Za-z0-9_]' "$1" &&
        rows "$1" | awk -F'|' '{
            for (i = 2; i < NF; i++) {
                value = $i
                gsub(/^[[:space:]]+/, "", value)
                gsub(/[[:space:]]+$/, "", value)
                if (value ~ /^\//) exit 1
                if (value ~ /(^|[[:space:](])\/[A-Za-z0-9._-]/) exit 1
            }
        }'
}

# claim_free_ok FILE: no table row claims support, playability, a boot, a
# screen or a reached state.
claim_free_ok()
{
    ! rows "$1" | grep -Eiq '(^|[^A-Za-z0-9_])(support|supported|works|boot|boots|booted|playable|screen|reached)([^A-Za-z0-9_]|$)'
}

# observed_dated_ok FILE: any row that is not "not run" has a dated Observed
# line carrying the four observation tokens.
observed_dated_ok()
{
    if rows "$1" | awk -F'|' '{
            value = $7
            gsub(/^[[:space:]]+/, "", value)
            gsub(/[[:space:]]+$/, "", value)
            if (value != "not run") found = 1
        }
        END { exit !found }'; then
        grep -qE '^Observed: [0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9] .*validation=[^ ]+ blocker=[^ ]+ screen=[^ ]+ route=[^ ]+' "$1"
    else
        return 0
    fi
}

# manifest_count FILE: the number of non-comment manifest rows.
manifest_count()
{
    awk '!/^[[:space:]]*#/ && NF > 0 { count++ } END { print count + 0 }' "$1"
}

# manifest_total FILE: the sum of the hex sizes as a lowercase 0x value.
manifest_total()
{
    awk '
    function hex(text,    i, value, digit) {
        sub(/^0x/, "", text)
        value = 0
        for (i = 1; i <= length(text); i++) {
            digit = index("0123456789abcdef", tolower(substr(text, i, 1))) - 1
            if (digit < 0) exit 1
            value = value * 16 + digit
        }
        return value
    }
    !/^[[:space:]]*#/ && NF > 0 { total += hex($2) }
    END { printf "0x%x\n", total }
    ' "$1"
}

# manifests_ok FILE SETS_DIR REQUIRE_ALL: every named row agrees with its
# manifest's member count and total size. A missing candidate manifest is
# skipped unless REQUIRE_ALL is 1.
manifests_ok()
{
    target=$1
    manifest_dir=$2
    require_all=$3
    n=1
    while test "$n" -le 4; do
        set_name=$(cell "$target" "$n" 2)
        members=$(cell "$target" "$n" 5)
        if test "$set_name" = —; then
            n=$((n + 1))
            continue
        fi
        manifest=$manifest_dir/$set_name.txt
        if test ! -f "$manifest"; then
            if test "$require_all" = 1; then
                return 1
            fi
            n=$((n + 1))
            continue
        fi
        expected_count=${members%%/*}
        expected_count=$(printf '%s' "$expected_count" | tr -d '[:space:]')
        expected_size=${members#*/}
        expected_size=$(printf '%s' "$expected_size" | tr -d '[:space:]')
        test "$(manifest_count "$manifest")" = "$expected_count" || return 1
        test "$(manifest_total "$manifest")" = "$expected_size" || return 1
        n=$((n + 1))
    done
}

# refuse CASE PREDICATE...: run a predicate and require it to reject the file.
refuse()
{
    name=$1
    shift
    if "$@"; then
        printf 'the cps1 matrix check accepted %s\n' "$name" >&2
        exit 1
    fi
    printf 'refused %s\n' "$name"
}

test -f "$matrix" || {
    printf '%s\n' 'cps1 matrix document missing' >&2
    exit 1
}
row_count_ok "$matrix" || {
    printf '%s\n' 'cps1 matrix row count rejected' >&2
    exit 1
}
printf '%s\n' 'cps1 matrix rows'
column_count_ok "$matrix" || {
    printf '%s\n' 'cps1 matrix column count rejected' >&2
    exit 1
}
printf '%s\n' 'cps1 matrix columns'
row_order_ok "$matrix" || {
    printf '%s\n' 'cps1 matrix row order rejected' >&2
    exit 1
}
printf '%s\n' 'cps1 matrix order'
vocabulary_ok "$matrix" || {
    printf '%s\n' 'cps1 matrix vocabulary rejected' >&2
    exit 1
}
printf '%s\n' 'cps1 matrix vocabulary'
path_free_ok "$matrix" || {
    printf '%s\n' 'cps1 matrix carries a path' >&2
    exit 1
}
printf '%s\n' 'cps1 matrix path-free'
claim_free_ok "$matrix" || {
    printf '%s\n' 'cps1 matrix carries a claim' >&2
    exit 1
}
printf '%s\n' 'cps1 matrix claim-free'
observed_dated_ok "$matrix" || {
    printf '%s\n' 'cps1 matrix observation is undated' >&2
    exit 1
}
printf '%s\n' 'cps1 matrix observations dated'
manifests_ok "$matrix" "$sets" 0 || {
    printf '%s\n' 'cps1 matrix disagrees with a manifest' >&2
    exit 1
}
printf '%s\n' 'cps1 matrix manifests agree'

# Negative controls: each planted matrix defect must be refused.
awk '
    /^\| *Title *\|/ { header = 1; print; next }
    header && /^\|[[:space:]:|-]+\|$/ { body = 1; print; next }
    body && /^\|/ { n++; if (n != 4) print; next }
    { print }
' "$matrix" > "$work/missing-row.md"
refuse missing-row row_count_ok "$work/missing-row.md"
home_cell=$(printf '/%s/example' Users)
sed "s|not probed|$home_cell|" "$matrix" > "$work/home-path.md"
refuse home-path path_free_ok "$work/home-path.md"
sed 's|not probed|supported|' "$matrix" > "$work/support-claim.md"
refuse support-claim claim_free_ok "$work/support-claim.md"
sed 's|not probed|screen|' "$matrix" > "$work/screen-claim.md"
refuse screen-claim claim_free_ok "$work/screen-claim.md"
sed 's|not probed|booted|' "$matrix" > "$work/booted-claim.md"
refuse booted-claim claim_free_ok "$work/booted-claim.md"
first_row=$(rows "$matrix" | sed -n '1p')
second_row=$(rows "$matrix" | sed -n '2p')
awk -v first="$first_row" -v second="$second_row" '
    $0 == first { print second; next }
    $0 == second { print first; next }
    { print }
' "$matrix" > "$work/order-swap.md"
refuse order-swap row_order_ok "$work/order-swap.md"
sed 's|not probed|unknown|' "$matrix" > "$work/frontend-value.md"
refuse frontend-value vocabulary_ok "$work/frontend-value.md"
mkdir "$work/sets"
cp "$sets"/*.txt "$work/sets/"
sed 's|0x10000|0x8000|' "$work/sets/ffight.txt" > "$work/sets/ffight-wrong.txt"
mv "$work/sets/ffight-wrong.txt" "$work/sets/ffight.txt"
refuse control-manifest-size manifests_ok "$matrix" "$work/sets" 0

printf '%s\n' 'cps1 matrix passed'
