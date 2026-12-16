/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_internal.h"
#include "qm_video.h"

#include <stdlib.h>
#include <string.h>

#define ADDRESS_MASK UINT32_C(0x00ffffff)
#define WORK_RAM_BASE UINT32_C(0x00ff0000)

enum {
    WORK_RAM_BYTES = 65536,
    MAIN_CLOCK = 10000000,
    PIXEL_CLOCK = 8000000,
    PIXELS_PER_LINE = 512,
    LINES_PER_FRAME = 262,
    FIRST_VBLANK_LINE = 240,
    CYCLES_PER_LINE = (uint64_t)PIXELS_PER_LINE * MAIN_CLOCK / PIXEL_CLOCK,
    CYCLES_PER_FRAME = CYCLES_PER_LINE * LINES_PER_FRAME,
    FIRST_VBLANK = CYCLES_PER_LINE * FIRST_VBLANK_LINE,
    IRQ_LEVEL = 2,
    IRQ_VECTOR_ADDRESS = (24 + IRQ_LEVEL) * 4,
    SR_SUPERVISOR = 0x2000,
    SR_TRACE = 0x8000,
    SR_IRQ_MASK = 0x0700,
    SR_NEGATIVE = 0x0008,
    SR_ZERO = 0x0004,
    SR_OVERFLOW = 0x0002,
    SR_CARRY = 0x0001,
    SR_NZVC = 0x000f
};

typedef enum {
    STEP_NONE,
    STEP_ADVANCE,
    STEP_STOP,
    STEP_CLEAR_BYTE_SHORT,
    STEP_CLEAR_BYTE_LONG,
    STEP_MOVE_IMMEDIATE_BYTE,
    STEP_MOVE_IMMEDIATE_WORD,
    STEP_MOVE_WORD_D0,
    STEP_AND_WORD_D0,
    STEP_COMPARE_IMMEDIATE_WORD,
    STEP_TEST_WORD,
    STEP_BRANCH,
    STEP_LEA_PC,
    STEP_LEA_ABSOLUTE,
    STEP_LEA_DISPLACEMENT,
    STEP_MOVE_QUICK,
    STEP_MOVE_WORD_REGISTER,
    STEP_MOVE_WORD_POSTINCREMENT,
    STEP_MOVE_LONG_POSTINCREMENT,
    STEP_MOVEM_LOAD_PC,
    STEP_MOVEM_STORE_INDIRECT,
    STEP_COMPARE_ADDRESS_LONG,
    STEP_DBRA,
    STEP_JUMP_INDIRECT,
    STEP_RTE,
    STEP_IRQ
} step_kind;

struct qm_machine {
    qm_cartridge *cart;
    qm_video video;
    qm_sound sound;
    uint8_t ram[WORK_RAM_BYTES];
    uint32_t pc;
    uint32_t address[8];
    uint32_t data[8];
    uint32_t buttons;
    uint16_t sr;
    uint16_t opcode;
    uint64_t cycles;
    uint64_t next_vblank;
    unsigned step_cycles_left;
    step_kind step;
    qm_fault fault;
    qm_cps_b_read cps_b_read;
    bool loaded;
    bool reset;
    bool stopped;
    bool pending_irq;
    bool vblank_scheduled;
};

static uint16_t read_be16(const uint8_t *bytes)
{
    return (uint16_t)(((uint16_t)bytes[0] << 8) | bytes[1]);
}

static uint32_t read_be32(const uint8_t *bytes)
{
    return ((uint32_t)read_be16(bytes) << 16) | read_be16(bytes + 2);
}

static void write_be16(uint8_t *bytes, uint16_t word)
{
    bytes[0] = (uint8_t)(word >> 8);
    bytes[1] = (uint8_t)word;
}

static void stop(qm_machine *machine, qm_fault_kind fault, uint32_t address)
{
    machine->fault = (qm_fault){fault, machine->cycles, machine->pc, address, machine->opcode};
}

static uint8_t *work_ram(qm_machine *machine, uint32_t address, uint32_t count)
{
    address &= ADDRESS_MASK;
    if (address < WORK_RAM_BASE || count > WORK_RAM_BYTES - (address - WORK_RAM_BASE))
        return NULL;
    return machine->ram + (address - WORK_RAM_BASE);
}

