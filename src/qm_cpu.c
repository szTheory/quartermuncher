/* SPDX-License-Identifier: Apache-2.0 */
/* 68000 interpreter. Instructions are decoded by family and reach their
 * operands through one effective-address evaluator. Cycle costs follow the
 * 68000 User's Manual tables and are known at decode; finish commits. Only the
 * forms that have been observed and tested are accepted. Every other encoding
 * is an opcode fault. */
#include "qm_cpu.h"

#include <string.h>

#define ADDRESS_MASK UINT32_C(0x00ffffff)

enum {
    SR_SUPERVISOR = 0x2000,
    SR_TRACE = 0x8000,
    SR_IRQ_MASK = 0x0700,
    SR_EXTEND = 0x0010,
    SR_NEGATIVE = 0x0008,
    SR_ZERO = 0x0004,
    SR_OVERFLOW = 0x0002,
    SR_CARRY = 0x0001,
    SR_NZVC = 0x000f,
    SR_CCR = 0x001f,
    SR_IMPLEMENTED = 0xa71f
};

/* Effective address modes. The first seven match the mode field, and the
 * next five the register field of mode 7. EA_QUICK is a value held in the
 * opcode. */
enum {
    EA_DN, EA_AN, EA_IND, EA_POSTINC, EA_PREDEC, EA_DISP, EA_INDEX,
    EA_ABS_W, EA_ABS_L, EA_PC_DISP, EA_PC_INDEX, EA_IMM, EA_NONE, EA_QUICK
};

/* The addressing categories an encoding may use, one bit per mode. */
#define MODE(mode) (1u << (mode))
#define ALL_MODES 0x0fffu
#define DATA_MODES (ALL_MODES & ~MODE(EA_AN))
#define ALTERABLE_MODES 0x01ffu
#define DATA_ALTERABLE (ALTERABLE_MODES & ~MODE(EA_AN))
#define CONTROL_MODES (MODE(EA_IND) | MODE(EA_DISP) | MODE(EA_INDEX) | MODE(EA_ABS_W) | \
                       MODE(EA_ABS_L) | MODE(EA_PC_DISP) | MODE(EA_PC_INDEX))

typedef enum {
    OP_ADVANCE, OP_STOP, OP_RTE, OP_RTS, OP_INTERRUPT, OP_TRAP, OP_MOVE_USP,
    OP_LEA, OP_PEA, OP_JMP, OP_JSR, OP_BSR, OP_BCC, OP_DBCC,
    OP_MOVEM_LOAD, OP_MOVEM_STORE,
    /* The rest reach their operands in operate. */
    OP_MOVE, OP_MOVEA, OP_CLR, OP_TST, OP_SCC,
    OP_MOVE_FROM_SR, OP_MOVE_CCR, OP_MOVE_SR, OP_ANDI_CCR, OP_ORI_CCR,
    OP_AND, OP_ADD, OP_ADDA, OP_CMP, OP_LSL
} operation;

typedef struct {
    uint8_t mode, reg;
    uint32_t address; /* Memory address, or the immediate value. */
} operand;

/* Extension words of the instruction being finished. */
typedef struct {
    uint16_t word[4];
    uint32_t address; /* Guest address of the next unread word. */
    unsigned next;
} extension;

static void fail(qm_cpu *cpu, qm_fault_kind kind, uint32_t address)
{
    cpu->fault = (qm_bus_fault){kind, address};
}

static bool bus_read(qm_cpu *cpu, qm_bus_access access, uint32_t address, unsigned size,
                     uint32_t *value)
{
    qm_bus_fault fault = cpu->bus.read(cpu->bus.context, access, address, size, value);
    if (fault.kind == QM_FAULT_NONE)
        return true;
    cpu->fault = fault;
    return false;
}

static bool bus_write(qm_cpu *cpu, qm_bus_access access, uint32_t address, unsigned size,
                      uint32_t value)
{
    qm_bus_fault fault = cpu->bus.write(cpu->bus.context, access, address, size, value);
    if (fault.kind == QM_FAULT_NONE)
        return true;
    cpu->fault = fault;
    return false;
}

/* A block of code words. A fault reports the start of the block. */
static bool fetch(qm_cpu *cpu, uint32_t address, unsigned words, uint16_t *out)
{
    uint32_t start = address & ADDRESS_MASK;
    if ((start & 1u) == 0u && start + 2u * words > ADDRESS_MASK + 1u) {
        fail(cpu, QM_FAULT_BUS, start);
        return false;
    }
    for (unsigned i = 0; i < words; ++i) {
        uint32_t value;
        if (!bus_read(cpu, QM_BUS_CODE, address + 2u * i, 2, &value)) {
            cpu->fault.address = start;
            return false;
        }
        out[i] = (uint16_t)value;
    }
    return true;
}

static uint32_t size_mask(unsigned size)
{
    return size == 4 ? UINT32_MAX : (UINT32_C(1) << (8u * size)) - 1u;
}

static uint32_t sign_bit(unsigned size)
{
    return UINT32_C(1) << (8u * size - 1u);
}

