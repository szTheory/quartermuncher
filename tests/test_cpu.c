/* SPDX-License-Identifier: Apache-2.0 */
/* Authored controls for the interpreter and its bus. All programs and values
 * are original to this project. */
#include "qm_internal.h"
#include "qm_video.h"

#include <assert.h>
#include <stdio.h>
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

/* Instruction controls run the interpreter on a flat test-owned memory, so a
 * result, its flags and its cycle cost are all visible. */
enum {
    MEMORY_BYTES = 0x10000,
    CODE_LIMIT = 0x8000,
    CODE_AT = 0x1000,
    DATA_AT = 0x9000,
    USER_STACK = 0xb000,
    SUPERVISOR_STACK = 0xc000,
    FLAG_X = 0x10, FLAG_N = 0x08, FLAG_Z = 0x04, FLAG_V = 0x02, FLAG_C = 0x01
};

static uint8_t memory[MEMORY_BYTES];

static qm_bus_fault memory_read(void *context, qm_bus_access access, uint32_t address,
                                unsigned size, uint32_t *value)
{
    (void)context;
    (void)access;
    address &= UINT32_C(0xffffff);
    if (size != 1 && (address & 1u) != 0u)
        return (qm_bus_fault){QM_FAULT_ALIGNMENT, address};
    if (address > MEMORY_BYTES - size)
        return (qm_bus_fault){QM_FAULT_BUS, address};
    *value = 0;
    for (unsigned i = 0; i < size; ++i)
        *value = (*value << 8) | memory[address + i];
    return (qm_bus_fault){QM_FAULT_NONE, 0};
}

static qm_bus_fault memory_write(void *context, qm_bus_access access, uint32_t address,
                                 unsigned size, uint32_t value)
{
    (void)context;
    (void)access;
    address &= UINT32_C(0xffffff);
    if (size != 1 && (address & 1u) != 0u)
        return (qm_bus_fault){QM_FAULT_ALIGNMENT, address};
    if (address > MEMORY_BYTES - size)
        return (qm_bus_fault){QM_FAULT_BUS, address};
    for (unsigned i = 0; i < size; ++i)
        memory[address + i] = (uint8_t)(value >> (8u * (size - 1u - i)));
    return (qm_bus_fault){QM_FAULT_NONE, 0};
}

static void poke(uint32_t address, unsigned size, uint32_t value)
{
    assert(memory_write(NULL, QM_BUS_DATA, address, size, value).kind == QM_FAULT_NONE);
}

static uint32_t peek(uint32_t address, unsigned size)
{
    uint32_t value = 0;
    assert(memory_read(NULL, QM_BUS_DATA, address, size, &value).kind == QM_FAULT_NONE);
    return value;
}

/* A supervisor processor with both stacks in place. */
static qm_cpu fresh(void)
{
    memset(memory, 0, sizeof(memory));
    qm_cpu cpu = {0};
    cpu.bus = (qm_cpu_bus){NULL, CODE_LIMIT, memory_read, memory_write};
    cpu.sr = 0x2700;
    cpu.pc = CODE_AT;
    cpu.address[7] = SUPERVISOR_STACK;
    cpu.other_sp = USER_STACK;
    return cpu;
}

/* Place one instruction at pc, run it and return its cycle cost. */
static unsigned run(qm_cpu *cpu, const uint16_t *words, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        poke(cpu->pc + 2u * (uint32_t)i, 2, words[i]);
    unsigned cycles = qm_cpu_decode(cpu);
    assert(cycles != 0 && cpu->fault.kind == QM_FAULT_NONE);
    qm_cpu_finish(cpu);
    assert(cpu->fault.kind == QM_FAULT_NONE);
    return cycles;
}

#define WORDS(...) (const uint16_t[]){__VA_ARGS__}, \
    sizeof((const uint16_t[]){__VA_ARGS__}) / sizeof(uint16_t)
#define RUN(cpu, ...) run(&(cpu), WORDS(__VA_ARGS__))

/* The instruction stops with this fault and leaves registers and status. */
static void refuse(qm_cpu cpu, qm_fault_kind kind, uint16_t opcode, uint16_t extension)
{
    poke(cpu.pc, 2, opcode);
    poke(cpu.pc + 2, 2, extension);
    qm_cpu before = cpu;
    if (qm_cpu_decode(&cpu) != 0)
        qm_cpu_finish(&cpu);
    assert(cpu.fault.kind == kind);
    assert(cpu.pc == before.pc && cpu.sr == before.sr && cpu.other_sp == before.other_sp);
    assert(memcmp(cpu.data, before.data, sizeof(cpu.data)) == 0);
    assert(memcmp(cpu.address, before.address, sizeof(cpu.address)) == 0);
}

static void test_privilege_and_trap(void)
{
    qm_cpu cpu = fresh();
    /* MOVE USP in both directions. */
    cpu.address[1] = 0xa000;
    assert(RUN(cpu, 0x4e61) == 4 && cpu.other_sp == 0xa000);
    cpu.other_sp = USER_STACK;
    assert(RUN(cpu, 0x4e6a) == 4 && cpu.address[2] == USER_STACK);
    /* MOVE to SR clears S, which swaps the stacks. */
    assert(RUN(cpu, 0x46fc, 0x0000) == 16);
    assert(cpu.sr == 0 && cpu.address[7] == USER_STACK && cpu.other_sp == SUPERVISOR_STACK);
    /* TRAP #4 pushes six bytes on the supervisor stack. */
    poke(0x90, 4, 0x2000);
    cpu.sr = FLAG_Z;
    uint32_t next = cpu.pc + 2;
    assert(RUN(cpu, 0x4e44) == 34);
    assert(cpu.pc == 0x2000 && cpu.sr == (0x2000 | FLAG_Z));
    assert(cpu.address[7] == SUPERVISOR_STACK - 6 && cpu.other_sp == USER_STACK);
    assert(peek(SUPERVISOR_STACK - 6, 2) == FLAG_Z && peek(SUPERVISOR_STACK - 4, 4) == next);
    /* RTE returns to user mode on the user stack. */
    assert(RUN(cpu, 0x4e73) == 20);
    assert(cpu.pc == next && cpu.sr == FLAG_Z);
    assert(cpu.address[7] == USER_STACK && cpu.other_sp == SUPERVISOR_STACK);
    /* IRQ2 from user mode uses the same frame. */
    poke(0x68, 4, 0x2200);
    assert(qm_cpu_exception(&cpu, 2) == 44);
    qm_cpu_finish(&cpu);
    assert(cpu.fault.kind == QM_FAULT_NONE && cpu.pc == 0x2200);
    assert(cpu.sr == (0x2200 | FLAG_Z) && cpu.address[7] == SUPERVISOR_STACK - 6);
    assert(peek(SUPERVISOR_STACK - 4, 4) == next);
    (void)RUN(cpu, 0x4e73);
    assert(cpu.pc == next && cpu.address[7] == USER_STACK);

    /* CCR instructions work in user mode; MOVE from SR is not privileged. */
    assert(RUN(cpu, 0x44fc, 0xffff) == 16 && cpu.sr == 0x001f);
    assert(RUN(cpu, 0x023c, 0x0011) == 20 && cpu.sr == 0x0011);
    assert(RUN(cpu, 0x003c, 0x0004) == 20 && cpu.sr == 0x0015);
    assert(RUN(cpu, 0x40c0) == 6 && cpu.data[0] == 0x0015);

    /* Privileged in user mode, and the trace bit, stop without any change. */
    static const uint16_t privileged[] = {0x46fc, 0x4e72, 0x4e73, 0x4e70, 0x4e60, 0x4e68};
    for (size_t i = 0; i < sizeof(privileged) / sizeof(privileged[0]); ++i)
        refuse(cpu, QM_FAULT_CPU_STATE, privileged[i], 0x2700);
    cpu = fresh();
    refuse(cpu, QM_FAULT_CPU_STATE, 0x46fc, 0xa700);

    /* The same frame on the machine's own bus: user code traps and returns. */
    static const uint8_t program[] = {
        0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
        0x41, 0xf9, 0x00, 0xff, 0x40, 0x00, /* 08: LEA $ff4000,A0 */
        0x4e, 0x60,                         /* 0e: MOVE A0,USP */
        0x46, 0xfc, 0x00, 0x00,             /* 10: MOVE #0,SR */
        0x4e, 0x44,                         /* 14: TRAP #4 */
        0x70, 0x07,                         /* 16: MOVEQ #7,D0 */
        0x4e, 0x72, 0x27, 0x00              /* 18: STOP, refused in user mode */
    };
    uint8_t image[0xa0] = {0};
    memcpy(image, program, sizeof(program));
    image[0x93] = 0x98;                                 /* Vector 36 */
    image[0x98] = 0x4e; image[0x99] = 0x73;             /* 98: RTE */
    qm_machine *machine = start(image, sizeof(image), false);
    qm_run_result result = qm_machine_run_until(machine, 1000);
    assert(result.state == QM_RUN_FAULT && result.fault.kind == QM_FAULT_CPU_STATE);
    assert(result.fault.pc == 0x18);
    qm_cpu_state state = qm_machine_cpu_state(machine);
    assert(state.sr == 0 && state.data[0] == 7 && state.address[7] == 0xff4000);
    qm_machine_destroy(machine);
}

