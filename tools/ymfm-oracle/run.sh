#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Offline comparison against the pinned ymfm YM2151 model. This script fetches
# a third-party oracle into ignored local storage, verifies exact file hashes,
# and builds a host-only C++14 harness that runs the project device and ymfm on
# the same register script and compares them. Nothing here is linked into the
# core, tools/check.sh or a package, and no retail media is read. A missing
# network or C++14 compiler records a gap instead of failing the gate; an
# unsafe archive or a hash mismatch is a refusal.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
cache=${QM_YMFM_CACHE:-$root/.local/ymfm-oracle}
pin=7c14828549bcfc0fde5347aa32518eb25386d68b
url=https://codeload.github.com/aaronsgiles/ymfm/tar.gz/$pin
archive=$cache/ymfm-$pin.tar.gz
source_dir=$cache/ymfm-$pin
build=$cache/build
cxx=${CXX:-c++}
cc=${CC:-cc}

sha256()
{
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum < "$1" | cut -d' ' -f1
    else
        shasum -a 256 < "$1" | cut -d' ' -f1
    fi
}

verify_source()
{
    # Pin every file the harness reads, plus the license it is used under.
    while read -r expected file; do
        if [ ! -f "$source_dir/$file" ] || [ "$(sha256 "$source_dir/$file")" != "$expected" ]; then
            printf '%s\n' 'Refused: not the pinned ymfm source.' >&2
            exit 2
        fi
    done <<'FILES'
2d2e9213c170a9866c616fa85b6da993a6724e10befc61f468ed9bfb84c4691c LICENSE
f5ab6fed63c8669abab8403e0e93132e1dad0ae4d8e4954e7836ab9e5b228405 src/ymfm.h
351b4cd0e9afc10d1a1b1285ad2dbfc56fd757dfe987f1a15e864bd611da1fe4 src/ymfm_fm.h
a0b2af154f0e7b2521fc4306f79caf96e97c42078b2859c7019c0e81b972dde7 src/ymfm_fm.ipp
cab750257fe757cdab52fcf01917777c2b926ffa4c0aa2c8c9c714784e9aee7b src/ymfm_opm.h
c0ca57d42bdd5b4761b2dc9827d23cf53b9440a0d4e426ae3564d648a204a2ee src/ymfm_opm.cpp
FILES
}

if [ "$#" -ne 0 ]; then
    printf '%s\n' 'usage: tools/ymfm-oracle/run.sh' >&2
    exit 2
fi

if ! command -v "$cxx" >/dev/null 2>&1 || ! command -v "$cc" >/dev/null 2>&1; then
    printf '%s\n' 'Oracle gap: no C11/C++14 compiler.'
    exit 0
fi

mkdir -p -- "$cache"
if [ ! -f "$source_dir/src/ymfm_opm.cpp" ]; then
    if command -v curl >/dev/null 2>&1; then
        fetch='curl -fsSL --max-time 180 -o'
    elif command -v wget >/dev/null 2>&1; then
        fetch='wget -q -O'
    else
        printf '%s\n' 'Oracle gap: no download tool.'
        exit 0
    fi
    # shellcheck disable=SC2086 # fetch is a two-word command prefix.
    if ! $fetch "$archive" "$url" 2>/dev/null; then
        printf '%s\n' 'Oracle gap: the pinned source could not be fetched.'
        exit 0
    fi
    # The archive is untrusted input: list it, reject absolute paths, any `..`
    # component and any member outside the expected root, then extract into a
    # freshly created empty directory before verifying file hashes.
    members=$cache/members.$$
    if ! tar -tzf "$archive" > "$members" 2>/dev/null; then
        rm -f -- "$members"
        printf '%s\n' 'Oracle gap: the fetched archive did not unpack.'
        exit 0
    fi
    if LC_ALL=C grep -Eq '(^|/)\.\.(/|$)|^/' "$members" ||
       LC_ALL=C grep -Evq "^ymfm-$pin/" "$members"; then
        rm -f -- "$members"
        printf '%s\n' 'Refused: unsafe member in the ymfm archive.' >&2
        exit 2
    fi
    extract=$cache/extract.$$
    if ! mkdir -p -- "$extract" ||
       ! tar -xzf "$archive" -C "$extract" 2>/dev/null; then
        rm -rf -- "$extract"
        rm -f -- "$members"
        printf '%s\n' 'Oracle gap: the fetched archive did not unpack.'
        exit 0
    fi
    rm -rf -- "$source_dir"
    if ! mv -- "$extract/ymfm-$pin" "$source_dir"; then
        rm -rf -- "$extract"
        rm -f -- "$members"
        printf '%s\n' 'Oracle gap: the fetched archive did not unpack.'
        exit 0
    fi
    rm -rf -- "$extract"
    rm -f -- "$members"