static uint32_t sign_extend(uint32_t value, unsigned size)
{
    uint32_t sign = sign_bit(size);
    return ((value & size_mask(size)) ^ sign) - sign;
}

static void logic_flags(qm_cpu *cpu, uint32_t value, unsigned size)
{
    cpu->sr &= (uint16_t)~SR_NZVC;
    if ((value & size_mask(size)) == 0u)
        cpu->sr |= SR_ZERO;
    else if ((value & sign_bit(size)) != 0u)
        cpu->sr |= SR_NEGATIVE;
}

static uint32_t add(qm_cpu *cpu, uint32_t destination, uint32_t source, unsigned size)
{
    uint64_t sum = (uint64_t)destination + source;
    uint32_t result = (uint32_t)sum & size_mask(size);
    logic_flags(cpu, result, size);
    cpu->sr &= (uint16_t)~SR_EXTEND;
    if (sum > size_mask(size))
        cpu->sr |= SR_CARRY | SR_EXTEND;
    if (((destination ^ result) & (source ^ result) & sign_bit(size)) != 0u)
        cpu->sr |= SR_OVERFLOW;
    return result;
}

static void compare(qm_cpu *cpu, uint32_t destination, uint32_t source, unsigned size)
{
    uint32_t difference = (destination - source) & size_mask(size);
    logic_flags(cpu, difference, size);
    if (((destination ^ source) & (destination ^ difference) & sign_bit(size)) != 0u)
        cpu->sr |= SR_OVERFLOW;
    if (destination < source)
        cpu->sr |= SR_CARRY;
}

static bool condition_true(const qm_cpu *cpu, unsigned condition)
{
    bool c = (cpu->sr & SR_CARRY) != 0, v = (cpu->sr & SR_OVERFLOW) != 0;
    bool z = (cpu->sr & SR_ZERO) != 0, n = (cpu->sr & SR_NEGATIVE) != 0;
    bool result;
    switch (condition >> 1) {
    case 0: result = true; break;           /* T, F */
    case 1: result = !c && !z; break;       /* HI, LS */
    case 2: result = !c; break;             /* CC, CS */
    case 3: result = !z; break;             /* NE, EQ */
    case 4: result = !v; break;             /* VC, VS */
    case 5: result = !n; break;             /* PL, MI */
    case 6: result = n == v; break;         /* GE, LT */
    default: result = !z && n == v; break;  /* GT, LE */
    }
    return (condition & 1u) != 0u ? !result : result;
}

static unsigned ea_mode(unsigned mode, unsigned reg)
{
    if (mode < 7)
        return mode;
    return reg <= 4 ? EA_ABS_W + reg : EA_NONE;
}

static unsigned ea_words(unsigned mode, unsigned size)
{
    switch (mode) {
    case EA_DISP:
    case EA_INDEX:
    case EA_ABS_W:
    case EA_PC_DISP:
    case EA_PC_INDEX:
        return 1;
    case EA_ABS_L:
        return 2;
    case EA_IMM:
        return size == 4 ? 2 : 1;
    default:
        return 0;
    }
}

/* Operand calculation and fetch time. */
static unsigned ea_cycles(unsigned mode, unsigned size)
{
    static const uint8_t cycles[EA_NONE] = {0, 0, 4, 4, 6, 8, 10, 8, 12, 8, 10, 4};
    if (mode >= EA_NONE)
        return 0;
    return cycles[mode] + (size == 4 && mode >= EA_IND ? 4u : 0u);
}

/* The extension word at the cursor, and the cursor past it. */
static uint16_t next_word(extension *ext)
{
    uint16_t word = ext->word[ext->next++];
    ext->address += 2;
    return word;
}

static uint32_t indexed(const qm_cpu *cpu, uint32_t base, uint16_t word)
{
    unsigned reg = (word >> 12) & 7u;
    uint32_t index = (word & 0x8000u) != 0u ? cpu->address[reg] : cpu->data[reg];
    if ((word & 0x0800u) == 0u)
        index = sign_extend(index, 2);
    return base + sign_extend(word, 1) + index;
}

static uint32_t step_bytes(unsigned reg, unsigned size)
{
    return size == 1 && reg == 7 ? 2u : size; /* A7 stays even. */
}

static operand resolve(qm_cpu *cpu, unsigned mode, unsigned reg, unsigned size,
                       extension *ext)
{
    operand op = {(uint8_t)mode, (uint8_t)reg, 0};
    uint32_t base = ext->address; /* PC-relative base. */
    switch (mode) {
    case EA_IND:
    case EA_POSTINC:
        op.address = cpu->address[reg];
        break;
    case EA_PREDEC:
        cpu->address[reg] -= step_bytes(reg, size);
        op.address = cpu->address[reg];
        break;
    case EA_DISP:
        op.address = cpu->address[reg] + sign_extend(next_word(ext), 2);
        break;
    case EA_INDEX:
        op.address = indexed(cpu, cpu->address[reg], next_word(ext));
        break;
    case EA_ABS_W:
        op.address = sign_extend(next_word(ext), 2);
        break;
    case EA_ABS_L:
        op.address = (uint32_t)next_word(ext) << 16;
        op.address |= next_word(ext);
        break;
    case EA_PC_DISP:
        op.address = base + sign_extend(next_word(ext), 2);
        break;
    case EA_PC_INDEX:
        op.address = indexed(cpu, base, next_word(ext));
        break;
    case EA_IMM:
        op.address = next_word(ext);
        if (size == 4)
            op.address = (op.address << 16) | next_word(ext);
        op.address &= size_mask(size);
        break;
    default:
        break;
    }
    return op;
}

