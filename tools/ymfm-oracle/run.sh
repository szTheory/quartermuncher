#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Offline comparison against the pinned ymfm YM2151 model. This script fetches
# a third-party oracle into ignored local storage, verifies exact file hashes,
# and builds a host-only C++14 harness. Nothing here is linked into the core,
# tools/check.sh or a package, and no retail media is read. A missing network or
# C++14 compiler records a gap instead of failing the gate; a hash mismatch is a
# refusal.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
cache=${QM_YMFM_CACHE:-$root/.local/ymfm-oracle}
pin=7c14828549bcfc0fde5347aa32518eb25386d68b
url=https://codeload.github.com/aaronsgiles/ymfm/tar.gz/$pin
archive=$cache/ymfm-$pin.tar.gz
source_dir=$cache/ymfm-$pin
build=$cache/build
cxx=${CXX:-c++}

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

if ! command -v "$cxx" >/dev/null 2>&1; then
    printf '%s\n' 'Oracle gap: no C++14 compiler.'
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
    if ! tar -xzf "$archive" -C "$cache" 2>/dev/null; then
        printf '%s\n' 'Oracle gap: the fetched archive did not unpack.'
        exit 0
    fi
fi
verify_source

mkdir -p -- "$build"
cat > "$build/harness.cpp" <<'HARNESS'
// Host-only oracle harness. It counts the chip's master clocks, services the
// two timers the interface schedules, and prints one fixed-order line per case.
#include "ymfm_opm.h"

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

void report(const char *name, long value, long expected)
{
    bool ok = value == expected;
    std::printf("%s value=%ld expected=%ld %s\n", name, value, expected, ok ? "ok" : "MISMATCH");
    if (!ok)
        ++failures;
}

void write_reg(ymfm::ym2151 &chip, uint8_t reg, uint8_t value)
{
    chip.write_address(reg);
    chip.write_data(value);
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

    long expiry_a = -1;
    long expiry_b = -1;
    uint8_t status = 0;
    for (long index = 1; index <= 512; ++index) {
        ymfm::ym2151::output_data out;
        chip.generate(&out);
        sched.tick();
        status = chip.read_status();
        if (expiry_a < 0 && (status & 0x01) != 0)
            expiry_a = index;
        if (expiry_b < 0 && (status & 0x02) != 0)
            expiry_b = index;
    }
    report("timer-a-expiry", expiry_a, 448);
    report("timer-b-expiry", expiry_b, 176);
    report("status-both", status, 0x03);
}

void status_cases()
{
    scheduler sched;
    ymfm::ym2151 chip(sched);
    chip.reset();
    report("status-idle", chip.read_status(), 0x00);

    write_reg(chip, 0x60, 0x20);
    report("status-busy", chip.read_status(), 0x80);
    long window = 0;
    while ((chip.read_status() & 0x80) != 0 && window < 64) {
        ymfm::ym2151::output_data out;
        chip.generate(&out);
        sched.tick();
        ++window;
    }
    report("busy-window-samples", window, 1);
}

// Key-on must sound, release must return to silence, and the DAC path must not
// pin at full scale.
void envelope_cases()
{
    scheduler sched;
    ymfm::ym2151 chip(sched);
    chip.reset();
    write_reg(chip, 0x20, 0xC7); // Pan both, algorithm 7.
    write_reg(chip, 0x28, 0x4A);
    for (unsigned op = 0; op < 4; ++op) {
        write_reg(chip, static_cast<uint8_t>(0x60 + 8 * op), 32);
        write_reg(chip, static_cast<uint8_t>(0x80 + 8 * op), 0x1F);
        write_reg(chip, static_cast<uint8_t>(0xE0 + 8 * op), 0x0F);
    }
    write_reg(chip, 0x08, 0x78);

    long first = -1;
    long full_scale = 0;
    for (long index = 1; index <= 512; ++index) {
        ymfm::ym2151::output_data out;
        chip.generate(&out);
        sched.tick();
        int left = out.data[0] < 0 ? -out.data[0] : out.data[0];
        int right = out.data[1] < 0 ? -out.data[1] : out.data[1];
        int peak = left > right ? left : right;
        if (peak != 0 && first < 0)
            first = index;
        if (peak >= 32767)
            ++full_scale;
    }
    report("envelope-keyed-first", first, 1);
    report("envelope-full-scale", full_scale, 0);

    write_reg(chip, 0x08, 0x00);
    long last = 0;
    for (long index = 1; index <= 2048; ++index) {
        ymfm::ym2151::output_data out;
        chip.generate(&out);
        sched.tick();
        if (out.data[0] != 0 || out.data[1] != 0)
            last = index;
    }
    report("envelope-release-last", last, 210);
}

} // namespace

int main()
{
    timer_cases();
    status_cases();
    envelope_cases();
    if (failures != 0) {
        std::printf("oracle mismatch cases=%d\n", failures);
        return 1;
    }
    std::printf("oracle complete\n");
    return 0;
}
HARNESS

if ! "$cxx" -std=c++14 -O2 -Wall -Wextra -I"$source_dir/src" \
    "$build/harness.cpp" "$source_dir/src/ymfm_opm.cpp" -o "$build/oracle" \
    > "$build/build.log" 2>&1; then
    printf '%s\n' 'Oracle gap: the harness did not build.'
    exit 0
fi

status=0
"$build/oracle" || status=$?
if [ "$status" -ne 0 ]; then
    printf '%s\n' 'Oracle comparison failed: a case disagrees with the declared expectations.' >&2
    exit 1
fi