static void test_control_flow(void)
{
    /* Every condition against every flag state, as Scc, Bcc and DBcc. */
    for (unsigned condition = 0; condition < 16; ++condition) {
        for (unsigned flags = 0; flags < 16; ++flags) {
            bool n = (flags & FLAG_N) != 0, z = (flags & FLAG_Z) != 0;
            bool v = (flags & FLAG_V) != 0, c = (flags & FLAG_C) != 0;
            const bool expected[16] = {
                true, false, !c && !z, c || z, !c, c, !z, z,
                !v, v, !n, n, n == v, n != v, !z && n == v, z || n != v
            };
            bool taken = expected[condition];
            uint16_t field = (uint16_t)(condition << 8);

            qm_cpu cpu = fresh();
            cpu.sr = (uint16_t)(0x2700 | flags);
            cpu.data[0] = 0x55555555;
            assert(RUN(cpu, (uint16_t)(0x50c0 | field)) == (taken ? 6u : 4u));
            assert(cpu.data[0] == (taken ? 0x555555ffu : 0x55555500u));
            assert(cpu.sr == (0x2700 | flags));

            cpu.data[1] = 5;
            uint32_t at = cpu.pc;
            assert(RUN(cpu, (uint16_t)(0x50c9 | field), 0x0010) == (taken ? 12u : 10u));
            assert(cpu.pc == (taken ? at + 4 : at + 2 + 0x10));
            assert(cpu.data[1] == (taken ? 5u : 4u));

            if (condition == 1)
                continue; /* The Bcc slot of F is BSR. */
            at = cpu.pc;
            assert(RUN(cpu, (uint16_t)(0x6010 | field)) == (taken ? 10u : 8u));
            assert(cpu.pc == (taken ? at + 2 + 0x10 : at + 2));
            at = cpu.pc;
            assert(RUN(cpu, (uint16_t)(0x6000 | field), 0x0100) == (taken ? 10u : 12u));
            assert(cpu.pc == (taken ? at + 2 + 0x100 : at + 4));
        }
    }
    /* DBcc falls through when the counter wraps. */
    qm_cpu cpu = fresh();
    cpu.data[2] = 0x12340000;
    assert(RUN(cpu, 0x51ca, 0x0010) == 14);
    assert(cpu.pc == CODE_AT + 4 && cpu.data[2] == 0x1234ffff);

    /* BSR, JSR and RTS. */
    cpu = fresh();
    assert(RUN(cpu, 0x6100, 0x0100) == 18);
    assert(cpu.pc == CODE_AT + 0x102 && cpu.address[7] == SUPERVISOR_STACK - 4);
    assert(peek(cpu.address[7], 4) == CODE_AT + 4);
    assert(RUN(cpu, 0x4e75) == 16);
    assert(cpu.pc == CODE_AT + 4 && cpu.address[7] == SUPERVISOR_STACK);
    assert(RUN(cpu, 0x6110) == 18 && peek(cpu.address[7], 4) == CODE_AT + 6);
    assert(cpu.pc == CODE_AT + 4 + 2 + 0x10);

    static const struct {
        uint16_t opcode, extension[2];
        unsigned words, jmp, jsr;
    } forms[] = {
        {0x4ed0, {0, 0}, 0, 8, 16},                 /* (A0) */
        {0x4ee8, {0x0010, 0}, 1, 10, 18},           /* (d16,A0) */
        {0x4ef0, {0x1008, 0}, 1, 14, 22},           /* (d8,A0,D1.W) */
        {0x4ef8, {0x2000, 0}, 1, 10, 18},           /* (xxx).W */
        {0x4ef9, {0x0000, 0x2000}, 2, 12, 20},      /* (xxx).L */
        {0x4efa, {0x0ffe, 0}, 1, 10, 18},           /* (d16,PC) */
        {0x4efb, {0x10fc, 0}, 1, 14, 22}            /* (d8,PC,D1.W) */
    };
    static const uint32_t targets[] = {0x2000, 0x2010, 0x200c, 0x2000, 0x2000, 0x2000, 0x1002};
    for (size_t i = 0; i < sizeof(forms) / sizeof(forms[0]); ++i) {
        for (unsigned call = 0; call < 2; ++call) {
            cpu = fresh();
            cpu.address[0] = 0x2000;
            cpu.data[1] = 0xabcd0004;
            uint16_t words[3] = {(uint16_t)(forms[i].opcode - (call ? 0x40 : 0)),
                                 forms[i].extension[0], forms[i].extension[1]};
            assert(run(&cpu, words, 1 + forms[i].words) == (call ? forms[i].jsr : forms[i].jmp));
            assert(cpu.pc == targets[i]);
            assert(cpu.address[7] == SUPERVISOR_STACK - (call ? 4u : 0u));
            if (call)
                assert(peek(cpu.address[7], 4) == CODE_AT + 2 + 2 * forms[i].words);
        }
    }
    /* A target outside program memory stops before anything is pushed. */
    cpu = fresh();
    cpu.address[0] = CODE_LIMIT;
    refuse(cpu, QM_FAULT_BUS, 0x4e90, 0);
}

static void test_moves(void)
{
    /* Widths, flags and the untouched part of the register. */
    qm_cpu cpu = fresh();
    cpu.sr = 0x2700 | FLAG_X | FLAG_V | FLAG_C;
    cpu.data[1] = 0x12345680;
    cpu.data[0] = 0xaaaaaaaa;
    assert(RUN(cpu, 0x1001) == 4 && cpu.data[0] == 0xaaaaaa80); /* MOVE.B D1,D0 */
    assert(cpu.sr == (0x2700 | FLAG_X | FLAG_N));
    assert(RUN(cpu, 0x303c, 0x0000) == 8 && cpu.data[0] == 0xaaaa0000);
    assert(cpu.sr == (0x2700 | FLAG_X | FLAG_Z));
    assert(RUN(cpu, 0x203c, 0x8000, 0x0001) == 12 && cpu.data[0] == 0x80000001);

    /* MOVEA extends a word and sets no flags. */
    uint16_t sr = cpu.sr;
    assert(RUN(cpu, 0x307c, 0x8000) == 8 && cpu.address[0] == 0xffff8000);
    assert(RUN(cpu, 0x2241) == 4 && cpu.address[1] == 0x12345680);
    assert(cpu.sr == sr);

    /* Every source mode into D0. */
    static const struct {
        uint16_t words[3];
        unsigned count, cycles;
        uint32_t value;
    } sources[] = {
        {{0x3010}, 1, 8, 0x1111},                   /* (A0) */
        {{0x3018}, 1, 8, 0x1111},                   /* (A0)+ */
        {{0x3020}, 1, 10, 0x0000},                  /* -(A0) */
        {{0x3028, 0x0002}, 2, 12, 0x2222},          /* (d16,A0) */
        {{0x3030, 0x1802}, 2, 14, 0x3333},          /* (d8,A0,D1.L) */
        {{0x3038, 0x2002}, 2, 12, 0x2222},          /* (xxx).W */
        {{0x3039, 0x0000, 0x9002}, 3, 16, 0x2222},  /* (xxx).L */
        {{0x303a, 0x7ffe}, 2, 12, 0x1111},          /* (d16,PC) */
        {{0x303b, 0x2800}, 2, 14, 0x3333}           /* (d8,PC,D2.L) */
    };
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i) {
        cpu = fresh();
        poke(DATA_AT, 2, 0x1111);
        poke(DATA_AT + 2, 2, 0x2222);
        poke(DATA_AT + 4, 2, 0x3333);
        cpu.address[0] = DATA_AT;
        cpu.data[1] = 2;
        cpu.data[2] = DATA_AT + 4 - (CODE_AT + 2);
        poke(0x2002, 2, 0x2222);
        uint16_t words[3];
        memcpy(words, sources[i].words, sizeof(words));
        assert(run(&cpu, words, sources[i].count) == sources[i].cycles);
        assert((uint16_t)cpu.data[0] == sources[i].value);
        assert(cpu.address[0] == (i == 1 ? DATA_AT + 2u : i == 2 ? DATA_AT - 2u : DATA_AT));
    }

    /* Memory destinations, long order and A7 byte steps of two. */
    cpu = fresh();
    cpu.data[0] = 0x01020304;
    cpu.address[1] = DATA_AT;
    assert(RUN(cpu, 0x22c0) == 12 && cpu.address[1] == DATA_AT + 4); /* MOVE.L D0,(A1)+ */
    assert(peek(DATA_AT, 4) == 0x01020304);
    assert(RUN(cpu, 0x2321) == 22 && cpu.address[1] == DATA_AT - 4); /* -(A1),-(A1) */
    assert(RUN(cpu, 0x1f00) == 8 && cpu.address[7] == SUPERVISOR_STACK - 2);
    assert(peek(cpu.address[7], 1) == 0x04);
    assert(RUN(cpu, 0x101f) == 8 && cpu.address[7] == SUPERVISOR_STACK);
    assert(RUN(cpu, 0x21c0, 0x0100) == 16 && peek(0x100, 4) == 0x01020304);

    /* LEA and PEA compute an address without reading it. */
    cpu = fresh();
    cpu.address[2] = DATA_AT;
    cpu.data[3] = 0xfffe;
    assert(RUN(cpu, 0x47f2, 0x3004) == 12 && cpu.address[3] == DATA_AT + 2);
    assert(RUN(cpu, 0x4bf8, 0x8000) == 8 && cpu.address[5] == 0xffff8000);
    assert(RUN(cpu, 0x486a, 0x0006) == 16 && peek(SUPERVISOR_STACK - 4, 4) == DATA_AT + 6);
    assert(RUN(cpu, 0x4878, 0x1234) == 16 && peek(SUPERVISOR_STACK - 8, 4) == 0x1234);
    assert(cpu.address[7] == SUPERVISOR_STACK - 8 && cpu.sr == 0x2700);

    /* MOVEM: predecrement order, the pushed base value and word loads. */
    cpu = fresh();
    cpu.data[0] = 0xaaaa8001;
    cpu.data[1] = 0x22222222;
    cpu.address[6] = 0x66666666;
    assert(RUN(cpu, 0x48e7, 0xc003) == 8 + 4 * 8); /* D0/D1/A6/A7,-(A7) */
    assert(cpu.address[7] == SUPERVISOR_STACK - 16);
    assert(peek(SUPERVISOR_STACK - 16, 4) == 0xaaaa8001);
    assert(peek(SUPERVISOR_STACK - 12, 4) == 0x22222222);
    assert(peek(SUPERVISOR_STACK - 8, 4) == 0x66666666);
    assert(peek(SUPERVISOR_STACK - 4, 4) == SUPERVISOR_STACK);
    cpu.data[0] = cpu.data[1] = 0;
    assert(RUN(cpu, 0x4cdf, 0x0003) == 12 + 2 * 8); /* (A7)+,D0/D1 */
    assert(cpu.data[0] == 0xaaaa8001 && cpu.data[1] == 0x22222222);
    assert(cpu.address[7] == SUPERVISOR_STACK - 8);
    cpu.address[0] = SUPERVISOR_STACK - 16;
    assert(RUN(cpu, 0x4ca8, 0x0104, 0x0002) == 16 + 2 * 4); /* (2,A0),D2/A0 words */
    assert(cpu.data[2] == 0xffff8001 && cpu.address[0] == 0x2222);
    cpu.address[1] = DATA_AT;
    assert(RUN(cpu, 0x4891, 0x0003) == 8 + 2 * 4); /* D0/D1,(A1) words */
    assert(peek(DATA_AT, 4) == 0x80012222 && cpu.address[1] == DATA_AT);

    /* CLR and TST at each width. */
    cpu = fresh();
    cpu.sr = 0x2700 | FLAG_X | FLAG_C;
    poke(DATA_AT, 4, 0x80000000);
    cpu.address[0] = DATA_AT;
    assert(RUN(cpu, 0x4a90) == 12 && cpu.sr == (0x2700 | FLAG_X | FLAG_N));
    assert(RUN(cpu, 0x4290) == 20 && peek(DATA_AT, 4) == 0);
    assert(cpu.sr == (0x2700 | FLAG_X | FLAG_Z));
    cpu.data[0] = 0xffffffff;
    assert(RUN(cpu, 0x4200) == 4 && cpu.data[0] == 0xffffff00);
    assert(RUN(cpu, 0x4280) == 6 && cpu.data[0] == 0);
    assert(RUN(cpu, 0x4a40) == 4);

    /* Illegal forms stop: byte moves with an address register, MOVE to PC. */
    cpu = fresh();
    static const uint16_t illegal[] = {0x1008, 0x1040, 0x15c0, 0x4208, 0x4a48, 0x41c0,
                                       0x4ec0, 0x4e98, 0x50fb,
                                       0x48d8, 0x4ce0};
    for (size_t i = 0; i < sizeof(illegal) / sizeof(illegal[0]); ++i)
        refuse(cpu, QM_FAULT_OPCODE, illegal[i], 0);
}

