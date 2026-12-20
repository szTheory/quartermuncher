/* SPDX-License-Identifier: Apache-2.0 */
/* 68000 interpreter. Instructions are decoded by family and reach their
 * operands through one effective-address evaluator. Cycle costs follow the
 * 68000 User's Manual tables and are known at decode; finish commits. Only the
 * instruction families the retail reference executes are accepted, with their
 * legal sizes and modes. Every other encoding is an opcode fault. */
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
    OP_MOVEM_LOAD, OP_MOVEM_STORE, OP_EXG,
    /* The rest reach their operands in operate. */
    OP_MOVE, OP_MOVEA, OP_CLR, OP_TST, OP_SCC,
    OP_MOVE_FROM_SR, OP_MOVE_CCR, OP_MOVE_SR, OP_ANDI_CCR, OP_ORI_CCR,
    OP_NOT, OP_NEG, OP_AND, OP_OR, OP_EOR, OP_ADD, OP_SUB, OP_ADDX, OP_SUBX, OP_CMP,
    OP_ADDA, OP_SUBA, OP_CMPA, OP_BTST, OP_BCLR, OP_BSET, OP_ABCD, OP_SBCD, OP_SHIFT, OP_SWAP, OP_EXT
} operation;

/* The type field of a shift or rotate. */
enum { SHIFT_ARITHMETIC = 0, SHIFT_LOGICAL = 1, SHIFT_EXTENDED = 2, SHIFT_ROTATE = 3, SHIFT_LEFT = 4 };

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
    if ((value & size_mask(size)) == 0u) {
        cpu->sr |= SR_ZERO; /* mutate: zero-flag */
    } else if ((value & sign_bit(size)) != 0u) {
        cpu->sr |= SR_NEGATIVE;
    }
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

static uint32_t subtract(qm_cpu *cpu, uint32_t destination, uint32_t source, unsigned size)
{
    uint32_t difference = (destination - source) & size_mask(size);
    logic_flags(cpu, difference, size);
    cpu->sr &= (uint16_t)~SR_EXTEND;
    if (((destination ^ source) & (destination ^ difference) & sign_bit(size)) != 0u)
        cpu->sr |= SR_OVERFLOW;
    if (destination < source)
        cpu->sr |= SR_CARRY | SR_EXTEND;
    return difference;
}

/* A compare is a subtraction that keeps X and stores nothing. */
static void compare(qm_cpu *cpu, uint32_t destination, uint32_t source, unsigned size)
{
    uint16_t extend = cpu->sr & SR_EXTEND;
    (void)subtract(cpu, destination, source, size);
    cpu->sr = (uint16_t)((cpu->sr & ~SR_EXTEND) | extend);
}

/* ADDX and SUBX: the plain arithmetic with X carried in. Z is unchanged when
 * the result is zero; N, V, C and X come from the result. */
static uint32_t add_extended(qm_cpu *cpu, uint32_t destination, uint32_t source,
                             unsigned size)
{
    unsigned extend = (cpu->sr & SR_EXTEND) != 0u;
    uint64_t sum = (uint64_t)destination + (uint64_t)source + (uint64_t)extend;
    uint32_t result = (uint32_t)sum & size_mask(size);
    uint16_t zero = cpu->sr & SR_ZERO;
    int64_t total = (int64_t)(int32_t)sign_extend(destination, size) +
                    (int64_t)(int32_t)sign_extend(source, size) + (int64_t)extend;
    int64_t limit = (int64_t)1 << (8u * size - 1u);
    cpu->sr &= (uint16_t)~(SR_NZVC | SR_EXTEND);
    if (result == 0u)
        cpu->sr |= zero;
    if ((result & sign_bit(size)) != 0u)
        cpu->sr |= SR_NEGATIVE;
    if (total < -limit || total > limit - 1)
        cpu->sr |= SR_OVERFLOW;
    if (sum > size_mask(size))
        cpu->sr |= SR_CARRY | SR_EXTEND;
    return result;
}