static bool load(qm_cpu *cpu, operand op, unsigned size, uint32_t *value)
{
    switch (op.mode) {
    case EA_DN:
        *value = cpu->data[op.reg] & size_mask(size);
        return true;
    case EA_AN:
        *value = cpu->address[op.reg] & size_mask(size);
        return true;
    case EA_IMM:
    case EA_QUICK:
        *value = op.address;
        return true;
    default:
        return bus_read(cpu, QM_BUS_DATA, op.address, size, value);
    }
}

static bool store(qm_cpu *cpu, operand op, unsigned size, uint32_t value)
{
    uint32_t mask = size_mask(size);
    switch (op.mode) {
    case EA_DN:
        cpu->data[op.reg] = (cpu->data[op.reg] & ~mask) | (value & mask);
        return true;
    case EA_AN:
        cpu->address[op.reg] = sign_extend(value, size);
        return true;
    default:
        return bus_write(cpu, QM_BUS_DATA, op.address, size, value & mask);
    }
}

/* A postincrement takes effect once its access has succeeded. */
static void complete(qm_cpu *cpu, operand op, unsigned size)
{
    if (op.mode == EA_POSTINC)
        cpu->address[op.reg] += step_bytes(op.reg, size);
}

static bool code_target(qm_cpu *cpu, uint32_t address, qm_fault_kind kind)
{
    if ((address & 1u) != 0u) {
        fail(cpu, QM_FAULT_ALIGNMENT, address & ADDRESS_MASK);
        return false;
    }
    if ((address & ADDRESS_MASK) >= cpu->bus.code_limit) {
        fail(cpu, kind, address & ADDRESS_MASK);
        return false;
    }
    return true;
}

static void jump(qm_cpu *cpu, uint32_t target)
{
    target &= ADDRESS_MASK;
    if (code_target(cpu, target, QM_FAULT_BUS))
        cpu->pc = target;
}

/* A7 is the stack of the current mode, so a mode change swaps the two. */
static void set_status(qm_cpu *cpu, uint32_t value)
{
    if (((cpu->sr ^ value) & SR_SUPERVISOR) != 0u) {
        uint32_t active = cpu->address[7];
        cpu->address[7] = cpu->other_sp; /* mutate: stack-swap */
        cpu->other_sp = active;
    }
    cpu->sr = (uint16_t)(value & SR_IMPLEMENTED);
}

/* Tracing is not modeled. */
static bool supported_status(qm_cpu *cpu, uint32_t sr)
{
    if ((sr & SR_TRACE) == 0u)
        return true;
    fail(cpu, QM_FAULT_CPU_STATE, cpu->pc);
    return false;
}

/* The six-byte exception frame: status, then the return address. Reading it
 * also proves the whole frame is stack memory before anything is written. */
static bool stack_frame(qm_cpu *cpu, uint32_t sp, uint32_t *sr, uint32_t *pc)
{
    if (bus_read(cpu, QM_BUS_STACK, sp, 2, sr) &&
        bus_read(cpu, QM_BUS_STACK, sp + 2, 4, pc))
        return true;
    fail(cpu, QM_FAULT_FRAME, sp & ADDRESS_MASK);
    return false;
}

/* Exceptions always run in supervisor mode and push on its stack. */
static bool enter_exception(qm_cpu *cpu, uint32_t vector, uint32_t return_pc, uint32_t sr)
{
    uint32_t pc, old_sr, old_pc;
    if (!bus_read(cpu, QM_BUS_CODE, vector * 4u, 4, &pc) ||
        !code_target(cpu, pc, QM_FAULT_VECTOR))
        return false;
    uint32_t sp = ((cpu->sr & SR_SUPERVISOR) != 0u ? cpu->address[7] : cpu->other_sp) - 6u;
    if (!stack_frame(cpu, sp, &old_sr, &old_pc) ||
        !bus_write(cpu, QM_BUS_STACK, sp, 2, cpu->sr) ||
        !bus_write(cpu, QM_BUS_STACK, sp + 2, 4, return_pc))
        return false;
    set_status(cpu, sr);
    cpu->address[7] = sp;
    cpu->pc = pc & ADDRESS_MASK;
    cpu->stopped = false;
    return true;
}

static void return_from_exception(qm_cpu *cpu)
{
    uint32_t sr, pc;
    if (!stack_frame(cpu, cpu->address[7], &sr, &pc) || !supported_status(cpu, sr) ||
        !code_target(cpu, pc, QM_FAULT_FRAME))
        return;
    cpu->address[7] += 6;
    set_status(cpu, sr);
    cpu->pc = pc & ADDRESS_MASK;
}