typedef struct {
    uint16_t words[3];
    uint8_t count;
    uint32_t d0, d1;
    uint16_t ccr;
    uint32_t result;      /* D0 afterwards. */
    uint16_t expected;    /* Condition codes afterwards. */
    unsigned cycles;
} register_case;

static void expect_registers(const register_case *cases, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        const register_case *c = &cases[i];
        qm_cpu cpu = fresh();
        cpu.data[0] = c->d0;
        cpu.data[1] = c->d1;
        cpu.sr = (uint16_t)(0x2700 | c->ccr);
        unsigned cycles = run(&cpu, c->words, c->count);
        if (cycles != c->cycles || cpu.data[0] != c->result ||
            cpu.sr != (0x2700 | c->expected) || cpu.pc != CODE_AT + 2u * c->count) {
            fprintf(stderr, "case %04x/%u: cycles=%u D0=%08x SR=%04x\n",
                    (unsigned)c->words[0], (unsigned)i, cycles,
                    (unsigned)cpu.data[0], (unsigned)cpu.sr);
            abort();
        }
    }
}

static void test_alu_flags(void)
{
    static const register_case cases[] = {
        /* ADD.B, .W, .L D1,D0 */
        {{0xd001}, 1, 0x1234567f, 1, 0, 0x12345680, FLAG_N | FLAG_V, 4},
        {{0xd001}, 1, 0xff, 1, 0, 0, FLAG_Z | FLAG_C | FLAG_X, 4},
        {{0xd041}, 1, 0x18000, 0x8000, 0, 0x10000, FLAG_Z | FLAG_V | FLAG_C | FLAG_X, 4},
        {{0xd081}, 1, 1, 2, FLAG_X | FLAG_C, 3, 0, 8},
        /* SUB */
        {{0x9041}, 1, 0, 1, 0, 0xffff, FLAG_N | FLAG_C | FLAG_X, 4},
        {{0x9001}, 1, 0x80, 1, FLAG_X, 0x7f, FLAG_V, 4},
        {{0x9081}, 1, 5, 5, 0, 0, FLAG_Z, 8},
        /* CMP keeps X and the destination. */
        {{0xb001}, 1, 1, 2, FLAG_X, 1, FLAG_X | FLAG_N | FLAG_C, 4},
        {{0xb081}, 1, 0x80000000, 1, 0, 0x80000000, FLAG_V, 6},
        /* AND, OR, EOR and NOT keep X and clear V and C. */
        {{0xc041}, 1, 0xff00ff0f, 0x00f0, FLAG_X | FLAG_V | FLAG_C, 0xff000000,
         FLAG_X | FLAG_Z, 4},
        {{0x8001}, 1, 0x01, 0x80, FLAG_C, 0x81, FLAG_N, 4},
        {{0x8081}, 1, 0x10000, 1, 0, 0x10001, 0, 8},
        {{0xc081}, 1, 0xffffffff, 0x80000000, 0, 0x80000000, FLAG_N, 8},
        {{0xb340}, 1, 0xffff, 0xffff, FLAG_X, 0, FLAG_X | FLAG_Z, 4},
        {{0xb380}, 1, 1, 3, 0, 2, 0, 8},
        {{0x4600}, 1, 0x1234560f, 0, FLAG_X | FLAG_C, 0x123456f0, FLAG_X | FLAG_N, 4},
        {{0x4680}, 1, 0xffffffff, 0, 0, 0, FLAG_Z, 6},
        /* Immediates. */
        {{0x0000, 0x0080}, 2, 1, 0, 0, 0x81, FLAG_N, 8},
        {{0x0280, 0x0000, 0xffff}, 3, 0x12345678, 0, 0, 0x5678, 0, 16},
        {{0x0080, 0x8000, 0x0000}, 3, 1, 0, 0, 0x80000001, FLAG_N, 16},
        {{0x0640, 0xffff}, 2, 1, 0, 0, 0, FLAG_Z | FLAG_C | FLAG_X, 8},
        {{0x0680, 0x0001, 0x0000}, 3, 0xffff, 0, 0, 0x1ffff, 0, 16},
        {{0x0400, 0x0001}, 2, 0, 0, 0, 0xff, FLAG_N | FLAG_C | FLAG_X, 8},
        {{0x0480, 0x0000, 0x0001}, 3, 0x80000000, 0, 0, 0x7fffffff, FLAG_V, 16},
        {{0x0c00, 0x0002}, 2, 1, 0, FLAG_X, 1, FLAG_X | FLAG_N | FLAG_C, 8},
        {{0x0c80, 0x0000, 0x0001}, 3, 1, 0, 0, 1, FLAG_Z, 14},
        /* ADDQ and SUBQ; a zero field means eight. */
        {{0x5040}, 1, 0x1fff8, 0, 0, 0x10000, FLAG_Z | FLAG_C | FLAG_X, 4},
        {{0x5280}, 1, 0x7fffffff, 0, 0, 0x80000000, FLAG_N | FLAG_V, 8},
        {{0x5300}, 1, 0, 0, 0, 0xff, FLAG_N | FLAG_C | FLAG_X, 4},
        {{0x5180}, 1, 8, 0, 0, 0, FLAG_Z, 8}
    };
    expect_registers(cases, sizeof(cases) / sizeof(cases[0]));

    /* Address register targets are long, sign-extend words and, except for a
     * compare, set no flags. */
    qm_cpu cpu = fresh();
    cpu.sr = 0x2700 | FLAG_X | FLAG_Z;
    cpu.address[0] = 0x0000ffff;
    assert(RUN(cpu, 0x5248) == 8 && cpu.address[0] == 0x10000);   /* ADDQ.W #1,A0 */
    assert(RUN(cpu, 0x5388) == 8 && cpu.address[0] == 0x0ffff);   /* SUBQ.L #1,A0 */
    cpu.data[1] = 0xffff;
    assert(RUN(cpu, 0xd0c1) == 8 && cpu.address[0] == 0x0fffe);   /* ADDA.W D1,A0 */
    assert(RUN(cpu, 0x90c1) == 8 && cpu.address[0] == 0x0ffff);   /* SUBA.W D1,A0 */
    assert(RUN(cpu, 0xd1fc, 0x0001, 0x0000) == 16 && cpu.address[0] == 0x1ffff);
    assert(RUN(cpu, 0x91c1) == 8 && cpu.address[0] == 0x10000);   /* SUBA.L D1,A0 */
    assert(cpu.sr == (0x2700 | FLAG_X | FLAG_Z));
    assert(RUN(cpu, 0xb0c1) == 6 && cpu.sr == (0x2700 | FLAG_X | FLAG_C)); /* CMPA.W */
    assert(RUN(cpu, 0xb1c8) == 6 && cpu.sr == (0x2700 | FLAG_X | FLAG_Z)); /* CMPA.L */

    /* Memory targets, at the cost of a read and a write. */
    static const struct {
        uint16_t words[3];
        uint8_t count, size;
        uint32_t before, after;
        uint16_t expected;
        unsigned cycles;
    } memory_cases[] = {
        {{0xd150}, 1, 2, 0x7fff, 0x8002, FLAG_N | FLAG_V, 12},          /* ADD.W D0,(A0) */
        {{0xd190}, 1, 4, 0xfffffffd, 0, FLAG_Z | FLAG_C | FLAG_X, 20},  /* ADD.L D0,(A0) */
        {{0x9110}, 1, 1, 0x05, 0x02, 0, 12},                            /* SUB.B */
        {{0xc150}, 1, 2, 0x00ff, 0x0003, 0, 12},                        /* AND.W */
        {{0x8110}, 1, 1, 0x80, 0x83, FLAG_N, 12},                       /* OR.B */
        {{0xb110}, 1, 1, 0x03, 0x00, FLAG_Z, 12},                       /* EOR.B */
        {{0x4650}, 1, 2, 0x00ff, 0xff00, FLAG_N, 12},                   /* NOT.W */
        {{0x0010, 0x0001}, 2, 1, 0x02, 0x03, 0, 16},                    /* ORI.B */
        {{0x0468, 0x0001, 0x0000}, 3, 2, 1, 0, FLAG_Z, 20},             /* SUBI.W d16 */
        {{0x0c50, 0x0001}, 2, 2, 1, 1, FLAG_Z, 12},                     /* CMPI.W */
        {{0x5268, 0x0000}, 2, 2, 0x00ff, 0x0100, 0, 16}                 /* ADDQ.W d16 */
    };
    for (size_t i = 0; i < sizeof(memory_cases) / sizeof(memory_cases[0]); ++i) {
        cpu = fresh();
        cpu.data[0] = 3;
        cpu.address[0] = DATA_AT;
        poke(DATA_AT, memory_cases[i].size, memory_cases[i].before);
        assert(run(&cpu, memory_cases[i].words, memory_cases[i].count) == memory_cases[i].cycles);
        assert(peek(DATA_AT, memory_cases[i].size) == memory_cases[i].after);
        assert(cpu.sr == (0x2700 | memory_cases[i].expected) && cpu.address[0] == DATA_AT);
    }
    /* A memory source with a postincrement. */
    cpu = fresh();
    cpu.address[0] = DATA_AT;
    poke(DATA_AT, 1, 0xf0);
    cpu.data[0] = 0x3f;
    assert(RUN(cpu, 0xc018) == 8 && cpu.data[0] == 0x30); /* AND.B (A0)+,D0 */
    assert(cpu.address[0] == DATA_AT + 1);
}

