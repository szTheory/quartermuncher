#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu
# Numeric parsing and formatting must not follow a comma-decimal locale.
export LC_ALL=C
# The fast mode cannot stand in for a form it does not run.
if [ "${QM_CHECK_FAST:-0}" = 1 ] &&
    { [ "${QM_CHECK_SANITIZE:-0}" = 1 ] || [ "${QM_CHECK_ANALYZE:-0}" = 1 ] || [ -n "${QM_CHECK_PREVIEW_DIR:-}" ]; }; then
    printf '%s\n' 'QM_CHECK_FAST cannot combine with sanitizer, analyzer or preview mode' >&2
    exit 1
fi
cd "$(git rev-parse --show-toplevel)"
gate_start=$(date +%s)
# step NAME START: print one group's wall time as a parseable mark.
step()
{
    printf 'step %s seconds=%s\n' "$1" "$(( $(date +%s) - $2 ))"
}

# CPU accounting uses the POSIX `times` builtin. `times` must be redirected to a
# file as a direct statement: the command-substitution and pipeline forms run
# the builtin in a subshell whose counters start at zero and report 0m0.000s.
# The output format differs by shell (dash six decimals, bash three), so awk
# parses the %dm%fs shape rather than a fixed width.
times_sum()
{
    awk '
    {
        for (i = 1; i <= NF; i++) {
            v = $i
            sub(/s$/, "", v)
            n = split(v, p, "m")
            if (n == 2) total += p[1] * 60 + p[2]
        }
    }
    END { printf "%.3f", total }
    ' "$1"
}

times_delta()
{
    awk -v a="$(times_sum "$2")" -v b="$(times_sum "$1")" \
        'BEGIN { printf "%.3f", a - b }'
}