/* A long on the active stack, as used by calls, returns and PEA. */
static bool push(qm_cpu *cpu, uint32_t value)
{
    if (!bus_write(cpu, QM_BUS_DATA, cpu->address[7] - 4u, 4, value))
        return false;
    cpu->address[7] -= 4u;
    return true;
}

bool qm_cpu_reset(qm_cpu *cpu)
{
    qm_cpu_bus bus = cpu->bus;
    memset(cpu, 0, sizeof(*cpu));
    cpu->bus = bus;
    cpu->sr = 0x2700;

    uint32_t sp, pc;
    if (!bus_read(cpu, QM_BUS_CODE, 0, 4, &sp) || !bus_read(cpu, QM_BUS_CODE, 4, 4, &pc)) {
        cpu->fault.address = 0;
        return false;
    }
    if ((sp & 1u) != 0u) {
        fail(cpu, QM_FAULT_ALIGNMENT, sp & ADDRESS_MASK);
        return false;
    }
    if (!code_target(cpu, pc, QM_FAULT_VECTOR))
        return false;
    cpu->address[7] = sp;
    cpu->pc = pc & ADDRESS_MASK;
    return true;
}

static bool allowed(unsigned mode, unsigned modes)
{
    return mode < EA_NONE && (modes & MODE(mode)) != 0u;
}

/* The mode and register fields in the low six bits. */
static unsigned source_mode(uint16_t opcode)
{
    return ea_mode((opcode >> 3) & 7u, opcode & 7u);
}

/* Record an instruction's operands. Their extension words follow the opcode,
 * the source's first. */
static void operands(qm_cpu_instruction *in, operation op, unsigned size,
                     unsigned source, unsigned source_reg,
                     unsigned target, unsigned target_reg)
{
    in->operation = (uint8_t)op;
    in->size = (uint8_t)size;
    in->source = (uint8_t)source;
    in->source_reg = (uint8_t)source_reg;
    in->target = (uint8_t)target;
    in->target_reg = (uint8_t)target_reg;
    in->words = (uint8_t)(ea_words(source, size) + ea_words(target, size));
}

/* An instruction without effective-address operands. */
static unsigned plain(qm_cpu_instruction *in, operation op, unsigned words, unsigned cycles)
{
    operands(in, op, 2, EA_NONE, 0, EA_NONE, 0);
    in->words = (uint8_t)words;
    return cycles;
}

static unsigned privileged(qm_cpu *cpu, unsigned cycles)
{
    if ((cpu->sr & SR_SUPERVISOR) != 0u)
        return cycles;
    fail(cpu, QM_FAULT_CPU_STATE, cpu->pc);
    return 0;
}

/* ANDI, ADDI, CMPI and the immediate forms that write the condition codes. */
static unsigned decode_immediate(qm_cpu_instruction *in, uint16_t opcode)
{
    if (opcode == 0x003cu || opcode == 0x023cu) {
        operands(in, opcode == 0x003cu ? OP_ORI_CCR : OP_ANDI_CCR, 2,
                 EA_IMM, 0, EA_NONE, 0);
        return 20;
    }
    unsigned kind = opcode >> 8;
    unsigned mode = source_mode(opcode);
    if (((opcode >> 6) & 3u) != 1u) /* Word forms only. */
        return 0;
    operation op;
    if (kind == 0x02 && opcode == 0x0240u)
        op = OP_AND;
    else if (kind == 0x06 && (mode == EA_DN || mode == EA_DISP))
        op = OP_ADD;
    else if (kind == 0x0c && mode == EA_DN)
        op = OP_CMP;
    else
        return 0;
    operands(in, op, 2, EA_IMM, 0, mode, opcode & 7u);
    if (mode == EA_DN)
        return 8;
    return (op == OP_CMP ? 8u : 12u) + ea_cycles(mode, in->size);
}

static unsigned decode_move(qm_cpu_instruction *in, uint16_t opcode)
{
    static const uint8_t sizes[4] = {0, 1, 4, 2};
    unsigned size = sizes[opcode >> 12];
    unsigned source = source_mode(opcode);
    unsigned target = ea_mode((opcode >> 6) & 7u, (opcode >> 9) & 7u);
    /* There are no byte accesses to an address register. */
    if (!allowed(source, size == 1 ? DATA_MODES : ALL_MODES) ||
        !allowed(target, size == 1 ? DATA_ALTERABLE : ALTERABLE_MODES))
        return 0;
    operands(in, target == EA_AN ? OP_MOVEA : OP_MOVE, size,
             source, opcode & 7u, target, (opcode >> 9) & 7u);
    /* A predecrement destination costs no more than an indirect one. */
    return 4u + ea_cycles(source, size) +
           ea_cycles(target == EA_PREDEC ? EA_IND : target, size);
}