static void test_shifts_bits(void)
{
    static const register_case cases[] = {
        /* LSL and LSR by an immediate count. */
        {{0xe308}, 1, 0x1281, 0, 0, 0x1202, FLAG_C | FLAG_X, 8},
        {{0xe048}, 1, 0x0100, 0, 0, 1, 0, 22},
        {{0xe248}, 1, 1, 0, 0, 0, FLAG_Z | FLAG_C | FLAG_X, 8},
        /* A register count is taken modulo 64; zero keeps X and clears C. */
        {{0xe3a8}, 1, 1, 32, 0, 0, FLAG_Z | FLAG_C | FLAG_X, 72},
        {{0xe3a8}, 1, 1, 33, FLAG_X, 0, FLAG_Z, 74},
        {{0xe3a8}, 1, 1, 64, FLAG_X | FLAG_C, 1, FLAG_X, 8},
        {{0xe2a8}, 1, 0x80000000, 32, 0, 0, FLAG_Z | FLAG_C | FLAG_X, 72},
        /* ROR leaves X alone. */
        {{0xe858}, 1, 0x000f, 0, FLAG_X, 0xf000, FLAG_X | FLAG_N | FLAG_C, 14},
        {{0xe258}, 1, 0x0002, 0, 0, 1, 0, 8},
        {{0xe278}, 1, 0x8000, 0, FLAG_C, 0x8000, FLAG_N, 6},
        /* ROXL and ROXR rotate through X. */
        {{0xe350}, 1, 0x8000, 0, 0, 0, FLAG_Z | FLAG_C | FLAG_X, 8},
        {{0xe350}, 1, 0, 0, FLAG_X, 1, 0, 8},
        {{0xe250}, 1, 1, 0, FLAG_X, 0x8000, FLAG_N | FLAG_C | FLAG_X, 8},
        {{0xe370}, 1, 5, 0, FLAG_X, 5, FLAG_X | FLAG_C, 6},
        {{0xe370}, 1, 5, 17, FLAG_X, 5, FLAG_X | FLAG_C, 40},
        /* ROL leaves X alone; a zero count clears C. */
        {{0xe998}, 1, 0x80000001, 0, FLAG_X, 0x00000018, FLAG_X, 16},
        {{0xe358}, 1, 0x8000, 0, 0, 0x0001, FLAG_C, 8},
        {{0xe118}, 1, 0x12345681, 0, 0, 0x12345681, FLAG_N | FLAG_C, 22},
        {{0xe378}, 1, 0x8000, 0, FLAG_X | FLAG_C, 0x8000, FLAG_X | FLAG_N, 6},
        {{0xe378}, 1, 0x8000, 64, FLAG_C, 0x8000, FLAG_N, 6},
        {{0xe3b8}, 1, 1, 33, 0, 2, 0, 74},
        /* BCLR on a data register takes the bit number modulo 32 and only sets
         * Z. Bits 16 to 31 cost two cycles more. */
        {{0x0380}, 1, 0x0000ffff, 33, FLAG_X | FLAG_C | FLAG_Z, 0x0000fffd,
         FLAG_X | FLAG_C, 8},
        {{0x0380}, 1, 0x80000000, 31, FLAG_N | FLAG_V, 0, FLAG_N | FLAG_V, 10},
        {{0x0380}, 1, 1, 16, 0, 1, FLAG_Z, 10},
        {{0x0380}, 1, 0x8000, 15, 0, 0, 0, 8},
        {{0x0880, 0x000f}, 2, 0x8000, 0, FLAG_Z, 0, 0, 12},
        {{0x0880, 0x0030}, 2, 0x00010000, 0, 0, 0, 0, 14},
        {{0x0880, 0x0000}, 2, 2, 0, FLAG_X, 2, FLAG_X | FLAG_Z, 12},
        /* BTST only sets Z; a register number is taken modulo 32. */
        {{0x0300}, 1, 2, 33, FLAG_X | FLAG_C | FLAG_Z, 2, FLAG_X | FLAG_C, 6},
        {{0x0800, 0x001f}, 2, 0x80000000, 0, FLAG_Z, 0x80000000, 0, 10},
        {{0x0800, 0x0000}, 2, 2, 0, FLAG_N, 2, FLAG_N | FLAG_Z, 10},
        /* BSET on a data register, numbered as for BCLR. It costs two cycles
         * less than BCLR. */
        {{0x03c0}, 1, 0, 33, FLAG_X | FLAG_C, 2, FLAG_X | FLAG_C | FLAG_Z, 6},
        {{0x03c0}, 1, 0x80000000, 31, FLAG_N | FLAG_V | FLAG_Z, 0x80000000,
         FLAG_N | FLAG_V, 8},
        {{0x03c0}, 1, 0, 16, 0, 0x00010000, FLAG_Z, 8},
        {{0x03c0}, 1, 0, 15, 0, 0x00008000, FLAG_Z, 6},
        {{0x08c0, 0x000f}, 2, 0, 0, 0, 0x00008000, FLAG_Z, 10},
        {{0x08c0, 0x0030}, 2, 0, 0, 0, 0x00010000, FLAG_Z, 12},
        {{0x08c0, 0x0000}, 2, 2, 0, FLAG_X | FLAG_Z, 3, FLAG_X | FLAG_Z, 10},
        /* ASR keeps the sign at every size; X and C are the last bit out. */
        {{0xe200}, 1, 0x12345681, 0, 0, 0x123456c0, FLAG_X | FLAG_N | FLAG_C, 8},
        {{0xe040}, 1, 0x12348000, 0, FLAG_X | FLAG_V, 0x1234ff80, FLAG_N, 22},
        {{0xe280}, 1, 0x80000000, 0, FLAG_V | FLAG_C, 0xc0000000, FLAG_N, 10},
        {{0xe240}, 1, 1, 0, 0, 0, FLAG_X | FLAG_Z | FLAG_C, 8},
        {{0xe2a0}, 1, 0x80000000, 63, 0, 0xffffffff, FLAG_X | FLAG_N | FLAG_C, 134},
        {{0xe2a0}, 1, 0x7fffffff, 63, FLAG_X, 0, FLAG_Z, 134},
        {{0xe220}, 1, 0x80, 9, 0, 0xff, FLAG_X | FLAG_N | FLAG_C, 24},
        /* A count of zero clears C and V and keeps X. */
        {{0xe260}, 1, 0x8000, 64, FLAG_X | FLAG_V | FLAG_C, 0x8000,
         FLAG_X | FLAG_N, 6},
        {{0xe360}, 1, 0, 0, FLAG_V | FLAG_C, 0, FLAG_Z, 6},
        /* ASL sets V if the most significant bit changes at any step. */
        {{0xe300}, 1, 0x40, 0, 0, 0x80, FLAG_N | FLAG_V, 8},
        {{0xe300}, 1, 0x80, 0, 0, 0, FLAG_X | FLAG_Z | FLAG_V | FLAG_C, 8},
        {{0xe300}, 1, 0xc0, 0, 0, 0x80, FLAG_X | FLAG_N | FLAG_C, 8},
        {{0xe500}, 1, 0x40, 0, 0, 0, FLAG_X | FLAG_Z | FLAG_V | FLAG_C, 10},
        {{0xe140}, 1, 0x00ff, 0, FLAG_X | FLAG_C, 0xff00, FLAG_N | FLAG_V, 22},
        {{0xe380}, 1, 0xffffffff, 0, 0, 0xfffffffe, FLAG_X | FLAG_N | FLAG_C, 10},
        {{0xe3a0}, 1, 0xffffffff, 32, 0, 0, FLAG_X | FLAG_Z | FLAG_V | FLAG_C, 72},
        {{0xe3a0}, 1, 0xffffffff, 33, FLAG_X, 0, FLAG_Z | FLAG_V, 74},
        {{0xe320}, 1, 0, 8, FLAG_V, 0, FLAG_Z, 22},
        /* SWAP and EXT. */
        {{0x4840}, 1, 0x00018000, 0, FLAG_X | FLAG_C, 0x80000001, FLAG_X | FLAG_N, 4},
        {{0x4880}, 1, 0x12340080, 0, FLAG_V, 0x1234ff80, FLAG_N, 4},
        {{0x48c0}, 1, 0x12340000, 0, 0, 0, FLAG_Z, 4}
    };
    expect_registers(cases, sizeof(cases) / sizeof(cases[0]));

    /* Memory shifts are one bit of a word. */
    static const struct {
        uint16_t opcode, before, ccr, after, expected;
    } shifts[] = {
        {0xe3d0, 0x8001, 0, 0x0002, FLAG_C | FLAG_X},                 /* LSL */
        {0xe2d0, 0x0001, 0, 0x0000, FLAG_Z | FLAG_C | FLAG_X},        /* LSR */
        {0xe6d0, 0x0001, 0, 0x8000, FLAG_N | FLAG_C},                 /* ROR */
        {0xe5d0, 0x4000, FLAG_X, 0x8001, FLAG_N},                     /* ROXL */
        {0xe4d0, 0x0000, FLAG_X, 0x8000, FLAG_N},                     /* ROXR */
        {0xe7d0, 0x8000, 0, 0x0001, FLAG_C},                          /* ROL */
        {0xe7d0, 0x4000, FLAG_X, 0x8000, FLAG_X | FLAG_N},
        {0xe0d0, 0x8001, 0, 0xc000, FLAG_X | FLAG_N | FLAG_C},        /* ASR */
        {0xe0d0, 0x0001, 0, 0x0000, FLAG_X | FLAG_Z | FLAG_C},
        {0xe1d0, 0x4000, FLAG_X, 0x8000, FLAG_N | FLAG_V},            /* ASL */
        {0xe1d0, 0x8000, 0, 0x0000, FLAG_X | FLAG_Z | FLAG_V | FLAG_C},
        {0xe1d0, 0xc000, 0, 0x8000, FLAG_X | FLAG_N | FLAG_C}
    };
    for (size_t i = 0; i < sizeof(shifts) / sizeof(shifts[0]); ++i) {
        qm_cpu cpu = fresh();
        cpu.sr = (uint16_t)(0x2700 | shifts[i].ccr);
        cpu.address[0] = DATA_AT;
        poke(DATA_AT, 2, shifts[i].before);
        assert(RUN(cpu, shifts[i].opcode) == 12);
        assert(peek(DATA_AT, 2) == shifts[i].after);
        assert(cpu.sr == (0x2700 | shifts[i].expected));
    }

    /* BTST on memory tests a byte. */
    qm_cpu cpu = fresh();
    cpu.address[0] = DATA_AT;
    poke(DATA_AT, 1, 0x02);
    cpu.data[1] = 9;
    assert(RUN(cpu, 0x0310) == 8 && cpu.sr == 0x2700);            /* BTST D1,(A0) */
    assert(RUN(cpu, 0x0810, 0x0000) == 12 && cpu.sr == (0x2700 | FLAG_Z));
    assert(RUN(cpu, 0x013c, 0x0001) == 10 && cpu.sr == 0x2700);          /* D0,#imm */
    assert(peek(DATA_AT, 1) == 0x02);
}

