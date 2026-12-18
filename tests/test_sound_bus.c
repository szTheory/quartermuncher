/* SPDX-License-Identifier: Apache-2.0 */
/* End-to-end tracer control: a retail cartridge's Z80 program runs on the
 * vendored core through the sound bus, reads a main command latch and stores it
 * in bus RAM. All programs and values here are original to this project. */
#include "qm_internal.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum {
    PROGRAM_BYTES = 0x100,
    FRAME_CYCLES = 167680,
    MIN_TSTATES = 60021,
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
    return 0;
}
