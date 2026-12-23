#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# The music-tempo record must keep its dated declaration, its failing positive
# control before the comparison, its comparison, pitch/balance and sensitivity
# figures, and its closed no-change verdict; it must stay path-free and make no
# absolute-tempo or timbre-change claim. Every rule has a planted defect the
# matching predicate must refuse, so a rule that never ran cannot pass silently.
set -eu
# Numeric parsing and formatting must not follow a comma-decimal locale.
export LC_ALL=C
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-tempo-record.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

record=$root/docs/music-tempo-record.md

# declaration_dated FILE: the dated declaration carries the exact route/frames,
# classes, tolerance and control lines.
declaration_dated()
{
    grep -qE '^Declared: [0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]$' "$1" &&
        grep -qxF 'route=tools/ffight-play.route frames=3600' "$1" &&
        grep -qxF 'classes=0x10 0x11 0x12 0x14 total' "$1" &&
        grep -qxF 'tolerance cadence=+/-0.1% or +/-2 events; median onset=+/-2%; cumulative drift<=1 frame' "$1" &&
        grep -qxF 'control=atempo=0.95 (1.0524x duration) must fail' "$1"
}

# control_before_comparison FILE: the Positive control heading precedes the
# Comparison heading.
control_before_comparison()
{
    awk '
        /^## Positive control$/ { control = NR }
        /^## Comparison$/ { comparison = NR }
        END { exit !(control && comparison && control < comparison) }
    ' "$1"
}

# control_failed FILE: the recorded positive control carries verdict=fail.
control_failed()
{
    grep -qE '^control .*verdict=fail' "$1"
}

# comparison_complete FILE: the comparison carries the align, both
# comparison-form cadence classes (anchored to reference= so the Probe
# section's count= lines cannot satisfy them), onsets, onset delta, drift and
# power keys.
comparison_complete()
{
    grep -q '^align ' "$1" &&
        grep -q '^cadence 0x10 reference=' "$1" &&
        grep -q '^cadence 0x12 reference=' "$1" &&
        grep -q '^onsets ' "$1" &&
        grep -q '^onset delta ' "$1" &&
        grep -q '^drift ' "$1" &&
        grep -q '^power ' "$1"
}

# pitch_balance_complete FILE: the pitch peak match, the rejected zero-crossing
# method, the oracle crossings, the balance-unavailable reason and exactly four
# aggregate band lines.
pitch_balance_complete()
{
    grep -q '^pitch peak_match ' "$1" &&
        grep -q '^pitch zero_crossing .*method=rejected' "$1" &&
        grep -q '^pitch oracle=439/439' "$1" &&
        grep -q '^balance unavailable reason=channel_sample-static' "$1" &&
        test "$(grep -c '^balance band ' "$1")" -eq 4
}

# verdict_ok FILE: the closed no-change (or fixed) verdict with the residual,
# the route-only claim, the absolute-tempo non-claim, the onset evidence and the
# source attestation.
verdict_ok()
{
    grep -qE '^verdict=(no-change|fixed)$' "$1" &&
        grep -q '^residual=four-operator/envelope' "$1" &&
        grep -qxF 'claim=agreement with pinned MAME on this route only' "$1" &&
        grep -qxF 'absolute_tempo=not-established' "$1" &&
        grep -qxF 'onset_evidence=cadence-conclusive;declared-detector-underpowered;sensitivity-no-divergence' "$1" &&
        grep -qxF 'source_change=none' "$1"
}

# sensitivity_recorded FILE: the Detector sensitivity heading plus the declared
# (underpowered) and calibrated (no-divergence) runs.
sensitivity_recorded()
{
    grep -qxF '## Detector sensitivity' "$1" &&
        grep -qE '^sensitivity declared .*verdict=underpowered$' "$1" &&
        grep -qE '^sensitivity calibrated .*verdict=no-divergence$' "$1"
}

