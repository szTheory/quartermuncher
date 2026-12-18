/* SPDX-License-Identifier: Apache-2.0 */
/* The CPS-1 sound bus: a vendored general Z80 core plus the complete retail
 * decode: fixed ROM, the 16 KiB bank window, 2 KiB RAM, the YM/OKI/bank/pin
 * ports and the two read-only latches. Retail advance is stepped from the
 * machine's absolute main-cycle clock, so the Z80 target is derived, never
 * accumulated. */
#include "qm_sound_bus.h"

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
    OPEN_BUS_VALUE = 0xFF
};

struct qm_sound_bus {
    struct z80 *cpu;
    const uint8_t *rom;     /* Borrowed fixed 32 KiB image. */
    const uint8_t *samples; /* Borrowed sample ROM for the authored device. */
    qm_sound *devices;      /* Borrowed authored backend, or NULL for retail stubs. */
    uint8_t ram[QM_SOUND_RAM_BYTES];
    uint8_t coverage[COVERAGE_BYTES];
    uint64_t main_cycle;
    uint64_t samples_emitted;
    uint64_t deficit_max;
    uint64_t coverage_steps;
    uint32_t holes_read;
    uint32_t holes_write;
    uint32_t ym_writes;
    uint32_t oki_writes;
    uint32_t device_writes;
    uint32_t coverage_opcodes;
    uint8_t command_latch;
    uint8_t fade_latch;
    uint8_t bank;
    uint8_t pin7;
    bool irq_level;
};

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
    /* Device data reads are inert for both content kinds this phase. They are
     * decoded ports, not open-bus holes. */
    if (address == YM_REGISTER_PORT || address == YM_DATA_PORT || address == OKI_PORT)
        return 0;
    if (address == COMMAND_LATCH_PORT)
        return bus->command_latch;
    if (address == FADE_LATCH_PORT)
        return bus->fade_latch;
    ++bus->holes_read;
    return (uint8_t)OPEN_BUS_VALUE; /* mutate: open-bus */
}

static void bus_write_byte(void *context, uint16_t address, uint8_t value)
{
    qm_sound_bus *bus = context;
    if (address >= RAM_BASE && address <= RAM_END) {
        bus->ram[address - RAM_BASE] = value;
        return;
    }
    if (address == YM_REGISTER_PORT || address == YM_DATA_PORT) {
        ++bus->ym_writes;
        ++bus->device_writes;
        if (bus->devices)
            qm_sound_write_ym(bus->devices, value, address == YM_DATA_PORT);
        return;
    }
    if (address == OKI_PORT) {
        ++bus->oki_writes;
        ++bus->device_writes;
        if (bus->devices)
            qm_sound_write_oki(bus->devices, bus->samples, value);
        return;
    }
    if (address == BANK_SELECT_PORT) {
        bus->bank = (uint8_t)(value & 1u); /* mutate: bank-select */
        return;
    }
    if (address == PIN7_PORT) {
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
                        qm_sound *devices)
{
    if (!bus)
        return;
    bus->rom = rom;
    bus->samples = samples;
    bus->devices = devices;
    memset(bus->ram, 0, sizeof(bus->ram));
    memset(bus->coverage, 0, sizeof(bus->coverage));
    bus->main_cycle = 0;
    bus->samples_emitted = 0;
    bus->deficit_max = 0;
    bus->coverage_steps = 0;
    bus->holes_read = 0;
    bus->holes_write = 0;
    bus->ym_writes = 0;
    bus->oki_writes = 0;
    bus->device_writes = 0;
    bus->coverage_opcodes = 0;
    bus->command_latch = 0;
    bus->fade_latch = 0;
    bus->bank = 0;
    bus->pin7 = 0;
    bus->irq_level = false;
    bus_core_init(bus);
}

void qm_sound_bus_latch_write(qm_sound_bus *bus, uint32_t address, unsigned size,
                              uint16_t value)
{
    (void)size; /* The accepted lane always carries its byte in the low half. */
    if (address >= COMMAND_LATCH_BASE && address <= COMMAND_LATCH_END)
        bus->command_latch = (uint8_t)(value & 0xFFu); /* mutate: latch-decode */
    else if (address >= FADE_LATCH_BASE && address <= FADE_LATCH_END)
        bus->fade_latch = (uint8_t)(value & 0xFFu);
}

uint8_t qm_sound_bus_read_ram(const qm_sound_bus *bus, uint16_t address)
{
    if (!bus || address < RAM_BASE || address > RAM_END)
        return (uint8_t)OPEN_BUS_VALUE;
    return bus->ram[address - RAM_BASE];
}

/* Mark the opcode byte at PC before it executes. Allocation free and the guest
 * memory is never touched. */
static void mark_coverage(qm_sound_bus *bus)
{
    uint8_t opcode = bus->cpu->read_byte(bus->cpu->userdata, bus->cpu->pc);
    uint8_t mask = (uint8_t)(1u << (opcode & 7u));
    uint8_t *byte = &bus->coverage[opcode >> 3];
    if ((*byte & mask) == 0u) {
        *byte |= mask;
        ++bus->coverage_opcodes;
    }
    ++bus->coverage_steps;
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
        uint64_t target = cycle * (uint64_t)QM_SOUND_Z80_HZ / (uint64_t)QM_SOUND_MAIN_HZ;
        while ((uint64_t)bus->cpu->cyc < target) {
            /* A held level line is re-asserted every step because the core
             * clears int_pending on acceptance. A low line clears the request. */
            if (bus->irq_level)
                z80_gen_int(bus->cpu, 0);
            else
                bus->cpu->int_pending = false;
            bool accepting = bus->cpu->int_pending && bus->cpu->iff1;
            if (!bus->cpu->halted)
                mark_coverage(bus);
            z80_step(bus->cpu);
            uint64_t cyc = (uint64_t)bus->cpu->cyc;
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
        if (bus->devices) {
            uint64_t sample = cycle * (uint64_t)QM_SOUND_AUDIO_RATE /
                              (uint64_t)QM_SOUND_MAIN_HZ;
            while (bus->samples_emitted < sample) {
                qm_sound_tick(bus->devices, bus->samples);
                ++bus->samples_emitted;
            }
        }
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
    state.tstates = (uint64_t)cpu->cyc;
    state.deficit_max = bus->deficit_max;
    state.holes_read = bus->holes_read;
    state.holes_write = bus->holes_write;
    state.ym_writes = bus->ym_writes;
    state.oki_writes = bus->oki_writes;
    state.device_writes = bus->device_writes;
    state.coverage_opcodes = bus->coverage_opcodes;
    state.coverage_steps = bus->coverage_steps;
    state.iff1 = cpu->iff1 ? 1u : 0u;
    state.iff2 = cpu->iff2 ? 1u : 0u;
    state.interrupt_mode = cpu->interrupt_mode;
    state.bank = bus->bank;
    state.pin7 = bus->pin7;
    state.command_latch = bus->command_latch;
    state.fade_latch = bus->fade_latch;
    return state;
}
