/* SPDX-License-Identifier: Apache-2.0 */
/* The CPS-1 sound bus: a vendored general Z80 core plus the complete retail
 * decode: fixed ROM, the 16 KiB bank window, 2 KiB RAM, the YM/OKI/bank/pin
 * ports and the two read-only latches. Retail advance is stepped from the
 * machine's absolute main-cycle clock, so the Z80 target is derived, never
 * accumulated. */
#include "qm_sound_bus.h"

#include "qm_oki.h"

#include "z80.h"

#include <stdlib.h>
#include <string.h>

enum {
    FIXED_ROM_BYTES = 0x8000,
    BANK_BASE = 0x8000,
    BANK_END = 0xBFFF,
    BANK_ENTRY_BASE = 0x10000,
    BANK_BYTES = 0x4000,
    RAM_BASE = 0xD000,
    RAM_END = 0xD7FF,
    YM_REGISTER_PORT = 0xF000,
    YM_DATA_PORT = 0xF001,
    OKI_PORT = 0xF002,
    BANK_SELECT_PORT = 0xF004,
    PIN7_PORT = 0xF006,
    COMMAND_LATCH_PORT = 0xF008,
    FADE_LATCH_PORT = 0xF00A,
    COMMAND_LATCH_BASE = 0x800180,
    COMMAND_LATCH_END = 0x800187,
    FADE_LATCH_BASE = 0x800188,
    FADE_LATCH_END = 0x80018F,
    COVERAGE_BYTES = 32,
    COVERAGE_MAPS = 5,
    /* Native samples retained behind the generation frontier. Output sample j
     * reads native[floor(P_j)] and native[floor(P_j)+1]; the 8-deep history
     * covers the at-most-two-sample lead the absolute clocks can produce. */
    NATIVE_HISTORY = 8,
    OPEN_BUS_VALUE = 0xFF
};

/* One recorded OKI command: the 1-based frame the write arrived in and the
 * command byte itself. The ring is bounded and monotonic; an evicted record is
 * never reported as valid. */
typedef struct {
    uint32_t frame;
    uint8_t value;
} oki_event_record;

struct qm_sound_bus {
    struct z80 *cpu;
    const uint8_t *rom;     /* Borrowed fixed 0x18000 image: 32 KiB fixed plus two 16 KiB banks. */
    const uint8_t *samples; /* Borrowed sample ROM for the authored device. */
    qm_sound *devices;      /* Borrowed authored OKI backend, or NULL for retail stubs. */
    qm_sound_oki_backend backend; /* AUTHORED keeps HEAD; FOUR_VOICE decodes via qm_oki. */
    /* Retail-only output gain in Q15. Unity by default and after every reset;
     * the machine sets it from retail_board() so the authored paths never move. */
    int32_t output_gain_q15;
    size_t samples_length;  /* Explicit borrowed sample-image length. */
    qm_ym2151 ym;           /* Instance-owned OPM. */
    qm_oki oki;             /* Instance-owned four-voice M6295-compatible device. */
    qm_resampler ym_resampler;  /* The YM absolute-position ratio (715909/614400). */
    qm_resampler oki_resampler; /* The OKI absolute-position ratio (625/3960). */
    /* Native samples by absolute index modulo NATIVE_HISTORY. Output sample j
     * interpolates native[floor(P_j)] and native[floor(P_j)+1]. */
    int32_t native_history[NATIVE_HISTORY];
    int32_t oki_native_history[NATIVE_HISTORY];
    int16_t pcm_ring[QM_SOUND_PCM_RING];
    uint8_t ram[QM_SOUND_RAM_BYTES];
    /* One 256-bit map each: unprefixed then the CB, ED, DD and FD prefixes. */
    uint8_t coverage[COVERAGE_MAPS][COVERAGE_BYTES];
    uint32_t coverage_counts[COVERAGE_MAPS];
    uint64_t main_cycle;
    uint64_t native_emitted;
    uint64_t pcm_emitted;
    uint64_t sync_cycle;    /* Main cycle at the start of the current step. */
    uint64_t deficit_max;
    uint64_t coverage_steps;
    /* The vendored core counts T-states in unsigned long, which is 32 bits on
     * LLP64 (Windows) and 32-bit ARM. Moves of that counter are folded into a
     * project-owned 64-bit origin so the absolute compare never sees a wrapped,
     * smaller counter. Bound: the origin holds every wrap up to 2^64 T-states
     * (~163,000 emulated years at 3.58 MHz). */
    uint64_t cyc_wrap;
    uint32_t holes_read;
    uint32_t holes_write;
    uint32_t ym_writes;
    uint32_t oki_writes;
    uint32_t device_writes;
    /* Four-voice OKI producer and command activity. oki_native_emitted counts
     * native samples generated; the bases anchor the absolute target. */
    uint64_t oki_native_emitted;
    uint64_t oki_native_base;
    uint64_t oki_cycle_base;
    uint64_t oki_order;
    uint32_t oki_order_count;
    uint32_t oki_status_reads;
    uint32_t oki_first_cmd_frame;
    bool oki_first_cmd_seen;
    /* Bounded OKI command-event ring: the most recent QM_SOUND_OKI_EVENT_RING
     * writes and a monotonic total. Records are overwritten oldest-first. */
    oki_event_record oki_events[QM_SOUND_OKI_EVENT_RING];
    uint64_t oki_event_total;
    /* The one final-clamp accounting: total clamped samples and the longest
     * consecutive run. */
    uint64_t clip_samples;
    uint32_t clip_run;
    uint32_t clip_run_max;
    /* YM timer/status counters mirrored from the device, plus the first-write
     * order fold the probe compares against the private reference. */
    uint32_t ym_timer_a;
    uint32_t ym_timer_b;
    uint32_t ym_clear_a;
    uint32_t ym_clear_b;
    uint32_t ym_status_reads;
    uint32_t ym_a_frame;
    uint32_t ym_b_frame;
    uint64_t ym_order;
    uint32_t ym_order_count;
    bool ym_a_frame_seen;
    bool ym_b_frame_seen;
    uint8_t command_latch;
    uint8_t fade_latch;
    uint8_t bank;
    uint8_t pin7;
    bool irq_level;
};

