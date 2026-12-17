/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_internal.h"
#include "qm_video.h"

#include <assert.h>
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
    SR_IRQ_MASK = 0x0700
};

struct qm_machine {
    qm_cartridge *cart;
    qm_video video;
    qm_sound sound;
    uint8_t ram[WORK_RAM_BYTES];
    qm_cpu cpu;
    uint32_t buttons;
    uint64_t cycles;
    uint64_t next_vblank;
    unsigned step_cycles_left;
    qm_fault fault;
    qm_cps_b_read cps_b_read;
    qm_graphics_observer graphics_observer;
    void *graphics_context;
    bool loaded;
    bool reset;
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
    machine->fault = (qm_fault){fault, machine->cycles, machine->cpu.pc, address,
                                machine->cpu.opcode};
}

static void take_cpu_fault(qm_machine *machine)
{
    if (machine->cpu.fault.kind != QM_FAULT_NONE)
        stop(machine, machine->cpu.fault.kind, machine->cpu.fault.address);
}

static qm_bus_fault bus_ok(void)
{
    return (qm_bus_fault){QM_FAULT_NONE, 0};
}

static qm_bus_fault bus_fault(qm_fault_kind kind, uint32_t address)
{
    return (qm_bus_fault){kind, address};
}

static uint8_t *work_ram(qm_machine *machine, uint32_t address, uint32_t count)
{
    address &= ADDRESS_MASK;
    if (address < WORK_RAM_BASE || count > WORK_RAM_BYTES - (address - WORK_RAM_BASE))
        return NULL;
    return machine->ram + (address - WORK_RAM_BASE);
}

static qm_bus_fault read_bus(qm_machine *machine, uint32_t address, uint32_t count,
                             const uint8_t **bytes)
{
    address &= ADDRESS_MASK;
    if ((address & 1u) != 0u)
        return bus_fault(QM_FAULT_ALIGNMENT, address);
    uint32_t program_size = machine->cart->program_size;
    if (address < program_size && count <= program_size - address) {
        *bytes = machine->cart->program + address;
        return bus_ok();
    }
    *bytes = work_ram(machine, address, count);
    return *bytes ? bus_ok() : bus_fault(QM_FAULT_BUS, address);
}

/* A retail board profile, as opposed to the authored diagnostic. */
static bool retail_board(const qm_machine *machine)
{
    return machine->cart->cps_startup && !machine->cart->interactive;
}

static qm_bus_fault cpu_read(void *context, qm_bus_access access, uint32_t address,
                             unsigned size, uint32_t *value);
static qm_bus_fault cpu_write(void *context, qm_bus_access access, uint32_t address,
                              unsigned size, uint32_t value);

qm_machine *qm_machine_create(void)
{
    qm_machine *machine = calloc(1, sizeof(qm_machine));
    if (machine)
        machine->cpu.bus = (qm_cpu_bus){.context = machine, .read = cpu_read, .write = cpu_write};
    return machine;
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
    machine->buttons = 0;
    machine->fault = (qm_fault){0};
    machine->cps_b_read = (qm_cps_b_read){0};
    machine->pending_irq = false;
    /* The pinned reference raises retail IRQ2 at whole frame periods. The
     * authored diagnostic keeps its vblank at line 240 of each period. */
    machine->next_vblank = retail_board(machine) ? CYCLES_PER_FRAME : FIRST_VBLANK;
    machine->vblank_scheduled = true;
    machine->step_cycles_left = 0;
    memset(machine->ram, 0, sizeof(machine->ram));
    if (machine->cart->interactive || machine->cart->cps_startup)
        memset(&machine->video, 0, sizeof(machine->video));
    machine->video.authored_object = machine->cart->interactive;
    if (machine->cart->interactive)
        memset(&machine->sound, 0, sizeof(machine->sound));

    machine->cpu.bus.code_limit = machine->cart->program_size;
    bool loaded = qm_cpu_reset(&machine->cpu);
    take_cpu_fault(machine);
    return loaded;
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
    qm_cpu_state state = {.pc = machine->cpu.pc, .sr = machine->cpu.sr};
    memcpy(state.address, machine->cpu.address, sizeof(state.address));
    memcpy(state.data, machine->cpu.data, sizeof(state.data));
    return state;
}

qm_cpu_bus qm_machine_bus(const qm_machine *machine)
{
    return machine->cpu.bus;
}

qm_cps_b_read qm_machine_cps_b_read(const qm_machine *machine)
{
    return machine->cps_b_read;
}

void qm_machine_observe_graphics(qm_machine *machine, qm_graphics_observer observer,
                                 void *context)
{
    machine->graphics_observer = observer;
    machine->graphics_context = context;
}

