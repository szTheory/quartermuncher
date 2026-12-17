/* SPDX-License-Identifier: Apache-2.0 */
/* Authored controls for the interpreter's bus. All programs and values are
 * original to this project. */
#include "qm_internal.h"
#include "qm_video.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum {
    PROGRAM_BYTES = 0x100,
    ROM_PATTERN = 0x80,
    RAM_AT = 0xff1000,
    GFX_AT = 0x900200
};

static qm_machine *start(const uint8_t *program, size_t length, bool interactive)
{
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine && length <= PROGRAM_BYTES);
    memcpy(cart->program, program, length);
    for (unsigned i = 0; i < 8; ++i)
        cart->program[ROM_PATTERN + i] = (uint8_t)(0x11 * (i + 1));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = interactive;
    cart->cps_startup = !interactive;
    cart->cps_b_04 = true;
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));
    return machine;
}

static const uint8_t idle[] = {
    0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
    0x4e, 0x72, 0x27, 0x00 /* STOP. */
};

static uint32_t get(qm_cpu_bus bus, uint32_t address, unsigned size)
{
    uint32_t value = 0;
    assert(bus.read(bus.context, QM_BUS_DATA, address, size, &value).kind == QM_FAULT_NONE);
    return value;
}

static void put(qm_cpu_bus bus, uint32_t address, unsigned size, uint32_t value)
{
    assert(bus.write(bus.context, QM_BUS_DATA, address, size, value).kind == QM_FAULT_NONE);
}

/* The same bytes at every width, big-endian, from each kind of memory. */
static void expect_widths(qm_cpu_bus bus, uint32_t base)
{
    for (unsigned i = 0; i < 8; ++i)
        assert(get(bus, base + i, 1) == 0x11u * (i + 1));
    assert(get(bus, base, 2) == 0x1122 && get(bus, base + 6, 2) == 0x7788);
    assert(get(bus, base, 4) == 0x11223344 && get(bus, base + 2, 4) == 0x33445566);
}

static void test_bus_widths(void)
{
    qm_machine *machine = start(idle, sizeof(idle), false);
    qm_cpu_bus bus = qm_machine_bus(machine);
    expect_widths(bus, ROM_PATTERN);

    static const uint32_t bases[] = {RAM_AT, GFX_AT};
    for (size_t i = 0; i < sizeof(bases) / sizeof(bases[0]); ++i) {
        uint32_t base = bases[i];
        put(bus, base, 4, 0x11223344);
        put(bus, base + 4, 2, 0x5566);
        put(bus, base + 6, 1, 0x77);
        put(bus, base + 7, 1, 0x88);
        expect_widths(bus, base);
        /* The top byte of a guest address is not decoded. */
        expect_widths(bus, base | UINT32_C(0x5a000000));
    }
    /* A long access is two words on a 24-bit bus, so it wraps. */
    put(bus, 0xfffffe, 2, 0xcafe);
    assert(get(bus, 0xfffffe, 4) == 0xcafe00ff);
    qm_machine_destroy(machine);
}

typedef struct {
    uint32_t address;
    unsigned size;
    qm_fault_kind kind;
    uint32_t fault;
} refusal;

static void expect_refusals(qm_cpu_bus bus, bool write, const refusal *cases, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        uint32_t value = 0;
        qm_bus_fault got = write
            ? bus.write(bus.context, QM_BUS_DATA, cases[i].address, cases[i].size, 0)
            : bus.read(bus.context, QM_BUS_DATA, cases[i].address, cases[i].size, &value);
        assert(got.kind == cases[i].kind && got.address == cases[i].fault);
    }
}