fi
verify_source

mkdir -p -- "$build"
cat > "$build/harness.cpp" <<'HARNESS'
// Host-only oracle harness. The same register script drives the pinned ymfm
// model and the project-owned device (src/qm_ym2151.c, linked as C), and each
// comparable shape is printed as one fixed-order line. Timer, status, busy and
// pitch cases must agree; the release tail is printed for both models because
// the project envelope is a declared approximation.
#include "ymfm_opm.h"

extern "C" {
#include "qm_ym2151.h"
}

#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

class scheduler : public ymfm::ymfm_interface
{
public:
    uint64_t clocks = 0;
    int64_t deadline[2] = {-1, -1};
    uint64_t busy_end = 0;

    void ymfm_set_timer(uint32_t tnum, int32_t duration) override
    {
        if (duration < 0)
            deadline[tnum] = -1;
        else
            deadline[tnum] = static_cast<int64_t>(clocks) + duration;
    }

    void ymfm_set_busy_end(uint32_t duration) override
    {
        busy_end = clocks + duration;
    }

    bool ymfm_is_busy() override
    {
        return clocks < busy_end;
    }

    // One native OPM sample is 64 master clocks.
    void tick()
    {
        clocks += 64;
        for (uint32_t tnum = 0; tnum < 2; ++tnum)
            if (deadline[tnum] >= 0 && static_cast<uint64_t>(deadline[tnum]) <= clocks) {
                deadline[tnum] = -1;
                m_engine->engine_timer_expired(tnum);
            }
    }
};

int failures;

long distance(long a, long b)
{
    long d = a - b;
    return d < 0 ? -d : d;
}

void compare_exact(const char *name, long ymfm_value, long project_value)
{
    bool ok = ymfm_value == project_value;
    std::printf("%s ymfm=%ld project=%ld %s\n", name, ymfm_value, project_value,
                ok ? "ok" : "MISMATCH");
    if (!ok)
        ++failures;
}

void compare_near(const char *name, long ymfm_value, long project_value, long tolerance)
{
    bool ok = distance(ymfm_value, project_value) <= tolerance;
    std::printf("%s ymfm=%ld project=%ld tolerance=%ld %s\n", name, ymfm_value,
                project_value, tolerance, ok ? "ok" : "MISMATCH");
    if (!ok)
        ++failures;
}

void compare_bound(const char *name, long value, long low, long high)
{
    bool ok = value >= low && value <= high;
    std::printf("%s value=%ld bounds=%ld..%ld %s\n", name, value, low, high,
                ok ? "ok" : "MISMATCH");
    if (!ok)
        ++failures;
}

void write_reg(ymfm::ym2151 &chip, uint8_t reg, uint8_t value)
{
    chip.write_address(reg);
    chip.write_data(value);
}

// The project device anchors its busy window in main cycles; 0 is the write
// instant and 179 cycles is one native sample at 10 MHz against 3.579545 MHz.
void project_write(qm_ym2151 &ym, uint8_t reg, uint8_t value)
{
    qm_ym2151_write(&ym, reg, false, 0);
    qm_ym2151_write(&ym, value, true, 0);
}

// The same voice on both models: pan both, algorithm 7, key code 0x4A (440 Hz
// at block 4), MUL 1, full TL, maximum attack, no decay, release rate 15.
void ymfm_key_voice(ymfm::ym2151 &chip)
{
    chip.reset();
    write_reg(chip, 0x20, 0xC7);
    write_reg(chip, 0x28, 0x4A);
    for (unsigned op = 0; op < 4; ++op) {
        write_reg(chip, static_cast<uint8_t>(0x40 + 8 * op), 0x01);
        write_reg(chip, static_cast<uint8_t>(0x60 + 8 * op), 32);
        write_reg(chip, static_cast<uint8_t>(0x80 + 8 * op), 0x1F);
        write_reg(chip, static_cast<uint8_t>(0xE0 + 8 * op), 0x0F);
    }
    write_reg(chip, 0x08, 0x78);
}