static const uint8_t *read_bus(qm_machine *machine, uint32_t address, uint32_t count)
{
    address &= ADDRESS_MASK;
    if ((address & 1u) != 0u) {
        stop(machine, QM_FAULT_ALIGNMENT, address);
        return NULL;
    }
    uint32_t program_size = machine->cart->program_size;
    if (address < program_size && count <= program_size - address)
        return machine->cart->program + address;
    const uint8_t *mapped = work_ram(machine, address, count);
    if (!mapped)
        stop(machine, QM_FAULT_BUS, address);
    return mapped;
}

static bool valid_code_address(qm_machine *machine, uint32_t address, qm_fault_kind kind)
{
    if ((address & 1u) != 0u) {
        stop(machine, QM_FAULT_ALIGNMENT, address & ADDRESS_MASK);
        return false;
    }
    if ((address & ADDRESS_MASK) >= machine->cart->program_size) {
        stop(machine, kind, address & ADDRESS_MASK);
        return false;
    }
    return true;
}

qm_machine *qm_machine_create(void)
{
    return calloc(1, sizeof(qm_machine));
}

void qm_machine_destroy(qm_machine *machine)
{
    if (machine)
        free(machine->cart);
    free(machine);
}

void qm_machine_install_cart(qm_machine *machine, qm_cartridge *cart)
{
    free(machine->cart);
    machine->cart = cart;
    machine->loaded = true;
    machine->reset = false;
    machine->cycles = 0;
    machine->fault = (qm_fault){0};
    machine->cps_b_read = (qm_cps_b_read){0};
}

const qm_cartridge *qm_machine_cartridge(const qm_machine *machine)
{
    return machine->cart;
}

const qm_video *qm_machine_video(const qm_machine *machine)
{
    return &machine->video;
}

qm_load_result qm_machine_load(qm_machine *machine, const void *data, size_t length)
{
    if (!machine || !data)
        return QM_LOAD_ARGUMENT;
    qm_load_result result = qm_media_decode(NULL, data, length);
    if (result != QM_LOAD_OK)
        return result;
    qm_cartridge *cart = malloc(sizeof(*cart));
    if (!cart)
        return QM_LOAD_MEMORY;
    result = qm_media_decode(cart, data, length);
    if (result != QM_LOAD_OK) {
        free(cart);
        return result;
    }
    qm_machine_install_cart(machine, cart);
    return QM_LOAD_OK;
}

bool qm_machine_reset(qm_machine *machine)
{
    if (!machine || !machine->loaded)
        return false;
    machine->reset = true;
    machine->cycles = 0;
    machine->pc = 0;
    memset(machine->address, 0, sizeof(machine->address));
    memset(machine->data, 0, sizeof(machine->data));
    machine->opcode = 0;
    machine->buttons = 0;
    machine->sr = 0x2700;
    machine->fault = (qm_fault){0};
    machine->cps_b_read = (qm_cps_b_read){0};
    machine->pending_irq = false;
    machine->stopped = false;
    machine->next_vblank = FIRST_VBLANK;
    machine->vblank_scheduled = true;
    machine->step = STEP_NONE;
    machine->step_cycles_left = 0;
    memset(machine->ram, 0, sizeof(machine->ram));
    if (machine->cart->interactive || machine->cart->cps_startup)
        memset(&machine->video, 0, sizeof(machine->video));
    if (machine->cart->interactive)
        memset(&machine->sound, 0, sizeof(machine->sound));

    const uint8_t *vectors = read_bus(machine, 0, 8);
    if (!vectors)
        return false;
    uint32_t sp = read_be32(vectors);
    uint32_t pc = read_be32(vectors + 4);
    if ((sp & 1u) != 0u) {
        stop(machine, QM_FAULT_ALIGNMENT, sp & ADDRESS_MASK);
        return false;
    }
    if (!valid_code_address(machine, pc, QM_FAULT_VECTOR))
        return false;
    machine->address[7] = sp;
    machine->pc = pc & ADDRESS_MASK;
    return true;
}

bool qm_machine_read_word(const qm_machine *machine, uint32_t address, uint16_t *word)
{
    if (!machine || !machine->reset || !word || (address & 1u) != 0u ||
        address < WORK_RAM_BASE || address >= ADDRESS_MASK)
        return false;
    *word = read_be16(machine->ram + (address - WORK_RAM_BASE));
    return true;
}