/* LEA, PEA, JMP and JSR compute an address. Costs are by mode. */
static unsigned decode_control(qm_cpu_instruction *in, uint16_t opcode, operation op)
{
    static const uint8_t cycles[4][EA_NONE] = {
        {0, 0, 4, 0, 0, 8, 12, 8, 12, 8, 12, 0},        /* LEA */
        {0, 0, 12, 0, 0, 16, 20, 16, 20, 16, 20, 0},    /* PEA */
        {0, 0, 8, 0, 0, 10, 14, 10, 12, 10, 14, 0},     /* JMP */
        {0, 0, 16, 0, 0, 18, 22, 18, 20, 18, 22, 0}     /* JSR */
    };
    unsigned mode = source_mode(opcode);
    if (!allowed(mode, CONTROL_MODES))
        return 0;
    operands(in, op, 4, mode, opcode & 7u, EA_NONE, (opcode >> 9) & 7u);
    return cycles[op - OP_LEA][mode];
}

/* MOVEM. The register mask sets the cost and comes before the address words. */
static unsigned decode_movem(qm_cpu *cpu, uint16_t opcode)
{
    static const uint8_t load_base[EA_NONE] = {0, 0, 12, 12, 0, 16, 18, 16, 20, 16, 18, 0};
    static const uint8_t store_base[EA_NONE] = {0, 0, 8, 0, 8, 12, 14, 12, 16, 0, 0, 0};
    qm_cpu_instruction *in = &cpu->step;
    bool loading = (opcode & 0x0400u) != 0u;
    unsigned mode = source_mode(opcode);
    unsigned size = (opcode & 0x0040u) != 0u ? 4 : 2;
    unsigned modes = loading ? CONTROL_MODES | MODE(EA_POSTINC)
                             : (CONTROL_MODES & ~(MODE(EA_PC_DISP) | MODE(EA_PC_INDEX))) |
                               MODE(EA_PREDEC);
    if (!allowed(mode, modes))
        return 0;
    operands(in, loading ? OP_MOVEM_LOAD : OP_MOVEM_STORE, size,
             mode, opcode & 7u, EA_NONE, 0);
    ++in->words;
    uint16_t mask;
    if (!fetch(cpu, cpu->pc + 2, 1, &mask))
        return 0;
    in->quick = mask;
    unsigned cycles = loading ? load_base[mode] : store_base[mode];
    for (; mask != 0; mask >>= 1)
        cycles += (mask & 1u) * 2u * size;
    return cycles;
}

/* One operand that is read and then written: CLR, Scc and MOVE from SR. */
static unsigned decode_single(qm_cpu_instruction *in, uint16_t opcode, operation op,
                              unsigned size)
{
    unsigned mode = source_mode(opcode);
    if (!allowed(mode, DATA_ALTERABLE))
        return 0;
    operands(in, op, size, EA_NONE, 0, mode, opcode & 7u);
    if (mode == EA_DN)
        return size == 4 || op == OP_MOVE_FROM_SR ? 6 : 4;
    return (size == 4 ? 12u : 8u) + ea_cycles(mode, size);
}

static unsigned decode_miscellaneous(qm_cpu *cpu, uint16_t opcode)
{
    qm_cpu_instruction *in = &cpu->step;
    unsigned mode = source_mode(opcode);
    unsigned size_field = (opcode >> 6) & 3u;
    switch (opcode) {
    case 0x4e70: /* RESET */
        /* The standard CPS-1 profile has no modeled device on RESET output. */
        return privileged(cpu, plain(in, OP_ADVANCE, 0, 132));
    case 0x4e71: /* NOP */
        return plain(in, OP_ADVANCE, 0, 4);
    case 0x4e72: /* STOP */
        return privileged(cpu, plain(in, OP_STOP, 1, 4));
    case 0x4e73: /* RTE */
        return privileged(cpu, plain(in, OP_RTE, 0, 20));
    case 0x4e75: /* RTS */
        return plain(in, OP_RTS, 0, 16);
    default:
        break;
    }
    if ((opcode & 0xfff0u) == 0x4e40u) { /* TRAP */
        unsigned cycles = plain(in, OP_TRAP, 0, 34);
        in->quick = opcode & 15u;
        return cycles;
    }
    if ((opcode & 0xfff0u) == 0x4e60u) { /* MOVE to or from USP */
        unsigned cycles = plain(in, OP_MOVE_USP, 0, 4);
        in->condition = (opcode >> 3) & 1u; /* Set: USP to the register. */
        in->target_reg = opcode & 7u;
        return privileged(cpu, cycles);
    }
    if ((opcode & 0xffc0u) == 0x4e80u)
        return decode_control(in, opcode, OP_JSR);
    if ((opcode & 0xffc0u) == 0x4ec0u)
        return decode_control(in, opcode, OP_JMP);
    if ((opcode & 0xf1c0u) == 0x41c0u)
        return decode_control(in, opcode, OP_LEA);
    if ((opcode & 0xffc0u) == 0x40c0u)
        return decode_single(in, opcode, OP_MOVE_FROM_SR, 2);
    if ((opcode & 0xffc0u) == 0x44c0u || (opcode & 0xffc0u) == 0x46c0u) {
        bool system = (opcode & 0x0200u) != 0u;
        if (!allowed(mode, DATA_MODES))
            return 0;
        operands(in, system ? OP_MOVE_SR : OP_MOVE_CCR, 2, mode, opcode & 7u, EA_NONE, 0);
        unsigned cycles = 12u + ea_cycles(mode, 2);
        return system ? privileged(cpu, cycles) : cycles;
    }
    if ((opcode & 0xff00u) == 0x4200u && size_field != 3u)
        return decode_single(in, opcode, OP_CLR, 1u << size_field);
    if ((opcode & 0xff00u) == 0x4a00u && size_field != 3u) { /* TST */
        unsigned size = 1u << size_field;
        if (!allowed(mode, DATA_ALTERABLE))
            return 0;
        operands(in, OP_TST, size, mode, opcode & 7u, EA_NONE, 0);
        return 4u + ea_cycles(mode, size);
    }
    if ((opcode & 0xffc0u) == 0x4840u)
        return decode_control(in, opcode, OP_PEA);
    if ((opcode & 0xfb80u) == 0x4880u)
        return decode_movem(cpu, opcode);
    return 0;
}