static uint32_t subtract_extended(qm_cpu *cpu, uint32_t destination, uint32_t source,
                                  unsigned size)
{
    unsigned extend = (cpu->sr & SR_EXTEND) != 0u;
    uint32_t difference = (uint32_t)((uint64_t)destination - (uint64_t)source -
                                     (uint64_t)extend) & size_mask(size);
    uint16_t zero = cpu->sr & SR_ZERO;
    int64_t total = (int64_t)(int32_t)sign_extend(destination, size) -
                    (int64_t)(int32_t)sign_extend(source, size) - (int64_t)extend;
    int64_t limit = (int64_t)1 << (8u * size - 1u);
    cpu->sr &= (uint16_t)~(SR_NZVC | SR_EXTEND);
    if (difference == 0u)
        cpu->sr |= zero;
    if ((difference & sign_bit(size)) != 0u)
        cpu->sr |= SR_NEGATIVE;
    if (total < -limit || total > limit - 1)
        cpu->sr |= SR_OVERFLOW;
    if ((uint64_t)destination < (uint64_t)source + (uint64_t)extend)
        cpu->sr |= SR_CARRY | SR_EXTEND;
    return difference;
}

/* One bit at a time, so every count up to 63 behaves as the processor does:
 * C is the last bit out, and X follows it except for a plain rotate. An
 * arithmetic shift keeps the sign going right, and going left sets V if the
 * sign changes at any step. */
static uint32_t shift(qm_cpu *cpu, uint32_t value, unsigned size, unsigned type,
                      unsigned count)
{
    unsigned kind = type & 3u;
    bool left = (type & SHIFT_LEFT) != 0u;
    bool extend = (cpu->sr & SR_EXTEND) != 0u;
    bool carry = kind == SHIFT_EXTENDED && extend;
    bool overflow = false;
    for (unsigned i = 0; i < count; ++i) {
        bool out = (value & (left ? sign_bit(size) : 1u)) != 0u;
        bool in = kind == SHIFT_EXTENDED ? extend : kind == SHIFT_ROTATE && out;
        if (kind == SHIFT_ARITHMETIC && !left)
            in = (value & sign_bit(size)) != 0u;
        if (left)
            value = ((value << 1) & size_mask(size)) | (in ? 1u : 0u);
        else
            value = (value >> 1) | (in ? sign_bit(size) : 0u);
        overflow = overflow || (kind == SHIFT_ARITHMETIC && left && out != ((value & sign_bit(size)) != 0u)); /* mutate: shift-overflow */
        carry = out;
        if (kind != SHIFT_ROTATE)
            extend = out;
    }
    logic_flags(cpu, value, size);
    if (carry)
        cpu->sr |= SR_CARRY;
    if (overflow)
        cpu->sr |= SR_OVERFLOW;
    cpu->sr = (uint16_t)((cpu->sr & ~SR_EXTEND) | (extend ? SR_EXTEND : 0));
    return value;
}

/* Packed decimal destination - source - X. X and C are the decimal borrow, a
 * nonzero result clears Z and a zero one leaves it. N takes bit 7 and V is
 * cleared; the manual leaves both undefined, as it does invalid digits. */
static uint32_t subtract_decimal(qm_cpu *cpu, uint32_t destination, uint32_t source)
{
    unsigned extend = (cpu->sr & SR_EXTEND) != 0u;
    unsigned low = (destination & 15u) + 10u - (source & 15u) - extend;
    unsigned low_borrow = low < 10u;
    low -= low_borrow ? 0u : 10u;
    unsigned high = ((destination >> 4) & 15u) + 10u - ((source >> 4) & 15u) - low_borrow;
    unsigned borrow = high < 10u;
    high -= borrow ? 0u : 10u;
    uint32_t result = ((high << 4) + low) & 0xffu;
    cpu->sr &= (uint16_t)~(SR_EXTEND | SR_NEGATIVE | SR_OVERFLOW | SR_CARRY);
    if (result != 0u)
        cpu->sr &= (uint16_t)~SR_ZERO;
    if ((result & 0x80u) != 0u)
        cpu->sr |= SR_NEGATIVE;
    if (borrow != 0u)
        cpu->sr |= SR_CARRY | SR_EXTEND;
    return result;
}

