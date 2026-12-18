/* SPDX-License-Identifier: Apache-2.0 */
/* End-to-end tracer control: a retail cartridge's Z80 program runs on the
 * vendored core through the sound bus, reads a main command latch and stores it
 * in bus RAM. A three-frame retail run proves the absolute T-state target and
 * an authored scene proves the retained PCM witness. All programs and values
 * here are original to this project. */
#include "qm_internal.h"
#include "phase2_fixture.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum {
    PROGRAM_BYTES = 0x100,
    FRAME_CYCLES = 167680,
    MIN_TSTATES = 60021,
    THREE_FRAME_TSTATES_LOW = 180065,
    THREE_FRAME_TSTATES_HIGH = 180089,
    DEFICIT_LIMIT = 24,
    SILENT_SAMPLES_LOW = 804,
    SILENT_SAMPLES_HIGH = 805
};

/* A retail restart vector and a main CPU that stops immediately. */
static const uint8_t idle[] = {
    0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
    0x4e, 0x72, 0x27, 0x00 /* STOP. */
};

/* LD A,(0xF008); LD (0xD000),A; HALT */
static const uint8_t tracer[] = {0x3a, 0x08, 0xf0, 0x32, 0x00, 0xd0, 0x76};

static void put(qm_cpu_bus bus, uint32_t address, unsigned size, uint32_t value)
{
    assert(bus.write(bus.context, QM_BUS_DATA, address, size, value).kind == QM_FAULT_NONE);
}

static qm_fault_kind read_fault(qm_cpu_bus bus, uint32_t address, unsigned size)
{
    uint32_t value = 0;
    return bus.read(bus.context, QM_BUS_DATA, address, size, &value).kind;
}

static qm_fault_kind write_fault(qm_cpu_bus bus, uint32_t address, unsigned size,
                                 uint32_t value)
{
    return bus.write(bus.context, QM_BUS_DATA, address, size, value).kind;
}

/* Minimal Z80 assembler for the authored bus programs. */
static size_t z80_ld_a_mem(uint8_t *code, size_t pc, unsigned address)
{
    code[pc++] = 0x3a;
    code[pc++] = (uint8_t)address;
    code[pc++] = (uint8_t)(address >> 8);
    return pc;
}

static size_t z80_ld_mem_a(uint8_t *code, size_t pc, unsigned address)
{
    code[pc++] = 0x32;
    code[pc++] = (uint8_t)address;
    code[pc++] = (uint8_t)(address >> 8);
    return pc;
}

static size_t z80_ld_a_imm(uint8_t *code, size_t pc, uint8_t value)
{
    code[pc++] = 0x3e;
    code[pc++] = value;
    return pc;
}

static size_t z80_halt(uint8_t *code, size_t pc)
{
    code[pc++] = 0x76;
    return pc;
}

static bool has_signal(const qm_frame *frame)
{
    for (size_t i = 0; i < frame->pcm_count; ++i) {
        if (frame->pcm[i] != 0)
            return true;
    }
    return false;
}

/* Retail content advances from the absolute machine clock: after three frames
 * the derived T-state target is 180065, above the three per-frame floors
 * (180063). Retail device writes are inert and the frame stays silent. */
static void absolute_clock_case(void)
{
    /* A retail restart vector and a main CPU that stops immediately. */
    static const uint8_t idle[] = {
        0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
        0x4e, 0x72, 0x27, 0x00 /* STOP. */
    };
    static const uint8_t halt[] = {0x76};
    static const size_t samples_expected[] = {SILENT_SAMPLES_LOW, SILENT_SAMPLES_HIGH,
                                              SILENT_SAMPLES_HIGH};
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = false;
    cart->cps_startup = true;
    memcpy(cart->z80, halt, sizeof(halt));
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));

    qm_frame frame = {0};
    for (size_t i = 0; i < sizeof(samples_expected) / sizeof(samples_expected[0]); ++i) {
        assert(qm_machine_run_frame(machine, 0, &frame));
        assert(frame.cycles == FRAME_CYCLES * (i + 1));
        assert(frame.pcm_count == samples_expected[i]);
        for (size_t s = 0; s < frame.pcm_count; ++s)
            assert(frame.pcm[s] == 0);
    }
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.tstates >= THREE_FRAME_TSTATES_LOW);
    assert(state.tstates < THREE_FRAME_TSTATES_HIGH);
    assert(state.deficit_max < DEFICIT_LIMIT);
    qm_machine_destroy(machine);
}