/* One full turn of the core's counter. ULONG_MAX + 1 is 2^32 where unsigned
 * long is 32 bits and wraps to 0 where it is already 64 bits, so adding it is
 * the portable no-op on LP64 and the correct 32-bit fold elsewhere. */
static const uint64_t CYC_WRAP = (uint64_t)((unsigned long)-1) + 1u;

/* The canonical FNV-1a fold shared by the digest and the YM write-order key.
 * Declared up here because the write path folds before the digest section. */
static uint64_t digest_word(uint64_t hash, uint64_t word);

static uint64_t bus_cpu_cycles(const qm_sound_bus *bus)
{
    return bus->cyc_wrap + (uint64_t)bus->cpu->cyc;
}

/* Q15 scaling with half-away-from-zero rounding. Unity returns the value
 * bit-for-bit: that short-circuit is the authored-path byte-identity guarantee,
 * because the rounded form is not identity for negative values under C's
 * truncating division. The int64 intermediate is safe because the reachable
 * four-voice sum is bounded by the device output ranges (the YM mix is below
 * about 2^17 and the OKI mix below about 2^13) and the setter caps the gain at
 * INT32_MAX, so the product stays below about 2^49. The setter's bound, not a
 * compile-time constant, is what makes this safe: widening either the mix or
 * the accepted gain domain requires revisiting this multiply. */
static int64_t scale_q15(int64_t value, int32_t gain_q15)
{
    if (gain_q15 == QM_SOUND_GAIN_UNITY_Q15)
        return value;
    int64_t scaled = value * (int64_t)gain_q15;
    scaled += scaled >= 0 ? 16384 : -16384;
    return scaled / 32768;
}

/* Absolute-clock scaling without an unchecked multiply: value * numerator would
 * wrap after about six emulated days at these rates, so the quotient and the
 * remainder are scaled separately. Both partial products stay far inside 64
 * bits for any reachable cycle count. */
static uint64_t scale_cycles(uint64_t value, uint64_t numerator, uint64_t denominator)
{
    return (value / denominator) * numerator +
           ((value % denominator) * numerator) / denominator;
}

/* The two absolute deadlines that share the main-cycle clock. */
static uint64_t native_target(uint64_t main_cycle)
{
    return scale_cycles(main_cycle, (uint64_t)QM_SOUND_YM_HZ,
                        (uint64_t)QM_SOUND_YM_DIVIDER * (uint64_t)QM_SOUND_MAIN_HZ);
}

static uint64_t pcm_target(uint64_t main_cycle)
{
    return scale_cycles(main_cycle, (uint64_t)QM_SOUND_AUDIO_RATE,
                        (uint64_t)QM_SOUND_MAIN_HZ);
}

/* The OKI native deadline from the same absolute main-cycle clock. The base is
 * the anchor a pin-7 change re-anchors; before any change it is 0/0. */
static uint64_t oki_native_target(const qm_sound_bus *bus, uint64_t main_cycle)
{
    if (main_cycle <= bus->oki_cycle_base)
        return bus->oki_native_base;
    return bus->oki_native_base +
           (main_cycle - bus->oki_cycle_base) /
               ((uint64_t)QM_SOUND_OKI_MAIN_DIVIDER * (uint64_t)bus->oki.divisor);
}

/* The one native-sample producer. The generated sample is retained by its
 * absolute index so an output sample can read the absolute pair it needs. */
static void bus_emit_native(qm_sound_bus *bus)
{
    int32_t sample = qm_ym2151_sample(&bus->ym);
    bus->native_history[(size_t)(bus->native_emitted % (uint64_t)NATIVE_HISTORY)] = sample;
    ++bus->native_emitted;
}

/* The OKI native producer, mirroring the YM one on its own absolute index. */
static void bus_emit_oki_native(qm_sound_bus *bus)
{
    int32_t sample = qm_oki_sample(&bus->oki);
    bus->oki_native_history[(size_t)(bus->oki_native_emitted %
                                     (uint64_t)NATIVE_HISTORY)] = sample;
    ++bus->oki_native_emitted;
}

static int32_t bus_native_at(const qm_sound_bus *bus, uint64_t index)
{
    return bus->native_history[(size_t)(index % (uint64_t)NATIVE_HISTORY)];
}

static int32_t bus_oki_native_at(const qm_sound_bus *bus, uint64_t index)
{
    return bus->oki_native_history[(size_t)(index % (uint64_t)NATIVE_HISTORY)];
}

/* The one output-sample producer. Output sample j sits at the absolute native
 * position P_j = base_pos + (j - base_index)*step/den for each source and
 * interpolates native[floor(P_j)] with native[floor(P_j)+1] at frac(P_j).
 * Output must be generated in order, so the generators run at most one native
 * sample ahead of the absolute clock. The 48 kHz count stays the absolute-clock
 * difference; no phase accumulates. The authored backend keeps the HEAD
 * single-source arithmetic exactly; the four-voice backend mixes the declared
 * gained YM and OKI terms in int64 and keeps the one final int16 clamp. */