/* Word, even byte and odd byte of the retail player and system words. */
static void expect_inputs(qm_cpu_bus bus, uint16_t players, uint16_t system)
{
    assert(get(bus, 0x800000, 2) == players && get(bus, 0x800018, 2) == system);
    assert(get(bus, 0x800000, 1) == players >> 8 && get(bus, 0x800001, 1) == (players & 0xffu));
    assert(get(bus, 0x800018, 1) == system >> 8 && get(bus, 0x800019, 1) == (system & 0xffu));
}

/* The retail board reads the host buttons, active low, and rejects a coin
 * the guest has locked out. */
static void test_devices(void)
{
    static const struct {
        uint32_t buttons;
        uint16_t players, system;
    } inputs[] = {
        {0, 0xffff, 0xffff},
        {QM_P1_RIGHT, 0xfffe, 0xffff}, {QM_P1_LEFT, 0xfffd, 0xffff},
        {QM_P1_DOWN, 0xfffb, 0xffff}, {QM_P1_UP, 0xfff7, 0xffff},
        {QM_P1_BUTTON1, 0xffef, 0xffff}, {QM_P1_BUTTON2, 0xffdf, 0xffff},
        {QM_P1_BUTTON3, 0xffbf, 0xffff},
        {QM_P2_RIGHT, 0xfeff, 0xffff}, {QM_P2_LEFT, 0xfdff, 0xffff},
        {QM_P2_DOWN, 0xfbff, 0xffff}, {QM_P2_UP, 0xf7ff, 0xffff},
        {QM_P2_BUTTON1, 0xefff, 0xffff}, {QM_P2_BUTTON2, 0xdfff, 0xffff},
        {QM_P2_BUTTON3, 0xbfff, 0xffff},
        {QM_P1_COIN, 0xffff, 0xfeff}, {QM_P2_COIN, 0xffff, 0xfdff},
        {QM_SERVICE, 0xffff, 0xfbff},
        {QM_P1_START, 0xffff, 0xefff}, {QM_P2_START, 0xffff, 0xdfff}
    };
    static const struct {
        uint32_t address;
        uint16_t value;
    } switches[] = {{0x80001a, 0xffff}, {0x80001c, 0xf4ff}, {0x80001e, 0x9fff}};
    qm_machine *machine = start(idle, sizeof(idle), false);
    qm_cpu_bus bus = qm_machine_bus(machine);
    qm_frame frame;
    for (size_t i = 0; i < sizeof(inputs) / sizeof(inputs[0]); ++i) {
        assert(qm_machine_run_frame(machine, inputs[i].buttons, &frame));
        assert(frame.pcm_count == 804 || frame.pcm_count == 805);
        expect_inputs(bus, inputs[i].players, inputs[i].system);
    }
    assert(qm_machine_run_frame(machine, UINT32_MAX, &frame));
    for (size_t i = 0; i < sizeof(switches) / sizeof(switches[0]); ++i) {
        assert(get(bus, switches[i].address, 2) == switches[i].value);
        assert(get(bus, switches[i].address, 1) == switches[i].value >> 8);
    }

    /* Both coins are unlocked after reset. Bits 2 and 3 of the control byte
     * unlock coins 1 and 2, by a word write or an even-byte write. */
    static const struct {
        uint8_t control;
        uint16_t system;
    } locks[] = {{0x00, 0xffff}, {0x04, 0xfeff}, {0x08, 0xfdff}, {0x0c, 0xfcff}};
    assert(qm_machine_run_frame(machine, QM_P1_COIN | QM_P2_COIN, &frame));
    expect_inputs(bus, 0xffff, 0xfcff);
    for (size_t i = 0; i < sizeof(locks) / sizeof(locks[0]); ++i) {
        put(bus, 0x800030, 2, (uint32_t)locks[i].control << 8 | 0xffu);
        expect_inputs(bus, 0xffff, locks[i].system);
        put(bus, 0x800030, 2, 0xffff);
        put(bus, 0x800030, 1, locks[i].control);
        expect_inputs(bus, 0xffff, locks[i].system);
        put(bus, 0x800031, 1, 0xff); /* Not the control byte. */
        expect_inputs(bus, 0xffff, locks[i].system);
    }
    put(bus, 0x800030, 1, 0);
    assert(qm_machine_reset(machine));
    assert(qm_machine_run_frame(machine, QM_P1_COIN | QM_P2_COIN, &frame));
    expect_inputs(bus, 0xffff, 0xfcff);

    /* The main-side latch range accepts both byte lanes and even words and
     * discards them; every read and everything outside the range still
     * faults. */
    static const struct {
        uint32_t address;
        unsigned size;
    } latch_ok[] = {
        {0x800180, 1}, {0x800181, 1}, {0x80018e, 1}, {0x80018f, 1},
        {0x800182, 2}, {0x80018e, 2}
    };
    for (size_t i = 0; i < sizeof(latch_ok) / sizeof(latch_ok[0]); ++i)
        put(bus, latch_ok[i].address, latch_ok[i].size, 0x12);
    /* The probe snapshot retains the last accepted latch write: the even word
     * at 0x80018e, with the size and value it was written with. */
    qm_probe_state latch_snapshot = qm_machine_probe_state(machine);
    assert(latch_snapshot.have_latch);
    assert(latch_snapshot.latch_address == 0x80018e);
    assert(latch_snapshot.latch_value == 0x12 && latch_snapshot.latch_size == 2);
    assert(latch_snapshot.latch_cycle > 0);
    assert(qm_machine_run_frame(machine, 0, &frame) && frame.pcm_count >= 804);
    uint32_t value = 0;
    static const uint32_t unreadable[] = {0x800030, 0x800180, 0x800002, 0x800020};
    for (size_t i = 0; i < sizeof(unreadable) / sizeof(unreadable[0]); ++i)
        assert(bus.read(bus.context, QM_BUS_DATA, unreadable[i], 2, &value).kind ==
               QM_FAULT_BUS);
    static const uint32_t odd_switches[] = {0x80001b, 0x80001d, 0x80001f};
    for (size_t i = 0; i < sizeof(odd_switches) / sizeof(odd_switches[0]); ++i)
        assert(bus.read(bus.context, QM_BUS_DATA, odd_switches[i], 1, &value).kind ==
               QM_FAULT_BUS);
    static const struct {
        uint32_t address;
        unsigned size;
        qm_fault_kind kind;
        uint32_t fault;
    } latch_refused[] = {
        {0x800080, 2, QM_FAULT_BUS, 0x800080},
        {0x800190, 2, QM_FAULT_BUS, 0x800190},
        {0x800181, 2, QM_FAULT_ALIGNMENT, 0x800181},
        {0x80018f, 2, QM_FAULT_ALIGNMENT, 0x80018f}
    };
    /* 0x80017e is the last CPS-B register, not a latch address: the register
     * file accepts its word while a byte there is not decoded. */
    put(bus, 0x80017e, 2, 0);
    assert(bus.write(bus.context, QM_BUS_DATA, 0x80017e, 1, 0).kind == QM_FAULT_BUS);
    for (size_t i = 0; i < sizeof(latch_refused) / sizeof(latch_refused[0]); ++i) {
        qm_bus_fault got = bus.write(bus.context, QM_BUS_DATA, latch_refused[i].address,
                                     latch_refused[i].size, 0);
        assert(got.kind == latch_refused[i].kind && got.address == latch_refused[i].fault);
    }
    assert(bus.write(bus.context, QM_BUS_DATA, 0x80001c, 2, 0).kind == QM_FAULT_BUS);
    qm_machine_destroy(machine);
}