/* Authored content still reaches the YM/OKI witness through the bus and emits
 * non-zero PCM at the same 48 kHz frame cadence. */
static void authored_witness_case(void)
{
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(0);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    assert(qm_machine_reset(machine));

    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, QM_P1_START, &frame));
    assert(!has_signal(&frame));
    assert(qm_machine_run_frame(machine, QM_P1_COIN, &frame));
    assert(!has_signal(&frame));
    assert(qm_machine_run_frame(machine, QM_P1_COIN, &frame));
    assert(!has_signal(&frame));
    assert(qm_machine_run_frame(machine, QM_P1_START, &frame));
    assert(frame.pcm_count == SILENT_SAMPLES_LOW || frame.pcm_count == SILENT_SAMPLES_HIGH);
    assert(has_signal(&frame));
    qm_machine_destroy(machine);
}

/* The complete map: fixed ROM, both bank entries through 0xF004, the RAM
 * boundary, counted read and write holes, the read-only latches and the
 * write-only bank/pin ports. */
static void map_case(void)
{
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = false;
    cart->cps_startup = true;

    uint8_t *code = cart->z80;
    size_t pc = 0;
    pc = z80_ld_a_mem(code, pc, 0x7FFF);
    pc = z80_ld_mem_a(code, pc, 0xD000);
    pc = z80_ld_a_mem(code, pc, 0x8000);
    pc = z80_ld_mem_a(code, pc, 0xD001);
    pc = z80_ld_a_imm(code, pc, 1);
    pc = z80_ld_mem_a(code, pc, 0xf004);
    pc = z80_ld_a_mem(code, pc, 0x8000);
    pc = z80_ld_mem_a(code, pc, 0xD002);
    pc = z80_ld_a_imm(code, pc, 0);
    pc = z80_ld_mem_a(code, pc, 0xf004);
    pc = z80_ld_a_imm(code, pc, 0x22);
    pc = z80_ld_mem_a(code, pc, 0xD7FF);
    pc = z80_ld_a_mem(code, pc, 0xD7FF);
    pc = z80_ld_mem_a(code, pc, 0xD7FE);
    pc = z80_ld_a_mem(code, pc, 0xE000);
    pc = z80_ld_mem_a(code, pc, 0xD003);
    pc = z80_ld_mem_a(code, pc, 0xE001);
    pc = z80_ld_a_mem(code, pc, 0xf004);
    pc = z80_ld_mem_a(code, pc, 0xD006);
    pc = z80_ld_a_mem(code, pc, 0xf006);
    pc = z80_ld_mem_a(code, pc, 0xD007);
    pc = z80_ld_a_mem(code, pc, 0xF008);
    pc = z80_ld_mem_a(code, pc, 0xD004);
    pc = z80_ld_a_mem(code, pc, 0xF00A);
    pc = z80_ld_mem_a(code, pc, 0xD005);
    pc = z80_ld_a_imm(code, pc, 1);
    pc = z80_ld_mem_a(code, pc, 0xf006);
    pc = z80_halt(code, pc);
    assert(pc < QM_FFIGHT_Z80_BYTES);

    /* rom[0x7fff] is the fixed-ROM marker; the two bank entries are the
     * 0x10000 and 0x14000 images of the window. */
    cart->z80[0x7FFF] = 0x11;
    cart->z80[0x10000] = 0x40;
    cart->z80[0x14000] = 0x80;
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));

    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    put(qm_machine_bus(machine), 0x800180, 1, 0x33);
    put(qm_machine_bus(machine), 0x800188, 1, 0x44);

    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));

    assert(qm_sound_bus_read_ram(sound, 0xD000) == 0x11);
    assert(qm_sound_bus_read_ram(sound, 0xD001) == 0x40);
    assert(qm_sound_bus_read_ram(sound, 0xD002) == 0x80);
    assert(qm_sound_bus_read_ram(sound, 0xD003) == 0xFF);
    assert(qm_sound_bus_read_ram(sound, 0xD004) == 0x33);
    assert(qm_sound_bus_read_ram(sound, 0xD005) == 0x44);
    assert(qm_sound_bus_read_ram(sound, 0xD006) == 0xFF);
    assert(qm_sound_bus_read_ram(sound, 0xD007) == 0xFF);
    assert(qm_sound_bus_read_ram(sound, 0xD7FE) == 0x22);

    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.holes_read == 3);
    assert(state.holes_write == 1);
    assert(state.bank == 0);
    assert(state.pin7 == 1);
    qm_machine_destroy(machine);
}