/* Scc and DBcc. */
static unsigned decode_quick(qm_cpu *cpu, uint16_t opcode)
{
    qm_cpu_instruction *in = &cpu->step;
    unsigned condition = (opcode >> 8) & 15u;
    if (((opcode >> 6) & 3u) != 3u)
        return 0;
    if (((opcode >> 3) & 7u) == 1u) { /* DBcc */
        unsigned cycles = condition_true(cpu, condition) ? 12u
            : (uint16_t)cpu->data[opcode & 7u] == 0u ? 14u : 10u;
        (void)plain(in, OP_DBCC, 1, cycles);
        in->condition = (uint8_t)condition;
        in->target_reg = opcode & 7u;
        return cycles;
    }
    unsigned cycles = decode_single(in, opcode, OP_SCC, 1);
    in->condition = (uint8_t)condition;
    if (cycles != 0 && in->target == EA_DN)
        cycles = condition_true(cpu, condition) ? 6u : 4u;
    return cycles;
}

/* Bcc and BSR. A zero displacement byte selects a following word. */
static unsigned decode_branch(qm_cpu *cpu, uint16_t opcode)
{
    qm_cpu_instruction *in = &cpu->step;
    unsigned condition = (opcode >> 8) & 15u;
    unsigned words = (opcode & 255u) == 0u ? 1 : 0;
    if (condition == 1u)
        return plain(in, OP_BSR, words, 18);
    unsigned cycles = condition_true(cpu, condition) ? 10u : words != 0u ? 12u : 8u;
    (void)plain(in, OP_BCC, words, cycles);
    in->condition = (uint8_t)condition;
    return cycles;
}

/* CMP and ADD into a data register, CMPA and ADDA into an address register. */
static unsigned decode_arithmetic(qm_cpu_instruction *in, uint16_t opcode)
{
    bool is_add = (opcode >> 12) == 0xdu;
    unsigned opmode = (opcode >> 6) & 7u;
    unsigned mode = source_mode(opcode);
    unsigned reg = opcode & 7u, target = (opcode >> 9) & 7u;
    if (opmode == 1u) { /* Word, data register target. */
        if (mode != (is_add ? EA_DN : EA_IND))
            return 0;
        operands(in, is_add ? OP_ADD : OP_CMP, 2, mode, reg, EA_DN, target);
        return 4u + ea_cycles(mode, 2);
    }
    if (opmode == 7u) { /* Long, address register target. */
        if (is_add ? mode != EA_DN && mode != EA_IMM : mode != EA_AN)
            return 0;
        operands(in, is_add ? OP_ADDA : OP_CMP, 4, mode, reg, EA_AN, target);
        /* ADDA.L from a register or an immediate takes two more. */
        unsigned base = is_add && (mode == EA_DN || mode == EA_AN || mode == EA_IMM) ? 8u : 6u;
        return base + ea_cycles(mode, 4);
    }
    return 0;
}

static unsigned decode_shift(qm_cpu_instruction *in, uint16_t opcode)
{
    if ((opcode & 0xf1f8u) != 0xe148u) /* LSL.W #n,Dn */
        return 0;
    unsigned count = (opcode >> 9) & 7u;
    operands(in, OP_LSL, 2, EA_NONE, 0, EA_DN, opcode & 7u);
    in->quick = count != 0u ? count : 8u;
    return 6u + 2u * in->quick;
}

/* Returns 0 for an encoding that is not accepted or a failed fetch. */
static unsigned decode_instruction(qm_cpu *cpu, uint16_t opcode)
{
    qm_cpu_instruction *in = &cpu->step;
    switch (opcode >> 12) {
    case 0x0:
        return decode_immediate(in, opcode);
    case 0x1:
    case 0x2:
    case 0x3:
        return decode_move(in, opcode);
    case 0x4:
        return decode_miscellaneous(cpu, opcode);
    case 0x5:
        return decode_quick(cpu, opcode);
    case 0x6:
        return decode_branch(cpu, opcode);
    case 0x7: /* MOVEQ */
        if ((opcode & 0x0100u) != 0u)
            return 0;
        operands(in, OP_MOVE, 4, EA_QUICK, 0, EA_DN, (opcode >> 9) & 7u);
        in->quick = sign_extend(opcode, 1);
        return 4;
    case 0xb:
    case 0xd:
        return decode_arithmetic(in, opcode);
    case 0xe:
        return decode_shift(in, opcode);
    default:
        return 0;
    }
}