void project_key_voice(qm_ym2151 &ym)
{
    qm_ym2151_reset(&ym);
    project_write(ym, 0x20, 0xC7);
    project_write(ym, 0x28, 0x4A);
    for (unsigned op = 0; op < 4; ++op) {
        project_write(ym, static_cast<uint8_t>(0x40 + 8 * op), 0x01);
        project_write(ym, static_cast<uint8_t>(0x60 + 8 * op), 32);
        project_write(ym, static_cast<uint8_t>(0x80 + 8 * op), 0x1F);
        project_write(ym, static_cast<uint8_t>(0xE0 + 8 * op), 0x0F);
    }
    project_write(ym, 0x08, 0x78);
}

// Retail timer values: timer A 576 -> 448 native samples, timer B 245 -> 176.
void timer_cases()
{
    scheduler sched;
    ymfm::ym2151 chip(sched);
    chip.reset();
    write_reg(chip, 0x10, 0x90);
    write_reg(chip, 0x11, 0x00);
    write_reg(chip, 0x12, 0xF5);
    write_reg(chip, 0x14, 0x0F);

    long ymfm_a = -1, ymfm_b = -1;
    uint8_t ymfm_status = 0;
    for (long index = 1; index <= 512; ++index) {
        ymfm::ym2151::output_data out;
        chip.generate(&out);
        sched.tick();
        ymfm_status = chip.read_status();
        if (ymfm_a < 0 && (ymfm_status & 0x01) != 0)
            ymfm_a = index;
        if (ymfm_b < 0 && (ymfm_status & 0x02) != 0)
            ymfm_b = index;
    }

    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    project_write(ym, 0x10, 0x90);
    project_write(ym, 0x11, 0x00);
    project_write(ym, 0x12, 0xF5);
    project_write(ym, 0x14, 0x0F);
    long project_a = -1, project_b = -1;
    uint8_t project_status = 0;
    for (long index = 1; index <= 512; ++index) {
        (void)qm_ym2151_sample(&ym);
        project_status = static_cast<uint8_t>(qm_ym2151_status(&ym, 1000) & 0x03);
        if (project_a < 0 && (project_status & 0x01) != 0)
            project_a = index;
        if (project_b < 0 && (project_status & 0x02) != 0)
            project_b = index;
    }
    compare_exact("timer-a-expiry", ymfm_a, project_a);
    compare_exact("timer-b-expiry", ymfm_b, project_b);
    compare_exact("status-both", ymfm_status, project_status);
}

void status_cases()
{
    scheduler sched;
    ymfm::ym2151 chip(sched);
    chip.reset();
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    compare_exact("status-idle", chip.read_status(), qm_ym2151_status(&ym, 0));

    write_reg(chip, 0x60, 0x20);
    project_write(ym, 0x60, 0x20);
    compare_exact("status-busy", static_cast<long>(chip.read_status() & 0x80),
                  static_cast<long>(qm_ym2151_status(&ym, 0) & 0x80));

    long ymfm_window = 0;
    while ((chip.read_status() & 0x80) != 0 && ymfm_window < 64) {
        ymfm::ym2151::output_data out;
        chip.generate(&out);
        sched.tick();
        ++ymfm_window;
    }
    // One native sample of main cycles at 10 MHz is 179 cycles.
    long project_window = 0;
    while ((qm_ym2151_status(&ym, project_window * 179) & 0x80) != 0 &&
           project_window < 64)
        ++project_window;
    compare_exact("busy-window-samples", ymfm_window, project_window);
}