/* Both latches take the 68000 byte lane by last value: bytes anywhere in the
 * range, even words at or below 0x80018e, and the low byte of a word. Main-bus
 * reads of the range and odd word starts still fault. */
static void latch_case(void)
{
    static const uint8_t halt[] = {0x76};
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = false;
    cart->cps_startup = true;
    memcpy(cart->z80, halt, sizeof(halt));
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));

    qm_cpu_bus bus = qm_machine_bus(machine);
    put(bus, 0x800180, 1, 0x11);
    assert(qm_machine_sound_bus_state(machine).command_latch == 0x11);
    put(bus, 0x800181, 1, 0x22);
    assert(qm_machine_sound_bus_state(machine).command_latch == 0x22);
    put(bus, 0x800182, 2, 0xAABB);
    assert(qm_machine_sound_bus_state(machine).command_latch == 0xBB);
    put(bus, 0x800188, 1, 0x33);
    assert(qm_machine_sound_bus_state(machine).fade_latch == 0x33);
    put(bus, 0x80018f, 1, 0x44);
    assert(qm_machine_sound_bus_state(machine).fade_latch == 0x44);
    put(bus, 0x80018E, 2, 0xCCDD);
    assert(qm_machine_sound_bus_state(machine).fade_latch == 0xDD);

    assert(read_fault(bus, 0x800180, 1) == QM_FAULT_BUS);
    assert(read_fault(bus, 0x80018f, 1) == QM_FAULT_BUS);
    assert(write_fault(bus, 0x800190, 2, 0x1234) == QM_FAULT_BUS);
    assert(write_fault(bus, 0x800181, 2, 0x1234) == QM_FAULT_ALIGNMENT);

    qm_probe_state probe = qm_machine_probe_state(machine);
    assert(probe.have_latch);
    assert(probe.latch_address == 0x80018E);
    assert(probe.latch_value == 0xCCDD);
    assert(probe.latch_size == 2);
    qm_machine_destroy(machine);
}

/* The Z80 may read each latch twice: the value never clears on read. */
static void read_twice_case(void)
{
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = false;
    cart->cps_startup = true;

    uint8_t *code = cart->z80;
    size_t pc = 0;
    pc = z80_ld_a_mem(code, pc, 0xF008);
    pc = z80_ld_mem_a(code, pc, 0xD000);
    pc = z80_ld_a_mem(code, pc, 0xF008);
    pc = z80_ld_mem_a(code, pc, 0xD001);
    pc = z80_ld_a_mem(code, pc, 0xF00A);
    pc = z80_ld_mem_a(code, pc, 0xD002);
    pc = z80_ld_a_mem(code, pc, 0xF00A);
    pc = z80_ld_mem_a(code, pc, 0xD003);
    pc = z80_halt(code, pc);
    assert(pc < QM_FFIGHT_Z80_BYTES);

    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    put(qm_machine_bus(machine), 0x800180, 1, 0x5A);
    put(qm_machine_bus(machine), 0x800188, 1, 0x6B);

    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));

    assert(qm_sound_bus_read_ram(sound, 0xD000) == 0x5A);
    assert(qm_sound_bus_read_ram(sound, 0xD001) == 0x5A);
    assert(qm_sound_bus_read_ram(sound, 0xD002) == 0x6B);
    assert(qm_sound_bus_read_ram(sound, 0xD003) == 0x6B);
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.command_latch == 0x5A);
    assert(state.fade_latch == 0x6B);
    qm_machine_destroy(machine);
}

int main(void)
{
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = false;
    cart->cps_startup = true;
    memcpy(cart->z80, tracer, sizeof(tracer));
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));

    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    put(qm_machine_bus(machine), 0x800180, 2, 0x00ab);

    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);

    assert(frame.cycles == FRAME_CYCLES);
    assert(state.command_latch == 0xab);
    assert(qm_sound_bus_read_ram(sound, 0xd000) == 0xab);
    assert(state.tstates >= MIN_TSTATES);
    assert(state.deficit_max < DEFICIT_LIMIT);
    assert(frame.pcm_count == SILENT_SAMPLES_LOW || frame.pcm_count == SILENT_SAMPLES_HIGH);
    for (size_t i = 0; i < frame.pcm_count; ++i)
        assert(frame.pcm[i] == 0);

    qm_machine_destroy(machine);
    absolute_clock_case();
    authored_witness_case();
    map_case();
    latch_case();
    read_twice_case();
    return 0;
}