static void bus_generate_to(qm_sound_bus *bus, uint64_t main_cycle)
{
    uint64_t native = native_target(main_cycle);
    uint64_t pcm = pcm_target(main_cycle);
    if (bus->backend == QM_SOUND_OKI_BACKEND_AUTHORED) {
        while (bus->native_emitted < native)
            bus_emit_native(bus);
        while (bus->pcm_emitted < pcm) {
            uint64_t native_index = 0;
            uint32_t fraction = 0;
            qm_resampler_position(&bus->ym_resampler, bus->pcm_emitted,
                                  &native_index, &fraction);
            /* The two taps are floor(P_j) and the next native sample. */
            while (bus->native_emitted < native_index + 2u)
                bus_emit_native(bus);
            int32_t mixed = qm_resampler_interpolate(
                bus_native_at(bus, native_index),
                bus_native_at(bus, native_index + 1u), fraction,
                bus->ym_resampler.den);
            if (bus->devices)
                mixed += qm_sound_sample(bus->devices, bus->samples);
            if (mixed > INT16_MAX)
                mixed = INT16_MAX;
            if (mixed < INT16_MIN)
                mixed = INT16_MIN;
#if defined(QM_SOUND_BYPASS) && QM_SOUND_BYPASS
            /* Compile-time-only output disable: the clock, the devices and the
             * sample cadence stay live; only the emitted sample is silent. */
            mixed = 0;
#endif
            bus->pcm_ring[bus->pcm_emitted % QM_SOUND_PCM_RING] = (int16_t)mixed;
            ++bus->pcm_emitted;
        }
        /* The device owns the expiry counters; mirror them after every catch-up
         * so a status read and the continuous loop see the same native index. */
        bus->ym_timer_a = bus->ym.timer_a_expiries;
        bus->ym_timer_b = bus->ym.timer_b_expiries;
        return;
    }

    uint64_t oki_native = oki_native_target(bus, main_cycle);
    while (bus->native_emitted < native)
        bus_emit_native(bus);
    while (bus->oki_native_emitted < oki_native)
        bus_emit_oki_native(bus);
    while (bus->pcm_emitted < pcm) {
        uint64_t ym_index = 0;
        uint64_t oki_index = 0;
        uint32_t ym_fraction = 0;
        uint32_t oki_fraction = 0;
        qm_resampler_position(&bus->ym_resampler, bus->pcm_emitted, &ym_index,
                              &ym_fraction);
        qm_resampler_position(&bus->oki_resampler, bus->pcm_emitted, &oki_index,
                              &oki_fraction);
        while (bus->native_emitted < ym_index + 2u)
            bus_emit_native(bus);
        while (bus->oki_native_emitted < oki_index + 2u)
            bus_emit_oki_native(bus);
        int32_t ym = qm_resampler_interpolate(
            bus_native_at(bus, ym_index), bus_native_at(bus, ym_index + 1u),
            ym_fraction, bus->ym_resampler.den);
        int32_t oki = qm_resampler_interpolate(
            bus_oki_native_at(bus, oki_index), bus_oki_native_at(bus, oki_index + 1u),
            oki_fraction, bus->oki_resampler.den);
        /* Each gained term is divided by 32768 before the int64 sum, so a
         * single-source run's PCM is its exact scaled addend. */
        int64_t ym_term = (int64_t)ym * QM_SOUND_YM_GAIN_Q15 / 32768;
        int64_t oki_term = 0;
        oki_term = (int64_t)oki * QM_SOUND_OKI_GAIN_Q15 / 32768; /* mutate: oki-mix */
        int64_t sum = ym_term + oki_term;
        sum = scale_q15(sum, bus->output_gain_q15); /* mutate: retail-gain */
        int16_t out = 0;
        if (sum > INT16_MAX) {
            out = INT16_MAX;
            ++bus->clip_samples;
            ++bus->clip_run;
            if (bus->clip_run > bus->clip_run_max)
                bus->clip_run_max = bus->clip_run;
        } else if (sum < INT16_MIN) {
            out = INT16_MIN;
            ++bus->clip_samples;
            ++bus->clip_run;
            if (bus->clip_run > bus->clip_run_max)
                bus->clip_run_max = bus->clip_run;
        } else {
            out = (int16_t)sum;
            bus->clip_run = 0;
        }
#if defined(QM_SOUND_BYPASS) && QM_SOUND_BYPASS
        /* Compile-time-only output disable: the clock, the devices and the
         * sample cadence stay live; only the emitted sample is silent. */
        out = 0;
#endif
        bus->pcm_ring[bus->pcm_emitted % QM_SOUND_PCM_RING] = out;
        ++bus->pcm_emitted;
    }
    bus->ym_timer_a = bus->ym.timer_a_expiries;
    bus->ym_timer_b = bus->ym.timer_b_expiries;
}

/* The complete retail decode. Every unclaimed address is an observable hole:
 * reads return the open-bus value and writes are ignored, each counted, and
 * neither faults. A read of the bank-select or pin-7 port is such a hole
 * because the reference map decodes only writes there. */
static uint8_t bus_read_byte(void *context, uint16_t address)
{
    qm_sound_bus *bus = context;
    if (address < FIXED_ROM_BYTES)
        return bus->rom ? bus->rom[address] : (uint8_t)OPEN_BUS_VALUE;
    if (address >= BANK_BASE && address <= BANK_END) {
        /* bank is masked to one bit, so the window entry stays inside the
         * 0x18000 image whatever the guest wrote. */
        if (!bus->rom)
            return (uint8_t)OPEN_BUS_VALUE;
        uint32_t offset = (uint32_t)BANK_ENTRY_BASE +
                          (uint32_t)(bus->bank & 1u) * (uint32_t)BANK_BYTES +
                          (uint32_t)(address - BANK_BASE);
        return bus->rom[offset];
    }
    if (address >= RAM_BASE && address <= RAM_END)
        return bus->ram[address - RAM_BASE];
    /* Only the data port syncs the device: the register port is an unused
     * read that returns open bus, the data port returns busy/timer status and
     * the OKI port stays inert. None is an open-bus hole. */
    if (address == YM_REGISTER_PORT)
        return (uint8_t)OPEN_BUS_VALUE;
    if (address == YM_DATA_PORT) {
        bus_generate_to(bus, bus->sync_cycle);
        ++bus->ym_status_reads;
        uint8_t status = qm_ym2151_status(&bus->ym, bus->sync_cycle);
        /* Attribute the first status observation of each timer to the exact
         * 1-based per-cycle frame, matching the OKI event convention, so 0
         * unambiguously means the timer was never observed. */
        if ((status & 0x01u) != 0u && !bus->ym_a_frame_seen) {
            bus->ym_a_frame = (uint32_t)(bus->sync_cycle / 167680u) + 1u;
            bus->ym_a_frame_seen = true;
        }
        if ((status & 0x02u) != 0u && !bus->ym_b_frame_seen) {
            bus->ym_b_frame = (uint32_t)(bus->sync_cycle / 167680u) + 1u;
            bus->ym_b_frame_seen = true;
        }
        return status;
    }
    if (address == OKI_PORT) {
        /* The authored backend keeps the HEAD zero-valued read exactly; the
         * four-voice backend brings the producer current to this cycle and
         * returns the real status byte. */
        if (bus->backend == QM_SOUND_OKI_BACKEND_AUTHORED)
            return 0;
        bus_generate_to(bus, bus->sync_cycle);
        ++bus->oki_status_reads;
        return qm_oki_status(&bus->oki);
    }
    if (address == COMMAND_LATCH_PORT)
        return bus->command_latch;
    if (address == FADE_LATCH_PORT)
        return bus->fade_latch;
    ++bus->holes_read;
    uint8_t open = 0;
    open = (uint8_t)OPEN_BUS_VALUE; /* mutate: open-bus */
    return open;
}

