/* SPDX-License-Identifier: Apache-2.0 */
/* Authored controls for the interpreter and its bus. All programs and values
 * are original to this project. */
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
        0x4e, 0x41,                         /* 14: TRAP #1 */
        0x70, 0x07,                         /* 16: MOVEQ #7,D0 */
        0x4e, 0x72, 0x27, 0x00              /* 18: STOP, refused in user mode */
    };
    uint8_t image[0x90] = {0};
    memcpy(image, program, sizeof(program));
    image[0x87] = 0x88;                                 /* Vector 33 */
    image[0x88] = 0x4e; image[0x89] = 0x73;             /* 88: RTE */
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
        {{0x3038, 0x9002}, 2, 12, 0x2222},          /* (xxx).W */
        {{0x3039, 0x0000, 0x9002}, 3, 16, 0x2222},  /* (xxx).L */
        {{0x303a, 0x7ffe}, 2, 12, 0x1111},          /* (d16,PC) */
        {{0x303b, 0x2000}, 2, 14, 0x3333}           /* (d8,PC,D2.W) */
    };
    for (size_t i = 0; i < sizeof(sources) / sizeof(sources[0]); ++i) {
        cpu = fresh();
        poke(DATA_AT, 2, 0x1111);
        poke(DATA_AT + 2, 2, 0x2222);
        poke(DATA_AT + 4, 2, 0x3333);
        cpu.address[0] = DATA_AT;
        cpu.data[1] = 2;
        cpu.data[2] = DATA_AT + 4 - (CODE_AT + 2);
        if (i == 5 || i == 6) {
            /* Absolute word addresses sign-extend; use the long form value. */
            poke(0x2002, 2, 0x2222);
        }
        uint16_t words[3];
        memcpy(words, sources[i].words, sizeof(words));
        if (i == 5)
            words[1] = 0x2002;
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

int main(void)
{
    test_privilege_and_trap();
    test_control_flow();
    test_moves();
    test_clear_reads_first();
    test_bus_widths();
    test_bus_refusals();
    return EXIT_SUCCESS;
}