static void observe_graphics(qm_machine *machine, uint32_t address, uint16_t value,
                             uint8_t size, bool write)
{
    if (machine->graphics_observer && address >= QM_GFX_RAM_BASE &&
        address < QM_GFX_RAM_BASE + QM_GFX_RAM_BYTES)
        machine->graphics_observer(machine->graphics_context,
                                   (qm_graphics_access){machine->cpu.pc, address, value, size, write});
}

static qm_bus_fault read_data_word(qm_machine *machine, uint32_t address, uint16_t *value)
{
    address &= ADDRESS_MASK;
    if (machine->cart->cps_b_04 && address == 0x800160u) {
        /* CPS-B-04 exposes a fixed identification word. */
        *value = 0x0004;
        machine->cps_b_read = (qm_cps_b_read){
            machine->cps_b_read.count + 1, machine->cpu.pc, address, *value
        };
        return bus_ok();
    }
    if (machine->cart->interactive && address == 0x800000) {
        *value = (uint16_t)~(machine->buttons & 0x7f7fu);
        return bus_ok();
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
        return bus_ok();
    }
    if ((machine->cart->interactive || machine->cart->cps_startup) &&
        qm_video_read_ram_word(&machine->video, address, value)) {
        observe_graphics(machine, address, *value, 2, false);
        return bus_ok();
    }
    const uint8_t *bytes;
    qm_bus_fault fault = read_bus(machine, address, 2, &bytes);
    if (fault.kind == QM_FAULT_NONE)
        *value = read_be16(bytes);
    return fault;
}

static qm_bus_fault read_data_byte(qm_machine *machine, uint32_t address, uint8_t *value)
{
    address &= ADDRESS_MASK;
    if (address < machine->cart->program_size) {
        *value = machine->cart->program[address];
        return bus_ok();
    }
    const uint8_t *bytes = work_ram(machine, address, 1);
    if (bytes) {
        *value = *bytes;
        return bus_ok();
    }
    uint16_t word;
    if ((machine->cart->interactive || machine->cart->cps_startup) &&
        qm_video_read_ram_word(&machine->video, address & ~UINT32_C(1), &word)) {
        *value = (uint8_t)((address & 1u) != 0u ? word : word >> 8);
        observe_graphics(machine, address, *value, 1, false);
        return bus_ok();
    }
    return bus_fault(QM_FAULT_BUS, address);
}

static qm_bus_fault store_data_word(qm_machine *machine, uint32_t address, uint16_t value)
{
    address &= ADDRESS_MASK;
    if ((address & 1u) != 0u)
        return bus_fault(QM_FAULT_ALIGNMENT, address);
    uint8_t *dest = work_ram(machine, address, 2);
    if (dest) {
        write_be16(dest, value);
    } else if (machine->cart->interactive && address == 0x800180) {
        qm_sound_command(&machine->sound, (uint8_t)value);
    } else if ((!machine->cart->interactive && !machine->cart->cps_startup) ||
               !qm_video_write(&machine->video, address, value)) {
        return bus_fault(QM_FAULT_BUS, address);
    }
    observe_graphics(machine, address, value, 2, true);
    return bus_ok();
}

static qm_bus_fault store_data_byte(qm_machine *machine, uint32_t address, uint8_t value)
{
    address &= ADDRESS_MASK;
    uint8_t *dest = work_ram(machine, address, 1);
    if (dest) {
        *dest = value;
    } else if (machine->cart->cps_startup && address >= 0x800030 && address <= 0x800037 &&
               machine->cpu.opcode == 0x13fc) {
        /* Coin outputs are cabinet bookkeeping and have no guest readback. */
    } else if ((!machine->cart->interactive && !machine->cart->cps_startup) ||
               !qm_video_write_ram_byte(&machine->video, address, value)) {
        return bus_fault(QM_FAULT_BUS, address);
    }
    observe_graphics(machine, address, value, 1, true);
    return bus_ok();
}

static qm_bus_fault cpu_read(void *context, qm_bus_access access, uint32_t address,
                             unsigned size, uint32_t *value)
{
    qm_machine *machine = context;
    assert(machine);
    const uint8_t *bytes;
    if (access == QM_BUS_STACK) {
        bytes = work_ram(machine, address, size);
        if (!bytes)
            return bus_fault(QM_FAULT_FRAME, address & ADDRESS_MASK);
    } else if (access == QM_BUS_CODE) {
        qm_bus_fault fault = read_bus(machine, address, size, &bytes);
        if (fault.kind != QM_FAULT_NONE)
            return fault;
    } else if (size == 1) {
        uint8_t byte = 0;
        qm_bus_fault fault = read_data_byte(machine, address, &byte);
        *value = byte;
        return fault;
    } else {
        uint16_t high = 0, low = 0;
        qm_bus_fault fault = read_data_word(machine, address, &high);
        if (size == 4 && fault.kind == QM_FAULT_NONE)
            fault = read_data_word(machine, address + 2, &low);
        *value = size == 4 ? ((uint32_t)high << 16) | low : high;
        return fault;
    }
    *value = size == 4 ? read_be32(bytes) : read_be16(bytes);
    return bus_ok();
}