# 86400 marks a platform whose `times` cannot see the digest, so zero is real there.
check_cpu_bound()
{
    awk -v cpu="$1" -v bound="$2" \
        'BEGIN { exit !(cpu ~ /^[0-9]+([.][0-9]+)?$/ && (cpu > 0 || bound == 86400) && cpu <= bound) }'
}
step_start=$(date +%s)
# Every shell script is linted where shellcheck is installed, so a new script is
# covered by default. The two named files carry findings that predate this rule.
# SC2015 is excluded because CI's 0.9 reports it where newer releases do not.
if command -v shellcheck > /dev/null 2>&1; then
    set --
    for script in tools/*.sh; do
        case $script in
            tools/check-release-gate.sh | tools/check-tempo-record.sh) ;;
            *) set -- "$@" "$script" ;;
        esac
    done
    shellcheck --exclude=SC2015 "$@"
    printf '%s\n' 'shellcheck passed'
else
    printf '%s\n' 'shellcheck skipped: shellcheck absent'
fi
tools/check-public-tree.sh --index
tools/check-public-tree.sh --history HEAD
tools/check-release-gate.sh
tools/check-licenses.sh
tools/check-claims.sh
tools/check-es-de.sh
tools/check-release-asset.sh --self-test
tools/release-draft.sh --self-test
# The Deck session script runs on Linux, so its dry run does too.
if [ "$(uname -s)" = Linux ]; then
    bash tools/deck-session.sh self-test
else
    printf '%s\n' 'deck session self-test skipped: not Linux'
fi
tools/check-cps1-matrix.sh
tools/check-tempo-record.sh
tools/stage-explore-route.sh --self-test

# The licence audit must refuse a malformed manifest line rather than read an
# empty identifier and stop checking the lines after it.
licence_probe=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-licence-probe.XXXXXXXX")
cp vendor/SPDX.txt "$licence_probe/manifest.txt"
printf '%s\n' 'vendor/z80/z80.c' 'vendor/z80/z80.h GPL-2.0 vendor/z80/LICENSE' >> "$licence_probe/manifest.txt"
if tools/check-licenses.sh --manifest "$licence_probe/manifest.txt" > "$licence_probe/log" 2>&1; then
    rm -rf "$licence_probe"
    printf '%s\n' 'licence audit accepted a path-only manifest line' >&2
    exit 1
fi
grep -q 'does not carry a path, an identifier and a notice' "$licence_probe/log"
rm -rf "$licence_probe"
printf '%s\n' 'malformed manifest line refused'

source_root=$PWD
preview_output=${QM_CHECK_PREVIEW_DIR:-}
work=$(mktemp -d "${TMPDIR:-/tmp}/quartermuncher-check.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM
cd "$work"
"$source_root/tools/check-public-tree-control.sh" "$work/public-tree"

# The analyzer flag selector must name its compiler: clang gets the conversion
# pair and a non-clang compiler is refused with the exact line, so the vendored
# Z80 never receives a clang-only pair under GCC.
mkdir "$work/analyzer-stubs"
printf '#!/bin/sh\nprintf "%%s\\n" "clang version 18.1.0"\n' > "$work/analyzer-stubs/clang"
printf '#!/bin/sh\nprintf "%%s\\n" "cc (Ubuntu 13.3.0) 13.3.0"\n' > "$work/analyzer-stubs/gcc"
chmod +x "$work/analyzer-stubs/clang" "$work/analyzer-stubs/gcc"
test "$("$source_root/tools/analyzer-compiler.sh" "$work/analyzer-stubs/clang")" = \
    '-Wno-implicit-int-conversion -Wno-sign-conversion' ||
    { printf 'analyzer compiler control: clang pair not selected\n' >&2; exit 1; }
analyzer_status=0
"$source_root/tools/analyzer-compiler.sh" "$work/analyzer-stubs/gcc" \
    > "$work/analyzer-refusal" 2>&1 || analyzer_status=$?
test "$analyzer_status" -eq 1 &&
    test "$(cat "$work/analyzer-refusal")" = 'analyzer refused: --analyze requires clang' ||
    { cat "$work/analyzer-refusal" >&2; printf 'analyzer compiler control: non-clang not refused\n' >&2; exit 1; }
printf 'analyzer compiler control passed\n'
# The CPU bound control is cheap and must run in every mode, including fast.
check_cpu_bound 1 2 ||
    { printf 'cpu bound control rejected a value under the bound\n' >&2; exit 1; }
if check_cpu_bound 3 2; then
    printf 'cpu bound control accepted a value over the bound\n' >&2
    exit 1
fi
# An empty or zero value is a parse failure, not a fast run.
if check_cpu_bound '' 2 || check_cpu_bound 0.000 2; then
    printf 'cpu bound control accepted an unparsed value\n' >&2
    exit 1
fi
printf '%s\n' 'cpu bound control passed'
step static "$step_start"

step_start=$(date +%s)
compiler=${CC:-cc}
set -- -std=c11 -pedantic -Wall -Wextra -Wconversion -Wsign-conversion -Werror
if [ "${QM_CHECK_SANITIZE:-0}" = 1 ]; then
    set -- "$@" -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
fi
set -- "$@" -I"$source_root/include" -I"$source_root/vendor/z80"
"$compiler" "$@" -I"$source_root/vendor/libretro" -fsyntax-only "$source_root/src/qm_libretro.c"
"$compiler" "$@" -I"$source_root/tests" -fsyntax-only "$source_root/tools/write-preview-fixture.c"
"$compiler" "$@" -I"$source_root/vendor/libretro" -fsyntax-only "$source_root/tests/test_installed_core.c"
"$compiler" "$@" -I"$source_root/src" -c "$source_root/src/qm_cpu.c" "$source_root/src/qm_machine.c" "$source_root/src/qm_media.c" "$source_root/src/qm_video.c" "$source_root/src/qm_sound.c" "$source_root/src/qm_sound_bus.c" "$source_root/src/qm_ym2151.c" "$source_root/src/qm_oki.c" "$source_root/src/qm_resampler.c" "$source_root/src/qm_ffight.c"

# The vendored Z80 core is compiled once, outside the strict list, with only
# the two conversion exceptions its upstream code needs. Sanitizer flags in
# "$@" still reach it. Clang and GCC name the implicit conversion warning
# differently, so the exception follows the compiler that is running.
conversion_exceptions='-Wno-conversion -Wno-sign-conversion'
if "$compiler" --version 2>/dev/null | grep -q clang; then
    conversion_exceptions='-Wno-implicit-int-conversion -Wno-sign-conversion'
fi
# -fPIC lets the same object join the shared core; GCC's default PIE is not
# enough for an external data reference in a shared object.
# shellcheck disable=SC2086 # conversion_exceptions is two fixed flags.
"$compiler" "$@" -fPIC $conversion_exceptions \
    -c "$source_root/vendor/z80/z80.c" -o z80.o
step compile "$step_start"

step_start=$(date +%s)
# The retail input and video path through the adapter runs first, so a broken
# mapping is reported by this test. Only this build renames the bundle loader.
retail_loader=-Dqm_machine_load_ffight_bundle=qm_test_load_retail
"$compiler" "$@" "$retail_loader" -I"$source_root/src" -I"$source_root/vendor/libretro" -c "$source_root/src/qm_libretro.c" -o retail-libretro.o
"$compiler" "$@" -I"$source_root/src" -I"$source_root/vendor/libretro" -c "$source_root/tests/test_retail_libretro.c" -o retail-test.o
"$compiler" "$@" retail-libretro.o retail-test.o qm_ffight.o qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o -o test-retail-libretro
./test-retail-libretro

# The shared core through dlopen, built with the same flags as the tests.
"$compiler" "$@" -fPIC -shared -I"$source_root/src" -I"$source_root/vendor/libretro" \
    "$source_root/src/qm_cpu.c" "$source_root/src/qm_machine.c" "$source_root/src/qm_media.c" "$source_root/src/qm_video.c" \
    "$source_root/src/qm_sound.c" "$source_root/src/qm_sound_bus.c" "$source_root/src/qm_ym2151.c" "$source_root/src/qm_oki.c" "$source_root/src/qm_resampler.c" "$source_root/src/qm_ffight.c" "$source_root/src/qm_libretro.c" -o authored-core.so z80.o
"$compiler" "$@" -I"$source_root/tests" "$source_root/tools/write-preview-fixture.c" -o write-fixture
./write-fixture authored.qmd
"$compiler" "$@" -I"$source_root/vendor/libretro" "$source_root/tests/test_installed_core.c" -ldl -o test-installed
version=$(sed -n 's/^display_version = "\(.*\)"$/\1/p' "$source_root/packaging/quartermuncher_libretro.info")
./test-installed "$work/authored-core.so" authored.qmd "$version"

"$compiler" "$@" -I"$source_root/src" qm_ffight.o qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o "$source_root/tests/test_ffight.c" -o test-ffight
"$compiler" "$@" -I"$source_root/src" qm_ffight.o qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o "$source_root/tools/qm-ffight.c" -o verify-ffight
"$compiler" "$@" -I"$source_root/src" qm_video.o "$source_root/tests/test_video.c" -o test-video
./test-video
"$compiler" "$@" -I"$source_root/src" qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o "$source_root/tests/test_cpu.c" -o test-cpu
./test-cpu
"$compiler" "$@" -I"$source_root/src" -I"$source_root/tests" qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o "$source_root/tests/test_sound_bus.c" -o test-sound-bus
./test-sound-bus
"$compiler" "$@" -I"$source_root/src" -I"$source_root/tests" "$source_root/src/qm_ym2151.c" "$source_root/src/qm_resampler.c" "$source_root/tests/test_ym2151.c" -o test-ym2151
./test-ym2151
"$compiler" "$@" -I"$source_root/src" -I"$source_root/tests" "$source_root/src/qm_oki.c" "$source_root/src/qm_resampler.c" "$source_root/tests/test_oki.c" -o test-oki
./test-oki
# The resampler path is integer-only: no floating type in its implementation.
if grep -Eq '\b(float|double)\b' "$source_root/src/qm_resampler.c"; then
    printf '%s\n' 'the resampler uses a floating type' >&2
    exit 1
fi
printf '%s\n' 'resampler is integer-only'
# The loader refusals and the Final Fight unit test are unit checks, so they run
# with the rest of the unit block rather than after the mutation controls.
expect_refusal()
{
    expected=$1
    shift
    if ./verify-ffight "$@" > ffight-diagnostic 2>&1; then
        return 1
    fi
    test "$(cat ffight-diagnostic)" = "$expected"
}

expect_refusal 'Missing member ff_42.11h.' "$work/ff_36.11f"
expect_refusal 'Missing member ff_42.11h.' --prepare "$work/private.qmff" "$work/ff_36.11f"
test ! -e "$work/private.qmff"
expect_refusal 'Missing member ff_42.11h.' --startup "$work/ff_36.11f"
expect_refusal 'Missing member ff_42.11h.' --checkpoint "$work/ff_36.11f"
expect_refusal 'Missing member ff_42.11h.' --object-clear "$work/ff_36.11f"
expect_refusal 'Missing member ff_42.11h.' --palette-clear "$work/ff_36.11f"
expect_refusal 'Expected sixteen palette words as 64 hexadecimal digits.' --palette-populate
expect_refusal 'Expected sixteen palette words as 64 hexadecimal digits.' --palette-populate bad
expect_refusal 'Missing member ff_42.11h.' --palette-populate \
    0000000000000000000000000000000000000000000000000000000000000000 "$work/ff_36.11f"
expect_refusal 'Expected sixteen palette words as 64 hexadecimal digits.' --cps-b-self-test
expect_refusal 'Missing member ff_42.11h.' --cps-b-self-test \
    0000000000000000000000000000000000000000000000000000000000000000 "$work/ff_36.11f"
expect_refusal 'Expected sixteen palette words as 64 hexadecimal digits.' --palette-self-test
expect_refusal 'Missing member ff_42.11h.' --palette-self-test \
    0000000000000000000000000000000000000000000000000000000000000000 "$work/ff_36.11f"
expect_refusal 'Duplicate member ff_36.11f.' "$work/ff_36.11f" "$work/other/ff_36.11f"
expect_refusal 'Unexpected runtime member.' "$work/unexpected"
: > ff_36.11f
expect_refusal 'Unreadable, non-regular, or wrong-sized member ff_36.11f.' \
    "$work/ff_36.11f" ff_42.11h ff_37.12f ffe_43.12h ff-32m.8h ff-5m.7a \
    ff-7m.9a ff-1m.3a ff-3m.5a ff_09.12b ff_18.11c ff_19.12c
mkdir linked
dd if=/dev/zero of=authored-member bs=131072 count=1 2>/dev/null
ln -s "$work/authored-member" linked/ff_36.11f
expect_refusal 'Unreadable, non-regular, or wrong-sized member ff_36.11f.' \
    "$work/linked/ff_36.11f" ff_42.11h ff_37.12f ffe_43.12h ff-32m.8h ff-5m.7a \
    ff-7m.9a ff-1m.3a ff-3m.5a ff_09.12b ff_18.11c ff_19.12c
./test-ffight
"$compiler" "$@" -I"$source_root/src" qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o "$source_root/tests/test_phase1.c" -o test-phase1
"$compiler" "$@" qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o "$source_root/tests/test_phase1_consumer.c" -o test-consumer
./test-phase1
./test-consumer
# The version-2 refusal must stay in the loader test, not vanish silently.
grep -q 'QM_LOAD_VERSION' "$source_root/tests/test_phase2.c"
"$compiler" "$@" -I"$source_root/src" qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o "$source_root/tests/test_phase2.c" -o test-interactive
./test-interactive
"$compiler" "$@" -I"$source_root/src" qm_ffight.o qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o "$source_root/tools/qm-checkpoint.c" -o qm-checkpoint
status=0
./qm-checkpoint > checkpoint-diagnostic 2>&1 || status=$?
test "$status" -eq 2
grep -q '^usage:' checkpoint-diagnostic
printf '%s\n' 'checkpoint usage refused'
# The authored digest must be identical across two fresh processes.
"$compiler" "$@" -I"$source_root/src" -I"$source_root/tests" -I"$source_root/vendor/z80" \
    qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o \
    "$source_root/tools/qm-sound-digest.c" -o qm-sound-digest
./qm-sound-digest > digest-a
./qm-sound-digest > digest-b
cmp digest-a digest-b
printf '%s\n' 'sound digest stable'
# The version refusal is a gate control, not only a loader-test side path.
status=0
./qm-sound-digest --corrupt-version > corrupt-digest 2>&1 || status=$?
test "$status" -eq 2
test "$(cat corrupt-digest)" = 'Refused: unsupported media version.'
printf '%s\n' 'sound digest version refusal passed'
# The exploratory set tools share one validate-then-boot path: the validator
# refuses a bad set before the runner reads it, and the runner reports the
# core's own admission result. A host without python3 prints its explicit skip
# line and the C-only controls still run.
"$compiler" "$@" -I"$source_root/src" qm_ffight.o qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o "$source_root/tools/qm-explore-set.c" -o qm-explore-set
"$source_root/tools/validate-set.sh" --self-test
printf '%s\n' 'validate-set self-test passed'
"$source_root/tools/explore-set.sh" --self-test
printf '%s\n' 'cps1 explore controls passed'
step unit "$step_start"
# The fast required signal stops here: the static checks, strict compile and
# unit tests are the whole fast subset. The excluded blocks below never run in
# this mode, so a fast run cannot report a mutant, speed-floor, digest, witness,
# recipe, analyzer or bundle result.
if [ "${QM_CHECK_FAST:-0}" = 1 ]; then
    printf '%s\n' 'fast subset complete'
    exit 0
fi

# The speed floor times an optimised authored run. Sanitizer and analyzer builds
# have no rate worth judging.
step_start=$(date +%s)
if [ "${QM_CHECK_SANITIZE:-0}" = 1 ] || [ "${QM_CHECK_ANALYZE:-0}" = 1 ]; then
    printf 'speed floor skipped\n'
else
    "$compiler" "$@" -O2 -I"$source_root/src" "$source_root/src/qm_cpu.c" "$source_root/src/qm_machine.c" \
        "$source_root/src/qm_media.c" "$source_root/src/qm_video.c" "$source_root/src/qm_sound.c" \
        "$source_root/src/qm_sound_bus.c" "$source_root/src/qm_ym2151.c" "$source_root/src/qm_oki.c" "$source_root/src/qm_resampler.c" \
        "$source_root/tests/test_speed.c" z80.o -o test-speed
    ./test-speed
    # Plant: a stall in every rendered frame must miss the floor.
    test "$(grep -c 'sprite-render' "$source_root/src/qm_machine.c")" -eq 1
    awk '{ print } /sprite-render/ { print "        void qm_test_stall(void); qm_test_stall();" }' \
        "$source_root/src/qm_machine.c" > mutant.c
    "$compiler" "$@" -Wno-error -O2 -I"$source_root/src" "$source_root/src/qm_cpu.c" mutant.c \
        "$source_root/src/qm_media.c" "$source_root/src/qm_video.c" "$source_root/src/qm_sound.c" \
        "$source_root/src/qm_sound_bus.c" "$source_root/src/qm_ym2151.c" "$source_root/src/qm_oki.c" "$source_root/src/qm_resampler.c" "$source_root/tests/test_speed.c" z80.o -o test-mutant > mutant.log 2>&1 ||
        { cat mutant.log; printf 'mutant speed-floor did not compile\n' >&2; exit 1; }
    status=0
    (./test-mutant) > mutant.log 2>&1 || status=$?
    test "$status" -eq 1 && grep -q '^speed floor missed' mutant.log ||
        { cat mutant.log; printf 'mutant speed-floor survived\n' >&2; exit 1; }
    printf 'mutant speed-floor caught\n'
fi
step speed "$step_start"

step_start=$(date +%s)
# Mutation control: without the marked line, the named test must fail. Warnings
# are not errors here, so a value the line leaves unused cannot stand in for it.
for case in stack-swap:qm_cpu:cpu zero-flag:qm_cpu:cpu \
    retail-input:qm_machine:retail coin-lockout:qm_machine:retail \
    latch-range:qm_machine:cpu \
    adapter-coin:qm_libretro:retail frame-video:qm_libretro:retail \
    retail-audio:qm_libretro:retail shift-overflow:qm_cpu:cpu \
    decimal-carry:qm_cpu:cpu descriptor:qm_libretro:retail \
    latch-decode:qm_sound_bus:bus bank-select:qm_sound_bus:bus \
    z80-clock:qm_sound_bus:bus \
    open-bus:qm_sound_bus:bus oki-mix:qm_sound_bus:bus \
    timer-period:qm_ym2151:ym2151 irq-level:qm_ym2151:ym2151 \
    key-on-mask:qm_ym2151:ym2151 resampler-phase:qm_resampler:ym2151 \
    resampler-anchor:qm_resampler:oki \
    phrase-bounds:qm_oki:oki pin7-divisor:qm_oki:oki \
    ignore-start:qm_oki:oki oki-status:qm_oki:oki \
    bundle-sound:qm_ffight:ffight \
    bundle-sound-bus:qm_sound_bus:ffight; do
    mutant=${case%%:*}
    test_name=${case##*:}
    unit=${case#*:}
    unit=${unit%:*}
    test "$(grep -c "mutate: $mutant" "$source_root/src/$unit.c")" -eq 1
    sed "/mutate: $mutant/d" "$source_root/src/$unit.c" > mutant.c
    define=
    if [ "$unit" = qm_libretro ]; then
        define=$retail_loader
    fi
    # test-cpu links as source; the retail test links its prebuilt objects.
    if [ "$test_name" = cpu ]; then
        set_test=$source_root/tests/test_cpu.c
    elif [ "$test_name" = bus ]; then
        set_test=$source_root/tests/test_sound_bus.c
    elif [ "$test_name" = ym2151 ]; then
        set_test=$source_root/tests/test_ym2151.c
    elif [ "$test_name" = oki ]; then
        set_test=$source_root/tests/test_oki.c
    elif [ "$test_name" = ffight ]; then
        set_test=$source_root/tests/test_ffight.c
    else
        set_test=retail-test.o
    fi
    adapter=retail-libretro.o
    ffight=qm_ffight.o
    cpu=qm_cpu.o
    machine=qm_machine.o
    bus=qm_sound_bus.o
    ym=qm_ym2151.o
    oki=qm_oki.o
    resampler=qm_resampler.o
    case $unit in
        qm_cpu) cpu=mutant.o ;;
        qm_machine) machine=mutant.o ;;
        qm_libretro) adapter=mutant.o ;;
        qm_sound_bus) bus=mutant.o ;;
        qm_ym2151) ym=mutant.o ;;
        qm_oki) oki=mutant.o ;;
        qm_resampler) resampler=mutant.o ;;
        qm_ffight) ffight=mutant.o ;;
    esac
    case $test_name in
        retail) ;;
        ffight) adapter= ;;
        *) adapter=; ffight= ;;
    esac
    { "$compiler" "$@" -Wno-error ${define:+"$define"} -I"$source_root/src" \
            -I"$source_root/tests" -I"$source_root/vendor/z80" \
            -I"$source_root/vendor/libretro" -c mutant.c -o mutant.o &&
        "$compiler" "$@" -Wno-error -I"$source_root/src" -I"$source_root/tests" \
            -I"$source_root/vendor/z80" ${adapter:+"$adapter"} ${ffight:+"$ffight"} \
            "$cpu" "$machine" qm_media.o qm_video.o qm_sound.o "$ym" "$oki" "$resampler" "$bus" z80.o "$set_test" -o test-mutant; } > mutant.log 2>&1 ||
        { cat mutant.log; printf 'mutant %s did not compile\n' "$mutant" >&2; exit 1; }
    if (./test-mutant) > mutant.log 2>&1; then
        printf 'mutant %s survived\n' "$mutant" >&2
        exit 1
    fi
    printf 'mutant %s caught\n' "$mutant"
done
# Bypass control: the compile-time sound disable must be refused by the named
# authored test. Only the stored output sample is forced to zero, so a build
# that still passes means the sound path is not actually exercised.
{ "$compiler" "$@" -DQM_SOUND_BYPASS=1 -I"$source_root/src" -I"$source_root/tests" \
        -c "$source_root/src/qm_sound_bus.c" -o bypass.o &&
    "$compiler" "$@" -I"$source_root/src" -I"$source_root/tests" \
        qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o bypass.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o \
        "$source_root/tests/test_sound_bus.c" -o test-bypass; } > bypass.log 2>&1 ||
    { cat bypass.log; printf 'sound bypass did not compile\n' >&2; exit 1; }
if (./test-bypass) > bypass.log 2>&1; then
    printf 'sound bypass survived\n' >&2
    exit 1
fi
printf 'sound bypass refused\n'
# Four-voice bypass control: the authored control above aborts on its own path
# first, so a deleted four-voice guard would still print 'sound bypass refused'.
# This pair builds only the four-voice test, which never selects the authored
# backend: =0 must stay live and print a nonzero count, and =1 must be refused.
for bypass in 0 1; do
    { "$compiler" "$@" -DQM_SOUND_BYPASS=$bypass -I"$source_root/src" -I"$source_root/tests" \
            -c "$source_root/src/qm_sound_bus.c" -o "four-bypass-$bypass.o"; } \
        > "four-bypass-$bypass.log" 2>&1 ||
        { cat "four-bypass-$bypass.log"; printf 'four-voice bypass did not compile\n' >&2; exit 1; }
done
{ "$compiler" "$@" -I"$source_root/src" -I"$source_root/tests" \
        qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o four-bypass-0.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o \
        "$source_root/tests/test_sound_bypass_four_voice.c" -o test-four-bypass-0; } \
    > four-bypass.log 2>&1 ||
    { cat four-bypass.log; printf 'four-voice bypass did not compile\n' >&2; exit 1; }
if ! ./test-four-bypass-0 > four-bypass.log 2>&1; then
    cat four-bypass.log >&2
    printf 'four-voice bypass disabled build failed\n' >&2
    exit 1
fi
grep -q '^four-voice bypass control: nonzero=[1-9]' four-bypass.log ||
    { cat four-bypass.log >&2; printf 'four-voice bypass control is silent\n' >&2; exit 1; }
printf 'four-voice bypass disabled build passes\n'
{ "$compiler" "$@" -I"$source_root/src" -I"$source_root/tests" \
        qm_cpu.o qm_machine.o qm_media.o qm_video.o qm_sound.o four-bypass-1.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o \
        "$source_root/tests/test_sound_bypass_four_voice.c" -o test-four-bypass-1; } \
    > four-bypass.log 2>&1 ||
    { cat four-bypass.log; printf 'four-voice bypass did not compile\n' >&2; exit 1; }
if ./test-four-bypass-1 > four-bypass.log 2>&1; then
    printf 'four-voice bypass survived\n' >&2
    exit 1
fi
printf 'four-voice bypass refused\n'
# Only this machine control sees the retail sprite latch order.
test "$(grep -c 'mutate: sprite-latch' "$source_root/src/qm_machine.c")" -eq 1
sed '/mutate: sprite-latch/d' "$source_root/src/qm_machine.c" > mutant.c
{ "$compiler" "$@" -Wno-error -I"$source_root/src" -c mutant.c -o mutant.o &&
    "$compiler" "$@" -Wno-error -I"$source_root/src" qm_ffight.o qm_cpu.o mutant.o qm_media.o qm_video.o qm_sound.o qm_sound_bus.o qm_ym2151.o qm_oki.o qm_resampler.o z80.o \
        "$source_root/tests/test_ffight.c" -o test-mutant; } > mutant.log 2>&1 ||
    { cat mutant.log; printf 'mutant sprite-latch did not compile\n' >&2; exit 1; }
if (./test-mutant) > mutant.log 2>&1; then
    printf 'mutant sprite-latch survived\n' >&2
    exit 1
fi
printf 'mutant sprite-latch caught\n'
step mutation "$step_start"
# The long authored digest: 60 emulated seconds, with every frame 804/805 and
# no silent gap across the keyed window. The default form runs it twice in
# fresh processes to prove determinism. The sanitizer and analyzer forms run it
# once: the Linux job's measured three-form sequence reached the 780-second
# threshold, and those forms judge correctness, not determinism.
step_start=$(date +%s)
long_start=$(date +%s)
# `times` snapshots are direct statements redirected to files; a subshell would
# report zeros. The CPU delta is the load-independent bound; wall time stays
# printed for information.
times > "$work/cpu-before"
./qm-sound-digest --long 3600 > long-digest-a
correctness_form=0
if [ "${QM_CHECK_SANITIZE:-0}" = 1 ] || [ "${QM_CHECK_ANALYZE:-0}" = 1 ]; then
    correctness_form=1
else
    ./qm-sound-digest --long 3600 > long-digest-b
fi
times > "$work/cpu-after"
long_seconds=$(( $(date +%s) - long_start ))
printf 'long authored digest seconds=%s\n' "$long_seconds"
long_cpu=$(times_delta "$work/cpu-before" "$work/cpu-after")
printf 'long authored digest cpu-seconds=%s\n' "$long_cpu"
# Sanitizer and analyzer builds measure correctness, not rate, so the bound is
# not applied there. The default form is bounded by CPU time per platform: each
# value is ceil(1.5 * the maximum of three measured default-form repeats at one
# SHA, recorded in docs/maintainer-workflow.md). The wall time stays printed for
# information and the job timeout, not this bound, is the hang guard. MSYS2
# `times` does not account for a native Windows child process, so the Windows
# case keeps the non-restrictive sentinel.
if [ "$correctness_form" = 1 ]; then
    printf '%s\n' 'long authored digest latency bound skipped'
    printf '%s\n' 'long authored digest run once in a correctness form'
else
    case "$(uname -s)" in
Darwin) long_cpu_bound=58 ;; # measured 38.073 cpu-seconds, 1.5x headroom
Linux) long_cpu_bound=71 ;; # measured 46.980 cpu-seconds, 1.5x headroom
MINGW*|MSYS*) long_cpu_bound=86400 ;; # MSYS2 times omits the native child's CPU
*) long_cpu_bound=86400 ;; # unknown platform: non-restrictive sentinel
    esac
    long_cpu_bound=${QM_LONG_DIGEST_CPU_BOUND:-$long_cpu_bound}
    if ! check_cpu_bound "$long_cpu" "$long_cpu_bound"; then
        printf 'long authored digest cpu bound failed: cpu=%s bound=%s\n' "$long_cpu" "$long_cpu_bound" >&2
        printf 'times before: %s\n' "$(cat "$work/cpu-before")" >&2
        printf 'times after: %s\n' "$(cat "$work/cpu-after")" >&2
        exit 1
    fi
    cmp long-digest-a long-digest-b
    printf '%s\n' 'long authored digest stable'
fi
step long-digest "$step_start"
step_start=$(date +%s)
# An inherited prebuilt core must not stand in for the checkout.
QM_WITNESS_CORE="$work/inherited-core.so" "$source_root/tools/retail-witness.sh" --authored

# Reference recipe refusals need neither ROMs nor MAME. An authored file stands
# in for MAME, so every committed route parses up to the digest refusal.
printf 'authored, not MAME\n' > authored-mame
expect_recipe_refusal()
{
    expected=$1
    shift
    status=0
    "$source_root/tools/mame-reference.sh" "$work/authored-mame" "$work" "$@" > recipe-diagnostic 2>&1 || status=$?
    test "$status" -eq 2 && test "$(cat recipe-diagnostic)" = "$expected" ||
        { cat recipe-diagnostic >&2; return 1; }
}
for bad in 'press jump 10 20' 'press coin 10 10801' 'press coin 20 10'; do
    printf '%s\nmark authored 5 1 9\n' "$bad" > bad.route
    expect_recipe_refusal 'Refused: bad route file.' "$work/recipe-out" 1 "$work/bad.route"
done
# The mark bound stays at the reference run, while a press at the declared
# long-play bound is admitted and reaches the digest refusal.
printf '%s\n' 'mark a 3601 1 3601' > bad.route
expect_recipe_refusal 'Refused: bad route file.' "$work/recipe-out" 1 "$work/bad.route"
printf '%s\n' 'press coin 10 10800' 'mark authored 5 1 9' > long-bound.route
expect_recipe_refusal 'Refused: not the pinned MAME executable.' "$work/recipe-out" 1 \
    "$work/long-bound.route"
mkdir recipe-used
: > recipe-used/kept
expect_recipe_refusal 'Refused: the output directory is not empty.' "$work/recipe-used" 1
for route in "$source_root"/tools/*.route; do
    expect_recipe_refusal 'Refused: not the pinned MAME executable.' "$work/recipe-out" 1 "$route"
done
test ! -e recipe-out
printf '%s\n' 'reference recipe refusals passed'
# The video recipe filters presses by its fixed 3,600-frame run, never by the
# documented dump-frame argument: with FRAMES=1 the six in-run play-route
# presses must survive. The recipe's filter-only seam prints the values a real
# run would use, so this control fails if the bound regresses to $4.
status=0
QM_REF_FILTER_ONLY=1 "$source_root/tools/mame-reference.sh" "$work/authored-mame" \
    "$work" "$work/filter-out" 1 "$source_root/tools/ffight-play.route" \
    > recipe-filter 2>&1 || status=$?
test "$status" -eq 0 &&
    grep -qx 'presses=coin:750-759,start:820-829,right:900-905,b1:1000-1005,right:1500-1599,b1:1650-1655,' recipe-filter &&
    grep -qx 'expected_inputs=6' recipe-filter ||
    { cat recipe-filter >&2; exit 1; }
printf '%s\n' 'reference recipe press filter passed'
# The audio recipe validates the same committed routes before it checks the
# MAME digest, so every one must reach that refusal, not a route refusal.
printf '#!/bin/sh\nexit 0\n' > authored-mame-exec
chmod +x authored-mame-exec
for route in "$source_root"/tools/*.route; do
    status=0
    "$source_root/tools/mame-audio-reference.sh" "$work/authored-mame-exec" "$work" \
        "$work/audio-recipe-out" 3600 "$route" > audio-recipe-diagnostic 2>&1 || status=$?
    test "$status" -eq 2 &&
        test "$(cat audio-recipe-diagnostic)" = 'Refused: not the pinned MAME executable.' ||
        { cat audio-recipe-diagnostic >&2; exit 1; }
done
test ! -e audio-recipe-out
printf '%s\n' 'audio reference recipe route accepted'
step witness-recipes "$step_start"

step_start=$(date +%s)
if [ "${QM_CHECK_ANALYZE:-0}" = 1 ]; then
    "$compiler" "$@" -I"$source_root/src" -I"$source_root/tests" -I"$source_root/vendor/z80" -I"$source_root/vendor/libretro" --analyze -Xanalyzer -analyzer-werror \
        "$source_root/src/qm_cpu.c" "$source_root/src/qm_machine.c" "$source_root/src/qm_media.c" "$source_root/src/qm_video.c" "$source_root/src/qm_sound.c" \
        "$source_root/src/qm_sound_bus.c" "$source_root/src/qm_ym2151.c" "$source_root/src/qm_oki.c" "$source_root/src/qm_resampler.c" \
        "$source_root/src/qm_ffight.c" "$source_root/tools/qm-ffight.c" "$source_root/tools/qm-checkpoint.c" \
        "$source_root/tools/qm-sound-digest.c" \
        "$source_root/tests/test_cpu.c" "$source_root/src/qm_libretro.c" "$source_root/tools/qm-witness.c" "$source_root/tests/test_ym2151.c" \
        "$source_root/tests/test_oki.c" \
        "$source_root/tests/test_installed_core.c" "$source_root/tests/test_retail_libretro.c" \
        "$source_root/tests/test_witness_core.c" "$source_root/tests/test_speed.c" \
        "$source_root/tests/test_sound_bus.c" "$source_root/tests/test_ffight.c" \
        "$source_root/tests/test_sound_bypass_four_voice.c" \
        "$source_root/tests/test_phase2.c"
    # The vendored Z80 is analyzed with only the two conversion exceptions its
    # upstream code needs, selected from the running compiler by the helper. A
    # non-clang compiler is refused by name rather than given a clang-only pair.
    analyzer_exceptions=$("$source_root/tools/analyzer-compiler.sh" "$compiler") || exit 1
    # shellcheck disable=SC2086 # analyzer_exceptions is two fixed flags.
    "$compiler" "$@" -I"$source_root/src" -I"$source_root/tests" -I"$source_root/vendor/z80" -I"$source_root/vendor/libretro" \
        --analyze -Xanalyzer -analyzer-werror \
        $analyzer_exceptions \
        "$source_root/vendor/z80/z80.c"
    printf '%s\n' 'analyzer sound coverage passed'
fi
step analyzer "$step_start"

step_start=$(date +%s)
if [ -n "$preview_output" ]; then
    cd "$source_root"
    tools/preview-linux.sh "$preview_output"
    printf '%s\n' 'bundle complete'
fi
step bundle "$step_start"
printf 'gate seconds=%s\n' "$(( $(date +%s) - gate_start ))"