/* The same decode without any observable side effect: the coverage peek must
 * not touch the hole counters or the guest memory. A hole reads open bus. */
static uint8_t bus_peek_byte(const qm_sound_bus *bus, uint16_t address)
{
    if (address < FIXED_ROM_BYTES)
        return bus->rom ? bus->rom[address] : (uint8_t)OPEN_BUS_VALUE;
    if (address >= BANK_BASE && address <= BANK_END) {
        if (!bus->rom)
            return (uint8_t)OPEN_BUS_VALUE;
        uint32_t offset = (uint32_t)BANK_ENTRY_BASE +
                          (uint32_t)(bus->bank & 1u) * (uint32_t)BANK_BYTES +
                          (uint32_t)(address - BANK_BASE);
        return bus->rom[offset];
    }
    if (address >= RAM_BASE && address <= RAM_END)
        return bus->ram[address - RAM_BASE];
    if (address == YM_REGISTER_PORT || address == YM_DATA_PORT)
        return 0;
    if (address == OKI_PORT)
        return bus->backend == QM_SOUND_OKI_BACKEND_AUTHORED
                   ? 0
                   : qm_oki_status(&bus->oki);
    if (address == COMMAND_LATCH_PORT)
        return bus->command_latch;
    if (address == FADE_LATCH_PORT)
        return bus->fade_latch;
    return (uint8_t)OPEN_BUS_VALUE;
}

static void record_oki_event(qm_sound_bus *bus, uint8_t value)
{
    /* Frame N is the Nth frame slice, so a write at main cycle c belongs to
     * frame c / 167680 + 1. The ring keeps the newest entries; the total is
     * monotonic so a drainer advances even after records are overwritten. */
    oki_event_record *event =
        &bus->oki_events[bus->oki_event_total % (uint64_t)QM_SOUND_OKI_EVENT_RING];
    event->frame = (uint32_t)(bus->sync_cycle / 167680u) + 1u;
    event->value = value;
    ++bus->oki_event_total;
}

static void bus_write_byte(void *context, uint16_t address, uint8_t value)
{
    qm_sound_bus *bus = context;
    if (address >= RAM_BASE && address <= RAM_END) {
        bus->ram[address - RAM_BASE] = value;
        return;
    }
    if (address == YM_REGISTER_PORT || address == YM_DATA_PORT) {
        bool is_data = address == YM_DATA_PORT;
        if (bus->ym_order_count < (uint32_t)QM_SOUND_YM_ORDER_WRITES) {
            uint64_t pair = ((uint64_t)(is_data ? 1u : 0u) << 8) | (uint64_t)value;
            bus->ym_order = digest_word(bus->ym_order, pair);
            ++bus->ym_order_count;
        }
        ++bus->ym_writes;
        ++bus->device_writes;
        /* Authored and retail content share the one OPM device. Bring the
         * device current to this cycle before the write so the busy deadline
         * and any 0x14 acknowledgement are anchored in main cycles. */
        bus_generate_to(bus, bus->sync_cycle);
        if (is_data && bus->ym.address == 0x14u) {
            if ((value & 0x10u) != 0u)
                ++bus->ym_clear_a;
            if ((value & 0x20u) != 0u)
                ++bus->ym_clear_b;
        }
        qm_ym2151_write(&bus->ym, value, is_data, bus->sync_cycle);
        return;
    }
    if (address == OKI_PORT) {
        if (bus->backend == QM_SOUND_OKI_BACKEND_AUTHORED) {
            ++bus->oki_writes;
            ++bus->device_writes;
            record_oki_event(bus, value);
            if (bus->devices)
                qm_sound_write_oki(bus->devices, bus->samples, value);
            return;
        }
        /* Bring the OKI producer current, fold the command order, attribute the
         * first command frame per cycle, then hand the byte to qm_oki. */
        bus_generate_to(bus, bus->sync_cycle);
        if (bus->oki_order_count < (uint32_t)QM_SOUND_OKI_ORDER_WRITES) {
            bus->oki_order = digest_word(bus->oki_order, (uint64_t)value);
            ++bus->oki_order_count;
        }
        ++bus->oki_writes;
        ++bus->device_writes;
        record_oki_event(bus, value);
        if (!bus->oki_first_cmd_seen) {
            bus->oki_first_cmd_frame = (uint32_t)(bus->sync_cycle / 167680u) + 1u;
            bus->oki_first_cmd_seen = true;
        }
        /* The one four-voice command delivery. Deleting this marked line leaves
         * the Z80 copy and the OKI event counters intact, so only the decoded
         * sound changes: the bundle-sound-bus mutant aborts
         * test_full_bundle_sound at its non-zero PCM assertion. */
        qm_oki_write(&bus->oki, value); /* mutate: bundle-sound-bus */
        return;
    }
    if (address == BANK_SELECT_PORT) {
        bus->bank = (uint8_t)(value & 1u); /* mutate: bank-select */
        return;
    }
    if (address == PIN7_PORT) {
        if (bus->backend == QM_SOUND_OKI_BACKEND_AUTHORED) {
            /* The authored backend keeps the HEAD assignment exactly: pin 7 is
             * a bus latch only, with no device write and no rate change. */
            bus->pin7 = (uint8_t)(value & 1u);
            return;
        }
        /* Four-voice backend: a pin-7 change is a rate change, not a restart.
         * Bring both producers current under the old rate, then re-anchor the
         * native frontier at this cycle and the resampler phase at the current
         * output index. Only the resampler step changes; every voice, its ADPCM
         * signal/step, its nibble cursor and the fixed denominator stay as they
         * were, so there is no restart, no backward native position and no
         * catch-up burst. */
        bool high = (value & 1u) != 0u;
        bus_generate_to(bus, bus->sync_cycle);
        uint64_t new_base = oki_native_target(bus, bus->sync_cycle);
        uint64_t new_cycle = bus->sync_cycle;
        qm_resampler_anchor(&bus->oki_resampler, bus->pcm_emitted);
        bus->oki_native_base = new_base;
        bus->oki_cycle_base = new_cycle;
        bus->oki_resampler.step = high ? (uint64_t)QM_SOUND_OKI_STEP_PIN7_HIGH
                                       : (uint64_t)QM_SOUND_OKI_STEP_PIN7_LOW;
        qm_oki_pin7(&bus->oki, high);
        bus->pin7 = (uint8_t)(value & 1u);
        return;
    }
    /* Writes to ROM, the latches and every other undeclared address are
     * ignored and counted; they never fault the guest. */
    ++bus->holes_write;
}