qm_cpu_state qm_machine_cpu_state(const qm_machine *machine)
{
    qm_cpu_state state = {.pc = machine->pc, .sr = machine->sr};
    memcpy(state.address, machine->address, sizeof(state.address));
    memcpy(state.data, machine->data, sizeof(state.data));
    return state;
}

qm_cps_b_read qm_machine_cps_b_read(const qm_machine *machine)
{
    return machine->cps_b_read;
}

static bool supported_status(qm_machine *machine, uint16_t sr)
{
    if ((sr & (SR_SUPERVISOR | SR_TRACE)) == SR_SUPERVISOR)
        return true;
    stop(machine, QM_FAULT_CPU_STATE, machine->pc);
    return false;
}

static void enter_irq(qm_machine *machine)
{
    const uint8_t *vector = read_bus(machine, IRQ_VECTOR_ADDRESS, 4);
    if (!vector)
        return;
    uint32_t pc = read_be32(vector);
    if (!valid_code_address(machine, pc, QM_FAULT_VECTOR))
        return;
    uint32_t sp = machine->address[7] - 6u;
    uint8_t *frame = work_ram(machine, sp, 6);
    if (!frame) {
        stop(machine, QM_FAULT_FRAME, sp & ADDRESS_MASK);
        return;
    }
    write_be16(frame, machine->sr);
    write_be16(frame + 2, (uint16_t)(machine->pc >> 16));
    write_be16(frame + 4, (uint16_t)machine->pc);
    machine->address[7] = sp;
    machine->pc = pc & ADDRESS_MASK;
    machine->sr = (uint16_t)((machine->sr & (uint16_t)~SR_IRQ_MASK) | (IRQ_LEVEL << 8));
    machine->stopped = false;
}

static void return_from_exception(qm_machine *machine)
{
    const uint8_t *frame = work_ram(machine, machine->address[7], 6);
    if (!frame) {
        stop(machine, QM_FAULT_FRAME, machine->address[7] & ADDRESS_MASK);
        return;
    }
    uint16_t sr = read_be16(frame);
    uint32_t pc = read_be32(frame + 2);
    if (!supported_status(machine, sr) || !valid_code_address(machine, pc, QM_FAULT_FRAME))
        return;
    machine->address[7] += 6;
    machine->sr = sr;
    machine->pc = pc & ADDRESS_MASK;
}

static void word_flags(qm_machine *machine, uint16_t value)
{
    machine->sr &= (uint16_t)~SR_NZVC;
    if (value == 0)
        machine->sr |= SR_ZERO;
    else if ((value & 0x8000u) != 0u)
        machine->sr |= SR_NEGATIVE;
}

static bool read_data_word(qm_machine *machine, uint32_t address, uint16_t *value)
{
    address &= ADDRESS_MASK;
    if (machine->cart->cps_b_04 && address == 0x800160u) {
        /* CPS-B-04 exposes a fixed identification word. */
        *value = 0x0004;
        machine->cps_b_read = (qm_cps_b_read){
            machine->cps_b_read.count + 1, machine->pc, address, *value
        };
        return true;
    }
    if (machine->cart->interactive && address == 0x800000) {
        *value = (uint16_t)~(machine->buttons & 0x7f7fu);
        return true;
    }
    if (machine->cart->interactive && address == 0x800018) {
        unsigned system = 0xffu;
        if ((machine->buttons & QM_P1_COIN) != 0u)
            system &= ~0x01u;
        if ((machine->buttons & QM_P2_COIN) != 0u)
            system &= ~0x02u;
        if ((machine->buttons & QM_SERVICE) != 0u)
            system &= ~0x04u;
        if ((machine->buttons & QM_P1_START) != 0u)
            system &= ~0x10u;
        if ((machine->buttons & QM_P2_START) != 0u)
            system &= ~0x20u;
        *value = (uint16_t)((system << 8) | 0xffu);
        return true;
    }
    const uint8_t *bytes = read_bus(machine, address, 2);
    if (!bytes)
        return false;
    *value = read_be16(bytes);
    return true;
}