unsigned qm_cpu_decode(qm_cpu *cpu)
{
    cpu->opcode = 0;
    cpu->step = (qm_cpu_instruction){0};
    uint16_t opcode;
    if (!fetch(cpu, cpu->pc, 1, &opcode))
        return 0;
    cpu->opcode = opcode;
    unsigned cycles = decode_instruction(cpu, opcode);
    if (cycles == 0 && cpu->fault.kind == QM_FAULT_NONE)
        fail(cpu, QM_FAULT_OPCODE, cpu->pc);
    return cycles;
}

unsigned qm_cpu_exception(qm_cpu *cpu, unsigned level)
{
    cpu->opcode = 0;
    cpu->step = (qm_cpu_instruction){.operation = OP_INTERRUPT, .quick = level};
    return 44;
}

/* Bit 0 of the mask names D0, or A7 for a predecrement store. */
static void move_registers(qm_cpu *cpu, extension *ext)
{
    const qm_cpu_instruction *in = &cpu->step;
    bool loading = in->operation == OP_MOVEM_LOAD;
    unsigned size = in->size;
    uint16_t mask = (uint16_t)in->quick;
    (void)next_word(ext); /* The mask, already read at decode. */

    if (in->source == EA_PREDEC) {
        /* The base register keeps its value until the last store. */
        uint32_t address = cpu->address[in->source_reg];
        for (unsigned index = 16; index-- > 0; mask >>= 1) {
            if ((mask & 1u) == 0)
                continue;
            uint32_t value = index < 8 ? cpu->data[index] : cpu->address[index - 8];
            address -= size;
            if (!bus_write(cpu, QM_BUS_DATA, address, size, value & size_mask(size)))
                return;
        }
        cpu->address[in->source_reg] = address;
    } else {
        uint32_t address = in->source == EA_POSTINC
            ? cpu->address[in->source_reg]
            : resolve(cpu, in->source, in->source_reg, size, ext).address;
        for (unsigned index = 0; index < 16; ++index, mask >>= 1) {
            if ((mask & 1u) == 0)
                continue;
            uint32_t *reg = index < 8 ? &cpu->data[index] : &cpu->address[index - 8];
            if (loading) {
                uint32_t value;
                if (!bus_read(cpu, QM_BUS_DATA, address, size, &value))
                    return;
                *reg = sign_extend(value, size);
            } else if (!bus_write(cpu, QM_BUS_DATA, address, size, *reg & size_mask(size))) {
                return;
            }
            address += size;
        }
        /* The incremented address wins over a value loaded into the base. */
        if (in->source == EA_POSTINC)
            cpu->address[in->source_reg] = address;
    }
    cpu->pc += 2u + 2u * in->words;
}

/* Operations that read a source, then read or write a target. */
static bool operate(qm_cpu *cpu, extension *ext)
{
    const qm_cpu_instruction *in = &cpu->step;
    unsigned size = in->size;
    uint32_t value = 0, old = 0;

    if (in->source != EA_NONE) {
        operand source = resolve(cpu, in->source, in->source_reg, size, ext);
        if (in->source == EA_QUICK)
            source.address = in->quick & size_mask(size);
        if (!load(cpu, source, size, &value))
            return false;
        complete(cpu, source, size);
    }
    switch (in->operation) {
    case OP_TST:
        logic_flags(cpu, value, size);
        return true;
    case OP_MOVE_CCR:
        cpu->sr = (uint16_t)((cpu->sr & ~SR_CCR) | (value & SR_CCR));
        return true;
    case OP_ANDI_CCR:
        cpu->sr &= (uint16_t)(value | ~(uint32_t)SR_CCR);
        return true;
    case OP_ORI_CCR:
        cpu->sr |= (uint16_t)(value & SR_CCR);
        return true;
    case OP_MOVE_SR:
        if (!supported_status(cpu, value))
            return false;
        set_status(cpu, value);
        return true;
    default:
        break;
    }

    operand target = resolve(cpu, in->target, in->target_reg, size, ext);
    uint16_t sr = cpu->sr;
    switch (in->operation) {
    case OP_CLR:
    case OP_SCC:
    case OP_MOVE_FROM_SR:
        /* The 68000 reads the destination before it replaces it. */
        if (!load(cpu, target, size, &old))
            return false;
        if (in->operation == OP_CLR)
            logic_flags(cpu, 0, size);
        else if (in->operation == OP_SCC)
            value = condition_true(cpu, in->condition) ? 0xffu : 0u;
        else
            value = cpu->sr;
        break;
    case OP_AND:
    case OP_ADD:
    case OP_LSL:
        if (!load(cpu, target, size, &old))
            return false;
        if (in->operation == OP_ADD) {
            value = add(cpu, old, value, size);
        } else if (in->operation == OP_AND) {
            value &= old;
            logic_flags(cpu, value, size);
        } else {
            uint64_t shifted = (uint64_t)old << in->quick;
            value = (uint32_t)shifted;
            logic_flags(cpu, value, size);
            cpu->sr &= (uint16_t)~SR_EXTEND;
            if (((shifted >> (8u * size)) & 1u) != 0u)
                cpu->sr |= SR_CARRY | SR_EXTEND;
        }
        break;
    case OP_CMP:
        if (!load(cpu, target, size, &old))
            return false;
        compare(cpu, old, value, size);
        complete(cpu, target, size);
        return true;
    case OP_ADDA:
        value += cpu->address[in->target_reg];
        break;
    case OP_MOVE:
        logic_flags(cpu, value, size);
        break;
    default:
        break;
    }
    if (!store(cpu, target, size, value)) {
        cpu->sr = sr; /* A failed write changes no flags. */
        return false;
    }
    complete(cpu, target, size);
    return true;
}