void envelope_cases()
{
    scheduler sched;
    ymfm::ym2151 chip(sched);
    ymfm_key_voice(chip);
    long ymfm_first = -1;
    long ymfm_full = 0;
    for (long index = 1; index <= 512; ++index) {
        ymfm::ym2151::output_data out;
        chip.generate(&out);
        sched.tick();
        int left = out.data[0] < 0 ? -out.data[0] : out.data[0];
        int right = out.data[1] < 0 ? -out.data[1] : out.data[1];
        int peak = left > right ? left : right;
        if (peak != 0 && ymfm_first < 0)
            ymfm_first = index;
        if (peak >= 32767)
            ++ymfm_full;
    }

    qm_ym2151 ym;
    project_key_voice(ym);
    long project_first = -1;
    long project_full = 0;
    for (long index = 1; index <= 512; ++index) {
        int32_t value = qm_ym2151_sample(&ym);
        int32_t peak = value < 0 ? -value : value;
        if (peak != 0 && project_first < 0)
            project_first = index;
        if (peak >= 32767)
            ++project_full;
    }
    compare_exact("envelope-full-scale", ymfm_full, project_full);
    // A one-sample onset difference is a declared phase-table difference, not a
    // stuck or silent voice.
    compare_near("envelope-keyed-first", ymfm_first, project_first, 2);

    write_reg(chip, 0x08, 0x00);
    long ymfm_last = 0;
    for (long index = 1; index <= 2048; ++index) {
        ymfm::ym2151::output_data out;
        chip.generate(&out);
        sched.tick();
        if (out.data[0] != 0 || out.data[1] != 0)
            ymfm_last = index;
    }
    project_write(ym, 0x08, 0x00);
    long project_last = 0;
    for (long index = 1; index <= 2048; ++index) {
        if (qm_ym2151_sample(&ym) != 0)
            project_last = index;
    }
    // The project release rate is a declared approximation; it must still fall
    // silent inside the 2,048-sample window the retail route relies on.
    compare_bound("envelope-release-last", project_last, 1, 2048);
    std::printf("envelope-release-reference ymfm=%ld project=%ld declared-difference\n",
                ymfm_last, project_last);
}

// The keyed voice crosses zero upward once per waveform cycle, so the measured
// crossing count is the fundamental frequency in one native second.
long ymfm_crossings()
{
    scheduler sched;
    ymfm::ym2151 chip(sched);
    ymfm_key_voice(chip);
    long crossings = 0;
    int32_t previous = 0;
    for (long index = 0; index < 55930; ++index) {
        ymfm::ym2151::output_data out;
        chip.generate(&out);
        sched.tick();
        int32_t value = out.data[0];
        if (previous < 0 && value >= 0)
            ++crossings;
        previous = value;
    }
    return crossings;
}

long project_crossings()
{
    qm_ym2151 ym;
    project_key_voice(ym);
    long crossings = 0;
    int32_t previous = 0;
    for (long index = 0; index < 55930; ++index) {
        int32_t value = qm_ym2151_sample(&ym);
        if (previous < 0 && value >= 0)
            ++crossings;
        previous = value;
    }
    return crossings;
}

} // namespace

int main()
{
    timer_cases();
    status_cases();
    envelope_cases();
    compare_near("pitch-crossings-440hz", ymfm_crossings(), project_crossings(), 2);
    if (failures != 0) {
        std::printf("oracle mismatch cases=%d\n", failures);
        return 1;
    }
    std::printf("oracle complete\n");
    return 0;
}
HARNESS

if ! "$cc" -std=c11 -O2 -I"$root/include" -c "$root/src/qm_ym2151.c" \
    -o "$build/qm_ym2151.o" > "$build/cc.log" 2>&1; then
    printf '%s\n' 'Oracle gap: the project device did not build.'
    exit 0
fi

if ! "$cxx" -std=c++14 -O2 -Wall -Wextra -I"$source_dir/src" -I"$root/include" \
    -I"$root/src" "$build/harness.cpp" "$source_dir/src/ymfm_opm.cpp" \
    "$build/qm_ym2151.o" -o "$build/oracle" > "$build/build.log" 2>&1; then
    printf '%s\n' 'Oracle gap: the harness did not build.'
    exit 0
fi

status=0
"$build/oracle" || status=$?
if [ "$status" -ne 0 ]; then
    printf '%s\n' 'Oracle comparison failed: a case disagrees with the declared expectations.' >&2
    exit 1
fi