# path_free FILE: no home directory (POSIX or Windows), no drive path, no
# temp/private prefix or tilde path, no private capture directory and no
# capture or bundle filename.
path_free()
{
    ! grep -Eq '(^|[^A-Za-z0-9._-])/(Users|home)/[A-Za-z0-9_]' "$1" &&
        ! grep -Eq '\\Users\\|\\home\\|[A-Za-z]:[\\/]' "$1" &&
        ! grep -Eq '(^|[^A-Za-z0-9._-])/(tmp|private)/|~/' "$1" &&
        ! grep -Eq '\.(wav|pcm|qmff|bundle)([^A-Za-z0-9]|$)' "$1" &&
        ! grep -q '\.local/' "$1" &&
        ! grep -q '\.qmff' "$1"
}

# no_absolute_tempo_claim FILE: no claim that the arcade's tempo is established
# or that the project matches the arcade in absolute terms. Any sentence naming
# "absolute tempo" must negate it, so an affirmative "establishes/proves the
# absolute tempo" cannot slip past the verb-form patterns.
no_absolute_tempo_claim()
{
    ! grep -Eiq 'arcade tempo (is|matches|equals)|tempo is correct|matches the arcade' "$1" &&
        awk '
            { text = text " " $0 }
            END {
                gsub(/[.!?][ \t]+/, "&\n", text)
                count = split(text, sentences, "\n")
                for (i = 1; i <= count; i++) {
                    if (sentences[i] ~ /[Aa]bsolute tempo/) {
                        low = tolower(sentences[i])
                        if (low !~ /(^|[^a-z])(not|never|cannot|no)([^a-z]|$)/) {
                            bad = 1
                        }
                    }
                }
                exit bad
            }
        ' "$1"
}

# no_timbre_change FILE: every source_change= attestation is exactly none, and
# no prose line states a change to an envelope, waveform, TL, pan or level
# parameter.
no_timbre_change()
{
    awk '
        /^source_change=/ {
            count++
            if ($0 != "source_change=none") bad = 1
        }
        END { exit !(count > 0 && !bad) }
    ' "$1" &&
        ! grep -Eiq '(changed|modified|altered|adjusted|retuned).{0,40}(envelope|waveform|TL|pan|level)' "$1"
}

# refuse CASE PREDICATE...: run a predicate and require it to reject the file.
refuse()
{
    name=$1
    shift
    if "$@"; then
        printf 'the tempo record check accepted %s\n' "$name" >&2
        exit 1
    fi
    printf 'refused %s\n' "$name"
}

test -f "$record" || {
    printf '%s\n' 'tempo record missing' >&2
    exit 1
}
printf '%s\n' 'tempo record present'

declaration_dated "$record" || {
    printf '%s\n' 'tempo declaration rejected' >&2
    exit 1
}
printf '%s\n' 'tempo declaration dated'

control_before_comparison "$record" || {
    printf '%s\n' 'tempo control does not precede the comparison' >&2
    exit 1
}
printf '%s\n' 'tempo control before comparison'

control_failed "$record" || {
    printf '%s\n' 'tempo control did not fail' >&2
    exit 1
}
printf '%s\n' 'tempo control failed'

comparison_complete "$record" || {
    printf '%s\n' 'tempo comparison is incomplete' >&2
    exit 1
}
printf '%s\n' 'tempo comparison complete'

pitch_balance_complete "$record" || {
    printf '%s\n' 'tempo pitch or balance is incomplete' >&2
    exit 1
}
printf '%s\n' 'tempo pitch and balance complete'

verdict_ok "$record" || {
    printf '%s\n' 'tempo verdict is not closed' >&2
    exit 1
}
printf '%s\n' 'tempo verdict closed'

sensitivity_recorded "$record" || {
    printf '%s\n' 'tempo sensitivity runs are not recorded' >&2
    exit 1
}
printf '%s\n' 'tempo sensitivity recorded'

path_free "$record" || {
    printf '%s\n' 'tempo record carries a path' >&2
    exit 1
}
printf '%s\n' 'tempo record path-free'

no_absolute_tempo_claim "$record" || {
    printf '%s\n' 'tempo record carries an absolute-tempo claim' >&2
    exit 1
}
printf '%s\n' 'tempo no absolute-tempo claim'

no_timbre_change "$record" || {
    printf '%s\n' 'tempo record asserts a timbre change' >&2
    exit 1
}
printf '%s\n' 'tempo no timbre change'

# Negative controls: each planted record defect must be refused.
sed 's|^Declared: [0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]$|Declared: |' \
    "$record" > "$work/declaration-undated.md"