static qm_bus_fault cpu_write(void *context, qm_bus_access access, uint32_t address,
                              unsigned size, uint32_t value)
{
    qm_machine *machine = context;
    assert(machine); /* qm_machine_create binds the bus to its machine. */
    if (access == QM_BUS_STACK) {
        uint8_t *bytes = work_ram(machine, address, size);
        if (!bytes)
            return bus_fault(QM_FAULT_FRAME, address & ADDRESS_MASK);
        if (size == 4) {
            write_be16(bytes, (uint16_t)(value >> 16));
            bytes += 2;
        }
        write_be16(bytes, (uint16_t)value);
        return bus_ok();
    }
    if (size == 1)
        return store_data_byte(machine, address, (uint8_t)value);
    if (size == 2)
        return store_data_word(machine, address, (uint16_t)value);
    qm_bus_fault fault = store_data_word(machine, address, (uint16_t)(value >> 16));
    if (fault.kind == QM_FAULT_NONE)
        fault = store_data_word(machine, address + 2, (uint16_t)value);
    return fault;
}

static void update_raster(qm_machine *machine)
{
    if (!machine->vblank_scheduled || machine->cycles < machine->next_vblank)
        return;
    machine->pending_irq = true;
    if (machine->cart->interactive)
        qm_video_latch(&machine->video);
    else if (retail_board(machine))
        /* Draw before the interrupt handler can change the registers. */
        qm_video_render(&machine->video, machine->cart->graphics, QM_FFIGHT_GRAPHICS_BYTES);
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
        if (machine->step_cycles_left == 0) {
            unsigned mask = (machine->cpu.sr & SR_IRQ_MASK) >> 8;
            if (machine->pending_irq && IRQ_LEVEL > mask) {
                machine->step_cycles_left = qm_cpu_exception(&machine->cpu, IRQ_LEVEL);
                machine->pending_irq = false;
            } else if (machine->cpu.stopped) {
                if ((IRQ_LEVEL > mask || machine->cart->interactive || retail_board(machine)) &&
                    machine->vblank_scheduled && machine->next_vblank < deadline) {
                    advance_to(machine, machine->next_vblank);
                } else {
                    advance_to(machine, deadline);
                }
                continue;
            } else {
                machine->step_cycles_left = qm_cpu_decode(&machine->cpu);
                take_cpu_fault(machine);
                if (machine->fault.kind != QM_FAULT_NONE)
                    break;
            }
        }

        uint64_t budget = deadline - machine->cycles;
        if ((machine->cart->interactive || retail_board(machine)) && machine->vblank_scheduled &&
            machine->next_vblank - machine->cycles < budget)
            budget = machine->next_vblank - machine->cycles;
        unsigned slice = budget < machine->step_cycles_left
                       ? (unsigned)budget : machine->step_cycles_left;
        uint64_t before = machine->cycles;
        advance_to(machine, before + slice);
        update_raster(machine);
        machine->step_cycles_left -= (unsigned)(machine->cycles - before);
        if (machine->step_cycles_left == 0 && machine->fault.kind == QM_FAULT_NONE) {
            qm_cpu_finish(&machine->cpu);
            take_cpu_fault(machine);
        }
    }

    /* A vblank on the deadline belongs to the time already run. */
    if (machine->fault.kind == QM_FAULT_NONE)
        update_raster(machine);

    qm_run_state state = QM_RUN_RUNNING;
    if (machine->fault.kind != QM_FAULT_NONE)
        state = QM_RUN_FAULT;
    else if (machine->cpu.stopped && machine->step_cycles_left == 0)
        state = QM_RUN_WAITING;
    return (qm_run_result){state, machine->cycles, machine->fault};
}

bool qm_machine_run_frame(qm_machine *machine, uint32_t buttons, qm_frame *frame)
{
    if (!frame)
        return false;
    *frame = (qm_frame){0};
    if (!machine || !machine->reset ||
        (!machine->cart->interactive && !machine->cart->cps_startup) ||
        UINT64_MAX - machine->cycles < CYCLES_PER_FRAME)
        return false;
    machine->buttons = buttons;
    machine->sound.pcm_count = 0;
    uint64_t end = machine->cycles - machine->cycles % CYCLES_PER_FRAME + CYCLES_PER_FRAME;
    qm_run_result result = qm_machine_run_until(machine, end);
    if (result.state == QM_RUN_FAULT)
        return false;
    /* Retail frames were drawn at vblank. */
    if (machine->cart->interactive)
        qm_video_render(&machine->video, machine->cart->graphics, QM_GRAPHICS_BYTES);
    *frame = (qm_frame){machine->cycles, machine->video.pixels,
                        machine->sound.pcm, machine->sound.pcm_count};
    return true;
}