/* BCLR and BSET in memory change one bit of a byte, numbered modulo 8. BSET
 * is the same encoding 0x40 higher, at the same cost. */
static void test_bit_writes(void)
{
    enum { SHORT_AT = 0x7000 }; /* Reachable by (xxx).W without sign extension. */
    static const struct {
        uint16_t words[4];
        uint8_t count;
        int32_t operand, after; /* A0 relative to the byte, before and after. */
        unsigned cycles;
    } cases[] = {
        {{0x0390}, 1, 0, 0, 12},                        /* D1,(A0) */
        {{0x0398}, 1, 0, 1, 12},                        /* D1,(A0)+ */
        {{0x03a0}, 1, 1, 0, 14},                        /* D1,-(A0) */
        {{0x03a8, 0x0004}, 2, -4, -4, 16},              /* D1,(d16,A0) */
        {{0x03b0, 0x9004}, 2, -4, -4, 18},              /* D1,(4,A0,A1.W) */
        {{0x03b8, SHORT_AT}, 2, 0, 0, 16},              /* D1,(xxx).W */
        {{0x03b9, 0x0000, DATA_AT}, 3, 0, 0, 20},       /* D1,(xxx).L */
        {{0x0890, 9}, 2, 0, 0, 16},                     /* #9,(A0) */
        {{0x0898, 9}, 2, 0, 1, 16},
        {{0x08a0, 9}, 2, 1, 0, 18},
        {{0x08a8, 9, 0x0004}, 3, -4, -4, 20},
        {{0x08b0, 9, 0x9004}, 3, -4, -4, 22},
        {{0x08b8, 9, SHORT_AT}, 3, 0, 0, 20},
        {{0x08b9, 9, 0x0000, DATA_AT}, 4, 0, 0, 24}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        /* A set bit, then a clear one, for BCLR and then BSET. */
        for (unsigned pass = 0; pass < 4; ++pass) {
            unsigned set = pass & 1u;
            uint16_t words[4];
            memcpy(words, cases[i].words, sizeof(words));
            words[0] = (uint16_t)(words[0] + (pass & 2u ? 0x40u : 0u));
            uint8_t after = pass & 2u ? 0xff : 0xfd;
            qm_cpu cpu = fresh();
            cpu.sr = 0x2700 | FLAG_X | FLAG_N | FLAG_V | FLAG_C;
            cpu.data[1] = 9;
            cpu.address[0] = DATA_AT + (uint32_t)cases[i].operand;
            uint32_t at = (cases[i].words[0] & 0x3fu) == 0x38u ? SHORT_AT : DATA_AT;
            poke(at, 1, set ? 0xff : 0xfd);
            unsigned cycles = run(&cpu, words, cases[i].count);
            unsigned expected = FLAG_X | FLAG_N | FLAG_V | FLAG_C | (set ? 0 : FLAG_Z);
            if (cycles != cases[i].cycles || peek(at, 1) != after ||
                cpu.sr != (0x2700 | expected) || cpu.pc != CODE_AT + 2u * cases[i].count ||
                cpu.address[0] != DATA_AT + (uint32_t)cases[i].after) {
                fprintf(stderr, "bit write %04x: cycles=%u SR=%04x\n",
                        (unsigned)words[0], cycles, (unsigned)cpu.sr);
                abort();
            }
        }
    }
    /* A byte step keeps A7 even. */
    qm_cpu cpu = fresh();
    cpu.address[7] = DATA_AT;
    poke(DATA_AT, 1, 0x01);
    assert(RUN(cpu, 0x089f, 0x0000) == 16);       /* BCLR #0,(A7)+ */
    assert(cpu.address[7] == DATA_AT + 2 && peek(DATA_AT, 1) == 0);
    poke(DATA_AT, 1, 0x01);
    assert(RUN(cpu, 0x08a7, 0x0000) == 18);       /* BCLR #0,-(A7) */
    assert(cpu.address[7] == DATA_AT && peek(DATA_AT, 1) == 0);
    assert(RUN(cpu, 0x08df, 0x0007) == 16);       /* BSET #7,(A7)+ */
    assert(cpu.address[7] == DATA_AT + 2 && peek(DATA_AT, 1) == 0x80);
}

/* Decimal results are asserted for valid digits only; N and V are undefined. */
static void test_sbcd(void)
{
    static const struct {
        uint8_t destination, source, ccr, result, expected;
    } cases[] = {
        {0x42, 0x17, FLAG_Z, 0x25, 0},
        {0x00, 0x01, FLAG_Z, 0x99, FLAG_X | FLAG_C},
        {0x42, 0x17, FLAG_X, 0x24, 0},
        {0x10, 0x09, FLAG_X, 0x00, 0},
        {0x10, 0x09, FLAG_X | FLAG_Z, 0x00, FLAG_Z},
        {0x25, 0x25, FLAG_C | FLAG_Z, 0x00, FLAG_Z},
        {0x25, 0x25, FLAG_X | FLAG_Z, 0x99, FLAG_X | FLAG_C},
        {0x00, 0x99, FLAG_X, 0x00, FLAG_X | FLAG_C}
    };
    const unsigned asserted = FLAG_X | FLAG_Z | FLAG_C;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        /* D1,D0 keeps the rest of the register. */
        qm_cpu cpu = fresh();
        cpu.sr = (uint16_t)(0x2700 | cases[i].ccr);
        cpu.data[0] = 0x12345600u | cases[i].destination;
        cpu.data[1] = 0xabcdef00u | cases[i].source;
        assert(RUN(cpu, 0x8101) == 6);
        assert(cpu.data[0] == (0x12345600u | cases[i].result));
        assert(cpu.data[1] == (0xabcdef00u | cases[i].source));
        assert((cpu.sr & asserted) == cases[i].expected && cpu.pc == CODE_AT + 2);

        /* -(A1),-(A0) */
        cpu = fresh();
        cpu.sr = (uint16_t)(0x2700 | cases[i].ccr);
        cpu.address[0] = DATA_AT + 1;
        cpu.address[1] = DATA_AT + 17;
        poke(DATA_AT, 1, cases[i].destination);
        poke(DATA_AT + 16, 1, cases[i].source);
        assert(RUN(cpu, 0x8109) == 18);
        assert(peek(DATA_AT, 1) == cases[i].result);
        assert(peek(DATA_AT + 16, 1) == cases[i].source);
        assert((cpu.sr & asserted) == cases[i].expected);
        assert(cpu.address[0] == DATA_AT && cpu.address[1] == DATA_AT + 16);
    }
    /* A byte step keeps A7 even, and one register steps twice. */
    qm_cpu cpu = fresh();
    cpu.address[0] = DATA_AT + 1;
    cpu.address[7] = DATA_AT + 18;
    poke(DATA_AT, 1, 0x50);
    poke(DATA_AT + 16, 1, 0x08);
    assert(RUN(cpu, 0x810f) == 18 && peek(DATA_AT, 1) == 0x42); /* -(A7),-(A0) */
    assert(cpu.address[7] == DATA_AT + 16);
    cpu.address[2] = DATA_AT + 2;
    poke(DATA_AT, 1, 0x50);
    poke(DATA_AT + 1, 1, 0x08);
    assert(RUN(cpu, 0x850a) == 18 && peek(DATA_AT, 1) == 0x42); /* -(A2),-(A2) */
    assert(cpu.address[2] == DATA_AT);
}