static void test_bus_refusals(void)
{
    static const refusal reads[] = {
        {PROGRAM_BYTES, 1, QM_FAULT_BUS, PROGRAM_BYTES},
        {PROGRAM_BYTES - 2, 4, QM_FAULT_BUS, PROGRAM_BYTES},
        {0xfeffff, 1, QM_FAULT_BUS, 0xfeffff},
        {0x930000, 2, QM_FAULT_BUS, 0x930000},
        {0x92fffe, 4, QM_FAULT_BUS, 0x930000},
        {0x01800040, 2, QM_FAULT_BUS, 0x800040},
        {0x800161, 1, QM_FAULT_BUS, 0x800161}, /* Devices are word wide. */
        {0x800030, 1, QM_FAULT_BUS, 0x800030}, /* Coin outputs are write-only. */
        {RAM_AT + 1, 2, QM_FAULT_ALIGNMENT, RAM_AT + 1},
        {GFX_AT + 1, 4, QM_FAULT_ALIGNMENT, GFX_AT + 1},
        {0xffffffff, 2, QM_FAULT_ALIGNMENT, 0xffffff}
    };
    static const refusal writes[] = {
        {0, 1, QM_FAULT_BUS, 0},
        {ROM_PATTERN, 2, QM_FAULT_BUS, ROM_PATTERN},
        {0x800040, 1, QM_FAULT_BUS, 0x800040},
        {0x800030, 2, QM_FAULT_BUS, 0x800030},
        {0x800180, 2, QM_FAULT_BUS, 0x800180}, /* Sound latch: interactive only. */
        {0x92fffe, 4, QM_FAULT_BUS, 0x930000},
        {0x930000, 1, QM_FAULT_BUS, 0x930000},
        {RAM_AT + 1, 2, QM_FAULT_ALIGNMENT, RAM_AT + 1},
        {GFX_AT + 1, 4, QM_FAULT_ALIGNMENT, GFX_AT + 1}
    };
    qm_machine *machine = start(idle, sizeof(idle), false);
    qm_cpu_bus bus = qm_machine_bus(machine);
    expect_refusals(bus, false, reads, sizeof(reads) / sizeof(reads[0]));
    expect_refusals(bus, true, writes, sizeof(writes) / sizeof(writes[0]));
    put(bus, 0x800030, 1, 0);
    assert(get(bus, 0x800160, 2) == 0x0004);

    /* Exception frames stay wholly inside work RAM. Code never leaves memory. */
    uint32_t value = 0;
    assert(bus.read(bus.context, QM_BUS_STACK, 0xfffffe, 4, &value).kind == QM_FAULT_FRAME);
    assert(bus.write(bus.context, QM_BUS_STACK, GFX_AT, 2, 0).kind == QM_FAULT_FRAME);
    assert(bus.read(bus.context, QM_BUS_CODE, GFX_AT, 2, &value).kind == QM_FAULT_BUS);
    assert(bus.read(bus.context, QM_BUS_CODE, 0x800160, 2, &value).kind == QM_FAULT_BUS);
    qm_machine_destroy(machine);

    machine = start(idle, sizeof(idle), true);
    bus = qm_machine_bus(machine);
    put(bus, 0x800180, 2, 1);
    assert(get(bus, 0x800000, 2) == 0xffff && get(bus, 0x800018, 2) == 0xffff);
    static const refusal interactive[] = {
        {0x800000, 1, QM_FAULT_BUS, 0x800000},
        {0x800160, 1, QM_FAULT_BUS, 0x800160}
    };
    expect_refusals(bus, false, interactive, sizeof(interactive) / sizeof(interactive[0]));
    qm_machine_destroy(machine);
}

typedef struct {
    qm_graphics_access access[4];
    size_t count;
} witness;

static void record(void *context, qm_graphics_access access)
{
    witness *seen = context;
    if (seen->count < sizeof(seen->access) / sizeof(seen->access[0]))
        seen->access[seen->count] = access;
    ++seen->count;
}

static void test_clear_reads_first(void)
{
    static const uint8_t program[] = {
        0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
        0x13, 0xfc, 0x00, 0x64, 0x00, 0x90, 0x02, 0x01, /* Seed one byte. */
        0x42, 0x39, 0x00, 0x90, 0x02, 0x01,             /* CLR.B it. */
        0x42, 0x39, 0x00, 0x80, 0x00, 0x30              /* CLR.B a write-only port. */
    };
    qm_machine *machine = start(program, sizeof(program), false);
    witness seen = {0};
    assert(qm_machine_run_until(machine, 20).state == QM_RUN_RUNNING);
    qm_machine_observe_graphics(machine, record, &seen);
    assert(qm_machine_run_until(machine, 40).state == QM_RUN_RUNNING);
    assert(seen.count == 2);
    assert(!seen.access[0].write && seen.access[0].value == 0x64);
    assert(seen.access[1].write && seen.access[1].value == 0);
    for (size_t i = 0; i < 2; ++i)
        assert(seen.access[i].address == 0x900201 && seen.access[i].size == 1 &&
               seen.access[i].pc == 0x10);

    qm_run_result run = qm_machine_run_until(machine, 60);
    assert(run.state == QM_RUN_FAULT && run.fault.kind == QM_FAULT_BUS);
    assert(run.fault.cycle == 60 && run.fault.pc == 0x16 && run.fault.address == 0x800030);
    qm_machine_destroy(machine);
}

int main(void)
{
    test_clear_reads_first();
    test_bus_widths();
    test_bus_refusals();
    return EXIT_SUCCESS;
}