static bool store_data_word(qm_machine *machine, uint32_t address, uint16_t value)
{
    address &= ADDRESS_MASK;
    if ((address & 1u) != 0u) {
        stop(machine, QM_FAULT_ALIGNMENT, address);
        return false;
    }
    uint8_t *dest = work_ram(machine, address, 2);
    if (dest) {
        write_be16(dest, value);
    } else if (machine->cart->interactive && address == 0x800180) {
        qm_sound_command(&machine->sound, (uint8_t)value);
    } else if ((!machine->cart->interactive && !machine->cart->cps_startup) ||
               !qm_video_write(&machine->video, address, value)) {
        stop(machine, QM_FAULT_BUS, address);
        return false;
    }
    return true;
}

static void immediate_word_store(qm_machine *machine)
{
    const uint8_t *operands = read_bus(machine, machine->pc + 2, 6);
    if (!operands)
        return;
    uint16_t value = read_be16(operands);
    if (store_data_word(machine, read_be32(operands + 2), value)) {
        word_flags(machine, value);
        machine->pc += 8;
    }
}

static void absolute_byte_store(qm_machine *machine, uint32_t address,
                                uint8_t value, uint32_t instruction_size)
{
    address &= ADDRESS_MASK;
    uint8_t *dest = work_ram(machine, address, 1);
    if (dest) {
        *dest = value;
    } else if (machine->cart->cps_startup && address >= 0x800030 && address <= 0x800037 &&
               machine->step == STEP_MOVE_IMMEDIATE_BYTE) {
        /* Coin outputs are cabinet bookkeeping and have no guest readback. */
    } else if ((!machine->cart->interactive && !machine->cart->cps_startup) ||
               !qm_video_write_ram_byte(&machine->video, address, value)) {
        stop(machine, QM_FAULT_BUS, address);
        return;
    }
    /* Update N from the byte's sign while preserving the extend flag. */
    word_flags(machine, (uint16_t)((uint16_t)value << 8));
    machine->pc += instruction_size;
}

static bool branch_taken(const qm_machine *machine)
{
    bool zero = (machine->sr & SR_ZERO) != 0;
    bool carry = (machine->sr & SR_CARRY) != 0;
    unsigned condition = (machine->opcode >> 8) & 15u;
    return condition == 0 || (condition == 3 && (carry || zero)) ||
           (condition == 6 && !zero) || (condition == 7 && zero);
}

static void word_branch(qm_machine *machine)
{
    unsigned raw = machine->opcode & 255u;
    unsigned size = 2;
    int displacement;
    if (raw == 0) {
        const uint8_t *argument = read_bus(machine, machine->pc + 2, 2);
        if (!argument)
            return;
        raw = read_be16(argument);
        displacement = raw < 0x8000 ? (int)raw : (int)raw - 65536;
        size = 4;
    } else {
        displacement = raw < 128 ? (int)raw : (int)raw - 256;
    }
    if (branch_taken(machine)) {
        uint32_t target = (machine->pc + 2 + (uint32_t)displacement) & ADDRESS_MASK;
        if (valid_code_address(machine, target, QM_FAULT_BUS))
            machine->pc = target;
    } else {
        machine->pc += size;
    }
}

static uint32_t sign_extend_word(uint16_t value)
{
    return (uint32_t)value - ((value & 0x8000u) != 0u ? UINT32_C(0x10000) : 0u);
}

static void set_data_low_word(qm_machine *machine, unsigned reg, uint16_t value)
{
    machine->data[reg] = (machine->data[reg] & UINT32_C(0xffff0000)) | value;
}

static void load_effective_address(qm_machine *machine)
{
    unsigned reg = (machine->opcode >> 9) & 7u;
    unsigned length = machine->step == STEP_LEA_ABSOLUTE ? 4u : 2u;
    const uint8_t *operand = read_bus(machine, machine->pc + 2, length);
    if (!operand)
        return;
    if (machine->step == STEP_LEA_ABSOLUTE) {
        machine->address[reg] = read_be32(operand);
    } else {
        uint32_t base = machine->step == STEP_LEA_PC ? machine->pc + 2
                                                    : machine->address[machine->opcode & 7u];
        machine->address[reg] = base + sign_extend_word(read_be16(operand));
    }
    machine->pc += 2 + length;
}

static bool store_data_long(qm_machine *machine, uint32_t address, uint32_t value)
{
    return store_data_word(machine, address, (uint16_t)(value >> 16)) &&
           store_data_word(machine, address + 2, (uint16_t)value);
}