/* EORI and NEG at each size, on a data register and in memory. */
static void test_eori_neg(void)
{
    static const register_case cases[] = {
        /* EORI keeps X and clears V and C. */
        {{0x0a00, 0x00ff}, 2, 0x1234560f, 0, FLAG_X | FLAG_V | FLAG_C, 0x123456f0,
         FLAG_X | FLAG_N, 8},
        {{0x0a40, 0xffff}, 2, 0x1234ffff, 0, 0, 0x12340000, FLAG_Z, 8},
        {{0x0a80, 0x8000, 0x0001}, 3, 1, 0, FLAG_C, 0x80000000, FLAG_N, 16},
        /* NEG of zero, one and the most negative value. X follows C. */
        {{0x4400}, 1, 0x12345600, 0, FLAG_X | FLAG_C, 0x12345600, FLAG_Z, 4},
        {{0x4400}, 1, 0x12345601, 0, 0, 0x123456ff, FLAG_X | FLAG_N | FLAG_C, 4},
        {{0x4400}, 1, 0x12345680, 0, 0, 0x12345680,
         FLAG_X | FLAG_N | FLAG_V | FLAG_C, 4},
        {{0x4440}, 1, 0x12340000, 0, FLAG_X, 0x12340000, FLAG_Z, 4},
        {{0x4440}, 1, 0x12340001, 0, 0, 0x1234ffff, FLAG_X | FLAG_N | FLAG_C, 4},
        {{0x4440}, 1, 0x12348000, 0, 0, 0x12348000,
         FLAG_X | FLAG_N | FLAG_V | FLAG_C, 4},
        {{0x4480}, 1, 0, 0, FLAG_N, 0, FLAG_Z, 6},
        {{0x4480}, 1, 1, 0, 0, 0xffffffff, FLAG_X | FLAG_N | FLAG_C, 6},
        {{0x4480}, 1, 0x80000000, 0, 0, 0x80000000,
         FLAG_X | FLAG_N | FLAG_V | FLAG_C, 6}
    };
    expect_registers(cases, sizeof(cases) / sizeof(cases[0]));

    static const struct {
        uint16_t words[3];
        uint8_t count, size;
        int8_t operand, step; /* A0 relative to the value, before and after. */
        uint32_t before, after;
        uint16_t expected;
        unsigned cycles;
    } forms[] = {
        {{0x0a10, 0x000f}, 2, 1, 0, 0, 0x3c, 0x33, 0, 16},              /* EORI.B (A0) */
        {{0x0a58, 0x8000}, 2, 2, 0, 2, 0x0001, 0x8001, FLAG_N, 16},     /* EORI.W (A0)+ */
        {{0x0a60, 0x0001}, 2, 2, 2, 0, 0x0001, 0x0000, FLAG_Z, 18},     /* EORI.W -(A0) */
        {{0x0a90, 0xffff, 0x0000}, 3, 4, 0, 0, 0x00010001, 0xfffe0001,
         FLAG_N, 28},                                                   /* EORI.L (A0) */
        {{0x0a68, 0x00ff, 0x0004}, 3, 2, -4, -4, 0x00f0, 0x000f, 0, 20}, /* EORI.W d16 */
        {{0x4410}, 1, 1, 0, 0, 0x01, 0xff, FLAG_X | FLAG_N | FLAG_C, 12}, /* NEG.B (A0) */
        {{0x4460}, 1, 2, 2, 0, 0xffff, 0x0001, FLAG_X | FLAG_C, 14},    /* NEG.W -(A0) */
        {{0x4468, 0x0004}, 2, 2, -4, -4, 0, 0, FLAG_Z, 16},             /* NEG.W d16 */
        {{0x4490}, 1, 4, 0, 0, 0x00000002, 0xfffffffe,
         FLAG_X | FLAG_N | FLAG_C, 20}                                  /* NEG.L (A0) */
    };
    for (size_t i = 0; i < sizeof(forms) / sizeof(forms[0]); ++i) {
        qm_cpu cpu = fresh();
        cpu.address[0] = DATA_AT + (uint32_t)forms[i].operand;
        poke(DATA_AT, forms[i].size, forms[i].before);
        assert(run(&cpu, forms[i].words, forms[i].count) == forms[i].cycles);
        if (peek(DATA_AT, forms[i].size) != forms[i].after) {
            fprintf(stderr, "form %04x: %08x\n", (unsigned)forms[i].words[0],
                    (unsigned)peek(DATA_AT, forms[i].size));
            abort();
        }
        assert(cpu.sr == (0x2700 | forms[i].expected));
        assert(cpu.address[0] == DATA_AT + (uint32_t)forms[i].step);
    }
}

/* EXG swaps two whole registers and leaves every flag. */
static void test_exg(void)
{
    qm_cpu cpu = fresh();
    cpu.sr = 0x2700 | FLAG_X | FLAG_N | FLAG_Z | FLAG_V | FLAG_C;
    uint16_t sr = cpu.sr;
    cpu.data[0] = 0x80000001;
    cpu.data[1] = 0x12345678;
    assert(RUN(cpu, 0xc141) == 6);              /* EXG D0,D1 */
    assert(cpu.data[0] == 0x12345678 && cpu.data[1] == 0x80000001);
    cpu.address[2] = 0xcafe0002;
    cpu.address[3] = 3;
    assert(RUN(cpu, 0xc54b) == 6);              /* EXG A2,A3 */
    assert(cpu.address[2] == 3 && cpu.address[3] == 0xcafe0002);
    cpu.data[4] = 4;
    cpu.address[5] = 0xffff0005;
    assert(RUN(cpu, 0xc98d) == 6);              /* EXG D4,A5 */
    assert(cpu.data[4] == 0xffff0005 && cpu.address[5] == 4);
    assert(RUN(cpu, 0xc188) == 6);              /* EXG D0,A0 */
    assert(cpu.address[0] == 0x12345678 && cpu.data[0] == 0);
    assert(cpu.sr == sr && cpu.pc == CODE_AT + 8);
}

/* A destination that reads but cannot be written changes no flag and no
 * memory. Program ROM on the machine's own bus is such a place. */
static void test_failed_store(void)
{
    static const uint16_t cases[][2] = {
        {0x03d0, 0},      /* BSET D1,(A0) */
        {0x08d0, 0},      /* BSET #0,(A0) */
        {0x0a50, 0xffff}, /* EORI.W #,(A0) */
        {0x4450, 0},      /* NEG.W (A0) */
        {0xe0d0, 0},      /* ASR.W (A0) */
        {0xe1d0, 0}       /* ASL.W (A0) */
    };
    qm_machine *machine = start(idle, sizeof(idle), false);
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        qm_cpu cpu = {0};
        cpu.bus = qm_machine_bus(machine);
        cpu.pc = 0xff4000;
        cpu.sr = 0x2700 | FLAG_X | FLAG_Z | FLAG_C;
        cpu.address[0] = ROM_PATTERN;
        put(cpu.bus, cpu.pc, 2, cases[i][0]);
        put(cpu.bus, cpu.pc + 2, 2, cases[i][1]);
        assert(qm_cpu_decode(&cpu) != 0);
        qm_cpu_finish(&cpu);
        assert(cpu.fault.kind == QM_FAULT_BUS && cpu.pc == 0xff4000);
        assert(cpu.sr == (0x2700 | FLAG_X | FLAG_Z | FLAG_C));
        assert(get(cpu.bus, ROM_PATTERN, 2) == 0x1122);
    }
    qm_machine_destroy(machine);
}

/* Decimal results are asserted for valid digits only. N takes bit 7 and V is
 * cleared, as for SBCD; the manual leaves both undefined. */
static void test_abcd(void)
{
    static const struct {
        uint8_t destination, source, ccr, result, expected;
    } cases[] = {
        {0x42, 0x17, FLAG_Z, 0x59, 0},
        {0x99, 0x01, 0, 0x00, FLAG_X | FLAG_C},
        {0x99, 0x01, FLAG_Z, 0x00, FLAG_X | FLAG_Z | FLAG_C},
        {0x42, 0x17, FLAG_X, 0x60, 0},
        {0x09, 0x00, FLAG_X | FLAG_Z, 0x10, 0},
        {0x00, 0x00, FLAG_Z | FLAG_C, 0x00, FLAG_Z},
        {0x00, 0x00, 0, 0x00, 0},
        {0x99, 0x99, FLAG_X, 0x99, FLAG_X | FLAG_N | FLAG_C},
        {0x55, 0x45, FLAG_C, 0x00, FLAG_X | FLAG_C},
        {0x40, 0x40, FLAG_V, 0x80, FLAG_N}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        /* D1,D0 keeps the rest of the register. */
        qm_cpu cpu = fresh();
        cpu.sr = (uint16_t)(0x2700 | cases[i].ccr);
        cpu.data[0] = 0x12345600u | cases[i].destination;
        cpu.data[1] = 0xabcdef00u | cases[i].source;
        assert(RUN(cpu, 0xc101) == 6);
        assert(cpu.data[0] == (0x12345600u | cases[i].result));
        assert(cpu.data[1] == (0xabcdef00u | cases[i].source));
        assert(cpu.sr == (0x2700 | cases[i].expected) && cpu.pc == CODE_AT + 2);

        /* -(A1),-(A0) */
        cpu = fresh();
        cpu.sr = (uint16_t)(0x2700 | cases[i].ccr);
        cpu.address[0] = DATA_AT + 1;
        cpu.address[1] = DATA_AT + 17;
        poke(DATA_AT, 1, cases[i].destination);
        poke(DATA_AT + 16, 1, cases[i].source);
        assert(RUN(cpu, 0xc109) == 18);
        assert(peek(DATA_AT, 1) == cases[i].result);
        assert(peek(DATA_AT + 16, 1) == cases[i].source);
        assert(cpu.sr == (0x2700 | cases[i].expected));
        assert(cpu.address[0] == DATA_AT && cpu.address[1] == DATA_AT + 16);
    }
    /* A byte step keeps A7 even, and one register steps twice. */
    qm_cpu cpu = fresh();
    cpu.address[0] = DATA_AT + 1;
    cpu.address[7] = DATA_AT + 18;
    poke(DATA_AT, 1, 0x34);
    poke(DATA_AT + 16, 1, 0x08);
    assert(RUN(cpu, 0xc10f) == 18 && peek(DATA_AT, 1) == 0x42); /* -(A7),-(A0) */
    assert(cpu.address[7] == DATA_AT + 16);
    cpu.address[2] = DATA_AT + 2;
    poke(DATA_AT, 1, 0x34);
    poke(DATA_AT + 1, 1, 0x08);
    assert(RUN(cpu, 0xc50a) == 18 && peek(DATA_AT, 1) == 0x42); /* -(A2),-(A2) */
    assert(cpu.address[2] == DATA_AT);
}