static uint8_t bus_port_in(struct z80 *cpu, uint8_t port)
{
    (void)cpu;
    (void)port;
    return (uint8_t)OPEN_BUS_VALUE;
}

static void bus_port_out(struct z80 *cpu, uint8_t port, uint8_t value)
{
    (void)cpu;
    (void)port;
    (void)value;
}

/* z80_init clears the callbacks, so bind all four and the userdata after every
 * init. Both the create path and reset call this helper. */
static void bus_core_init(qm_sound_bus *bus)
{
    z80_init(bus->cpu);
    bus->cpu->read_byte = bus_read_byte;
    bus->cpu->write_byte = bus_write_byte;
    bus->cpu->port_in = bus_port_in;
    bus->cpu->port_out = bus_port_out;
    bus->cpu->userdata = bus;
}

qm_sound_bus *qm_sound_bus_init(void)
{
    qm_sound_bus *bus = calloc(1, sizeof(*bus));
    if (!bus)
        return NULL;
    bus->cpu = calloc(1, sizeof(*bus->cpu));
    if (!bus->cpu) {
        free(bus);
        return NULL;
    }
    bus->output_gain_q15 = QM_SOUND_GAIN_UNITY_Q15;
    bus_core_init(bus);
    return bus;
}

void qm_sound_bus_dispose(qm_sound_bus *bus)
{
    if (!bus)
        return;
    free(bus->cpu);
    free(bus);
}

void qm_sound_bus_reset(qm_sound_bus *bus, const uint8_t *rom, const uint8_t *samples,
                        size_t samples_length, qm_sound *devices,
                        qm_sound_oki_backend backend)
{
    if (!bus)
        return;
    bus->rom = rom;
    bus->samples = samples;
    bus->samples_length = samples_length;
    bus->devices = devices;
    bus->backend = backend;
    memset(bus->ram, 0, sizeof(bus->ram));
    memset(bus->coverage, 0, sizeof(bus->coverage));
    memset(bus->coverage_counts, 0, sizeof(bus->coverage_counts));
    bus->main_cycle = 0;
    bus->native_emitted = 0;
    bus->pcm_emitted = 0;
    bus->sync_cycle = 0;
    memset(bus->pcm_ring, 0, sizeof(bus->pcm_ring));
    memset(bus->native_history, 0, sizeof(bus->native_history));
    memset(bus->oki_native_history, 0, sizeof(bus->oki_native_history));
    qm_ym2151_reset(&bus->ym);
    qm_resampler_init(&bus->ym_resampler, (uint64_t)QM_RESAMPLE_STEP,
                      (uint64_t)QM_RESAMPLE_DEN);
    qm_resampler_init(&bus->oki_resampler, (uint64_t)QM_SOUND_OKI_STEP_PIN7_HIGH,
                      (uint64_t)QM_SOUND_OKI_RESAMPLE_DEN);
    if (backend == QM_SOUND_OKI_BACKEND_FOUR_VOICE) {
        qm_oki_reset(&bus->oki, samples, samples_length);
        /* The CPS-1 driver defaults pin 7 high; the device snapshot and qm_oki
         * must agree on divisor 132 at reset. */
        bus->pin7 = 1;
    } else {
        /* The authored backend keeps the HEAD reset state: qm_oki untouched
         * and pin 7 low, so authored digests stay byte-identical. */
        memset(&bus->oki, 0, sizeof(bus->oki));
        bus->pin7 = 0;
    }
    bus->oki_native_emitted = 0;
    bus->oki_native_base = 0;
    bus->oki_cycle_base = 0;
    bus->oki_order = UINT64_C(0xcbf29ce484222325);
    bus->oki_order_count = 0;
    bus->oki_status_reads = 0;
    bus->oki_first_cmd_frame = 0;
    bus->oki_first_cmd_seen = false;
    memset(bus->oki_events, 0, sizeof(bus->oki_events));
    bus->oki_event_total = 0;
    bus->clip_samples = 0;
    bus->clip_run = 0;
    bus->clip_run_max = 0;
    bus->deficit_max = 0;
    bus->coverage_steps = 0;
    bus->cyc_wrap = 0;
    bus->holes_read = 0;
    bus->holes_write = 0;
    bus->ym_writes = 0;
    bus->oki_writes = 0;
    bus->device_writes = 0;
    bus->ym_timer_a = 0;
    bus->ym_timer_b = 0;
    bus->ym_clear_a = 0;
    bus->ym_clear_b = 0;
    bus->ym_status_reads = 0;
    bus->ym_a_frame = 0;
    bus->ym_b_frame = 0;
    bus->ym_order = UINT64_C(0xcbf29ce484222325);
    bus->ym_order_count = 0;
    bus->ym_a_frame_seen = false;
    bus->ym_b_frame_seen = false;
    bus->command_latch = 0;
    bus->fade_latch = 0;
    bus->bank = 0;
    bus->irq_level = false;
    /* A reused bus must not leak a retail gain into an authored run. */
    bus->output_gain_q15 = QM_SOUND_GAIN_UNITY_Q15;
    bus_core_init(bus);
}

void qm_sound_bus_set_output_gain_q15(qm_sound_bus *bus, int32_t gain_q15)
{
    if (!bus)
        return;
    bus->output_gain_q15 = gain_q15 > 0 ? gain_q15 : QM_SOUND_GAIN_UNITY_Q15;
}

void qm_sound_bus_latch_write(qm_sound_bus *bus, uint32_t address, unsigned size,
                              uint16_t value)
{
    (void)size; /* The accepted lane always carries its byte in the low half. */
    if (address >= COMMAND_LATCH_BASE && address <= COMMAND_LATCH_END) {
        bus->command_latch = (uint8_t)(value & 0xFFu); /* mutate: latch-decode */
    } else if (address >= FADE_LATCH_BASE && address <= FADE_LATCH_END) {
        bus->fade_latch = (uint8_t)(value & 0xFFu);
    }
}