static void move_long_postincrement(qm_machine *machine)
{
    unsigned destination = (machine->opcode >> 9) & 7u;
    uint32_t address = machine->address[destination];
    uint32_t value = machine->data[machine->opcode & 7u];
    if (store_data_long(machine, address, value)) {
        machine->address[destination] += 4;
        /* The long move uses both words for Z and the top bit for N. */
        uint16_t flags_value = (uint16_t)((value >> 16) | ((value & 0xffffu) != 0u));
        word_flags(machine, flags_value);
        machine->pc += 2;
    }
}

static void move_multiple_long(qm_machine *machine)
{
    bool load = machine->step == STEP_MOVEM_LOAD_PC;
    unsigned length = load ? 6u : 4u;
    const uint8_t *operands = read_bus(machine, machine->pc + 2, length - 2);
    if (!operands)
        return;
    uint16_t mask = read_be16(operands);
    /* The PC base is the effective address extension, after the mask. */
    uint32_t address = load ? machine->pc + 4 + sign_extend_word(read_be16(operands + 2))
                            : machine->address[machine->opcode & 7u];
    for (unsigned index = 0; index < 16; ++index, mask >>= 1) {
        if ((mask & 1u) == 0)
            continue;
        uint32_t *reg = index < 8 ? &machine->data[index] : &machine->address[index - 8];
        if (load) {
            uint16_t high, low;
            if (!read_data_word(machine, address, &high) ||
                !read_data_word(machine, address + 2, &low))
                return;
            *reg = ((uint32_t)high << 16) | low;
        } else if (!store_data_long(machine, address, *reg)) {
            return;
        }
        address += 4;
    }
    machine->pc += length;
}

static void compare_flags(qm_machine *machine, uint32_t destination, uint32_t source,
                          uint32_t sign_bit)
{
    uint32_t difference = destination - source;
    machine->sr &= (uint16_t)~SR_NZVC;
    if ((difference & sign_bit) != 0u)
        machine->sr |= SR_NEGATIVE;
    if (difference == 0u)
        machine->sr |= SR_ZERO;
    if (((destination ^ source) & (destination ^ difference) & sign_bit) != 0u)
        machine->sr |= SR_OVERFLOW;
    if (destination < source)
        machine->sr |= SR_CARRY;
}

static void decrement_and_branch(qm_machine *machine)
{
    const uint8_t *operand = read_bus(machine, machine->pc + 2, 2);
    if (!operand)
        return;
    unsigned reg = machine->opcode & 7u;
    uint16_t count = (uint16_t)(machine->data[reg] - 1u);
    set_data_low_word(machine, reg, count);
    if (count == UINT16_MAX) {
        machine->pc += 4;
    } else {
        uint32_t target = (machine->pc + 2 + sign_extend_word(read_be16(operand))) & ADDRESS_MASK;
        if (valid_code_address(machine, target, QM_FAULT_BUS))
            machine->pc = target;
    }
}