/* Packed decimal destination + source + X, with flags as subtract_decimal
 * sets them and C and X as the decimal carry. */
static uint32_t add_decimal(qm_cpu *cpu, uint32_t destination, uint32_t source)
{
    unsigned extend = (cpu->sr & SR_EXTEND) != 0u;
    unsigned low = (destination & 15u) + (source & 15u) + extend;
    unsigned low_carry = low > 9u;
    low -= low_carry ? 10u : 0u;
    unsigned high = ((destination >> 4) & 15u) + ((source >> 4) & 15u) + low_carry;
    unsigned carry = high > 9u;
    high -= carry ? 10u : 0u;
    uint32_t result = ((high << 4) + low) & 0xffu;
    cpu->sr &= (uint16_t)~(SR_EXTEND | SR_NEGATIVE | SR_OVERFLOW | SR_CARRY);
    if (result != 0u)
        cpu->sr &= (uint16_t)~SR_ZERO;
    if ((result & 0x80u) != 0u)
        cpu->sr |= SR_NEGATIVE;
    if (carry != 0u) cpu->sr |= SR_CARRY | SR_EXTEND; /* mutate: decimal-carry */
    return result;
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

/* BTST tests a long in a data register and a byte elsewhere. The bit number
 * is a data register or a word after the opcode. */
static unsigned decode_bit_test(qm_cpu_instruction *in, uint16_t opcode, bool immediate)
{
    unsigned mode = source_mode(opcode);
    if (!allowed(mode, immediate ? DATA_MODES & ~MODE(EA_IMM) : DATA_MODES))
        return 0;
    unsigned size = mode == EA_DN ? 4 : 1;
    operands(in, OP_BTST, size, EA_NONE, (opcode >> 9) & 7u, mode, opcode & 7u);
    in->condition = immediate;
    in->words = (uint8_t)(in->words + immediate);
    if (mode == EA_DN)
        return immediate ? 10 : 6;
    if (mode == EA_IMM)
        return 10;
    return (immediate ? 8u : 4u) + ea_cycles(mode, size);
}

/* BCLR and BSET read and write the operand BTST only reads. On a data register
 * the tables print a maximum, two cycles lower for BSET than for BCLR. Bits 0
 * to 15 are taken to cost two cycles less; the manual does not say so. */
static unsigned decode_bit_write(qm_cpu *cpu, uint16_t opcode, operation op,
                                 bool immediate)
{
    qm_cpu_instruction *in = &cpu->step;
    unsigned mode = source_mode(opcode);
    if (!allowed(mode, DATA_ALTERABLE))
        return 0;
    unsigned size = mode == EA_DN ? 4 : 1;
    unsigned reg = (opcode >> 9) & 7u;
    operands(in, op, size, EA_NONE, reg, mode, opcode & 7u);
    in->condition = immediate;
    in->words = (uint8_t)(in->words + immediate);
    if (mode != EA_DN)
        return (immediate ? 12u : 8u) + ea_cycles(mode, size);
    uint32_t bit = cpu->data[reg];
    if (immediate) {
        uint16_t word;
        if (!fetch(cpu, cpu->pc + 2, 1, &word))
            return 0;
        bit = word;
    }
    unsigned low = (immediate ? 12u : 8u) - (op == OP_BSET ? 2u : 0u);
    return low + ((bit & 31u) < 16u ? 0u : 2u);
}

/* Line 0: immediate operations and BTST, BCLR and BSET. */
static unsigned decode_immediate(qm_cpu *cpu, uint16_t opcode)
{
    qm_cpu_instruction *in = &cpu->step;
    if (opcode == 0x003cu || opcode == 0x023cu) {
        operands(in, opcode == 0x003cu ? OP_ORI_CCR : OP_ANDI_CCR, 2,
                 EA_IMM, 0, EA_NONE, 0);
        return 20;
    }
    if ((opcode & 0xf1c0u) == 0x0100u)
        return decode_bit_test(in, opcode, false);
    if ((opcode & 0xffc0u) == 0x0800u)
        return decode_bit_test(in, opcode, true);
    if ((opcode & 0xf1c0u) == 0x0180u)
        return decode_bit_write(cpu, opcode, OP_BCLR, false);
    if ((opcode & 0xffc0u) == 0x0880u)
        return decode_bit_write(cpu, opcode, OP_BCLR, true);
    if ((opcode & 0xf1c0u) == 0x01c0u)
        return decode_bit_write(cpu, opcode, OP_BSET, false);
    if ((opcode & 0xffc0u) == 0x08c0u)
        return decode_bit_write(cpu, opcode, OP_BSET, true);

    operation op;
    switch (opcode >> 8) {
    case 0x00: op = OP_OR; break;
    case 0x02: op = OP_AND; break;
    case 0x04: op = OP_SUB; break;
    case 0x06: op = OP_ADD; break;
    case 0x0a: op = OP_EOR; break;
    case 0x0c: op = OP_CMP; break;
    default: return 0;
    }
    unsigned mode = source_mode(opcode);
    unsigned size_field = (opcode >> 6) & 3u;
    if (size_field == 3u || !allowed(mode, DATA_ALTERABLE))
        return 0;
    unsigned size = 1u << size_field;
    operands(in, op, size, EA_IMM, 0, mode, opcode & 7u);
    if (mode == EA_DN) {
        if (size != 4)
            return 8;
        return op == OP_CMP ? 14 : 16;
    }
    unsigned base = size == 4 ? 20 : 12;
    if (op == OP_CMP)
        base = size == 4 ? 12 : 8;
    return base + ea_cycles(mode, size);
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

/* One operand that is read and then written: CLR, NEG, NOT, Scc and MOVE from
 * SR. */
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
    if ((opcode & 0xff00u) == 0x4400u && size_field != 3u)
        return decode_single(in, opcode, OP_NEG, 1u << size_field);
    if ((opcode & 0xff00u) == 0x4600u && size_field != 3u)
        return decode_single(in, opcode, OP_NOT, 1u << size_field);
    if ((opcode & 0xff00u) == 0x4a00u && size_field != 3u) { /* TST */
        unsigned size = 1u << size_field;
        if (!allowed(mode, DATA_ALTERABLE))
            return 0;
        operands(in, OP_TST, size, mode, opcode & 7u, EA_NONE, 0);
        return 4u + ea_cycles(mode, size);
    }
    if ((opcode & 0xfff8u) == 0x4840u || (opcode & 0xffb8u) == 0x4880u) {
        bool swap = (opcode & 0x0080u) == 0u;
        operands(in, swap ? OP_SWAP : OP_EXT, (opcode & 0x0040u) != 0u ? 4 : 2,
                 EA_NONE, 0, EA_DN, opcode & 7u);
        return 4;
    }
    if ((opcode & 0xffc0u) == 0x4840u)
        return decode_control(in, opcode, OP_PEA);
    if ((opcode & 0xfb80u) == 0x4880u)
        return decode_movem(cpu, opcode);
    return 0;
}

/* ADDQ and SUBQ. A zero data field means eight. */
static unsigned decode_add_quick(qm_cpu_instruction *in, uint16_t opcode)
{
    unsigned mode = source_mode(opcode);
    unsigned size = 1u << ((opcode >> 6) & 3u);
    if (!allowed(mode, size == 1 ? DATA_ALTERABLE : ALTERABLE_MODES))
        return 0;
    bool subtracting = (opcode & 0x0100u) != 0u;
    /* On an address register the operation is long and sets no flags. */
    operation op = mode == EA_AN ? (subtracting ? OP_SUBA : OP_ADDA)
                                 : (subtracting ? OP_SUB : OP_ADD);
    if (mode == EA_AN)
        size = 4;
    operands(in, op, size, EA_QUICK, 0, mode, opcode & 7u);
    unsigned data = (opcode >> 9) & 7u;
    in->quick = data != 0u ? data : 8u;
    if (mode == EA_AN)
        return 8;
    if (mode == EA_DN)
        return size == 4 ? 8 : 4;
    return (size == 4 ? 12u : 8u) + ea_cycles(mode, size);
}

/* Line 5: ADDQ, SUBQ, Scc and DBcc. */
static unsigned decode_quick(qm_cpu *cpu, uint16_t opcode)
{
    qm_cpu_instruction *in = &cpu->step;
    unsigned condition = (opcode >> 8) & 15u;
    if (((opcode >> 6) & 3u) != 3u)
        return decode_add_quick(in, opcode);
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

/* CMPA, ADDA and SUBA: a word source is sign-extended to the long target. */
static unsigned decode_address(qm_cpu_instruction *in, uint16_t opcode)
{
    unsigned line = opcode >> 12;
    unsigned size = (opcode & 0x0100u) != 0u ? 4 : 2;
    unsigned mode = source_mode(opcode);
    if (!allowed(mode, ALL_MODES))
        return 0;
    operation op = line == 0xbu ? OP_CMPA : line == 0x9u ? OP_SUBA : OP_ADDA;
    operands(in, op, size, mode, opcode & 7u, EA_AN, (opcode >> 9) & 7u);
    unsigned base = 8;
    if (op == OP_CMPA)
        base = 6;
    else if (size == 4 && mode != EA_DN && mode != EA_AN && mode != EA_IMM)
        base = 6;
    return base + ea_cycles(mode, size);
}

/* ABCD and SBCD: between data registers, or between bytes by predecrement. */
static unsigned decode_decimal(qm_cpu_instruction *in, uint16_t opcode, operation op)
{
    unsigned mode = (opcode & 0x0008u) != 0u ? EA_PREDEC : EA_DN;
    operands(in, op, 1, mode, opcode & 7u, mode, (opcode >> 9) & 7u);
    return mode == EA_DN ? 6 : 18;
}

/* EXG swaps two data registers, two address registers, or one of each. */
static unsigned decode_exchange(qm_cpu_instruction *in, uint16_t opcode)
{
    unsigned opmode = (opcode >> 3) & 31u;
    operands(in, OP_EXG, 4, opmode == 9u ? EA_AN : EA_DN, (opcode >> 9) & 7u,
             opmode == 8u ? EA_DN : EA_AN, opcode & 7u);
    return 6;
}

/* Lines 8, 9, B, C and D: OR, SUB, CMP and EOR, AND, and ADD between a data
 * register and an effective address. */
static unsigned decode_binary(qm_cpu_instruction *in, uint16_t opcode)
{
    unsigned line = opcode >> 12;
    unsigned opmode = (opcode >> 6) & 7u;
    unsigned mode = source_mode(opcode);
    unsigned reg = opcode & 7u, data = (opcode >> 9) & 7u;
    bool logical = line == 0x8u || line == 0xcu;
    /* SBCD and ABCD take the register modes that OR and AND Dn,<ea> cannot. */
    if ((opcode & 0xf1f0u) == 0x8100u)
        return decode_decimal(in, opcode, OP_SBCD);
    if ((opcode & 0xf1f0u) == 0xc100u)
        return decode_decimal(in, opcode, OP_ABCD);
    /* EXG takes three register forms that AND Dn,<ea> cannot. */
    unsigned exchange = opcode & 0xf1f8u;
    if (exchange == 0xc140u || exchange == 0xc148u || exchange == 0xc188u)
        return decode_exchange(in, opcode);
    if ((opmode & 3u) == 3u) /* Multiply and divide are not accepted. */
        return logical ? 0 : decode_address(in, opcode);

    operation op = line == 0x8u ? OP_OR : line == 0x9u ? OP_SUB
                 : line == 0xbu ? OP_CMP : line == 0xcu ? OP_AND : OP_ADD;
    unsigned size = 1u << (opmode & 3u);
    /* ADDX and SUBX share the ADD and SUB lines. Opmode 4-6 with a data
     * register or an address register names the extended form: the register
     * pair carries X, and the address-register encoding predecrements both
     * addresses. Mode 100 is the ordinary ADD/SUB to -(An). */
    if ((line == 0x9u || line == 0xdu) && opmode >= 4u &&
        (mode == EA_DN || mode == EA_AN)) {
        operation extended = line == 0xdu ? OP_ADDX : OP_SUBX;
        if (mode == EA_DN) {
            operands(in, extended, size, EA_DN, reg, EA_DN, data);
            return size == 4 ? 8 : 4;
        }
        operands(in, extended, size, EA_PREDEC, reg, EA_PREDEC, data);
        return size == 4 ? 30 : 18;
    }
    if (opmode < 4u) { /* <ea>,Dn */
        unsigned modes = logical || size == 1 ? DATA_MODES : ALL_MODES;
        if (!allowed(mode, modes))
            return 0;
        operands(in, op, size, mode, reg, EA_DN, data);
        unsigned base = 4;
        if (size == 4)
            base = op != OP_CMP && (mode == EA_DN || mode == EA_AN || mode == EA_IMM) ? 8 : 6;
        return base + ea_cycles(mode, size);
    }
    /* Dn,<ea>. Only EOR takes a data register here; the other register forms
     * are different instructions that are not accepted. */
    unsigned modes = line == 0xbu ? DATA_ALTERABLE : DATA_ALTERABLE & ~MODE(EA_DN);
    if (!allowed(mode, modes))
        return 0;
    operands(in, line == 0xbu ? OP_EOR : op, size, EA_DN, data, mode, reg);
    if (mode == EA_DN)
        return size == 4 ? 8 : 4;
    return (size == 4 ? 12u : 8u) + ea_cycles(mode, size);
}

/* Arithmetic and logical shifts and both rotates, on a data register or one bit
 * of a word. */
static unsigned decode_shift(qm_cpu *cpu, uint16_t opcode)
{
    qm_cpu_instruction *in = &cpu->step;
    bool memory = (opcode & 0x00c0u) == 0x00c0u;
    unsigned type = memory ? (opcode >> 9) & 7u : (opcode >> 3) & 3u;
    bool left = (opcode & 0x0100u) != 0u;
    if (type > SHIFT_ROTATE) /* A memory form with bit 11 set. */
        return 0;
    unsigned field = (opcode >> 9) & 7u;
    unsigned size, count, cycles;
    if (memory) {
        unsigned mode = source_mode(opcode);
        if (!allowed(mode, DATA_ALTERABLE & ~MODE(EA_DN)))
            return 0;
        size = 2;
        count = 1;
        operands(in, OP_SHIFT, size, EA_NONE, 0, mode, opcode & 7u);
        cycles = 8u + ea_cycles(mode, size);
    } else {
        size = 1u << ((opcode >> 6) & 3u);
        count = (opcode & 0x0020u) != 0u ? cpu->data[field] & 63u
              : field != 0u ? field : 8u;
        operands(in, OP_SHIFT, size, EA_NONE, 0, EA_DN, opcode & 7u);
        cycles = (size == 4 ? 8u : 6u) + 2u * count;
    }
    in->condition = (uint8_t)(type | (left ? SHIFT_LEFT : 0u));
    in->quick = count;
    return cycles;
}

/* Returns 0 for an encoding that is not accepted or a failed fetch. */
static unsigned decode_instruction(qm_cpu *cpu, uint16_t opcode)
{
    qm_cpu_instruction *in = &cpu->step;
    switch (opcode >> 12) {
    case 0x0:
        return decode_immediate(cpu, opcode);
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
    case 0x8:
    case 0x9:
    case 0xb:
    case 0xc:
    case 0xd:
        return decode_binary(in, opcode);
    case 0xe:
        return decode_shift(cpu, opcode);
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
        cpu->sr = (uint16_t)((cpu->sr & ~(uint32_t)SR_CCR) | (value & SR_CCR));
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
    case OP_BTST:
    case OP_BCLR:
    case OP_BSET: {
        uint32_t bit = in->condition != 0 ? next_word(ext) : cpu->data[in->source_reg];
        operand tested = resolve(cpu, in->target, in->target_reg, size, ext);
        if (!load(cpu, tested, size, &old))
            return false;
        uint32_t mask = UINT32_C(1) << (bit & (8u * size - 1u));
        uint16_t before = cpu->sr;
        cpu->sr &= (uint16_t)~SR_ZERO;
        if ((old & mask) == 0u)
            cpu->sr |= SR_ZERO;
        uint32_t changed = in->operation == OP_BSET ? old | mask : old & ~mask;
        if (in->operation != OP_BTST && !store(cpu, tested, size, changed)) {
            cpu->sr = before; /* A failed write changes no flags. */
            return false;
        }
        complete(cpu, tested, size);
        return true;
    }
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
    case OP_NOT:
    case OP_NEG:
    case OP_AND:
    case OP_OR:
    case OP_EOR:
    case OP_ADD:
    case OP_SUB:
    case OP_ADDX:
    case OP_SUBX:
    case OP_ABCD:
    case OP_SBCD:
    case OP_SHIFT:
        if (!load(cpu, target, size, &old))
            return false;
        if (in->operation == OP_ADD) {
            value = add(cpu, old, value, size);
        } else if (in->operation == OP_SUB) {
            value = subtract(cpu, old, value, size);
        } else if (in->operation == OP_ADDX) {
            value = add_extended(cpu, old, value, size);
        } else if (in->operation == OP_SUBX) {
            value = subtract_extended(cpu, old, value, size);
        } else if (in->operation == OP_NEG) {
            value = subtract(cpu, 0, old, size);
        } else if (in->operation == OP_ABCD) {
            value = add_decimal(cpu, old, value);
        } else if (in->operation == OP_SBCD) {
            value = subtract_decimal(cpu, old, value);
        } else if (in->operation == OP_SHIFT) {
            value = shift(cpu, old, size, in->condition, in->quick);
        } else {
            if (in->operation == OP_NOT)
                value = ~old;
            else if (in->operation == OP_AND)
                value &= old;
            else if (in->operation == OP_OR)
                value |= old;
            else
                value ^= old;
            logic_flags(cpu, value, size);
        }
        break;
    case OP_CMP:
        if (!load(cpu, target, size, &old))
            return false;
        compare(cpu, old, value, size);
        complete(cpu, target, size);
        return true;
    case OP_CMPA:
        compare(cpu, cpu->address[in->target_reg], sign_extend(value, size), 4);
        return true;
    case OP_ADDA:
        value = cpu->address[in->target_reg] + sign_extend(value, size);
        size = 4;
        break;
    case OP_SUBA:
        value = cpu->address[in->target_reg] - sign_extend(value, size);
        size = 4;
        break;
    case OP_SWAP:
        value = (cpu->data[in->target_reg] << 16) | (cpu->data[in->target_reg] >> 16);
        logic_flags(cpu, value, size);
        break;
    case OP_EXT:
        value = sign_extend(cpu->data[in->target_reg], size / 2u);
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
    ++cpu->instructions;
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
    case OP_EXG: {
        uint32_t *first = in->source == EA_AN ? &cpu->address[in->source_reg]
                                              : &cpu->data[in->source_reg];
        uint32_t *second = in->target == EA_AN ? &cpu->address[in->target_reg]
                                               : &cpu->data[in->target_reg];
        uint32_t held = *first;
        *first = *second;
        *second = held;
        cpu->pc = next;
        break;
    }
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
    case OP_NOT:
    case OP_NEG:
    case OP_AND:
    case OP_OR:
    case OP_EOR:
    case OP_ADD:
    case OP_SUB:
    case OP_ADDX:
    case OP_SUBX:
    case OP_CMP:
    case OP_ADDA:
    case OP_SUBA:
    case OP_CMPA:
    case OP_BTST:
    case OP_BCLR:
    case OP_BSET:
    case OP_ABCD:
    case OP_SBCD:
    case OP_SHIFT:
    case OP_SWAP:
    case OP_EXT:
        if (operate(cpu, &ext))
            cpu->pc = next;
        break;
    }
}
