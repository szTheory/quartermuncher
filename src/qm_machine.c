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
    SR_IRQ_MASK = 0x0700,
    QM_FRAME_PCM_CAPACITY = 806
};

struct qm_machine {
    qm_cartridge *cart;
    qm_video video;
    qm_sound sound;
    qm_sound_bus *sound_bus;
    qm_sound_oki_backend oki_backend; /* Authored backend selector, applied at reset. */
    uint8_t ram[WORK_RAM_BYTES];
    int16_t frame_pcm[QM_FRAME_PCM_CAPACITY];
    qm_cpu cpu;
    uint32_t buttons;
    uint32_t locked_coins; /* Coin buttons the retail cabinet rejects. */
    uint64_t cycles;
    uint64_t next_vblank;
    unsigned step_cycles_left;
    qm_fault fault;
    qm_cps_b_read cps_b_read;
    qm_probe_state probe;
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

/* A retail board profile, as opposed to the authored diagnostic. */
static bool retail_board(const qm_machine *machine)
{
    return machine->cart->cps_startup && !machine->cart->interactive;
}

static qm_bus_fault bus_read(void *context, qm_bus_access access, uint32_t address,
                             unsigned size, uint32_t *value);
static qm_bus_fault bus_write(void *context, qm_bus_access access, uint32_t address,
                              unsigned size, uint32_t value);

qm_machine *qm_machine_create(void)
{
    qm_machine *machine = calloc(1, sizeof(qm_machine));
    if (!machine)
        return NULL;
    machine->cpu.bus = (qm_cpu_bus){.context = machine, .read = bus_read, .write = bus_write};
    machine->sound_bus = qm_sound_bus_init();
    if (!machine->sound_bus) {
        free(machine);
        return NULL;
    }
    return machine;
}

void qm_machine_destroy(qm_machine *machine)
{
    if (machine) {
        qm_sound_bus_dispose(machine->sound_bus);
        free(machine->cart);
    }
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
    machine->probe = (qm_probe_state){0};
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
    machine->locked_coins = 0; /* Nothing is locked until the guest writes. */
    machine->fault = (qm_fault){0};
    machine->cps_b_read = (qm_cps_b_read){0};
    machine->probe = (qm_probe_state){0};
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
    memset(&machine->sound, 0, sizeof(machine->sound));
    memset(machine->frame_pcm, 0, sizeof(machine->frame_pcm));
    qm_sound_bus_reset(machine->sound_bus, machine->cart->z80, machine->cart->samples,
                       machine->cart->interactive ? (size_t)QM_SAMPLE_BYTES
                                                  : (size_t)QM_FFIGHT_SAMPLE_BYTES,
                       machine->cart->interactive &&
                               machine->oki_backend == QM_SOUND_OKI_BACKEND_AUTHORED
                           ? &machine->sound
                           : NULL,
                       machine->cart->interactive ? machine->oki_backend
                                                  : QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    /* The retail board is the only content kind that gets the output gain. The
     * authored four-voice control shares FOUR_VOICE, so the backend enum cannot
     * be the discriminator; retail_board() is. */
    qm_sound_bus_set_output_gain_q15(
        machine->sound_bus,
        retail_board(machine) ? QM_SOUND_RETAIL_GAIN_Q15 : QM_SOUND_GAIN_UNITY_Q15);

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
    qm_cpu_state state = {.pc = machine->cpu.pc, .sr = machine->cpu.sr,
                          .instructions = machine->cpu.instructions};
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

qm_probe_state qm_machine_probe_state(const qm_machine *machine)
{
    return machine->probe;
}

qm_sound_bus *qm_machine_sound_bus(qm_machine *machine)
{
    return machine->sound_bus;
}

void qm_machine_set_oki_backend(qm_machine *machine, qm_sound_oki_backend backend)
{
    if (!machine)
        return;
    machine->oki_backend = backend;
}

qm_sound_bus_state qm_machine_sound_bus_state(const qm_machine *machine)
{
    return qm_sound_bus_snapshot(machine->sound_bus);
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

static bool has_video(const qm_machine *machine)
{
    return machine->cart->interactive || machine->cart->cps_startup;
}

/* The player and system words for the held controls, active low. Any other
 * address is left alone. */
static bool cabinet_input(uint32_t address, uint32_t buttons, uint16_t *value)
{
    if (address == 0x800000) { /* Players */
        *value = (uint16_t)~(buttons & 0x7f7fu);
        return true;
    }
    if (address != 0x800018) /* Coins and start */
        return false;
    unsigned system = 0xffu;
    if ((buttons & QM_P1_COIN) != 0u)
        system &= ~0x01u;
    if ((buttons & QM_P2_COIN) != 0u)
        system &= ~0x02u;
    if ((buttons & QM_SERVICE) != 0u)
        system &= ~0x04u;
    if ((buttons & QM_P1_START) != 0u)
        system &= ~0x10u;
    if ((buttons & QM_P2_START) != 0u)
        system &= ~0x20u;
    *value = (uint16_t)((system << 8) | 0xffu);
    return true;
}

/* The retail player, system and DIP words with the default switches. The
 * player and system words also answer their odd byte. */
static bool retail_input(const qm_machine *machine, uint32_t address, unsigned size,
                         uint16_t *value)
{
    uint32_t base = address & ~UINT32_C(1);
    uint16_t word;
    switch (base) {
    case 0x800000: /* Players */
    case 0x800018: /* Coins and start */
        word = 0xffff;
        break;
    case 0x80001a: /* DIP A */
        word = 0xffff;
        break;
    case 0x80001c: /* DIP B */
        word = 0xf4ff;
        break;
    case 0x80001e: /* DIP C */
        word = 0x9fff;
        break;
    default:
        return false;
    }
    if (address != base && base != 0x800000 && base != 0x800018)
        return false;
    uint32_t buttons = 0;
    buttons |= machine->buttons; /* mutate: retail-input */
    buttons &= ~machine->locked_coins; /* mutate: coin-lockout */
    cabinet_input(base, buttons, &word);
    if (size == 1)
        word = (uint16_t)((address & 1u) != 0u ? word & 0xffu : word >> 8);
    *value = word;
    return true;
}

/* Board devices answer data accesses outside program ROM and work RAM. The
 * address is 24-bit, word accesses are even, and size is 1 or 2. */
static bool device_read(qm_machine *machine, uint32_t address, unsigned size, uint16_t *value)
{
    if (size == 2 && machine->cart->cps_b_04 && address == 0x800160u) {
        /* CPS-B-04 exposes a fixed identification word. */
        *value = 0x0004;
        machine->cps_b_read = (qm_cps_b_read){
            machine->cps_b_read.count + 1, machine->cpu.pc, address, *value
        };
        return true;
    }
    if (size == 2 && machine->cart->interactive &&
        cabinet_input(address, machine->buttons, value))
        return true;
    if (retail_board(machine) && retail_input(machine, address, size, value))
        return true;
    uint16_t word;
    if (has_video(machine) &&
        qm_video_read_ram_word(&machine->video, address & ~UINT32_C(1), &word)) {
        *value = word;
        if (size == 1)
            *value = (uint8_t)((address & 1u) != 0u ? word : word >> 8);
        observe_graphics(machine, address, *value, (uint8_t)size, false);
        return true;
    }
    return false;
}

/* The probe-only main latch write range: both byte lanes anywhere in
 * 0x800180-0x80018f, and even words in 0x800180-0x80018e. Reads of the range
 * stay faults. */
static bool latch_write(uint32_t address, unsigned size)
{
    if (address < 0x800180u || address > 0x80018fu) /* mutate: latch-range */
        return false;
    if (size == 1)
        return true;
    return size == 2 && address <= 0x80018eu && (address & 1u) == 0u;
}

/* Record an accepted sound latch write for the probe snapshot only. */
static void record_latch(qm_machine *machine, uint32_t address, unsigned size, uint16_t value)
{
    machine->probe.have_latch = true;
    machine->probe.latch_cycle = machine->cycles;
    machine->probe.latch_address = address;
    machine->probe.latch_value = value;
    machine->probe.latch_size = (uint8_t)size;
}

static bool device_write(qm_machine *machine, uint32_t address, unsigned size, uint16_t value)
{
    if ((machine->cart->interactive || machine->cart->cps_startup) &&
        latch_write(address, size)) {
        /* One accepted latch rule for authored and retail content: route the
         * main latch by byte lane and range, then record the probe snapshot. */
        qm_sound_bus_latch_write(machine->sound_bus, address, size, value);
        record_latch(machine, address, size, value);
    } else if (machine->cart->cps_startup &&
               ((size == 1 && address >= 0x800030 && address <= 0x800037) ||
                (size == 2 && address == 0x800030))) {
        /* Coin outputs have no guest readback. In the control byte at
         * 0x800030, a coin is locked while its bit is 0. */
        if (address == 0x800030) {
            unsigned control = size == 2 ? (unsigned)value >> 8 : (unsigned)value;
            machine->locked_coins = ((control & 0x04u) != 0u ? 0u : (uint32_t)QM_P1_COIN) |
                                    ((control & 0x08u) != 0u ? 0u : (uint32_t)QM_P2_COIN);
        }
    } else if (!has_video(machine) ||
               !(size == 1 ? qm_video_write_ram_byte(&machine->video, address, (uint8_t)value)
                           : qm_video_write(&machine->video, address, value))) {
        return false;
    }
    observe_graphics(machine, address, value, (uint8_t)size, true);
    return true;
}

/* One byte or word on the 24-bit bus: program ROM, work RAM, then devices. */
static qm_bus_fault access_read(qm_machine *machine, uint32_t address, unsigned size,
                                uint32_t *value)
{
    address &= ADDRESS_MASK;
    if (size == 2 && (address & 1u) != 0u)
        return bus_fault(QM_FAULT_ALIGNMENT, address);
    uint32_t program_size = machine->cart->program_size;
    const uint8_t *bytes = address < program_size && size <= program_size - address
                         ? machine->cart->program + address
                         : work_ram(machine, address, size);
    uint16_t device;
    if (bytes)
        *value = size == 1 ? *bytes : read_be16(bytes);
    else if (device_read(machine, address, size, &device))
        *value = device;
    else
        return bus_fault(QM_FAULT_BUS, address);
    return bus_ok();
}

static qm_bus_fault access_write(qm_machine *machine, uint32_t address, unsigned size,
                                 uint16_t value)
{
    address &= ADDRESS_MASK;
    if (size == 2 && (address & 1u) != 0u)
        return bus_fault(QM_FAULT_ALIGNMENT, address);
    uint8_t *bytes = work_ram(machine, address, size);
    if (bytes) {
        if (size == 1)
            *bytes = (uint8_t)value;
        else
            write_be16(bytes, value);
    } else if (!device_write(machine, address, size, value)) {
        return bus_fault(QM_FAULT_BUS, address);
    }
    return bus_ok();
}

/* Code fetches and exception frames are even-sized ranges of plain memory:
 * code from program ROM or work RAM, frames from work RAM only. */
static qm_bus_fault bus_read(void *context, qm_bus_access access, uint32_t address,
                             unsigned size, uint32_t *value)
{
    qm_machine *machine = context;
    assert(machine); /* qm_machine_create binds the bus to its machine. */
    address &= ADDRESS_MASK;
    if (access == QM_BUS_DATA) {
        if (size != 4)
            return access_read(machine, address, size, value);
        uint32_t high = 0, low = 0;
        qm_bus_fault fault = access_read(machine, address, 2, &high);
        if (fault.kind == QM_FAULT_NONE)
            fault = access_read(machine, address + 2, 2, &low);
        *value = (high << 16) | low;
        return fault;
    }
    const uint8_t *bytes = NULL;
    if (access == QM_BUS_CODE) {
        if ((address & 1u) != 0u)
            return bus_fault(QM_FAULT_ALIGNMENT, address);
        uint32_t program_size = machine->cart->program_size;
        if (address < program_size && size <= program_size - address)
            bytes = machine->cart->program + address;
    }
    if (!bytes)
        bytes = work_ram(machine, address, size);
    if (!bytes)
        return bus_fault(access == QM_BUS_CODE ? QM_FAULT_BUS : QM_FAULT_FRAME, address);
    *value = size == 4 ? read_be32(bytes) : read_be16(bytes);
    return bus_ok();
}

static qm_bus_fault bus_write(void *context, qm_bus_access access, uint32_t address,
                              unsigned size, uint32_t value)
{
    qm_machine *machine = context;
    assert(machine);
    address &= ADDRESS_MASK;
    if (access == QM_BUS_STACK) {
        uint8_t *bytes = work_ram(machine, address, size);
        if (!bytes)
            return bus_fault(QM_FAULT_FRAME, address);
        if (size == 4) {
            write_be16(bytes, (uint16_t)(value >> 16));
            bytes += 2;
        }
        write_be16(bytes, (uint16_t)value);
        return bus_ok();
    }
    if (access == QM_BUS_CODE)
        return bus_fault(QM_FAULT_BUS, address);
    if (size != 4)
        return access_write(machine, address, size, (uint16_t)value);
    qm_bus_fault fault = access_write(machine, address, 2, (uint16_t)(value >> 16));
    if (fault.kind == QM_FAULT_NONE)
        fault = access_write(machine, address + 2, 2, (uint16_t)value);
    return fault;
}

static void update_raster(qm_machine *machine)
{
    if (!machine->vblank_scheduled || machine->cycles < machine->next_vblank)
        return;
    machine->pending_irq = true;
    if (machine->cart->interactive)
        qm_video_latch(&machine->video);
    else if (retail_board(machine)) {
        /* Draw before the interrupt handler can change the registers. The frame
         * shows the sprite table copied at the previous vblank. */
        qm_video_render(&machine->video, machine->cart->graphics, QM_FFIGHT_GRAPHICS_BYTES); /* sprite-render */
        qm_video_latch(&machine->video); /* mutate: sprite-latch */
    }
    uint64_t elapsed = machine->cycles - machine->next_vblank;
    uint64_t until_next = CYCLES_PER_FRAME - (elapsed % CYCLES_PER_FRAME);
    machine->vblank_scheduled = UINT64_MAX - machine->cycles >= until_next;
    if (machine->vblank_scheduled)
        machine->next_vblank = machine->cycles + until_next;
}

static void advance_to(qm_machine *machine, uint64_t cycle)
{
    /* Authored and retail content share one absolute-clock sound-bus advance.
     * The bus owns the Z80 and its derived T-state target; the machine only
     * advances the clock it already trusts. */
    if (machine->cart->interactive || retail_board(machine))
        qm_sound_bus_advance(machine->sound_bus, cycle);
    machine->cycles = cycle;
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
            unsigned mask = ((unsigned)machine->cpu.sr & (unsigned)SR_IRQ_MASK) >> 8;
            if (machine->pending_irq && IRQ_LEVEL > mask) {
                machine->step_cycles_left = qm_cpu_exception(&machine->cpu, IRQ_LEVEL);
                machine->pending_irq = false;
                machine->probe.have_irq = true;
                machine->probe.irq_cycle = machine->cycles;
                machine->probe.irq_level = (uint8_t)IRQ_LEVEL;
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
    /* The slice origin is the frame boundary, not a stored sample count, so a
     * preceding mid-frame run_until cannot make the slice span two frames. */
    uint64_t start_cycle = machine->cycles - machine->cycles % CYCLES_PER_FRAME;
    uint64_t end = start_cycle + CYCLES_PER_FRAME;
    qm_run_result result = qm_machine_run_until(machine, end);
    if (result.state == QM_RUN_FAULT)
        return false;
    if (machine->cart->interactive)
        qm_video_render(&machine->video, machine->cart->graphics, QM_GRAPHICS_BYTES);
    /* Retail and authored content alike return the frame's real 48 kHz slice:
     * the absolute-clock difference between the frame boundaries. */
    uint64_t start = start_cycle * QM_AUDIO_RATE / MAIN_CLOCK;
    uint64_t end_index = end * QM_AUDIO_RATE / MAIN_CLOCK;
    size_t count = (size_t)(end_index - start);
    if (count > QM_FRAME_PCM_CAPACITY)
        count = 0;
    qm_sound_bus *bus = machine->sound_bus;
    for (size_t i = 0; i < count; ++i)
        machine->frame_pcm[i] = qm_sound_bus_pcm_at(bus, start + i);
    *frame = (qm_frame){machine->cycles, machine->video.pixels,
                        machine->frame_pcm, count};
    return true;
}

bool qm_machine_silence_frame(qm_machine *machine, qm_frame *frame)
{
    if (!frame)
        return false;
    *frame = (qm_frame){0};
    if (!machine || !machine->reset ||
        (!machine->cart->interactive && !machine->cart->cps_startup) ||
        UINT64_MAX - machine->cycles < CYCLES_PER_FRAME)
        return false;
    /* Derive the count from the same frame boundary a real frame uses, so a
     * guest stop mid-frame still contributes exactly 804 or 805 samples. */
    uint64_t start_cycle = machine->cycles - machine->cycles % CYCLES_PER_FRAME;
    uint64_t end = start_cycle + CYCLES_PER_FRAME;
    uint64_t start = start_cycle * QM_AUDIO_RATE / MAIN_CLOCK;
    uint64_t end_index = end * QM_AUDIO_RATE / MAIN_CLOCK;
    size_t count = (size_t)(end_index - start);
    if (count > QM_FRAME_PCM_CAPACITY)
        count = 0;
    for (size_t i = 0; i < count; ++i)
        machine->frame_pcm[i] = 0;
    machine->cycles = end;
    *frame = (qm_frame){machine->cycles, machine->video.pixels,
                        machine->frame_pcm, count};
    return true;
}