refuse declaration-undated declaration_dated "$work/declaration-undated.md"

grep -v '^## Positive control$' "$record" > "$work/control-missing.md"
refuse control-missing control_before_comparison "$work/control-missing.md"

sed '/^control /s|verdict=fail|verdict=pass|' \
    "$record" > "$work/control-passed.md"
refuse control-passed control_failed "$work/control-passed.md"

grep -v '^power ' "$record" > "$work/power-missing.md"
refuse power-missing comparison_complete "$work/power-missing.md"

sed '/^cadence 0x10 reference=/d' \
    "$record" > "$work/comparison-cadence-missing.md"
refuse comparison-cadence-missing comparison_complete "$work/comparison-cadence-missing.md"

sed 's|^balance unavailable reason=channel_sample-static mono-mix$|balance channel=1 level_db=0.0 claimed|' \
    "$record" > "$work/balance-claimed.md"
refuse balance-claimed pitch_balance_complete "$work/balance-claimed.md"

awk '/^balance band / { n++; if (n == 4) next } { print }' \
    "$record" > "$work/band-missing.md"
refuse band-missing pitch_balance_complete "$work/band-missing.md"

cp "$record" "$work/absolute-tempo-claim.md"
printf '%s\n' 'absolute tempo matches the arcade.' >> "$work/absolute-tempo-claim.md"
refuse absolute-tempo-claim no_absolute_tempo_claim "$work/absolute-tempo-claim.md"

cp "$record" "$work/absolute-tempo-established.md"
printf '%s\n' 'This establishes the arcade absolute tempo.' >> "$work/absolute-tempo-established.md"
refuse absolute-tempo-established no_absolute_tempo_claim "$work/absolute-tempo-established.md"

cp "$record" "$work/home-path.md"
home_path=$(printf '/%s/example/capture' Users)
printf 'probe captured at %s\n' "$home_path" >> "$work/home-path.md"
refuse home-path path_free "$work/home-path.md"

cp "$record" "$work/windows-home-path.md"
win_home=$(printf 'C:%sUsers%sjon' '\' '\')
printf 'probe captured at %s\n' "$win_home" >> "$work/windows-home-path.md"
refuse windows-home-path path_free "$work/windows-home-path.md"

cp "$record" "$work/tmp-path.md"
printf 'probe captured at %s\n' '/tmp/example' >> "$work/tmp-path.md"
refuse tmp-path path_free "$work/tmp-path.md"

cp "$record" "$work/private-path.md"
printf 'probe captured at %s\n' '/private/tmp/example' >> "$work/private-path.md"
refuse private-path path_free "$work/private-path.md"

cp "$record" "$work/tilde-path.md"
printf 'media at %s\n' '~/media' >> "$work/tilde-path.md"
refuse tilde-path path_free "$work/tilde-path.md"

cp "$record" "$work/capture-filename.md"
printf 'capture %s\n' 'ref-a.wav' >> "$work/capture-filename.md"
refuse capture-filename path_free "$work/capture-filename.md"

grep -v '^verdict=no-change$' "$record" > "$work/verdict-missing.md"
refuse verdict-missing verdict_ok "$work/verdict-missing.md"

sed 's|^source_change=none$|source_change=envelope|' \
    "$record" > "$work/source-change-envelope.md"
refuse source-change-envelope no_timbre_change "$work/source-change-envelope.md"

cp "$record" "$work/timbre-prose-change.md"
printf '%s\n' 'We changed the envelope waveform, TL, pan and level parameters.' >> "$work/timbre-prose-change.md"
refuse timbre-prose-change no_timbre_change "$work/timbre-prose-change.md"

grep -v '^sensitivity declared ' "$record" > "$work/sensitivity-declared-missing.md"
refuse sensitivity-declared-missing sensitivity_recorded "$work/sensitivity-declared-missing.md"

sed 's|^sensitivity calibrated |sensitivity predeclared |' \
    "$record" > "$work/sensitivity-calibrated-relabelled.md"
refuse sensitivity-calibrated-relabelled sensitivity_recorded "$work/sensitivity-calibrated-relabelled.md"

printf '%s\n' 'tempo record passed'