static void finish_step(qm_machine *machine)
{
    switch (machine->step) {
    case STEP_ADVANCE:
        machine->pc += 2;
        break;
    case STEP_STOP: {
        const uint8_t *operand = read_bus(machine, machine->pc + 2, 2);
        if (operand && supported_status(machine, read_be16(operand))) {
            machine->sr = read_be16(operand);
            machine->pc += 4;
            machine->stopped = true;
        }
        break;
    }
    case STEP_CLEAR_BYTE_SHORT: {
        const uint8_t *operand = read_bus(machine, machine->pc + 2, 2);
        if (operand) {
            uint32_t address = read_be16(operand);
            if (address >= 0x8000u)
                address |= 0xff0000u;
            absolute_byte_store(machine, address, 0, 4);
        }
        break;
    }
    case STEP_CLEAR_BYTE_LONG: {
        const uint8_t *operand = read_bus(machine, machine->pc + 2, 4);
        if (operand)
            absolute_byte_store(machine, read_be32(operand), 0, 6);
        break;
    }
    case STEP_MOVE_IMMEDIATE_BYTE: {
        const uint8_t *operands = read_bus(machine, machine->pc + 2, 6);
        if (operands)
            absolute_byte_store(machine, read_be32(operands + 2), operands[1], 8);
        break;
    }
    case STEP_MOVE_IMMEDIATE_WORD:
        immediate_word_store(machine);
        break;
    case STEP_MOVE_WORD_D0:
    case STEP_TEST_WORD: {
        const uint8_t *operand = read_bus(machine, machine->pc + 2, 4);
        uint16_t value;
        if (operand && read_data_word(machine, read_be32(operand), &value)) {
            if (machine->step == STEP_MOVE_WORD_D0)
                set_data_low_word(machine, 0, value);
            word_flags(machine, value);
            machine->pc += 6;
        }
        break;
    }
    case STEP_AND_WORD_D0: {
        const uint8_t *operand = read_bus(machine, machine->pc + 2, 2);
        if (operand) {
            uint16_t value = (uint16_t)machine->data[0] & read_be16(operand);
            set_data_low_word(machine, 0, value);
            word_flags(machine, value);
            machine->pc += 4;
        }
        break;
    }
    case STEP_COMPARE_IMMEDIATE_WORD: {
        const uint8_t *operand = read_bus(machine, machine->pc + 2, 2);
        if (operand) {
            unsigned reg = machine->opcode & 7u;
            compare_flags(machine, (uint16_t)machine->data[reg], read_be16(operand), 0x8000u);
            machine->pc += 4;
        }
        break;
    }
    case STEP_BRANCH:
        word_branch(machine);
        break;
    case STEP_LEA_PC:
    case STEP_LEA_ABSOLUTE:
    case STEP_LEA_DISPLACEMENT:
        load_effective_address(machine);
        break;
    case STEP_MOVE_QUICK: {
        unsigned reg = (machine->opcode >> 9) & 7u;
        uint32_t value = machine->opcode & 0xffu;
        if ((value & 0x80u) != 0u)
            value -= 0x100u;
        machine->data[reg] = value;
        word_flags(machine, (uint16_t)value);
        machine->pc += 2;
        break;
    }
    case STEP_MOVE_WORD_REGISTER: {
        const uint8_t *operand = read_bus(machine, machine->pc + 2, 2);
        if (operand) {
            uint16_t value = read_be16(operand);
            set_data_low_word(machine, (machine->opcode >> 9) & 7u, value);
            word_flags(machine, value);
            machine->pc += 4;
        }
        break;
    }
    case STEP_MOVE_WORD_POSTINCREMENT: {
        unsigned destination = (machine->opcode >> 9) & 7u;
        uint16_t value = (uint16_t)machine->data[machine->opcode & 7u];
        if (store_data_word(machine, machine->address[destination], value)) {
            machine->address[destination] += 2;
            word_flags(machine, value);
            machine->pc += 2;
        }
        break;
    }
    case STEP_MOVE_LONG_POSTINCREMENT:
        move_long_postincrement(machine);
        break;
    case STEP_MOVEM_LOAD_PC:
    case STEP_MOVEM_STORE_INDIRECT:
        move_multiple_long(machine);
        break;
    case STEP_COMPARE_ADDRESS_LONG:
        compare_flags(machine, machine->address[(machine->opcode >> 9) & 7u],
                      machine->address[machine->opcode & 7u], UINT32_C(0x80000000));
        machine->pc += 2;
        break;
    case STEP_DBRA:
        decrement_and_branch(machine);
        break;
    case STEP_JUMP_INDIRECT: {
        uint32_t target = machine->address[machine->opcode & 7u] & ADDRESS_MASK;
        if (valid_code_address(machine, target, QM_FAULT_BUS))
            machine->pc = target;
        break;
    }
    case STEP_RTE:
        return_from_exception(machine);
        break;
    case STEP_IRQ:
        enter_irq(machine);
        break;
    case STEP_NONE:
        break;
    }
    machine->step = STEP_NONE;
}