uint8_t qm_sound_bus_read_ram(const qm_sound_bus *bus, uint16_t address)
{
    if (!bus || address < RAM_BASE || address > RAM_END)
        return (uint8_t)OPEN_BUS_VALUE;
    return bus->ram[address - RAM_BASE];
}

/* Map a prefix byte to its coverage map, or -1 when it has none. */
static int coverage_slot(uint8_t prefix)
{
    switch (prefix) {
    case 0x00: return 0;
    case 0xCB: return 1;
    case 0xED: return 2;
    case 0xDD: return 3;
    case 0xFD: return 4;
    default: return -1;
    }
}

static void mark_bitmap(qm_sound_bus *bus, int slot, uint8_t opcode)
{
    uint8_t mask = (uint8_t)(1u << (opcode & 7u));
    uint8_t *byte = &bus->coverage[slot][opcode >> 3];
    if ((*byte & mask) == 0u) {
        *byte |= mask;
        ++bus->coverage_counts[slot];
    }
}

/* Mark the opcode byte at PC before it executes. The peek decodes the full map
 * without counting a hole, so diagnostics never change a reported counter. The
 * core executes an internal NOP without a fetch while halted, so that state is
 * skipped: 0x76 is recorded only when the HALT is actually fetched. */
static void mark_coverage(qm_sound_bus *bus)
{
    uint8_t opcode = bus_peek_byte(bus, bus->cpu->pc);
    mark_bitmap(bus, 0, opcode);
    int slot = coverage_slot(opcode);
    if (slot > 0) {
        uint8_t second = bus_peek_byte(bus, (uint16_t)(bus->cpu->pc + 1u));
        mark_bitmap(bus, slot, second);
    }
    ++bus->coverage_steps;
}

void qm_sound_bus_set_irq(qm_sound_bus *bus, bool level)
{
    if (bus)
        bus->irq_level = level;
}

void qm_sound_bus_advance(qm_sound_bus *bus, uint64_t main_cycle)
{
    if (!bus || !bus->cpu || main_cycle <= bus->main_cycle)
        return;
    /* Both deadlines are derived from the same absolute main-cycle clock in
     * main-cycle order: the Z80 target in T-states and the sample index in
     * 48 kHz samples. The target never accumulates per frame, so nothing drifts.
     * Step the core before ticking a sample at the same cycle, matching the
     * authored witness's original per-cycle order. */
    for (uint64_t cycle = bus->main_cycle + 1; cycle <= main_cycle; ++cycle) {
        bus->sync_cycle = cycle;
        /* The declaration is split from the marked assignment so deleting the
         * marked line still compiles and leaves the target at zero. */
        uint64_t target = 0;
        target = scale_cycles(cycle, (uint64_t)QM_SOUND_Z80_HZ, (uint64_t)QM_SOUND_MAIN_HZ); /* mutate: z80-clock */
        while (bus_cpu_cycles(bus) < target) {
            /* A held level line is re-asserted every step because the core
             * clears int_pending on acceptance. The line is the external held
             * request OR the YM timer level; a low combined line clears it. */
            bool level = bus->irq_level || qm_ym2151_irq(&bus->ym);
            if (level)
                z80_gen_int(bus->cpu, 0);
            else
                bus->cpu->int_pending = false;
            bool accepting = bus->cpu->int_pending && bus->cpu->iff1;
            if (!bus->cpu->halted)
                mark_coverage(bus);
            unsigned long before = bus->cpu->cyc;
            z80_step(bus->cpu);
            if (bus->cpu->cyc < before)
                bus->cyc_wrap += CYC_WRAP;
            uint64_t cyc = bus_cpu_cycles(bus);
            uint64_t over = cyc > target ? cyc - target : 0;
            if (accepting) {
                /* Exclude the 13-T-state IM 1 acceptance cost so the tracked
                 * value measures instruction overshoot only. */
                over = over > (uint64_t)QM_SOUND_IRQ_ACCEPT_TSTATES
                     ? over - (uint64_t)QM_SOUND_IRQ_ACCEPT_TSTATES : 0;
            }
            if (over > bus->deficit_max)
                bus->deficit_max = over;
        }
        /* The same absolute clock runs the output stage for authored and retail
         * content alike; only the OKI contribution is conditional. */
        bus_generate_to(bus, cycle);
    }
    bus->main_cycle = main_cycle;
}

qm_sound_bus_state qm_sound_bus_snapshot(const qm_sound_bus *bus)
{
    qm_sound_bus_state state = {0};
    if (!bus || !bus->cpu)
        return state;
    const struct z80 *cpu = bus->cpu;
    state.pc = cpu->pc;
    state.sp = cpu->sp;
    state.ix = cpu->ix;
    state.iy = cpu->iy;
    uint8_t flags = (uint8_t)((cpu->sf ? 0x80u : 0u) | (cpu->zf ? 0x40u : 0u) |
                              (cpu->yf ? 0x20u : 0u) | (cpu->hf ? 0x10u : 0u) |
                              (cpu->xf ? 0x08u : 0u) | (cpu->pf ? 0x04u : 0u) |
                              (cpu->nf ? 0x02u : 0u) | (cpu->cf ? 0x01u : 0u));
    state.af = (uint16_t)(((uint16_t)cpu->a << 8) | flags);
    state.bc = (uint16_t)(((uint16_t)cpu->b << 8) | cpu->c);
    state.de = (uint16_t)(((uint16_t)cpu->d << 8) | cpu->e);
    state.hl = (uint16_t)(((uint16_t)cpu->h << 8) | cpu->l);
    state.tstates = bus_cpu_cycles(bus);
    state.deficit_max = bus->deficit_max;
    state.holes_read = bus->holes_read;
    state.holes_write = bus->holes_write;
    state.ym_writes = bus->ym_writes;
    state.oki_writes = bus->oki_writes;
    state.device_writes = bus->device_writes;
    state.ym_timer_a = bus->ym_timer_a;
    state.ym_timer_b = bus->ym_timer_b;
    state.ym_clear_a = bus->ym_clear_a;
    state.ym_clear_b = bus->ym_clear_b;
    state.ym_status_reads = bus->ym_status_reads;
    state.ym_a_frame = bus->ym_a_frame;
    state.ym_b_frame = bus->ym_b_frame;
    state.ym_order = bus->ym_order;
    state.ym_status = qm_ym2151_status(&bus->ym, bus->sync_cycle);
    /* The authored backend reports zeros, matching its zero-valued bus read. */
    if (bus->backend == QM_SOUND_OKI_BACKEND_FOUR_VOICE) {
        uint8_t playing = 0;
        for (unsigned v = 0; v < QM_OKI_VOICES; ++v) {
            if (bus->oki.voice[v].playing)
                playing = (uint8_t)(playing | (uint8_t)(1u << v));
        }
        state.oki_playing_mask = playing;
        state.oki_status = qm_oki_status(&bus->oki);
        state.oki_divisor = qm_oki_divisor(&bus->oki);
        state.oki_status_reads = bus->oki_status_reads;
        state.oki_invalids = bus->oki.invalid_count;
        state.oki_last_invalid = bus->oki.invalid_sample;
        state.oki_first_cmd_frame = bus->oki_first_cmd_frame;
        state.oki_order = bus->oki_order;
        state.oki_native_emitted = bus->oki_native_emitted;
        state.oki_nonzero = bus->oki.nonzero_samples;
    }
    state.clip_samples = (uint32_t)bus->clip_samples;
    state.clip_run_max = bus->clip_run_max;
    state.coverage_steps = bus->coverage_steps;
    state.coverage_base_count = bus->coverage_counts[0];
    state.coverage_prefixed_count = bus->coverage_counts[1] + bus->coverage_counts[2] +
                                    bus->coverage_counts[3] + bus->coverage_counts[4];
    state.iff1 = cpu->iff1 ? 1u : 0u;
    state.iff2 = cpu->iff2 ? 1u : 0u;
    state.interrupt_mode = cpu->interrupt_mode;
    state.bank = bus->bank;
    state.pin7 = bus->pin7;
    state.command_latch = bus->command_latch;
    state.fade_latch = bus->fade_latch;
    return state;
}

