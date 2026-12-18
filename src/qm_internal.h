/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_INTERNAL_H
#define QM_INTERNAL_H

#include "qm_cpu.h"
#include "qm_machine.h"
#include "qm_sound.h"
#include "qm_sound_bus.h"

enum {
    QM_PROGRAM_BYTES = 2048,
    QM_GRAPHICS_BYTES = 0x110080,
    QM_FFIGHT_PROGRAM_BYTES = 0x100000,
    QM_FFIGHT_GRAPHICS_BYTES = 0x200000,
    QM_FFIGHT_Z80_BYTES = 0x18000,
    QM_FFIGHT_SAMPLE_BYTES = 0x40000
};

typedef struct {
    uint8_t program[QM_FFIGHT_PROGRAM_BYTES];
    uint8_t graphics[QM_FFIGHT_GRAPHICS_BYTES];
    uint8_t z80[QM_FFIGHT_Z80_BYTES];
    uint8_t samples[QM_FFIGHT_SAMPLE_BYTES];
    uint32_t program_size;
    /* Authored cabinet, renderer and sound witness behavior. */
    bool interactive;
    /* Retail main-CPU access to the CPS startup devices. */
    bool cps_startup;
    bool cps_b_04;
} qm_cartridge;

/* Internal, by-value snapshot for startup diagnostics. */
typedef struct {
    uint32_t pc;
    uint32_t address[8];
    uint32_t data[8];
    uint16_t sr;
    /* Completed main-CPU instructions since reset, a non-periodic progress
     * witness for the probe. */
    uint64_t instructions;
} qm_cpu_state;

qm_cpu_state qm_machine_cpu_state(const qm_machine *machine);
/* The machine's guest bus, for authored controls. It borrows the machine. */
qm_cpu_bus qm_machine_bus(const qm_machine *machine);

/* Guest word accesses to the board identification register since cold reset. */
typedef struct {
    uint64_t count;
    uint32_t pc;
    uint32_t address;
    uint16_t value;
} qm_cps_b_read;

qm_cps_b_read qm_machine_cps_b_read(const qm_machine *machine);

/* Probe-only by-value snapshot of the last accepted sound latch write and the
 * last sound interrupt taken. Non-semantic: the machine never reads it back and
 * no guest or run result depends on it. */
typedef struct {
    bool have_latch;
    uint64_t latch_cycle;
    uint32_t latch_address;
    uint16_t latch_value;
    uint8_t latch_size;
    bool have_irq;
    uint64_t irq_cycle;
    uint8_t irq_level;
} qm_probe_state;

qm_probe_state qm_machine_probe_state(const qm_machine *machine);

/* The instance-owned sound bus, borrowed for tests, the probe and tools. The
 * by-value snapshot is diagnostics only. */
qm_sound_bus *qm_machine_sound_bus(qm_machine *machine);
qm_sound_bus_state qm_machine_sound_bus_state(const qm_machine *machine);
/* Select the authored OKI backend for the next reset. The default is the
 * legacy single-voice qm_sound witness; the four-voice control selects qm_oki
 * without a QMD0 format change. Retail content ignores this and always uses
 * the four-voice backend. */
void qm_machine_set_oki_backend(qm_machine *machine, qm_sound_oki_backend backend);

typedef struct {
    uint32_t pc;
    uint32_t address;
    uint16_t value;
    uint8_t size;
    bool write;
} qm_graphics_access;

typedef void (*qm_graphics_observer)(void *context, qm_graphics_access access);

/* Optional host witness for completed guest accesses. The callback must not
 * advance or mutate the machine. Pass NULL to detach before releasing context. */
void qm_machine_observe_graphics(qm_machine *machine, qm_graphics_observer observer,
                                 void *context);

void qm_map_program_pair(uint8_t *destination, const uint8_t *even,
                         const uint8_t *odd, size_t member_size);
void qm_map_swapped_words(uint8_t *destination, const uint8_t *source, size_t size);
void qm_map_graphics_lanes(uint8_t *destination, const uint8_t *const lanes[4],
                           size_t member_size);
qm_load_result qm_media_decode(qm_cartridge *cart, const uint8_t *data, size_t length);
/* Transfer ownership of an already validated and assembled cartridge. */
void qm_machine_install_cart(qm_machine *machine, qm_cartridge *cart);
/* Borrowed read-only view until the next successful load or destroy. */
const qm_cartridge *qm_machine_cartridge(const qm_machine *machine);

#endif
