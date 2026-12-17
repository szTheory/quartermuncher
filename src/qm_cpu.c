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
    SR_NZVC = 0x000f
};

/* Effective address modes. The first seven match the mode field, and the
 * next five the register field of mode 7. */
enum {
    EA_DN, EA_AN, EA_IND, EA_POSTINC, EA_PREDEC, EA_DISP, EA_INDEX,
    EA_ABS_W, EA_ABS_L, EA_PC_DISP, EA_PC_INDEX, EA_IMM, EA_NONE
};

typedef enum {
    OP_ADVANCE, OP_STOP, OP_RTE, OP_INTERRUPT,
    OP_MOVE, OP_MOVEA, OP_MOVEQ, OP_LEA, OP_CLR, OP_TST,
    OP_MOVEM_LOAD, OP_MOVEM_STORE, OP_JMP,
    OP_AND, OP_ADD, OP_ADDA, OP_CMP, OP_LSL,
    OP_DBCC, OP_BCC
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

static bool supported_status(qm_cpu *cpu, uint16_t sr)
{
    if ((sr & (SR_SUPERVISOR | SR_TRACE)) == SR_SUPERVISOR)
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

static void enter_interrupt(qm_cpu *cpu, unsigned level)
{
    uint32_t pc, old_sr, old_pc;
    if (!bus_read(cpu, QM_BUS_CODE, (24u + level) * 4u, 4, &pc) ||
        !code_target(cpu, pc, QM_FAULT_VECTOR))
        return;
    uint32_t sp = cpu->address[7] - 6u;
    if (!stack_frame(cpu, sp, &old_sr, &old_pc) ||
        !bus_write(cpu, QM_BUS_STACK, sp, 2, cpu->sr) ||
        !bus_write(cpu, QM_BUS_STACK, sp + 2, 4, cpu->pc))
        return;
    cpu->address[7] = sp;
    cpu->pc = pc & ADDRESS_MASK;
    cpu->sr = (uint16_t)((cpu->sr & (uint16_t)~SR_IRQ_MASK) | (level << 8));
    cpu->stopped = false;
}

static void return_from_exception(qm_cpu *cpu)
{
    uint32_t sr, pc;
    if (!stack_frame(cpu, cpu->address[7], &sr, &pc) ||
        !supported_status(cpu, (uint16_t)sr) || !code_target(cpu, pc, QM_FAULT_FRAME))
        return;
    cpu->address[7] += 6;
    cpu->sr = (uint16_t)sr;
    cpu->pc = pc & ADDRESS_MASK;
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

/* ANDI, ADDI and CMPI. */
static unsigned decode_immediate(qm_cpu_instruction *in, uint16_t opcode)
{
    unsigned kind = opcode >> 8;
    unsigned mode = ea_mode((opcode >> 3) & 7u, opcode & 7u);
    if (((opcode >> 6) & 3u) != 1u) /* Word forms only. */
        return 0;
    if (kind == 0x02 && opcode == 0x0240u)
        in->operation = OP_AND;
    else if (kind == 0x06 && (mode == EA_DN || mode == EA_DISP))
        in->operation = OP_ADD;
    else if (kind == 0x0c && mode == EA_DN)
        in->operation = OP_CMP;
    else
        return 0;
    in->size = 2;
    in->source = EA_IMM;
    in->target = (uint8_t)mode;
    in->target_reg = opcode & 7u;
    if (mode == EA_DN)
        return 8;
    return (in->operation == OP_CMP ? 8u : 12u) + ea_cycles(mode, in->size);
}

static unsigned decode_move(qm_cpu_instruction *in, uint16_t opcode)
{
    static const struct {
        uint8_t size, source, target;
    } forms[] = {
        {1, EA_POSTINC, EA_DN}, {1, EA_IMM, EA_ABS_L},
        {2, EA_IMM, EA_ABS_L}, {2, EA_IMM, EA_DN}, {2, EA_ABS_L, EA_DN},
        {2, EA_PC_INDEX, EA_DN}, {2, EA_IND, EA_DN}, {2, EA_DN, EA_IND},
        {2, EA_DN, EA_DISP}, {2, EA_DN, EA_POSTINC},
        {4, EA_DN, EA_POSTINC}, {4, EA_AN, EA_AN}, {4, EA_IMM, EA_AN}
    };
    static const uint8_t sizes[4] = {0, 1, 4, 2};
    unsigned size = sizes[opcode >> 12];
    unsigned source = ea_mode((opcode >> 3) & 7u, opcode & 7u);
    unsigned target = ea_mode((opcode >> 6) & 7u, (opcode >> 9) & 7u);
    bool accepted = false;
    for (size_t i = 0; i < sizeof(forms) / sizeof(forms[0]); ++i) {
        if (forms[i].size == size && forms[i].source == source && forms[i].target == target)
            accepted = true;
    }
    /* The absolute word load has only been needed into D0. */
    if (source == EA_ABS_L && opcode != 0x3039u)
        accepted = false;
    if (!accepted)
        return 0;
    in->operation = target == EA_AN ? OP_MOVEA : OP_MOVE;
    in->size = (uint8_t)size;
    in->source = (uint8_t)source;
    in->source_reg = opcode & 7u;
    in->target = (uint8_t)target;
    in->target_reg = (opcode >> 9) & 7u;
    /* A predecrement destination costs no more than an indirect one. */
    return 4u + ea_cycles(source, size) +
           ea_cycles(target == EA_PREDEC ? EA_IND : target, size);
}

static unsigned decode_lea(qm_cpu_instruction *in, uint16_t opcode)
{
    static const uint8_t cycles[EA_NONE] = {0, 0, 4, 0, 0, 8, 12, 8, 12, 8, 12, 0};
    unsigned mode = ea_mode((opcode >> 3) & 7u, opcode & 7u);
    if (mode != EA_IND && mode != EA_DISP && mode != EA_ABS_L && mode != EA_PC_DISP)
        return 0;
    in->operation = OP_LEA;
    in->size = 4;
    in->source = (uint8_t)mode;
    in->source_reg = opcode & 7u;
    in->target = EA_AN;
    in->target_reg = (opcode >> 9) & 7u;
    return cycles[mode];
}

static unsigned decode_jmp(qm_cpu_instruction *in, uint16_t opcode)
{
    static const uint8_t cycles[EA_NONE] = {0, 0, 8, 0, 0, 10, 14, 10, 12, 10, 14, 0};
    unsigned mode = ea_mode((opcode >> 3) & 7u, opcode & 7u);
    if (mode != EA_IND && mode != EA_ABS_W)
        return 0;
    in->operation = OP_JMP;
    in->source = (uint8_t)mode;
    in->source_reg = opcode & 7u;
    return cycles[mode];
}

/* MOVEM.L (d16,PC),regs and MOVEM.L regs,(An). The mask sets the cost. */
static unsigned decode_movem(qm_cpu *cpu, uint16_t opcode)
{
    qm_cpu_instruction *in = &cpu->step;
    bool load_form = opcode == 0x4cfau;
    if (!load_form && (opcode & 0xfff8u) != 0x48d0u)
        return 0;
    in->operation = load_form ? OP_MOVEM_LOAD : OP_MOVEM_STORE;
    in->size = 4;
    in->source = load_form ? EA_PC_DISP : EA_IND;
    in->source_reg = opcode & 7u;
    uint16_t words[2];
    if (!fetch(cpu, cpu->pc + 2, load_form ? 2u : 1u, words))
        return 0;
    in->quick = words[0];
    unsigned cycles = load_form ? 16u : 8u;
    for (uint16_t mask = words[0]; mask != 0; mask >>= 1)
        cycles += (mask & 1u) * 8u;
    return cycles;
}

static unsigned decode_miscellaneous(qm_cpu *cpu, uint16_t opcode)
{
    qm_cpu_instruction *in = &cpu->step;
    switch (opcode) {
    case 0x4e70: /* RESET */
        if ((cpu->sr & SR_SUPERVISOR) == 0) {
            fail(cpu, QM_FAULT_CPU_STATE, cpu->pc);
            return 0;
        }
        /* The standard CPS-1 profile has no modeled device on RESET output. */
        in->operation = OP_ADVANCE;
        return 132;
    case 0x4e71: /* NOP */
        in->operation = OP_ADVANCE;
        return 4;
    case 0x4e72: /* STOP */
        in->operation = OP_STOP;
        in->words = 1;
        return 4;
    case 0x4e73: /* RTE */
        in->operation = OP_RTE;
        return 20;
    default:
        break;
    }
    if ((opcode & 0xf1c0u) == 0x41c0u)
        return decode_lea(in, opcode);
    if ((opcode & 0xffc0u) == 0x4ec0u)
        return decode_jmp(in, opcode);
    if ((opcode & 0xfb80u) == 0x4880u)
        return decode_movem(cpu, opcode);
    if (opcode == 0x4238u || opcode == 0x4239u) { /* CLR.B absolute */
        in->operation = OP_CLR;
        in->size = 1;
        in->target = (uint8_t)ea_mode(7, opcode & 7u);
        return 8u + ea_cycles(in->target, in->size);
    }
    if (opcode == 0x4a79u) { /* TST.W absolute long */
        in->operation = OP_TST;
        in->size = 2;
        in->source = EA_ABS_L;
        return 4u + ea_cycles(in->source, in->size);
    }
    return 0;
}

/* CMP and ADD into a data register, CMPA and ADDA into an address register. */
static unsigned decode_arithmetic(qm_cpu_instruction *in, uint16_t opcode)
{
    bool is_add = (opcode >> 12) == 0xdu;
    unsigned opmode = (opcode >> 6) & 7u;
    unsigned mode = ea_mode((opcode >> 3) & 7u, opcode & 7u);
    in->source = (uint8_t)mode;
    in->source_reg = opcode & 7u;
    in->target_reg = (opcode >> 9) & 7u;
    if (opmode == 1u) { /* Word, data register target. */
        if (mode != (is_add ? EA_DN : EA_IND))
            return 0;
        in->operation = is_add ? OP_ADD : OP_CMP;
        in->size = 2;
        in->target = EA_DN;
        return 4u + ea_cycles(mode, in->size);
    }
    if (opmode == 7u) { /* Long, address register target. */
        if (is_add ? mode != EA_DN && mode != EA_IMM : mode != EA_AN)
            return 0;
        in->operation = is_add ? OP_ADDA : OP_CMP;
        in->size = 4;
        in->target = EA_AN;
        /* ADDA.L from a register or an immediate takes two more. */
        unsigned base = is_add && (mode == EA_DN || mode == EA_AN || mode == EA_IMM) ? 8u : 6u;
        return base + ea_cycles(mode, in->size);
    }
    return 0;
}

static unsigned decode_shift(qm_cpu_instruction *in, uint16_t opcode)
{
    if ((opcode & 0xf1f8u) != 0xe148u) /* LSL.W #n,Dn */
        return 0;
    unsigned count = (opcode >> 9) & 7u;
    in->operation = OP_LSL;
    in->size = 2;
    in->target = EA_DN;
    in->target_reg = opcode & 7u;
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
        if ((opcode & 0xfff8u) != 0x51c8u) /* DBF */
            return 0;
        in->operation = OP_DBCC;
        in->words = 1;
        in->condition = 1;
        in->target_reg = opcode & 7u;
        return (uint16_t)cpu->data[opcode & 7u] == 0u ? 14 : 10;
    case 0x6: {
        unsigned condition = (opcode >> 8) & 15u;
        if (condition != 0 && condition != 3 && condition != 6 && condition != 7)
            return 0;
        in->operation = OP_BCC;
        in->condition = (uint8_t)condition;
        in->words = (opcode & 255u) == 0u ? 1 : 0;
        if (condition_true(cpu, condition))
            return 10;
        return in->words != 0 ? 12 : 8;
    }
    case 0x7:
        if ((opcode & 0x0100u) != 0u)
            return 0;
        in->operation = OP_MOVEQ;
        in->target_reg = (opcode >> 9) & 7u;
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
    if (cycles == 0) {
        if (cpu->fault.kind == QM_FAULT_NONE)
            fail(cpu, QM_FAULT_OPCODE, cpu->pc);
        return 0;
    }
    /* Operations with effective addresses count their extension words here. */
    qm_cpu_instruction *in = &cpu->step;
    if (in->operation >= OP_MOVE && in->operation <= OP_CMP) {
        unsigned words = 0;
        if (in->operation == OP_MOVEM_LOAD || in->operation == OP_MOVEM_STORE)
            words = 1; /* The register mask. */
        if (in->operation != OP_MOVEQ) {
            words += ea_words(in->source, in->size);
            words += ea_words(in->target, in->size);
        }
        in->words = (uint8_t)words;
    }
    return cycles;
}

unsigned qm_cpu_exception(qm_cpu *cpu, unsigned level)
{
    cpu->opcode = 0;
    cpu->step = (qm_cpu_instruction){.operation = OP_INTERRUPT, .quick = level};
    return 44;
}

static void move_registers(qm_cpu *cpu, extension *ext)
{
    const qm_cpu_instruction *in = &cpu->step;
    bool load_form = in->operation == OP_MOVEM_LOAD;
    (void)next_word(ext); /* The mask, already read at decode. */
    uint16_t mask = (uint16_t)in->quick;
    uint32_t address = resolve(cpu, in->source, in->source_reg, 4, ext).address;
    for (unsigned index = 0; index < 16; ++index, mask >>= 1) {
        if ((mask & 1u) == 0)
            continue;
        uint32_t *reg = index < 8 ? &cpu->data[index] : &cpu->address[index - 8];
        if (load_form) {
            uint32_t value;
            if (!bus_read(cpu, QM_BUS_DATA, address, 4, &value))
                return;
            *reg = value;
        } else if (!bus_write(cpu, QM_BUS_DATA, address, 4, *reg)) {
            return;
        }
        address += 4;
    }
    cpu->pc += 2u + 2u * in->words;
}

/* Operations that read a source, then read or write a target. */
static bool operate(qm_cpu *cpu, extension *ext)
{
    const qm_cpu_instruction *in = &cpu->step;
    unsigned size = in->size;
    uint32_t value = 0, old = 0;
    operand source, target;

    if (in->operation != OP_CLR) {
        source = resolve(cpu, in->source, in->source_reg, size, ext);
        if (!load(cpu, source, size, &value))
            return false;
        complete(cpu, source, size);
        if (in->operation == OP_TST) {
            logic_flags(cpu, value, size);
            return true;
        }
    }
    target = resolve(cpu, in->target, in->target_reg, size, ext);
    uint16_t sr = cpu->sr;
    switch (in->operation) {
    case OP_AND:
    case OP_ADD:
        if (!load(cpu, target, size, &old))
            return false;
        if (in->operation == OP_ADD) {
            value = add(cpu, old, value, size);
        } else {
            value &= old;
            logic_flags(cpu, value, size);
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
    case OP_CLR:
        /* The 68000 reads the destination before it clears it. */
        if (!load(cpu, target, size, &old))
            return false;
        logic_flags(cpu, value, size);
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

    switch ((operation)in->operation) {
    case OP_ADVANCE:
        cpu->pc = next;
        break;
    case OP_STOP:
        if (supported_status(cpu, ext.word[0])) {
            cpu->sr = ext.word[0];
            cpu->pc = next;
            cpu->stopped = true;
        }
        break;
    case OP_RTE:
        return_from_exception(cpu);
        break;
    case OP_INTERRUPT:
        enter_interrupt(cpu, in->quick);
        break;
    case OP_MOVEQ:
        cpu->data[in->target_reg] = in->quick;
        logic_flags(cpu, in->quick, 4);
        cpu->pc = next;
        break;
    case OP_LEA:
        cpu->address[in->target_reg] =
            resolve(cpu, in->source, in->source_reg, in->size, &ext).address;
        cpu->pc = next;
        break;
    case OP_JMP:
        jump(cpu, resolve(cpu, in->source, in->source_reg, 2, &ext).address);
        break;
    case OP_MOVEM_LOAD:
    case OP_MOVEM_STORE:
        move_registers(cpu, &ext);
        break;
    case OP_LSL: {
        uint64_t shifted = (uint64_t)(cpu->data[in->target_reg] & size_mask(in->size))
                           << in->quick;
        operand target = {EA_DN, in->target_reg, 0};
        (void)store(cpu, target, in->size, (uint32_t)shifted);
        logic_flags(cpu, (uint32_t)shifted, in->size);
        cpu->sr &= (uint16_t)~SR_EXTEND;
        if (((shifted >> (8u * in->size)) & 1u) != 0u)
            cpu->sr |= SR_CARRY | SR_EXTEND;
        cpu->pc = next;
        break;
    }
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
            jump(cpu, cpu->pc + 2 + sign_extend(ext.word[0], 2));
        break;
    }
    case OP_BCC:
        if (condition_true(cpu, in->condition)) {
            uint32_t displacement = in->words != 0 ? sign_extend(ext.word[0], 2)
                                                  : sign_extend(cpu->opcode, 1);
            jump(cpu, cpu->pc + 2 + displacement);
        } else {
            cpu->pc = next;
        }
        break;
    case OP_MOVE:
    case OP_MOVEA:
    case OP_CLR:
    case OP_TST:
    case OP_AND:
    case OP_ADD:
    case OP_ADDA:
    case OP_CMP:
        if (operate(cpu, &ext))
            cpu->pc = next;
        break;
    }
}