static void test_unimplemented_faults(void)
{
    static const uint16_t opcodes[] = {
        0xc0c1, 0xc1c1, 0x80c1, 0x81c1,         /* MULU, MULS, DIVU, DIVS */
        0x8140, 0x8180,                         /* PACK, UNPK */
        0x4800,                                 /* NBCD */
        0xb348, 0xc180,                         /* CMPM, AND to Dn */
        0xe0c0, 0xe1c0, 0xe1c8, 0xe0fa, 0xe1fc, /* ASL, ASR, illegal modes */
        0xe8d0, 0xe9d0, 0xeed0,                 /* Memory shifts, bit 11 set */
        0xe7c0, 0xe7c8, 0xe7fa, 0xe7fc,         /* ROL memory, illegal modes */
        0x0340, 0x0840,                         /* BCHG */
        0x03fa, 0x03fb, 0x03fc,                 /* BSET, illegal modes */
        0x08c8, 0x08fa, 0x08fb, 0x08fc,
        0x03ba, 0x03bb, 0x03bc,                 /* BCLR, illegal modes */
        0x0888, 0x08ba, 0x08bb, 0x08bc,
        0x0108, 0x01c8, 0x4040,                 /* MOVEP, NEGX */
        0x0a08, 0x0a48, 0x0a7a, 0x0abc,         /* EORI, illegal modes */
        0x0a3c, 0x0a7c, 0x0ac0,                 /* EORI to CCR and SR, size 3 */
        0x4408, 0x4448, 0x447a, 0x447c,         /* NEG, illegal modes */
        0x4e50, 0x4e58, 0x4ac0, 0x4180,         /* LINK, UNLK, TAS, CHK */
        0x4e76, 0x4e77, 0x4afc, 0x007c, 0x027c, /* TRAPV, RTR, ILLEGAL, to SR */
        0xa000, 0xf000,
        0x5008, 0x8048, 0x4858, 0x0c3a
    };
    qm_cpu cpu = fresh();
    cpu.data[1] = 1;
    cpu.address[0] = DATA_AT;
    for (size_t i = 0; i < sizeof(opcodes) / sizeof(opcodes[0]); ++i)
        refuse(cpu, QM_FAULT_OPCODE, opcodes[i], 0);
}

static uint32_t next_random(uint32_t *state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

/* A register value that lands in each part of the map, odd or even. */
static uint32_t random_register(uint32_t *state)
{
    static const uint32_t bases[] = {
        0, 0xfe, 0x800000, 0x800100, 0x900000, 0x92fff0, 0xff0000, 0xff8000, 0xfffff0
    };
    uint32_t choice = next_random(state) % 10u;
    uint32_t value = next_random(state);
    return choice == 9u ? value : bases[choice] + (value & 0x3fu);
}

/* Every opcode word on the machine's own bus, with arbitrary registers. The
 * sanitizer build shows that none reaches outside machine-owned memory. */
static void test_random_opcodes(void)
{
    qm_machine *machine = start(idle, sizeof(idle), false);
    uint32_t state = 0x51520000u;
    unsigned words = 0;
    for (uint32_t opcode = 0; opcode <= 0xffff; ++opcode, ++words) {
        for (unsigned round = 0; round < 4; ++round) {
            qm_cpu cpu = {0};
            cpu.bus = qm_machine_bus(machine);
            cpu.pc = 0xff4000;
            cpu.sr = (uint16_t)((round == 3 ? 0 : 0x2700) | (next_random(&state) & 0x1fu));
            for (unsigned i = 0; i < 8; ++i) {
                cpu.data[i] = random_register(&state);
                cpu.address[i] = random_register(&state);
            }
            cpu.other_sp = random_register(&state);
            put(cpu.bus, cpu.pc, 2, opcode);
            for (unsigned i = 1; i < 5; ++i)
                put(cpu.bus, cpu.pc + 2 * i, 2, next_random(&state) & (round & 1 ? 0x8fffu : 0xffffu));
            unsigned cycles = qm_cpu_decode(&cpu);
            if (cycles != 0)
                qm_cpu_finish(&cpu);
            else
                assert(cpu.fault.kind != QM_FAULT_NONE);
            assert(cycles <= 160);
        }
    }
    qm_machine_destroy(machine);
    printf("random opcode words run: %u\n", words);
}

/* ADDX and SUBX carry X between two registers or two predecremented bytes.
 * The retail divide loop at fixed program 0x3218 shifts D0:D3 left through
 * ADDX.L D0,D0; the hand-played route reached it and stopped on the missing
 * encoding, so this is the authored regression for that stop. */
static void test_addx_subx(void)
{
    qm_cpu cpu = fresh();
    /* ADDX.L D0,D0 with and without X. */
    cpu.data[0] = 1;
    assert(RUN(cpu, 0xd180) == 8 && cpu.data[0] == 2);
    assert(cpu.sr == 0x2700);
    cpu.data[0] = 1;
    cpu.sr = 0x2700 | FLAG_X;
    assert(RUN(cpu, 0xd180) == 8 && cpu.data[0] == 3);
    assert(cpu.sr == 0x2700);

    /* A carry out sets C and X; N follows the result. */
    cpu.data[0] = 0xffffffffu;
    cpu.sr = 0x2700 | FLAG_X;
    assert(RUN(cpu, 0xd180) == 8 && cpu.data[0] == 0xffffffffu);
    assert(cpu.sr == (0x2700 | FLAG_N | FLAG_X | FLAG_C));

    /* A zero result leaves Z as it was. */
    cpu.data[0] = 0;
    cpu.sr = 0x2700 | FLAG_Z;
    assert(RUN(cpu, 0xd180) == 8 && cpu.data[0] == 0);
    assert(cpu.sr == (0x2700 | FLAG_Z));
    cpu.data[0] = 0;
    cpu.sr = 0x2700;
    assert(RUN(cpu, 0xd180) == 8 && cpu.data[0] == 0);
    assert(cpu.sr == 0x2700);

    /* ADDX.W keeps the upper half of the register. */
    cpu.data[0] = 0x1234ffffu;
    cpu.data[1] = 1;
    cpu.sr = 0x2700;
    assert(RUN(cpu, 0xd141) == 4 && cpu.data[0] == 0x12340000u);
    assert(cpu.sr == (0x2700 | FLAG_X | FLAG_C));

    /* SUBX.L borrows through X. */
    cpu.data[0] = 0;
    cpu.sr = 0x2700 | FLAG_X;
    assert(RUN(cpu, 0x9180) == 8 && cpu.data[0] == 0xffffffffu);
    assert(cpu.sr == (0x2700 | FLAG_N | FLAG_X | FLAG_C));
    cpu.data[0] = 0;
    cpu.sr = 0x2700;
    assert(RUN(cpu, 0x9180) == 8 && cpu.data[0] == 0);
    assert(cpu.sr == 0x2700);

    /* ADDX.B -(A1),-(A0) predecrements both addresses. */
    cpu = fresh();
    cpu.address[0] = 0x2000;
    cpu.address[1] = 0x3000;
    poke(0x1fff, 1, 2);
    poke(0x2fff, 1, 1);
    assert(RUN(cpu, 0xd109) == 18 && peek(0x1fff, 1) == 3);
    assert(cpu.address[0] == 0x1fff && cpu.address[1] == 0x2fff);

    /* Mode 100 stays the ordinary ADD to a predecremented address. */
    cpu = fresh();
    cpu.data[0] = 5;
    cpu.address[1] = 0x3000;
    assert(RUN(cpu, 0xd121) == 14 && peek(0x2fff, 1) == 5);
    assert(cpu.address[1] == 0x2fff && cpu.address[0] == 0);

    /* The long memory form predecrements the same register twice. */
    cpu = fresh();
    cpu.address[0] = 0x3000;
    poke(0x2ff8, 4, 2);
    poke(0x2ffc, 4, 1);
    cpu.sr = 0x2700 | FLAG_X;
    assert(RUN(cpu, 0xd188) == 30 && peek(0x2ff8, 4) == 4);
    assert(cpu.address[0] == 0x2ff8);

    /* The retail loop as authored content: 100 / 7 = 14 remainder 2. */
    cpu = fresh();
    static const uint16_t loop[] = {
        0x7000,          /* MOVEQ #0,D0 */
        0x781f,          /* MOVEQ #31,D4 */
        0xd683,          /* ADD.L D3,D3 */
        0xd180,          /* ADDX.L D0,D0 */
        0xb082,          /* CMP.L D2,D0 */
        0x6504,          /* BCS +4 */
        0x9082,          /* SUB.L D2,D0 */
        0x5283,          /* ADDQ.L #1,D3 */
        0x51cc, 0xfff2,  /* DBRA D4, -14 */
        0x4e72, 0x2700   /* STOP */
    };
    for (size_t i = 0; i < sizeof(loop) / sizeof(loop[0]); ++i)
        poke(CODE_AT + 2u * (uint32_t)i, 2, loop[i]);
    cpu.data[2] = 7;
    cpu.data[3] = 100;
    for (unsigned steps = 0; steps < 400 && cpu.pc != CODE_AT + 20u; ++steps) {
        assert(qm_cpu_decode(&cpu) != 0);
        qm_cpu_finish(&cpu);
        assert(cpu.fault.kind == QM_FAULT_NONE);
    }
    assert(cpu.pc == CODE_AT + 20u && cpu.data[3] == 14 && cpu.data[0] == 2);
}

int main(void)
{
    test_privilege_and_trap();
    test_control_flow();
    test_moves();
    test_clear_reads_first();
    test_bus_widths();
    test_bus_refusals();
    test_alu_flags();
    test_shifts_bits();
    test_bit_writes();
    test_eori_neg();
    test_exg();
    test_failed_store();
    test_sbcd();
    test_abcd();
    test_addx_subx();
    test_devices();
    test_unimplemented_faults();
    test_random_opcodes();
    return EXIT_SUCCESS;
}