uint64_t qm_sound_bus_pcm_emitted(const qm_sound_bus *bus)
{
    return bus ? bus->pcm_emitted : 0;
}

int16_t qm_sound_bus_pcm_at(const qm_sound_bus *bus, uint64_t absolute_index)
{
    if (!bus)
        return 0;
    /* Only the retained window is readable: the newest QM_SOUND_PCM_RING
     * samples. A future index and an evicted index both return 0, so a stale
     * ring slot is never reported as live audio. */
    if (absolute_index >= bus->pcm_emitted)
        return 0;
    if (bus->pcm_emitted - absolute_index > (uint64_t)QM_SOUND_PCM_RING)
        return 0;
    return bus->pcm_ring[absolute_index % QM_SOUND_PCM_RING];
}

bool qm_sound_bus_opcode_seen(const qm_sound_bus *bus, uint8_t prefix, uint8_t opcode)
{
    if (!bus)
        return false;
    int slot = coverage_slot(prefix);
    if (slot < 0)
        return false;
    uint8_t mask = (uint8_t)(1u << (opcode & 7u));
    return (bus->coverage[slot][opcode >> 3] & mask) != 0u;
}

uint32_t qm_sound_bus_coverage_count(const qm_sound_bus *bus, uint8_t prefix)
{
    if (!bus)
        return 0;
    int slot = coverage_slot(prefix);
    return slot < 0 ? 0 : bus->coverage_counts[slot];
}

/* The same canonical fold as tools/qm-checkpoint.c: consecutive little-endian
 * 64-bit words of the folded bytes. Each scalar is one word. */
static uint64_t digest_word(uint64_t hash, uint64_t word)
{
    return (hash ^ word) * UINT64_C(0x100000001b3);
}

static uint64_t digest_bytes(uint64_t hash, const uint8_t *bytes, size_t size)
{
    for (size_t offset = 0; offset + 8 <= size; offset += 8) {
        uint64_t word = 0;
        for (unsigned i = 0; i < 8; ++i)
            word |= (uint64_t)bytes[offset + i] << (8 * i);
        hash = digest_word(hash, word);
    }
    return hash;
}

