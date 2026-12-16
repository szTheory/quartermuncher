/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_internal.h"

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
    SR_NZVC = 0x000f
};

typedef enum {
    STEP_NONE,
    STEP_STOP,
    STEP_MOVE_IMMEDIATE_WORD,
    STEP_RTE,
    STEP_IRQ
} step_kind;

struct qm_machine {
    qm_cartridge cart;
    uint8_t ram[WORK_RAM_BYTES];
    uint32_t pc;
    uint32_t sp;
    uint16_t sr;
    uint16_t opcode;
    uint64_t cycles;
    uint64_t next_vblank;
    unsigned step_cycles_left;
    step_kind step;
    qm_fault fault;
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
    if (address < QM_PROGRAM_BYTES && count <= QM_PROGRAM_BYTES - address)
        return machine->cart.program + address;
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
    if ((address & ADDRESS_MASK) >= QM_PROGRAM_BYTES) {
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
    free(machine);
}

qm_load_result qm_machine_load(qm_machine *machine, const void *data, size_t length)
{
    qm_cartridge cart;
    if (!machine || !data)
        return QM_LOAD_ARGUMENT;
    qm_load_result result = qm_media_decode(&cart, data, length);
    if (result != QM_LOAD_OK)
        return result;
    machine->cart = cart;
    machine->loaded = true;
    machine->reset = false;
    machine->cycles = 0;
    machine->fault = (qm_fault){0};
    return QM_LOAD_OK;
}

bool qm_machine_reset(qm_machine *machine)
{
    if (!machine || !machine->loaded)
        return false;
    machine->reset = true;
    machine->cycles = 0;
    machine->pc = 0;
    machine->sp = 0;
    machine->opcode = 0;
    machine->sr = 0x2700;
    machine->fault = (qm_fault){0};
    machine->pending_irq = false;
    machine->stopped = false;
    machine->next_vblank = FIRST_VBLANK;
    machine->vblank_scheduled = true;
    machine->step = STEP_NONE;
    machine->step_cycles_left = 0;
    memset(machine->ram, 0, sizeof(machine->ram));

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
    machine->sp = sp;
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
    uint32_t sp = machine->sp - 6u;
    uint8_t *frame = work_ram(machine, sp, 6);
    if (!frame) {
        stop(machine, QM_FAULT_FRAME, sp & ADDRESS_MASK);
        return;
    }
    write_be16(frame, machine->sr);
    write_be16(frame + 2, (uint16_t)(machine->pc >> 16));
    write_be16(frame + 4, (uint16_t)machine->pc);
    machine->sp = sp;
    machine->pc = pc & ADDRESS_MASK;
    machine->sr = (uint16_t)((machine->sr & (uint16_t)~SR_IRQ_MASK) | (IRQ_LEVEL << 8));
    machine->stopped = false;
}

static void return_from_exception(qm_machine *machine)
{
    const uint8_t *frame = work_ram(machine, machine->sp, 6);
    if (!frame) {
        stop(machine, QM_FAULT_FRAME, machine->sp & ADDRESS_MASK);
        return;
    }
    uint16_t sr = read_be16(frame);
    uint32_t pc = read_be32(frame + 2);
    if (!supported_status(machine, sr) || !valid_code_address(machine, pc, QM_FAULT_FRAME))
        return;
    machine->sp += 6;
    machine->sr = sr;
    machine->pc = pc & ADDRESS_MASK;
}

static void immediate_word_store(qm_machine *machine)
{
    const uint8_t *operands = read_bus(machine, machine->pc + 2, 6);
    if (!operands)
        return;
    uint32_t address = read_be32(operands + 2) & ADDRESS_MASK;
    if ((address & 1u) != 0u) {
        stop(machine, QM_FAULT_ALIGNMENT, address);
        return;
    }
    uint8_t *dest = work_ram(machine, address, 2);
    if (!dest) {
        stop(machine, QM_FAULT_BUS, address);
        return;
    }
    uint16_t value = read_be16(operands);
    write_be16(dest, value);
    machine->sr &= (uint16_t)~SR_NZVC;
    if (value == 0)
        machine->sr |= SR_ZERO;
    else if ((value & 0x8000u) != 0u)
        machine->sr |= SR_NEGATIVE;
    machine->pc += 8;
}

static void finish_step(qm_machine *machine)
{
    switch (machine->step) {
    case STEP_STOP: {
        const uint8_t *operand = read_bus(machine, machine->pc + 2, 2);
        if (operand && supported_status(machine, read_be16(operand))) {
            machine->sr = read_be16(operand);
            machine->pc += 4;
            machine->stopped = true;
        }
        break;
    }
    case STEP_MOVE_IMMEDIATE_WORD:
        immediate_word_store(machine);
        break;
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

static void decode(qm_machine *machine)
{
    machine->opcode = 0;
    const uint8_t *code = read_bus(machine, machine->pc, 2);
    if (!code)
        return;
    machine->opcode = read_be16(code);
    switch (machine->opcode) {
    case 0x4e72:
        machine->step = STEP_STOP;
        machine->step_cycles_left = 4;
        break;
    case 0x33fc:
        machine->step = STEP_MOVE_IMMEDIATE_WORD;
        machine->step_cycles_left = 20;
        break;
    case 0x4e73:
        machine->step = STEP_RTE;
        machine->step_cycles_left = 20;
        break;
    default:
        stop(machine, QM_FAULT_OPCODE, machine->pc);
        break;
    }
}

static void update_raster(qm_machine *machine)
{
    if (!machine->vblank_scheduled || machine->cycles < machine->next_vblank)
        return;
    machine->pending_irq = true;
    uint64_t elapsed = machine->cycles - machine->next_vblank;
    uint64_t until_next = CYCLES_PER_FRAME - (elapsed % CYCLES_PER_FRAME);
    machine->vblank_scheduled = UINT64_MAX - machine->cycles >= until_next;
    if (machine->vblank_scheduled)
        machine->next_vblank = machine->cycles + until_next;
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
                if (IRQ_LEVEL > mask && machine->vblank_scheduled &&
                    machine->next_vblank < deadline) {
                    machine->cycles = machine->next_vblank;
                } else {
                    machine->cycles = deadline;
                }
                continue;
            } else {
                decode(machine);
                if (machine->fault.kind != QM_FAULT_NONE)
                    break;
            }
        }

        uint64_t budget = deadline - machine->cycles;
        unsigned slice = budget < machine->step_cycles_left
                       ? (unsigned)budget : machine->step_cycles_left;
        machine->cycles += slice;
        machine->step_cycles_left -= slice;
        if (machine->step_cycles_left == 0)
            finish_step(machine);
    }

    qm_run_state state = QM_RUN_RUNNING;
    if (machine->fault.kind != QM_FAULT_NONE)
        state = QM_RUN_FAULT;
    else if (machine->stopped && machine->step == STEP_NONE)
        state = QM_RUN_WAITING;
    return (qm_run_result){state, machine->cycles, machine->fault};
}