void qm_cpu_finish(qm_cpu *cpu)
{
    const qm_cpu_instruction *in = &cpu->step;
    extension ext = {.address = cpu->pc + 2};
    if (in->words > sizeof(ext.word) / sizeof(ext.word[0]) ||
        !fetch(cpu, cpu->pc + 2, in->words, ext.word))
        return;
    uint32_t next = cpu->pc + 2u + 2u * in->words;
    /* Branch displacements are relative to the word after the opcode. */
    uint32_t branch = cpu->pc + 2u + (in->words != 0 ? sign_extend(ext.word[0], 2)
                                                     : sign_extend(cpu->opcode, 1));

    switch ((operation)in->operation) {
    case OP_ADVANCE:
        cpu->pc = next;
        break;
    case OP_STOP:
        if ((ext.word[0] & SR_SUPERVISOR) == 0u) {
            fail(cpu, QM_FAULT_CPU_STATE, cpu->pc);
        } else if (supported_status(cpu, ext.word[0])) {
            set_status(cpu, ext.word[0]);
            cpu->pc = next;
            cpu->stopped = true;
        }
        break;
    case OP_RTE:
        return_from_exception(cpu);
        break;
    case OP_INTERRUPT:
        (void)enter_exception(cpu, 24u + in->quick, cpu->pc,
                              (uint32_t)(cpu->sr & ~SR_IRQ_MASK) | SR_SUPERVISOR |
                              (in->quick << 8));
        break;
    case OP_TRAP:
        (void)enter_exception(cpu, 32u + in->quick, next, cpu->sr | (uint32_t)SR_SUPERVISOR);
        break;
    case OP_MOVE_USP:
        if (in->condition != 0)
            cpu->address[in->target_reg] = cpu->other_sp;
        else
            cpu->other_sp = cpu->address[in->target_reg];
        cpu->pc = next;
        break;
    case OP_LEA:
        cpu->address[in->target_reg] =
            resolve(cpu, in->source, in->source_reg, 4, &ext).address;
        cpu->pc = next;
        break;
    case OP_PEA:
        if (push(cpu, resolve(cpu, in->source, in->source_reg, 4, &ext).address))
            cpu->pc = next;
        break;
    case OP_JMP:
        jump(cpu, resolve(cpu, in->source, in->source_reg, 4, &ext).address);
        break;
    case OP_JSR:
    case OP_BSR: {
        uint32_t target = in->operation == OP_BSR ? branch
            : resolve(cpu, in->source, in->source_reg, 4, &ext).address;
        target &= ADDRESS_MASK;
        if (code_target(cpu, target, QM_FAULT_BUS) && push(cpu, next))
            cpu->pc = target;
        break;
    }
    case OP_RTS: {
        uint32_t target;
        if (bus_read(cpu, QM_BUS_DATA, cpu->address[7], 4, &target) &&
            code_target(cpu, target, QM_FAULT_BUS)) {
            cpu->address[7] += 4u;
            cpu->pc = target & ADDRESS_MASK;
        }
        break;
    }
    case OP_MOVEM_LOAD:
    case OP_MOVEM_STORE:
        move_registers(cpu, &ext);
        break;
    case OP_DBCC: {
        if (condition_true(cpu, in->condition)) {
            cpu->pc = next;
            break;
        }
        uint16_t count = (uint16_t)(cpu->data[in->target_reg] - 1u);
        operand target = {EA_DN, in->target_reg, 0};
        (void)store(cpu, target, 2, count);
        if (count == UINT16_MAX)
            cpu->pc = next;
        else
            jump(cpu, branch);
        break;
    }
    case OP_BCC:
        if (condition_true(cpu, in->condition))
            jump(cpu, branch);
        else
            cpu->pc = next;
        break;
    case OP_MOVE:
    case OP_MOVEA:
    case OP_CLR:
    case OP_TST:
    case OP_SCC:
    case OP_MOVE_FROM_SR:
    case OP_MOVE_CCR:
    case OP_MOVE_SR:
    case OP_ANDI_CCR:
    case OP_ORI_CCR:
    case OP_AND:
    case OP_ADD:
    case OP_ADDA:
    case OP_CMP:
    case OP_LSL:
        if (operate(cpu, &ext))
            cpu->pc = next;
        break;
    }
}