uint64_t qm_sound_bus_digest(const qm_sound_bus *bus)
{
    if (!bus || !bus->cpu)
        return 0;
    const struct z80 *cpu = bus->cpu;
    uint8_t flags = (uint8_t)((cpu->sf ? 0x80u : 0u) | (cpu->zf ? 0x40u : 0u) |
                              (cpu->yf ? 0x20u : 0u) | (cpu->hf ? 0x10u : 0u) |
                              (cpu->xf ? 0x08u : 0u) | (cpu->pf ? 0x04u : 0u) |
                              (cpu->nf ? 0x02u : 0u) | (cpu->cf ? 0x01u : 0u));
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    hash = digest_word(hash, (uint64_t)cpu->pc);
    hash = digest_word(hash, (uint64_t)cpu->sp);
    hash = digest_word(hash, (uint64_t)(((uint16_t)cpu->a << 8) | flags));
    hash = digest_word(hash, (uint64_t)(((uint16_t)cpu->b << 8) | cpu->c));
    hash = digest_word(hash, (uint64_t)(((uint16_t)cpu->d << 8) | cpu->e));
    hash = digest_word(hash, (uint64_t)(((uint16_t)cpu->h << 8) | cpu->l));
    hash = digest_word(hash, (uint64_t)cpu->ix);
    hash = digest_word(hash, (uint64_t)cpu->iy);
    hash = digest_word(hash, cpu->iff1 ? 1u : 0u);
    hash = digest_word(hash, cpu->iff2 ? 1u : 0u);
    hash = digest_word(hash, (uint64_t)cpu->interrupt_mode);
    hash = digest_word(hash, (uint64_t)bus->bank);
    hash = digest_word(hash, (uint64_t)bus->pin7);
    hash = digest_word(hash, (uint64_t)bus->command_latch);
    hash = digest_word(hash, (uint64_t)bus->fade_latch);
    hash = digest_bytes(hash, bus->ram, sizeof(bus->ram));
    /* YM state in a fixed explicit order (never the struct, a pointer, padding
     * or a host-layout field): the 256-byte register file, then the device
     * scalars, then the resampler and the output stage, then the bus counters. */
    hash = digest_bytes(hash, bus->ym.regs, sizeof(bus->ym.regs));
    hash = digest_word(hash, (uint64_t)bus->ym.address);
    hash = digest_word(hash, bus->ym.native_index);
    hash = digest_word(hash, bus->ym.busy_until_cycle);
    hash = digest_word(hash, (uint64_t)bus->ym.timer_a_value);
    hash = digest_word(hash, (uint64_t)bus->ym.timer_b_value);
    hash = digest_word(hash, (uint64_t)bus->ym.timer_a_period);
    hash = digest_word(hash, (uint64_t)bus->ym.timer_b_period);
    hash = digest_word(hash, (uint64_t)bus->ym.timer_a_remaining);
    hash = digest_word(hash, (uint64_t)bus->ym.timer_b_remaining);
    hash = digest_word(hash, (uint64_t)bus->ym.timer_a_expiries);
    hash = digest_word(hash, (uint64_t)bus->ym.timer_b_expiries);
    hash = digest_word(hash, (uint64_t)bus->ym.timer_mode);
    hash = digest_word(hash, (uint64_t)bus->ym.timer_enable);
    hash = digest_word(hash, bus->ym.timer_a_flag ? 1u : 0u);
    hash = digest_word(hash, bus->ym.timer_b_flag ? 1u : 0u);
    hash = digest_word(hash, bus->ym.timer_a_running ? 1u : 0u);
    hash = digest_word(hash, bus->ym.timer_b_running ? 1u : 0u);
    hash = digest_word(hash, (uint64_t)bus->ym_timer_a);
    hash = digest_word(hash, (uint64_t)bus->ym_timer_b);
    hash = digest_word(hash, (uint64_t)bus->ym_clear_a);
    hash = digest_word(hash, (uint64_t)bus->ym_clear_b);
    hash = digest_word(hash, (uint64_t)bus->ym_status_reads);
    hash = digest_word(hash, (uint64_t)bus->ym_a_frame);
    hash = digest_word(hash, (uint64_t)bus->ym_b_frame);
    /* The resampler has no stored accumulator: output sample j sits at the
     * absolute position P_j, so fold the derived pair as the resampler state. */
    {
        uint64_t resample_native = 0;
        uint32_t resample_fraction = 0;
        qm_resampler_position(&bus->ym_resampler, bus->pcm_emitted,
                              &resample_native, &resample_fraction);
        hash = digest_word(hash, resample_native);
        hash = digest_word(hash, (uint64_t)resample_fraction);
    }
    hash = digest_word(hash, bus->native_emitted);
    hash = digest_word(hash, bus->pcm_emitted);
    hash = digest_word(hash, (uint64_t)bus->ym_writes);
    hash = digest_word(hash, bus->ym_order);
    hash = digest_word(hash, (uint64_t)bus->holes_read);
    hash = digest_word(hash, (uint64_t)bus->holes_write);
    hash = digest_word(hash, (uint64_t)bus->oki_writes);
    hash = digest_bytes(hash, bus->coverage[0], sizeof(bus->coverage));
    /* Four-voice OKI block, appended after the unchanged HEAD fields in this
     * fixed explicit order: per-voice state, device counters, pin 7/divisor,
     * command/status/native activity, the one final-clamp accounting, then both
     * resampler anchors. Never a pointer, a struct or padding. The authored
     * backend folds none of this, so its HEAD digest stays byte-identical. */
    if (bus->backend == QM_SOUND_OKI_BACKEND_FOUR_VOICE) {
        for (unsigned v = 0; v < QM_OKI_VOICES; ++v) {
            const qm_oki_voice *voice = &bus->oki.voice[v];
            hash = digest_word(hash, (uint64_t)(uint32_t)voice->signal);
            hash = digest_word(hash, (uint64_t)voice->step);
            hash = digest_word(hash, (uint64_t)voice->base);
            hash = digest_word(hash, (uint64_t)voice->sample);
            hash = digest_word(hash, (uint64_t)voice->count);
            hash = digest_word(hash, (uint64_t)voice->volume);
            hash = digest_word(hash, voice->playing ? 1u : 0u);
        }
        hash = digest_word(hash, (uint64_t)(uint32_t)bus->oki.pending);
        hash = digest_word(hash, (uint64_t)bus->oki.invalid_count);
        hash = digest_word(hash, (uint64_t)bus->oki.invalid_sample);
        hash = digest_word(hash, (uint64_t)bus->oki.ignored_starts);
        hash = digest_word(hash, bus->oki.nonzero_samples);
        hash = digest_word(hash, bus->oki.native_index);
        hash = digest_word(hash, (uint64_t)bus->pin7);
        hash = digest_word(hash, (uint64_t)qm_oki_divisor(&bus->oki));
        hash = digest_word(hash, bus->oki_native_emitted);
        hash = digest_word(hash, (uint64_t)bus->oki_writes);
        hash = digest_word(hash, (uint64_t)bus->oki_status_reads);
        hash = digest_word(hash, bus->oki_order);
        hash = digest_word(hash, (uint64_t)bus->oki_first_cmd_frame);
        hash = digest_word(hash, bus->clip_samples);
        hash = digest_word(hash, (uint64_t)bus->clip_run_max);
        hash = digest_word(hash, bus->ym_resampler.step);
        hash = digest_word(hash, bus->ym_resampler.den);
        hash = digest_word(hash, bus->ym_resampler.base_pos);
        hash = digest_word(hash, bus->ym_resampler.base_index);
        hash = digest_word(hash, bus->oki_resampler.step);
        hash = digest_word(hash, bus->oki_resampler.den);
        hash = digest_word(hash, bus->oki_resampler.base_pos);
        hash = digest_word(hash, bus->oki_resampler.base_index);
    }
    return hash;
}

uint64_t qm_sound_bus_oki_event_count(const qm_sound_bus *bus)
{
    return bus ? bus->oki_event_total : 0;
}

bool qm_sound_bus_oki_event(const qm_sound_bus *bus, uint64_t index,
                            uint32_t *frame, uint8_t *value)
{
    if (!bus || !frame || !value)
        return false;
    /* A future index is not yet recorded; an index more than one ring behind
     * the total has been overwritten. Neither is reported as valid. */
    if (index >= bus->oki_event_total ||
        bus->oki_event_total - index > (uint64_t)QM_SOUND_OKI_EVENT_RING)
        return false;
    const oki_event_record *event =
        &bus->oki_events[index % (uint64_t)QM_SOUND_OKI_EVENT_RING];
    *frame = event->frame;
    *value = event->value;
    return true;
}
