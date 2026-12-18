/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_SOUND_BUS_H
#define QM_SOUND_BUS_H

#include "qm_machine.h"
#include "qm_sound.h"

enum {
    QM_SOUND_RAM_BYTES = 0x800,
    QM_SOUND_MAIN_HZ = 10000000,
    QM_SOUND_Z80_HZ = 3579545,
    QM_SOUND_AUDIO_RATE = 48000,
    QM_SOUND_IRQ_ACCEPT_TSTATES = 13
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
    uint32_t coverage_opcodes;
    uint64_t coverage_steps;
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
/* Step the core up to the absolute main-cycle clock. */
void qm_sound_bus_advance(qm_sound_bus *bus, uint64_t main_cycle);
/* Route one accepted main-bus latch write by byte lane and address range. */
void qm_sound_bus_latch_write(qm_sound_bus *bus, uint32_t address, unsigned size,
                              uint16_t value);
uint8_t qm_sound_bus_read_ram(const qm_sound_bus *bus, uint16_t address);
qm_sound_bus_state qm_sound_bus_snapshot(const qm_sound_bus *bus);

#endif
