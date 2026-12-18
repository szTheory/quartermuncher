/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_SOUND_BUS_H
#define QM_SOUND_BUS_H

#include "qm_machine.h"
#include "qm_resampler.h"
#include "qm_sound.h"
#include "qm_ym2151.h"

enum {
    QM_SOUND_RAM_BYTES = 0x800,
    QM_SOUND_MAIN_HZ = 10000000,
    /* The Z80 and the OPM share the 3.579545 MHz master clock; the device
     * header owns that fact and the bus derives both rates from it. */
    QM_SOUND_Z80_HZ = QM_YM2151_NATIVE_HZ,
    QM_SOUND_AUDIO_RATE = QM_AUDIO_RATE,
    QM_SOUND_IRQ_ACCEPT_TSTATES = 13,
    QM_SOUND_YM_HZ = QM_YM2151_NATIVE_HZ,
    QM_SOUND_YM_DIVIDER = QM_YM2151_NATIVE_DIVIDER,
    QM_SOUND_PCM_RING = 1024,
    /* The probe folds the first 256 YM address/data writes into one order key. */
    QM_SOUND_YM_ORDER_WRITES = 256
};

/* Instance-owned decode and Z80 core. The vendored core type stays opaque so
 * the third-party header never reaches a project header or test include path. */
typedef struct qm_sound_bus qm_sound_bus;
struct z80;

/* By-value snapshot of plain integers. Diagnostics only: the guest never reads
 * it back and no run result depends on it. */
typedef struct {
    uint16_t pc, sp, af, bc, de, hl, ix, iy;
    uint64_t tstates;
    uint64_t deficit_max;
    uint32_t holes_read, holes_write;
    uint32_t ym_writes, oki_writes, device_writes;
    /* YM timer and status activity. ym_writes counts every YM address and data
     * write; ym_order folds the first QM_SOUND_YM_ORDER_WRITES pairs. */
    uint32_t ym_timer_a, ym_timer_b;
    uint32_t ym_clear_a, ym_clear_b, ym_status_reads;
    uint32_t ym_a_frame, ym_b_frame;
    uint64_t ym_order;
    /* Status byte observed at the snapshot cycle (busy/timer bits). */
    uint8_t ym_status;
    uint64_t coverage_steps;
    uint32_t coverage_base_count;
    uint32_t coverage_prefixed_count;
    uint8_t iff1, iff2, interrupt_mode, bank, pin7;
    uint8_t command_latch, fade_latch;
} qm_sound_bus_state;

/* Allocate the bus and its vendored core once, with every callback bound.
 * Returns NULL on allocation failure. */
qm_sound_bus *qm_sound_bus_init(void);
void qm_sound_bus_dispose(qm_sound_bus *bus);
/* Borrow rom and samples, choose the optional authored device backend, and
 * clear RAM, latches, counters and the core. NULL devices means retail stubs. */
void qm_sound_bus_reset(qm_sound_bus *bus, const uint8_t *rom, const uint8_t *samples,
                        qm_sound *devices);
/* Drive the external held level INT line. The Z80 sees this OR the internal
 * YM timer level, re-asserted before every step while either is high. */
void qm_sound_bus_set_irq(qm_sound_bus *bus, bool level);
/* Step the core up to the absolute main-cycle clock. */
void qm_sound_bus_advance(qm_sound_bus *bus, uint64_t main_cycle);
/* Route one accepted main-bus latch write by byte lane and address range. */
void qm_sound_bus_latch_write(qm_sound_bus *bus, uint32_t address, unsigned size,
                              uint16_t value);
uint8_t qm_sound_bus_read_ram(const qm_sound_bus *bus, uint16_t address);
/* Opcode coverage: prefix 0 is unprefixed; the other values are 0xCB, 0xED,
 * 0xDD and 0xFD. Anything else is not a recorded map. */
bool qm_sound_bus_opcode_seen(const qm_sound_bus *bus, uint8_t prefix, uint8_t opcode);
uint32_t qm_sound_bus_coverage_count(const qm_sound_bus *bus, uint8_t prefix);
/* FNV-1a 64 fold over explicit fields in a fixed order. Never the raw core
 * struct: no pointer, padding byte or host-layout bitfield is folded. */
uint64_t qm_sound_bus_digest(const qm_sound_bus *bus);
qm_sound_bus_state qm_sound_bus_snapshot(const qm_sound_bus *bus);
/* Total 48 kHz output samples generated since reset, and one by absolute
 * index. The machine frame slices the ring at the frame boundary. */
uint64_t qm_sound_bus_pcm_emitted(const qm_sound_bus *bus);
int16_t qm_sound_bus_pcm_at(const qm_sound_bus *bus, uint64_t absolute_index);

#endif