static bool decode_register_instruction(qm_machine *machine)
{
    uint16_t opcode = machine->opcode;
    switch (opcode & 0xf1ffu) {
    case 0x41fa:
        machine->step = STEP_LEA_PC;
        machine->step_cycles_left = 8;
        return true;
    case 0x41f9:
        machine->step = STEP_LEA_ABSOLUTE;
        machine->step_cycles_left = 12;
        return true;
    case 0x303c:
        machine->step = STEP_MOVE_WORD_REGISTER;
        machine->step_cycles_left = 8;
        return true;
    }
    if ((opcode & 0xf100u) == 0x7000u) {
        machine->step = STEP_MOVE_QUICK;
        machine->step_cycles_left = 4;
    } else if ((opcode & 0xf1f8u) == 0x41e8u) {
        machine->step = STEP_LEA_DISPLACEMENT;
        machine->step_cycles_left = 8;
    } else if (opcode == 0x4cfau || (opcode & 0xfff8u) == 0x48d0u) {
        bool load = opcode == 0x4cfau;
        const uint8_t *operand = read_bus(machine, machine->pc + 2, load ? 4u : 2u);
        if (!operand)
            return true;
        unsigned cycles = load ? 16u : 8u;
        for (uint16_t mask = read_be16(operand); mask != 0; mask >>= 1)
            cycles += (mask & 1u) * 8u;
        machine->step = load ? STEP_MOVEM_LOAD_PC : STEP_MOVEM_STORE_INDIRECT;
        machine->step_cycles_left = cycles;
    } else if ((opcode & 0xf1f8u) == 0x30c0u) {
        machine->step = STEP_MOVE_WORD_POSTINCREMENT;
        machine->step_cycles_left = 8;
    } else if ((opcode & 0xf1f8u) == 0x20c0u) {
        machine->step = STEP_MOVE_LONG_POSTINCREMENT;
        machine->step_cycles_left = 12;
    } else if ((opcode & 0xf1f8u) == 0xb1c8u) {
        machine->step = STEP_COMPARE_ADDRESS_LONG;
        machine->step_cycles_left = 6;
    } else if ((opcode & 0xfff8u) == 0x51c8u) {
        machine->step = STEP_DBRA;
        machine->step_cycles_left = (uint16_t)machine->data[opcode & 7u] == 0u ? 14 : 10;
    } else if ((opcode & 0xfff8u) == 0x4ed0u) {
        machine->step = STEP_JUMP_INDIRECT;
        machine->step_cycles_left = 8;
    } else if ((opcode & 0xfff8u) == 0x0c40u) {
        machine->step = STEP_COMPARE_IMMEDIATE_WORD;
        machine->step_cycles_left = 8;
    } else {
        return false;
    }
    return true;
}

static void decode(qm_machine *machine)
{
    machine->opcode = 0;
    const uint8_t *code = read_bus(machine, machine->pc, 2);
    if (!code)
        return;
    machine->opcode = read_be16(code);
    switch (machine->opcode) {
    case 0x4e70:
        if ((machine->sr & SR_SUPERVISOR) == 0) {
            stop(machine, QM_FAULT_CPU_STATE, machine->pc);
            break;
        }
        /* The standard CPS-1 profile has no modeled device on RESET output. */
        machine->step = STEP_ADVANCE;
        machine->step_cycles_left = 132;
        break;
    case 0x4e71:
        machine->step = STEP_ADVANCE;
        machine->step_cycles_left = 4;
        break;
    case 0x4e72:
        machine->step = STEP_STOP;
        machine->step_cycles_left = 4;
        break;
    case 0x33fc:
        machine->step = STEP_MOVE_IMMEDIATE_WORD;
        machine->step_cycles_left = 20;
        break;
    case 0x4238:
        machine->step = STEP_CLEAR_BYTE_SHORT;
        machine->step_cycles_left = 16;
        break;
    case 0x4239:
        machine->step = STEP_CLEAR_BYTE_LONG;
        machine->step_cycles_left = 20;
        break;
    case 0x13fc:
        machine->step = STEP_MOVE_IMMEDIATE_BYTE;
        machine->step_cycles_left = 20;
        break;
    case 0x3039:
        machine->step = STEP_MOVE_WORD_D0;
        machine->step_cycles_left = 16;
        break;
    case 0x4a79:
        machine->step = STEP_TEST_WORD;
        machine->step_cycles_left = 16;
        break;
    case 0x0240:
        machine->step = STEP_AND_WORD_D0;
        machine->step_cycles_left = 8;
        break;
    case 0x4e73:
        machine->step = STEP_RTE;
        machine->step_cycles_left = 20;
        break;
    default:
        switch (machine->opcode >> 8) {
        case 0x60:
        case 0x63:
        case 0x66:
        case 0x67:
            machine->step = STEP_BRANCH;
            machine->step_cycles_left = branch_taken(machine) ? 10 :
                ((machine->opcode & 255u) == 0u ? 12 : 8);
            break;
        default:
            if (!decode_register_instruction(machine))
                stop(machine, QM_FAULT_OPCODE, machine->pc);
            break;
        }
        break;
    }
}

static void update_raster(qm_machine *machine)
{
    if (!machine->vblank_scheduled || machine->cycles < machine->next_vblank)
        return;
    machine->pending_irq = true;
    if (machine->cart->interactive)
        qm_video_latch(&machine->video);
    uint64_t elapsed = machine->cycles - machine->next_vblank;
    uint64_t until_next = CYCLES_PER_FRAME - (elapsed % CYCLES_PER_FRAME);
    machine->vblank_scheduled = UINT64_MAX - machine->cycles >= until_next;
    if (machine->vblank_scheduled)
        machine->next_vblank = machine->cycles + until_next;
}

static void advance_to(qm_machine *machine, uint64_t cycle)
{
    uint64_t delta = cycle - machine->cycles;
    if (machine->cart->interactive) {
        uint64_t advanced = qm_sound_advance(&machine->sound, machine->cart->z80,
                                             machine->cart->samples, delta);
        machine->cycles += advanced;
        if (machine->sound.fault) {
            stop(machine, QM_FAULT_SOUND, machine->sound.fault_address);
            machine->fault.opcode = machine->sound.opcode;
        }
    } else {
        machine->cycles = cycle;
    }
}

qm_run_result qm_machine_run_until(qm_machine *machine, uint64_t deadline)
{
    if (!machine || !machine->loaded)
        return (qm_run_result){.state = QM_RUN_NO_MEDIA};
    if (!machine->reset)
        return (qm_run_result){.state = QM_RUN_REQUIRES_RESET};

    if (deadline > machine->cycles && deadline - machine->cycles > MAIN_CLOCK)
        deadline = machine->cycles + MAIN_CLOCK;

    while (machine->cycles < deadline && machine->fault.kind == QM_FAULT_NONE) {
        update_raster(machine);
        if (machine->step == STEP_NONE) {
            unsigned mask = (machine->sr & SR_IRQ_MASK) >> 8;
            if (machine->pending_irq && IRQ_LEVEL > mask) {
                machine->opcode = 0;
                machine->step = STEP_IRQ;
                machine->step_cycles_left = 44;
                machine->pending_irq = false;
            } else if (machine->stopped) {
                if ((IRQ_LEVEL > mask || machine->cart->interactive) && machine->vblank_scheduled &&
                    machine->next_vblank < deadline) {
                    advance_to(machine, machine->next_vblank);
                } else {
                    advance_to(machine, deadline);
                }
                continue;
            } else {
                decode(machine);
                if (machine->fault.kind != QM_FAULT_NONE)
                    break;
            }
        }

        uint64_t budget = deadline - machine->cycles;
        if (machine->cart->interactive && machine->vblank_scheduled &&
            machine->next_vblank - machine->cycles < budget)
            budget = machine->next_vblank - machine->cycles;
        unsigned slice = budget < machine->step_cycles_left
                       ? (unsigned)budget : machine->step_cycles_left;
        uint64_t before = machine->cycles;
        advance_to(machine, before + slice);
        update_raster(machine);
        machine->step_cycles_left -= (unsigned)(machine->cycles - before);
        if (machine->step_cycles_left == 0 && machine->fault.kind == QM_FAULT_NONE)
            finish_step(machine);
    }

    qm_run_state state = QM_RUN_RUNNING;
    if (machine->fault.kind != QM_FAULT_NONE)
        state = QM_RUN_FAULT;
    else if (machine->stopped && machine->step == STEP_NONE)
        state = QM_RUN_WAITING;
    return (qm_run_result){state, machine->cycles, machine->fault};
}

bool qm_machine_run_frame(qm_machine *machine, uint32_t buttons, qm_frame *frame)
{
    if (!frame)
        return false;
    *frame = (qm_frame){0};
    if (!machine || !machine->reset || !machine->cart->interactive ||
        UINT64_MAX - machine->cycles < CYCLES_PER_FRAME)
        return false;
    machine->buttons = buttons;
    machine->sound.pcm_count = 0;
    qm_run_result result = qm_machine_run_until(machine, machine->cycles + CYCLES_PER_FRAME);
    if (result.state == QM_RUN_FAULT)
        return false;
    qm_video_render(&machine->video, machine->cart->graphics, QM_GRAPHICS_BYTES);
    *frame = (qm_frame){machine->cycles, machine->video.pixels,
                        machine->sound.pcm, machine->sound.pcm_count};
    return true;
}
