/* SPDX-License-Identifier: Apache-2.0 */
/* End-to-end tracer control: a retail cartridge's Z80 program runs on the
 * vendored core through the sound bus, reads a main command latch and stores it
 * in bus RAM. A three-frame retail run proves the absolute T-state target and
 * an authored scene proves the retained PCM witness. All programs and values
 * here are original to this project. */
#include "qm_internal.h"
#include "phase2_fixture.h"

#include <assert.h>
#include <stdio.h>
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

static size_t z80_di(uint8_t *code, size_t pc)
{
    code[pc++] = 0xF3;
    return pc;
}

static size_t z80_ei(uint8_t *code, size_t pc)
{
    code[pc++] = 0xFB;
    return pc;
}

static size_t z80_im1(uint8_t *code, size_t pc)
{
    code[pc++] = 0xED;
    code[pc++] = 0x56;
    return pc;
}

static size_t z80_ld_sp(uint8_t *code, size_t pc, unsigned address)
{
    code[pc++] = 0x31;
    code[pc++] = (uint8_t)address;
    code[pc++] = (uint8_t)(address >> 8);
    return pc;
}

static size_t z80_ld_hl(uint8_t *code, size_t pc, unsigned address)
{
    code[pc++] = 0x21;
    code[pc++] = (uint8_t)address;
    code[pc++] = (uint8_t)(address >> 8);
    return pc;
}

static size_t z80_inc_hl(uint8_t *code, size_t pc)
{
    code[pc++] = 0x34;
    return pc;
}

static size_t z80_nop(uint8_t *code, size_t pc)
{
    code[pc++] = 0x00;
    return pc;
}

static size_t z80_push_af(uint8_t *code, size_t pc)
{
    code[pc++] = 0xF5;
    return pc;
}

static size_t z80_pop_af(uint8_t *code, size_t pc)
{
    code[pc++] = 0xF1;
    return pc;
}

static size_t z80_bit_0_a(uint8_t *code, size_t pc)
{
    code[pc++] = 0xCB;
    code[pc++] = 0x47;
    return pc;
}

static size_t z80_reti(uint8_t *code, size_t pc)
{
    code[pc++] = 0xED;
    code[pc++] = 0x4D;
    return pc;
}

static size_t z80_ld_bc(uint8_t *code, size_t pc, unsigned value)
{
    code[pc++] = 0x01;
    code[pc++] = (uint8_t)value;
    code[pc++] = (uint8_t)(value >> 8);
    return pc;
}

static size_t z80_dec_bc(uint8_t *code, size_t pc)
{
    code[pc++] = 0x0B;
    return pc;
}

static size_t z80_ld_a_b(uint8_t *code, size_t pc)
{
    code[pc++] = 0x78;
    return pc;
}

static size_t z80_or_c(uint8_t *code, size_t pc)
{
    code[pc++] = 0xB1;
    return pc;
}

/* Append a two-byte relative jump and return the branch site for patching. */
static size_t z80_jr(uint8_t *code, size_t pc, uint8_t opcode)
{
    code[pc++] = opcode;
    code[pc++] = 0;
    return pc - 2;
}

static void z80_patch_jr(uint8_t *code, size_t branch, size_t target)
{
    int offset = (int)target - ((int)branch + 2);
    assert(offset >= -128 && offset <= 127);
    code[branch + 1] = (uint8_t)(offset & 0xFF);
}

static bool has_signal(const qm_frame *frame)
{
    for (size_t i = 0; i < frame->pcm_count; ++i) {
        if (frame->pcm[i] != 0)
            return true;
    }
    return false;
}

/* The one final saturation the bus applies to the linear sum. */
static int16_t clamp_sample(int32_t value)
{
    if (value > INT16_MAX)
        return INT16_MAX;
    if (value < INT16_MIN)
        return INT16_MIN;
    return (int16_t)value;
}

/* The retail gain's independent oracle: the same unity short-circuit and
 * half-away-from-zero rounding as the declared contract, written here rather
 * than borrowed from src/ so the test does not prove the code with itself. */
static int64_t scale_q15_oracle(int64_t value, int32_t gain_q15)
{
    if (gain_q15 == QM_SOUND_GAIN_UNITY_Q15)
        return value;
    int64_t scaled = value * (int64_t)gain_q15;
    scaled += scaled >= 0 ? 16384 : -16384;
    return scaled / 32768;
}

/* The one final saturation in the int64 domain. */
static int16_t clamp_sample64(int64_t value)
{
    if (value > INT16_MAX)
        return INT16_MAX;
    if (value < INT16_MIN)
        return INT16_MIN;
    return (int16_t)value;
}

/* Channel 0's YM register writes: both sides enabled, a mid key code, a
 * moderate total level, fast attack and a key-on for all four operators. The
 * same sequence arms the YM term in both gain scenes, so the mix has two
 * independently scaled sources. */
static const uint8_t ym_voice_writes[] = {
    0x20, 0xc7, 0x28, 0x4a,
    0x60, 32, 0x68, 32, 0x70, 32, 0x78, 32,
    0x80, 0x1f, 0x88, 0x1f, 0x90, 0x1f, 0x98, 0x1f,
    0xa0, 0x00, 0xa8, 0x00, 0xb0, 0x00, 0xb8, 0x00,
    0xc0, 0x00, 0xc8, 0x00, 0xd0, 0x00, 0xd8, 0x00,
    0xe0, 0x0f, 0xe8, 0x0f, 0xf0, 0x0f, 0xf8, 0x0f,
    0x08, 0x78
};

/* Append the YM register address/data pairs above to a Z80 program. */
static size_t z80_ym_voice_writes(uint8_t *code, size_t pc)
{
    for (size_t i = 0; i + 1 < sizeof(ym_voice_writes); i += 2) {
        pc = z80_ld_a_imm(code, pc, ym_voice_writes[i]);
        pc = z80_ld_mem_a(code, pc, 0xF000);
        pc = z80_ld_a_imm(code, pc, ym_voice_writes[i + 1]);
        pc = z80_ld_mem_a(code, pc, 0xF001);
    }
    return pc;
}

/* The declared gains are applied exactly once. The same YM-only program drives
 * the authored backend (no gain, no OKI device) and the four-voice backend with
 * an idle OKI source. At every unsaturated sample the authored PCM is the raw
 * interpolated YM value, and the four-voice PCM must be that value through the
 * declared QM_SOUND_YM_GAIN_Q15 once: no second application and no OKI term. */
static void four_voice_gain_case(void)
{
    uint8_t *rom = calloc(QM_FFIGHT_Z80_BYTES, 1);
    assert(rom);
    size_t pc = z80_ym_voice_writes(rom, 0);
    size_t loop = pc;
    pc = z80_nop(rom, pc);
    size_t branch = z80_jr(rom, pc, 0x18);
    z80_patch_jr(rom, branch, loop);
    assert(pc < QM_FFIGHT_Z80_BYTES);

    qm_sound_bus *authored = qm_sound_bus_init();
    qm_sound_bus *four = qm_sound_bus_init();
    assert(authored && four);
    qm_sound_bus_reset(authored, rom, NULL, 0, NULL, QM_SOUND_OKI_BACKEND_AUTHORED);
    qm_sound_bus_reset(four, rom, NULL, 0, NULL, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    for (uint64_t cycle = 1; cycle <= FRAME_CYCLES; ++cycle) {
        qm_sound_bus_advance(authored, cycle);
        qm_sound_bus_advance(four, cycle);
    }
    uint64_t count = qm_sound_bus_pcm_emitted(four);
    assert(count == qm_sound_bus_pcm_emitted(authored));
    assert(count == SILENT_SAMPLES_LOW || count == SILENT_SAMPLES_HIGH);
    uint32_t saturated = 0;
    uint32_t compared = 0;
    bool nonzero = false;
    for (uint64_t i = 0; i < count; ++i) {
        int16_t raw = qm_sound_bus_pcm_at(authored, i);
        int16_t mixed = qm_sound_bus_pcm_at(four, i);
        if (mixed != 0)
            nonzero = true;
        if (raw == INT16_MAX || raw == INT16_MIN) {
            ++saturated;
            continue;
        }
        assert(mixed == clamp_sample((int32_t)raw * QM_SOUND_YM_GAIN_Q15 / 32768));
        ++compared;
    }
    assert(nonzero);
    assert(compared > 0);
    assert(saturated < (uint32_t)count);
    printf("four-voice gain: compared=%u saturated=%u\n", compared, saturated);
    qm_sound_bus_dispose(authored);
    qm_sound_bus_dispose(four);
    free(rom);
}

/* The four-voice authored scene keeps the absolute-boundary cadence: every
 * frame runs, every frame is 804/805, and the cumulative emitted total equals
 * floor(frames * 167680 * 48000 / 10^7) at each frame boundary rather than an
 * accumulated per-frame budget. */
static void four_voice_cumulative_case(void)
{
    enum { CUMULATIVE_FRAMES = 25, CUMULATIVE_BUTTONS = 5 };
    static const uint32_t buttons[CUMULATIVE_BUTTONS] = {
        QM_P1_START, QM_P1_COIN, QM_P1_COIN, QM_P1_START, QM_P1_RIGHT
    };
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(PHASE2_FOUR_VOICES);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    qm_machine_set_oki_backend(machine, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    assert(qm_machine_reset(machine));
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);

    qm_frame frame = {0};
    uint64_t summed = 0;
    for (unsigned index = 0; index < CUMULATIVE_FRAMES; ++index) {
        uint32_t input = index < CUMULATIVE_BUTTONS ? buttons[index] : 0;
        assert(qm_machine_run_frame(machine, input, &frame));
        assert(frame.pcm_count == SILENT_SAMPLES_LOW ||
               frame.pcm_count == SILENT_SAMPLES_HIGH);
        summed += frame.pcm_count;
        uint64_t expected = (uint64_t)(index + 1u) * FRAME_CYCLES *
                            QM_SOUND_AUDIO_RATE / QM_SOUND_MAIN_HZ;
        assert(summed == expected);
        assert(qm_sound_bus_pcm_emitted(sound) == expected);
    }
    qm_machine_destroy(machine);
}

/* Retail content advances from the absolute machine clock: after three frames
 * the derived T-state target is 180065, above the three per-frame floors
 * (180063). Retail device writes are inert and the frame stays silent. */
static void absolute_clock_case(void)
{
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

/* The authored four-voice positive control: the new fixture control selects the
 * qm_oki backend, starts masks 1/2/4/8 from entries inside the 128-byte member,
 * reports the invalid start by sample number and re-triggers on a 9.348 ms
 * cadence. Over 300 bounded frames every frame in the keyed span is non-silent,
 * differs from the PHASE2_NO_OKI control (so the OKI term is non-zero), and
 * advances the OKI write and non-zero counters. Frames before the first OKI
 * command are byte-identical to the control. */
static void authored_four_voice_case(void)
{
    enum {
        FOUR_VOICE_FRAMES = 300,
        FOUR_VOICE_BUTTONS = 5
    };
    static const uint32_t buttons[FOUR_VOICE_BUTTONS] = {
        QM_P1_START, QM_P1_COIN, QM_P1_COIN, QM_P1_START, QM_P1_RIGHT
    };
    qm_machine *mixed = qm_machine_create();
    qm_machine *control = qm_machine_create();
    uint8_t *mixed_fixture = phase2_fixture_make(PHASE2_FOUR_VOICES);
    uint8_t *control_fixture =
        phase2_fixture_make(PHASE2_FOUR_VOICES | PHASE2_NO_OKI);
    assert(mixed && control && mixed_fixture && control_fixture);
    assert(qm_machine_load(mixed, mixed_fixture, PHASE2_BYTES) == QM_LOAD_OK);
    assert(qm_machine_load(control, control_fixture, PHASE2_BYTES) == QM_LOAD_OK);
    memset(mixed_fixture, 0, PHASE2_BYTES);
    free(mixed_fixture);
    memset(control_fixture, 0, PHASE2_BYTES);
    free(control_fixture);
    /* Both four-voice runs select qm_oki before reset. */
    qm_machine_set_oki_backend(mixed, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    qm_machine_set_oki_backend(control, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    assert(qm_machine_reset(mixed));
    assert(qm_machine_reset(control));

    qm_frame frame = {0};
    qm_frame control_frame = {0};
    uint32_t first_cmd_frame = 0;
    uint32_t previous_writes = 0;
    uint64_t previous_nonzero = 0;
    int32_t peak = 0;
    bool differed = false;
    for (unsigned index = 0; index < FOUR_VOICE_FRAMES; ++index) {
        uint32_t input = index < FOUR_VOICE_BUTTONS ? buttons[index] : 0;
        assert(qm_machine_run_frame(mixed, input, &frame));
        assert(qm_machine_run_frame(control, input, &control_frame));
        assert(frame.pcm_count == control_frame.pcm_count);
        assert(frame.pcm_count == SILENT_SAMPLES_LOW ||
               frame.pcm_count == SILENT_SAMPLES_HIGH);
        for (size_t s = 0; s < frame.pcm_count; ++s) {
            int32_t value = frame.pcm[s];
            if (value < 0)
                value = -value;
            if (value > peak)
                peak = value;
        }

        qm_sound_bus_state state = qm_machine_sound_bus_state(mixed);
        bool before_first_command = first_cmd_frame == 0u && state.oki_writes == 0u;
        if (before_first_command) {
            assert(memcmp(frame.pcm, control_frame.pcm,
                          frame.pcm_count * sizeof(*frame.pcm)) == 0);
        } else {
            if (first_cmd_frame == 0u)
                first_cmd_frame = index + 1u;
            uint32_t delta = state.oki_writes - previous_writes;
            assert(delta >= 1u);
            if (index + 1u > first_cmd_frame)
                assert(delta >= 4u);
            /* Every post-command frame advances the non-zero OKI samples. */
            assert(state.oki_nonzero > previous_nonzero);
            /* The mixed scene differs from PHASE2_NO_OKI while a voice plays. */
            if (memcmp(frame.pcm, control_frame.pcm,
                       frame.pcm_count * sizeof(*frame.pcm)) != 0)
                differed = true;
        }
        previous_writes = state.oki_writes;
        previous_nonzero = state.oki_nonzero;
    }
    assert(first_cmd_frame != 0u);
    assert(differed);

    qm_sound_bus *sound = qm_machine_sound_bus(mixed);
    assert(sound);
    /* Each valid start adds exactly its own voice bit; the invalid start on
     * voice 3 leaves the status at 0xF0 and starts nothing. */
    assert(qm_sound_bus_read_ram(sound, 0xD010) == 0xF1);
    assert(qm_sound_bus_read_ram(sound, 0xD011) == 0xF3);
    assert(qm_sound_bus_read_ram(sound, 0xD012) == 0xF7);
    assert(qm_sound_bus_read_ram(sound, 0xD013) == 0xFF);
    qm_sound_bus_state state = qm_machine_sound_bus_state(mixed);
    assert(state.oki_invalids == 1u);
    assert(state.oki_last_invalid == 4u);
    assert(state.oki_playing_mask != 0u);
    assert(state.clip_run_max <= (uint32_t)QM_SOUND_CLIP_RUN_LIMIT);
    printf("authored four-voice: peak=%d clip_samples=%u clip_run_max=%u\n",
           (int)peak, state.clip_samples, state.clip_run_max);
    qm_machine_destroy(mixed);
    qm_machine_destroy(control);
}

/* A mid-frame run_until must not shift the slice origin: run_frame still ends
 * on the next frame boundary and returns exactly the absolute-clock difference.
 * The cumulative total stays floor(frames * 167680 * 48000 / 10000000), so the
 * count is independent of how many generator calls split the frame. */
static void pcm_slice_case(void)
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
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);

    (void)qm_machine_run_until(machine, FRAME_CYCLES + FRAME_CYCLES / 2);
    qm_frame frame = {0};
    for (unsigned index = 2; index <= 4; ++index) {
        if (index == 3)
            (void)qm_machine_run_until(machine, (uint64_t)index * FRAME_CYCLES -
                                                 FRAME_CYCLES / 4);
        uint64_t boundary = (uint64_t)index * FRAME_CYCLES;
        uint64_t count = boundary * QM_SOUND_AUDIO_RATE / QM_SOUND_MAIN_HZ;
        uint64_t previous = (uint64_t)(index - 1) * FRAME_CYCLES *
                            QM_SOUND_AUDIO_RATE / QM_SOUND_MAIN_HZ;
        assert(qm_machine_run_frame(machine, 0, &frame));
        assert(frame.cycles == boundary);
        assert(frame.pcm_count == count - previous);
        assert(frame.pcm_count == SILENT_SAMPLES_LOW || frame.pcm_count == SILENT_SAMPLES_HIGH);
        assert(frame.pcm_count <= 806);
        assert(qm_sound_bus_pcm_emitted(sound) == count);
    }
    qm_machine_destroy(machine);
}

/* The PCM accessor serves only the retained window: the newest
 * QM_SOUND_PCM_RING samples. The fixture emits no sound before the fourth
 * frame, so eight frames guarantee the newest sample is non-silent. The
 * evicted index maps to the same ring slot as the newest sample, so without
 * the window check it would return that live sample instead of 0. */
static void pcm_window_case(void)
{
    enum { WINDOW_FRAMES = 8, WINDOW_BUTTONS = 5 };
    static const uint32_t buttons[WINDOW_BUTTONS] = {
        QM_P1_START, QM_P1_COIN, QM_P1_COIN, QM_P1_START, QM_P1_RIGHT
    };
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(PHASE2_FOUR_VOICES);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    qm_machine_set_oki_backend(machine, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    assert(qm_machine_reset(machine));
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);

    qm_frame frame = {0};
    for (unsigned index = 0; index < WINDOW_FRAMES; ++index) {
        uint32_t input = index < WINDOW_BUTTONS ? buttons[index] : 0u;
        assert(qm_machine_run_frame(machine, input, &frame));
    }
    uint64_t emitted = qm_sound_bus_pcm_emitted(sound);
    assert(emitted > QM_SOUND_PCM_RING);
    assert(qm_sound_bus_pcm_at(sound, emitted - 1u) != 0);
    assert(qm_sound_bus_pcm_at(sound, emitted - 1u - QM_SOUND_PCM_RING) == 0);
    assert(qm_sound_bus_pcm_at(sound, emitted) == 0);
    qm_machine_destroy(machine);
}

/* The four-voice generator split: a mid-frame run_until followed by run_frame
 * still ends on the absolute frame boundary and returns the exact 804/805
 * slice, so no generator split can change the count on the OKI path. */
static void four_voice_split_case(void)
{
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(PHASE2_FOUR_VOICES);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    qm_machine_set_oki_backend(machine, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    assert(qm_machine_reset(machine));
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);

    (void)qm_machine_run_until(machine, FRAME_CYCLES + FRAME_CYCLES / 2);
    qm_frame frame = {0};
    for (unsigned index = 2; index <= 4; ++index) {
        if (index == 3)
            (void)qm_machine_run_until(machine,
                                       (uint64_t)index * FRAME_CYCLES - FRAME_CYCLES / 4);
        uint64_t boundary = (uint64_t)index * FRAME_CYCLES;
        uint64_t expected = boundary * QM_SOUND_AUDIO_RATE / QM_SOUND_MAIN_HZ;
        uint64_t previous = (uint64_t)(index - 1) * FRAME_CYCLES *
                            QM_SOUND_AUDIO_RATE / QM_SOUND_MAIN_HZ;
        assert(qm_machine_run_frame(machine, 0, &frame));
        assert(frame.cycles == boundary);
        assert(frame.pcm_count == (size_t)(expected - previous));
        assert(frame.pcm_count == SILENT_SAMPLES_LOW ||
               frame.pcm_count == SILENT_SAMPLES_HIGH);
        assert(qm_sound_bus_pcm_emitted(sound) == expected);
    }
    qm_machine_destroy(machine);
}

/* The register port reads open bus (0xFF) and does not sync the device; the
 * data port returns status. Coverage queries never change a reported counter. */
static void open_bus_port_case(void)
{
    static const uint8_t program[] = {
        0x3a, 0x00, 0xf0, 0x32, 0x00, 0xd0, /* LD A,(0xF000); LD (0xD000),A */
        0x3a, 0x01, 0xf0, 0x32, 0x01, 0xd0, /* LD A,(0xF001); LD (0xD001),A */
        0x76                                /* HALT */
    };
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = false;
    cart->cps_startup = true;
    memcpy(cart->z80, program, sizeof(program));
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));

    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    assert(qm_sound_bus_read_ram(sound, 0xD000) == 0xFF);
    assert(qm_sound_bus_read_ram(sound, 0xD001) == 0x00);

    qm_sound_bus_state before = qm_machine_sound_bus_state(machine);
    (void)qm_sound_bus_opcode_seen(sound, 0x00, 0x3a);
    (void)qm_sound_bus_opcode_seen(sound, 0xED, 0x56);
    (void)qm_sound_bus_coverage_count(sound, 0x00);
    (void)qm_sound_bus_coverage_count(sound, 0xED);
    qm_sound_bus_state after = qm_machine_sound_bus_state(machine);
    assert(after.holes_read == before.holes_read);
    assert(after.holes_write == before.holes_write);
    assert(after.tstates == before.tstates);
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

/* A held level INT is accepted again after every handler EI: the retail IM 1
 * contract. The handler increments a RAM counter, then EI and RETI; the core
 * sets iff1 at the end of the EI step, so the next acceptance happens one
 * instruction later on the RETI. Returns the sound digest after the line drops
 * and the core drains. The 13-cycle IM 1 acceptance cost is excluded from the
 * tracked deficit, so the < 24 instruction-overshoot bound matches the no-IRQ
 * retail probe. */
static uint64_t im1_scenario(void)
{
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = false;
    cart->cps_startup = true;

    /* DI; IM 1; EI; LD SP,0xD7FF; HALT; JR -3 (back to the HALT). */
    static const uint8_t program[] = {0xF3, 0xED, 0x56, 0xFB, 0x31,
                                      0xFF, 0xD7, 0x76, 0x18, 0xFD};
    /* Handler at 0x0038: LD HL,0xD000; INC (HL); EI; RETI. */
    static const uint8_t handler[] = {0x21, 0x00, 0xD0, 0x34, 0xFB, 0xED, 0x4D};
    memcpy(cart->z80, program, sizeof(program));
    memcpy(cart->z80 + 0x38, handler, sizeof(handler));
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));

    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    qm_sound_bus_set_irq(sound, true);

    bool saw_mode = false;
    bool saw_counter = false;
    bool saw_iff1 = false;
    qm_sound_bus_state state = {0};
    for (uint64_t cycle = 1; cycle <= FRAME_CYCLES; ++cycle) {
        qm_sound_bus_advance(sound, cycle);
        state = qm_machine_sound_bus_state(machine);
        uint8_t counter = qm_sound_bus_read_ram(sound, 0xD000);
        if (state.interrupt_mode == 1)
            saw_mode = true;
        if (counter >= 2)
            saw_counter = true;
        /* iff1 is set at the end of the handler's EI step, never at the frame
         * boundary, where the last acceptance has already cleared it. */
        if (counter >= 1 && state.iff1 == 1)
            saw_iff1 = true;
    }
    assert(saw_mode);
    assert(saw_counter);
    assert(saw_iff1);
    assert(state.interrupt_mode == 1);
    assert(state.deficit_max < DEFICIT_LIMIT);

    /* Held-line coverage: the reset/IM/EI/SP/handler opcodes, and the ED
     * prefixed IM 1 and RETI. The instruction following EI is LD SP, so the
     * HALT is not fetched while the line stays high; with no interrupt to wake
     * a halted core, JR is never fetched at all. */
    assert(qm_sound_bus_opcode_seen(sound, 0x00, 0xF3)); /* DI */
    assert(qm_sound_bus_opcode_seen(sound, 0x00, 0xED)); /* IM 1 prefix */
    assert(qm_sound_bus_opcode_seen(sound, 0x00, 0xFB)); /* EI */
    assert(qm_sound_bus_opcode_seen(sound, 0x00, 0x31)); /* LD SP */
    assert(qm_sound_bus_opcode_seen(sound, 0x00, 0x21)); /* LD HL */
    assert(qm_sound_bus_opcode_seen(sound, 0x00, 0x34)); /* INC (HL) */
    assert(qm_sound_bus_opcode_seen(sound, 0xED, 0x56)); /* IM 1 */
    assert(qm_sound_bus_opcode_seen(sound, 0xED, 0x4D)); /* RETI */
    assert(!qm_sound_bus_opcode_seen(sound, 0x00, 0x76)); /* HALT */
    assert(!qm_sound_bus_opcode_seen(sound, 0x00, 0x18)); /* JR */
    assert(qm_sound_bus_coverage_count(sound, 0x00) >= 6);
    assert(qm_sound_bus_coverage_count(sound, 0xED) >= 2);

    /* Drop the line: the handler drains, RETI returns to the HALT, and the
     * halted core stays at 0x0007 with no further handler entry. */
    qm_sound_bus_set_irq(sound, false);
    for (uint64_t cycle = FRAME_CYCLES + 1; cycle <= 2 * FRAME_CYCLES; ++cycle)
        qm_sound_bus_advance(sound, cycle);
    uint8_t drained = qm_sound_bus_read_ram(sound, 0xD000);
    for (uint64_t cycle = 2 * FRAME_CYCLES + 1; cycle <= 3 * FRAME_CYCLES; ++cycle)
        qm_sound_bus_advance(sound, cycle);
    assert(qm_sound_bus_read_ram(sound, 0xD000) == drained);
    assert(qm_sound_bus_opcode_seen(sound, 0x00, 0x76)); /* HALT now fetched. */
    assert(!qm_sound_bus_opcode_seen(sound, 0x00, 0x18)); /* JR still never. */
    assert(qm_machine_sound_bus_state(machine).interrupt_mode == 1);

    uint64_t digest = qm_sound_bus_digest(sound);
    qm_machine_destroy(machine);
    return digest;
}

static void im1_case(void)
{
    uint64_t first = im1_scenario();
    uint64_t second = im1_scenario();
    assert(first == second);
}

/* The authored timer scenario: the guest programs both OPM timers, loads and
 * enables them, then EI. The IM 1 handler at 0x0038 reads status, records it,
 * clears exactly the observed timer through 0x14 and counts the entry. One
 * entry per expiry, no re-entry storm, and the line drops on the clear write.
 * Timer A is 448 native samples and timer B 176 for the retail values. */
static void timer_irq_case(void)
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
    pc = z80_di(code, pc);
    pc = z80_im1(code, pc);
    pc = z80_ld_sp(code, pc, 0xD7FF);
    pc = z80_ld_a_imm(code, pc, 0x10); /* Timer A high register. */
    pc = z80_ld_mem_a(code, pc, 0xF000);
    pc = z80_ld_a_imm(code, pc, 0x90);
    pc = z80_ld_mem_a(code, pc, 0xF001);
    pc = z80_ld_a_imm(code, pc, 0x11); /* Timer A low register. */
    pc = z80_ld_mem_a(code, pc, 0xF000);
    pc = z80_ld_a_imm(code, pc, 0x00);
    pc = z80_ld_mem_a(code, pc, 0xF001);
    pc = z80_ld_a_imm(code, pc, 0x12); /* Timer B register. */
    pc = z80_ld_mem_a(code, pc, 0xF000);
    pc = z80_ld_a_imm(code, pc, 0xF5);
    pc = z80_ld_mem_a(code, pc, 0xF001);
    pc = z80_ld_a_imm(code, pc, 0x14); /* Mode register: load and enable both. */
    pc = z80_ld_mem_a(code, pc, 0xF000);
    pc = z80_ld_a_imm(code, pc, 0x0F);
    pc = z80_ld_mem_a(code, pc, 0xF001);
    pc = z80_ei(code, pc);
    size_t loop = pc;
    pc = z80_nop(code, pc);
    (void)z80_jr(code, pc, 0x18); /* JR loop */
    assert(pc + 2 <= 0x38);
    z80_patch_jr(code, pc, loop);

    size_t h = 0x38;
    h = z80_push_af(code, h);
    h = z80_ld_a_mem(code, h, 0xF001);
    h = z80_ld_mem_a(code, h, 0xD001); /* Last observed status. */
    h = z80_bit_0_a(code, h);
    size_t to_b = z80_jr(code, h, 0x28); /* JR Z, timer B path. */
    h += 2;
    h = z80_ld_hl(code, h, 0xD000); /* Timer A entry count. */
    h = z80_inc_hl(code, h);
    h = z80_ld_a_imm(code, h, 0x14);
    h = z80_ld_mem_a(code, h, 0xF000);
    h = z80_ld_a_imm(code, h, 0x1F); /* Reset A, keep both loaded. */
    h = z80_ld_mem_a(code, h, 0xF001);
    size_t to_done = z80_jr(code, h, 0x18);
    h += 2;
    size_t b_path = h;
    h = z80_ld_hl(code, h, 0xD002); /* Timer B entry count. */
    h = z80_inc_hl(code, h);
    h = z80_ld_a_imm(code, h, 0x14);
    h = z80_ld_mem_a(code, h, 0xF000);
    h = z80_ld_a_imm(code, h, 0x2F); /* Reset B, keep both loaded. */
    h = z80_ld_mem_a(code, h, 0xF001);
    size_t done = h;
    h = z80_pop_af(code, h);
    h = z80_ei(code, h);
    h = z80_reti(code, h);
    assert(h < QM_FFIGHT_Z80_BYTES);
    z80_patch_jr(code, to_b, b_path);
    z80_patch_jr(code, to_done, done);

    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    assert(qm_machine_sound_bus_state(machine).ym_timer_a == 0u);

    const uint64_t frames = 4;
    for (uint64_t cycle = 1; cycle <= frames * FRAME_CYCLES; ++cycle)
        qm_sound_bus_advance(sound, cycle);

    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    /* The first status read is on frame 1, so the 1-based fields must be 1;
     * the old 0-based assignment yields 0 and fails here. */
    assert(state.ym_a_frame == 1u);
    assert(state.ym_b_frame == 1u);
    uint8_t count_a = qm_sound_bus_read_ram(sound, 0xD000);
    uint8_t count_b = qm_sound_bus_read_ram(sound, 0xD002);
    uint8_t last_status = qm_sound_bus_read_ram(sound, 0xD001);
    /* Four frames are about 3752 native samples: A ~8, B ~21. A wrong clock
     * unit lands far outside these ranges. */
    assert(state.ym_timer_a >= 6u && state.ym_timer_a <= 10u);
    assert(state.ym_timer_b >= 17u && state.ym_timer_b <= 24u);
    assert(count_a > 0u && count_b > 0u);
    /* One handler entry per expiry: the handler count never exceeds the device
     * expiry count, and at most one expiry is pending at the boundary. */
    assert((uint32_t)count_a <= state.ym_timer_a);
    assert(state.ym_timer_a - (uint32_t)count_a <= 1u);
    assert((uint32_t)count_b <= state.ym_timer_b);
    assert(state.ym_timer_b - (uint32_t)count_b <= 1u);
    /* The observed status carries a timer bit, never busy: the clear write
     * drops the line and the next entry waits for the next expiry. */
    assert((last_status & 0x03u) != 0u);
    assert((last_status & 0x80u) == 0u);
    assert(state.ym_status_reads >= count_a + count_b);
    assert(state.ym_clear_a >= count_a);
    assert(state.ym_clear_b >= count_b);
    assert(state.deficit_max < DEFICIT_LIMIT);
    qm_machine_destroy(machine);
}

/* The fixture can program both timers without changing PHASE2_BYTES or the
 * QMD0 v3 header: the written Z80 image stays inside the fixed member. */
static void fixture_timer_case(void)
{
    assert(PHASE2_BYTES == PHASE2_SAMPLE + 128);
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(PHASE2_TIMERS);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    assert(qm_machine_reset(machine));

    /* The authored program polls the command latch before its register run. */
    put(qm_machine_bus(machine), 0x800180, 1, 0x01);
    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.ym_timer_a > 0u);
    assert(state.ym_timer_b > 0u);
    assert(state.ym_writes > 0u);
    assert(state.ym_order != UINT64_C(0xcbf29ce484222325));
    qm_machine_destroy(machine);
}

/* The digest replay control: the same twelve-frame authored scene twice from
 * fresh machines must yield an identical sound-state digest and an identical
 * FNV-1a 64 fold over the 16-bit little-endian PCM byte stream. */
static const uint32_t digest_buttons[] = {
    QM_P1_START, QM_P1_COIN, QM_P1_COIN, QM_P1_START, QM_P1_RIGHT
};

static uint64_t pcm_fold(uint64_t hash, int16_t sample)
{
    uint16_t word = (uint16_t)sample;
    hash = (hash ^ (uint64_t)(word & 0xFFu)) * UINT64_C(0x100000001b3);
    hash = (hash ^ (uint64_t)(word >> 8)) * UINT64_C(0x100000001b3);
    return hash;
}

static uint64_t digest_scene(uint64_t *pcm_out)
{
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(0);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    assert(qm_machine_reset(machine));

    uint64_t pcm = UINT64_C(0xcbf29ce484222325);
    qm_frame frame = {0};
    for (size_t i = 0; i < 12; ++i) {
        uint32_t input = i < sizeof(digest_buttons) / sizeof(digest_buttons[0])
                       ? digest_buttons[i] : 0;
        assert(qm_machine_run_frame(machine, input, &frame));
        for (size_t s = 0; s < frame.pcm_count; ++s)
            pcm = pcm_fold(pcm, frame.pcm[s]);
    }
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    uint64_t digest = qm_sound_bus_digest(sound);
    qm_machine_destroy(machine);
    *pcm_out = pcm;
    return digest;
}

static void digest_replay_case(void)
{
    uint64_t first_pcm = 0, second_pcm = 0;
    uint64_t first = digest_scene(&first_pcm);
    uint64_t second = digest_scene(&second_pcm);
    assert(first != 0);
    assert(first_pcm != 0);
    assert(first == second);
    assert(first_pcm == second_pcm);
}

/* The digest is the cross-reference identity, so it must change when a folded
 * field changes. Two freshly reset buses start identical; one command-latch
 * byte makes exactly one folded field differ. */
static void digest_sensitivity_case(void)
{
    qm_sound_bus *first = qm_sound_bus_init();
    qm_sound_bus *second = qm_sound_bus_init();
    assert(first && second);
    qm_sound_bus_reset(first, NULL, NULL, 0, NULL, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    qm_sound_bus_reset(second, NULL, NULL, 0, NULL, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    uint64_t base = qm_sound_bus_digest(first);
    assert(base != 0);
    assert(base == qm_sound_bus_digest(second));

    qm_sound_bus_latch_write(second, 0x800180u, 2, 0x00ab);
    uint64_t changed = qm_sound_bus_digest(second);
    assert(changed != base);
    /* Folding the same state again is stable, so the difference is the field. */
    assert(changed == qm_sound_bus_digest(second));
    qm_sound_bus_dispose(first);
    qm_sound_bus_dispose(second);
}

/* One valid phrase entry 0 (start 8, stop 15) with non-zero ADPCM nibbles, so a
 * started voice contributes a non-zero OKI term to the frame. */
static void fill_oki_phrase(uint8_t *samples)
{
    samples[0] = 0;
    samples[1] = 0;
    samples[2] = 8;
    samples[3] = 0;
    samples[4] = 0;
    samples[5] = 15;
    for (size_t i = 8; i < 16; ++i)
        samples[i] = 0x77;
}

/* One long phrase entry 0 (start 8, stop 127 of the 128-byte authored image)
 * with slowly rising nibbles, so a started voice plays across a whole frame
 * (~127 native samples at divisor 132) and keeps playing into the next. */
static void fill_long_oki_phrase(uint8_t *samples)
{
    samples[0] = 0;
    samples[1] = 0;
    samples[2] = 8;
    samples[3] = 0;
    samples[4] = 0;
    samples[5] = 127;
    for (size_t i = 8; i < 128; ++i)
        samples[i] = 0x10; /* Nibbles 1,0: a slow rise, step index stays 0. */
}

/* A non-interactive cart selects the four-voice backend automatically. The
 * caller supplies the Z80 stub; `with_phrase` installs the phrase entry. */
static qm_machine *four_voice_machine(const uint8_t *program, size_t program_size,
                                      bool with_phrase)
{
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = false;
    cart->cps_startup = true;
    if (with_phrase)
        fill_oki_phrase(cart->samples);
    memcpy(cart->z80, program, program_size);
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));
    return machine;
}

/* The authored four-voice control: an interactive cart, so retail_board() is
 * false, that explicitly selects the four-voice backend. It shares the backend
 * with retail content, so it proves the gain is keyed on the content kind and
 * not on the backend enum. */
static qm_machine *authored_four_voice_machine(const uint8_t *program,
                                               size_t program_size)
{
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = true;
    cart->cps_startup = false;
    fill_oki_phrase(cart->samples);
    memcpy(cart->z80, program, program_size);
    qm_machine_install_cart(machine, cart);
    qm_machine_set_oki_backend(machine, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    assert(qm_machine_reset(machine));
    return machine;
}

/* The retail gain seam end to end: a retail-shaped cart carries
 * QM_SOUND_RETAIL_GAIN_Q15, an identical retail twin reset to unity and an
 * authored four-voice twin of the same shape prove where the scale applies.
 * Both the YM and the OKI source are live, so the scene distinguishes scaling
 * the int64 sum once from scaling either term; the YM oscillation also drives
 * the mix negative, exercising the sign branch of the rounding. Every
 * unsaturated retail sample must be the half-away-from-zero Q15 scale of its
 * unity twin, and the authored twin must equal the unity twin exactly. */
static void retail_gain_case(void)
{
    uint8_t program[PROGRAM_BYTES];
    size_t pc = z80_ym_voice_writes(program, 0);
    pc = z80_ld_a_imm(program, pc, 0x80); /* Select sample 0. */
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_ld_a_imm(program, pc, 0x10); /* Start voice 0 at volume 0. */
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_halt(program, pc);
    assert(pc < sizeof(program));

    qm_machine *retail = four_voice_machine(program, pc, true);
    qm_machine *unity = four_voice_machine(program, pc, true);
    qm_sound_bus *unity_sound = qm_machine_sound_bus(unity);
    assert(unity_sound);
    qm_sound_bus_set_output_gain_q15(unity_sound, QM_SOUND_GAIN_UNITY_Q15);
    qm_machine *authored = authored_four_voice_machine(program, pc);

    qm_frame retail_frame = {0};
    qm_frame unity_frame = {0};
    qm_frame authored_frame = {0};
    assert(qm_machine_run_frame(retail, 0, &retail_frame));
    assert(qm_machine_run_frame(unity, 0, &unity_frame));
    assert(qm_machine_run_frame(authored, 0, &authored_frame));
    assert(retail_frame.pcm_count == unity_frame.pcm_count);
    assert(authored_frame.pcm_count == unity_frame.pcm_count);

    uint32_t compared = 0;
    uint32_t scaled = 0;
    uint32_t negative = 0;
    for (size_t i = 0; i < unity_frame.pcm_count; ++i) {
        int16_t base = unity_frame.pcm[i];
        assert(authored_frame.pcm[i] == base);
        if (base == INT16_MAX || base == INT16_MIN)
            continue;
        if (base < 0)
            ++negative;
        int16_t expected =
            clamp_sample64(scale_q15_oracle(base, QM_SOUND_RETAIL_GAIN_Q15));
        assert(retail_frame.pcm[i] == expected);
        if (retail_frame.pcm[i] != base)
            ++scaled;
        ++compared;
    }
    assert(compared > 0);
    assert(scaled > 0);
    /* Both signs must be compared, or the half-away-from-zero offset's sign
     * branch would go unproven: an unconditional positive offset still rounds
     * positive samples identically. */
    assert(negative > 0);
    printf("retail gain: compared=%u scaled=%u negative=%u\n", compared, scaled,
           negative);

    qm_machine_destroy(retail);
    qm_machine_destroy(unity);
    qm_machine_destroy(authored);
}

/* The same four-voice machine with the long phrase entry, for a voice that
 * outlives a frame. */
static qm_machine *four_voice_long_phrase_machine(const uint8_t *program,
                                                  size_t program_size)
{
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = PROGRAM_BYTES;
    cart->interactive = false;
    cart->cps_startup = true;
    fill_long_oki_phrase(cart->samples);
    memcpy(cart->z80, program, program_size);
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));
    return machine;
}

/* The four-voice authored slice: pin 7, a select/second-half pair that starts
 * voice 0, then a status read into RAM. The stored byte is the real 0xF0 | 1
 * status, not the authored backend's zero, and the same frame carries a
 * non-zero OKI contribution. */
static void four_voice_status_case(void)
{
    uint8_t program[64];
    size_t pc = 0;
    pc = z80_ld_a_imm(program, pc, 1);
    pc = z80_ld_mem_a(program, pc, 0xf006);
    pc = z80_ld_a_imm(program, pc, 0x80); /* Select sample 0. */
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_ld_a_imm(program, pc, 0x10); /* Second half: voice 0, volume 0. */
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_ld_a_mem(program, pc, 0xf002); /* Real status: voice 0 playing. */
    pc = z80_ld_mem_a(program, pc, 0xD000);
    pc = z80_ld_a_imm(program, pc, 0x5A); /* Marker: the status read happened. */
    pc = z80_ld_mem_a(program, pc, 0xD001);
    pc = z80_halt(program, pc);
    assert(pc < sizeof(program));

    qm_machine *machine = four_voice_machine(program, pc, true);
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));

    assert(qm_sound_bus_read_ram(sound, 0xD000) == 0xF1);
    assert(qm_sound_bus_read_ram(sound, 0xD001) == 0x5A);
    assert(has_signal(&frame));
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.pin7 == 1);
    assert(state.oki_divisor == 132);
    assert(state.oki_status_reads >= 1);
    assert(state.oki_writes >= 2);
    assert(state.oki_first_cmd_frame == 1);
    assert(state.clip_run_max <= (uint32_t)QM_SOUND_CLIP_RUN_LIMIT);
    qm_machine_destroy(machine);
}

/* A freshly reset four-voice bus reports pin 7 high / divisor 132, the device
 * snapshot matching qm_oki, and an idle OKI contributes exactly zero samples
 * both before any command and after a reset. */
static void four_voice_reset_case(void)
{
    static const uint8_t halt_z80[] = {0x76};
    qm_machine *machine = four_voice_machine(halt_z80, sizeof(halt_z80), false);
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);

    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.pin7 == 1);
    assert(state.oki_divisor == 132);
    assert(state.oki_playing_mask == 0);
    assert(state.oki_status == 0xF0);

    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));
    for (size_t s = 0; s < frame.pcm_count; ++s)
        assert(frame.pcm[s] == 0);

    assert(qm_machine_reset(machine));
    assert(qm_machine_run_frame(machine, 0, &frame));
    for (size_t s = 0; s < frame.pcm_count; ++s)
        assert(frame.pcm[s] == 0);
    qm_machine_destroy(machine);
}

/* Two freshly reset four-voice buses digest identically and non-zero, and a
 * voice started through the guest changes the digest. */
static void four_voice_digest_case(void)
{
    qm_sound_bus *first = qm_sound_bus_init();
    qm_sound_bus *second = qm_sound_bus_init();
    assert(first && second);
    qm_sound_bus_reset(first, NULL, NULL, 0, NULL, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    qm_sound_bus_reset(second, NULL, NULL, 0, NULL, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    uint64_t fresh = qm_sound_bus_digest(first);
    assert(fresh != 0);
    assert(fresh == qm_sound_bus_digest(second));
    assert(fresh == qm_sound_bus_digest(first));
    qm_sound_bus_dispose(first);
    qm_sound_bus_dispose(second);

    uint8_t program[32];
    size_t pc = 0;
    pc = z80_ld_a_imm(program, pc, 0x80);
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_ld_a_imm(program, pc, 0x10);
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_halt(program, pc);
    assert(pc < sizeof(program));

    qm_machine *machine = four_voice_machine(program, pc, true);
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    uint64_t before = qm_sound_bus_digest(sound);
    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));
    uint64_t after = qm_sound_bus_digest(sound);
    assert(after != before);
    assert(after == qm_sound_bus_digest(sound));
    qm_machine_destroy(machine);
}

/* A status read on the four-voice backend reflects voices that already ended
 * at the read cycle: after a bounded delay the same voice reads 0xF0, not
 * 0xF1. The producer is brought current to the read cycle first. */
static void four_voice_status_end_case(void)
{
    uint8_t program[64];
    size_t pc = 0;
    pc = z80_ld_a_imm(program, pc, 0x80);
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_ld_a_imm(program, pc, 0x10);
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_ld_bc(program, pc, 0x0400); /* ~74,000 main cycles, well past end. */
    size_t loop = pc;
    pc = z80_dec_bc(program, pc);
    pc = z80_ld_a_b(program, pc);
    pc = z80_or_c(program, pc);
    size_t branch = z80_jr(program, pc, 0x20); /* JR NZ,loop */
    pc += 2;
    z80_patch_jr(program, branch, loop);
    pc = z80_ld_a_mem(program, pc, 0xf002);
    pc = z80_ld_mem_a(program, pc, 0xD000);
    pc = z80_halt(program, pc);
    assert(pc < sizeof(program));

    qm_machine *machine = four_voice_machine(program, pc, true);
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));
    assert(qm_sound_bus_read_ram(sound, 0xD000) == 0xF0);
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.oki_playing_mask == 0);
    qm_machine_destroy(machine);
}

/* A four-voice OKI source at a silent command volume (9) is playing but
 * contributes exactly zero, so the mixed sample is the YM path alone (idle
 * here, so zero) and no clipping is possible. */
static void four_voice_muted_case(void)
{
    uint8_t program[32];
    size_t pc = 0;
    pc = z80_ld_a_imm(program, pc, 0x80); /* Select sample 0. */
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_ld_a_imm(program, pc, 0x19); /* Second half: voice 0, volume 9. */
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_halt(program, pc);
    assert(pc < sizeof(program));

    qm_machine *machine = four_voice_machine(program, pc, true);
    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));
    assert(frame.pcm_count == SILENT_SAMPLES_LOW || frame.pcm_count == SILENT_SAMPLES_HIGH);
    for (size_t s = 0; s < frame.pcm_count; ++s)
        assert(frame.pcm[s] == 0);
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.oki_nonzero == 0);
    assert(state.clip_samples == 0);
    assert(state.clip_run_max == 0);
    qm_machine_destroy(machine);
}

/* The bounded OKI event ring records every 0xF002 write with a 1-based frame,
 * on the authored backend too, and refuses a future or evicted index. */
static void oki_event_ring_case(void)
{
    uint8_t *rom = calloc(QM_FFIGHT_Z80_BYTES, 1);
    assert(rom);
    size_t pc = 0;
    pc = z80_ld_a_imm(rom, pc, 0x81);
    pc = z80_ld_mem_a(rom, pc, 0xf002);
    pc = z80_ld_a_imm(rom, pc, 0x10);
    pc = z80_ld_mem_a(rom, pc, 0xf002);
    pc = z80_halt(rom, pc);
    assert(pc < QM_FFIGHT_Z80_BYTES);

    qm_sound_bus *bus = qm_sound_bus_init();
    assert(bus);
    qm_sound_bus_reset(bus, rom, NULL, 0, NULL, QM_SOUND_OKI_BACKEND_AUTHORED);
    for (uint64_t cycle = 1; cycle <= FRAME_CYCLES; ++cycle)
        qm_sound_bus_advance(bus, cycle);
    uint64_t count = qm_sound_bus_oki_event_count(bus);
    assert(count >= 2);
    uint32_t frame = 0;
    uint8_t value = 0;
    assert(qm_sound_bus_oki_event(bus, 0, &frame, &value));
    assert(frame == 1);
    assert(value == 0x81);
    assert(qm_sound_bus_oki_event(bus, 1, &frame, &value));
    assert(frame == 1);
    assert(value == 0x10);
    /* A future index is refused. */
    assert(!qm_sound_bus_oki_event(bus, count, &frame, &value));

    /* A 70-write burst overruns the 64-entry ring: the oldest indices are
     * evicted and refused, the newest is kept. */
    memset(rom, 0, QM_FFIGHT_Z80_BYTES);
    pc = 0;
    rom[pc++] = 0x06; /* LD B,70 */
    rom[pc++] = 70;
    size_t loop = pc;
    pc = z80_ld_a_imm(rom, pc, 0x55);
    pc = z80_ld_mem_a(rom, pc, 0xf002);
    size_t branch = pc;
    rom[pc++] = 0x10; /* DJNZ loop */
    rom[pc++] = (uint8_t)((int)loop - (int)(branch + 2));
    pc = z80_halt(rom, pc);
    assert(pc < QM_FFIGHT_Z80_BYTES);
    qm_sound_bus_reset(bus, rom, NULL, 0, NULL, QM_SOUND_OKI_BACKEND_AUTHORED);
    for (uint64_t cycle = 1; cycle <= FRAME_CYCLES; ++cycle)
        qm_sound_bus_advance(bus, cycle);
    count = qm_sound_bus_oki_event_count(bus);
    assert(count == 70);
    assert(!qm_sound_bus_oki_event(bus, 0, &frame, &value));
    assert(qm_sound_bus_oki_event(bus, count - 1, &frame, &value));
    assert(frame == 1 && value == 0x55);
    qm_sound_bus_dispose(bus);
    free(rom);
}

/* Append a BC-countdown busy loop (DEC BC; LD A,B; OR C; JR NZ) and return the
 * pc after the loop. About 26 T-states per iteration, so 800 iterations is a
 * little over a third of a frame. */
static size_t z80_busy_loop(uint8_t *code, size_t pc, unsigned iterations)
{
    pc = z80_ld_bc(code, pc, iterations);
    size_t top = pc;
    pc = z80_dec_bc(code, pc);
    pc = z80_ld_a_b(code, pc);
    pc = z80_or_c(code, pc);
    size_t branch = z80_jr(code, pc, 0x20);
    pc += 2;
    z80_patch_jr(code, branch, top);
    return pc;
}

/* The one rate-change vertical slice: a voice plays, the guest writes pin 7 low
 * mid-frame, and the voice keeps playing. The native frontier and the resampler
 * phase are re-anchored at the change cycle and only the resampler step changes.
 * The no-restart criterion is a declared delta bound: the largest consecutive
 * sample step in the 32 samples after the change is at most twice the largest
 * step in the 32 samples before it. A restart, a phase reset or a native
 * catch-up burst shows up as a far larger jump. */
static void mid_playback_pin7_case(void)
{
    uint8_t program[96];
    size_t pc = 0;
    pc = z80_ld_a_imm(program, pc, 1);
    pc = z80_ld_mem_a(program, pc, 0xf006); /* Pin 7 high: divisor 132. */
    pc = z80_ld_a_imm(program, pc, 0x80);   /* Select sample 0. */
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_ld_a_imm(program, pc, 0x10);   /* Start voice 0, volume 0. */
    pc = z80_ld_mem_a(program, pc, 0xf002);
    pc = z80_busy_loop(program, pc, 800);
    pc = z80_ld_a_imm(program, pc, 0);      /* Pin 7 low mid-playback: 165. */
    pc = z80_ld_mem_a(program, pc, 0xf006);
    pc = z80_busy_loop(program, pc, 800);
    pc = z80_ld_a_mem(program, pc, 0xf002); /* Status: still 0xF1. */
    pc = z80_ld_mem_a(program, pc, 0xD000);
    pc = z80_halt(program, pc);
    assert(pc < sizeof(program));

    qm_machine *machine = four_voice_long_phrase_machine(program, pc);
    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);

    /* Watch each main cycle so the change is located at its exact output
     * index: the first sample generated under the new step follows it. */
    uint64_t change_index = 0;
    uint64_t native_at_change = 0;
    bool changed = false;
    for (uint64_t cycle = 1; cycle <= FRAME_CYCLES; ++cycle) {
        qm_sound_bus_advance(sound, cycle);
        if (!changed && qm_machine_sound_bus_state(machine).pin7 == 0) {
            qm_sound_bus_state at = qm_machine_sound_bus_state(machine);
            change_index = qm_sound_bus_pcm_emitted(sound);
            native_at_change = at.oki_native_emitted;
            changed = true;
        }
    }
    assert(changed);
    assert(change_index >= 32u && change_index + 32u < (uint64_t)SILENT_SAMPLES_LOW);

    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));
    assert(frame.pcm_count == SILENT_SAMPLES_LOW || frame.pcm_count == SILENT_SAMPLES_HIGH);
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(qm_sound_bus_read_ram(sound, 0xD000) == 0xF1u); /* Voice 0 still playing. */
    assert(state.oki_playing_mask == 1u);
    assert(state.pin7 == 0u);
    assert(state.oki_divisor == 165u);
    /* The native frontier keeps advancing; it is not re-derived from zero. */
    assert(state.oki_native_emitted > native_at_change);

    int32_t before_max = 0;
    for (uint64_t i = change_index - 32u; i + 1u < change_index; ++i) {
        int32_t delta = (int32_t)qm_sound_bus_pcm_at(sound, i + 1u) -
                        (int32_t)qm_sound_bus_pcm_at(sound, i);
        if (delta < 0)
            delta = -delta;
        if (delta > before_max)
            before_max = delta;
    }
    int32_t after_max = 0;
    for (uint64_t i = change_index - 1u; i + 1u <= change_index + 31u; ++i) {
        int32_t delta = (int32_t)qm_sound_bus_pcm_at(sound, i + 1u) -
                        (int32_t)qm_sound_bus_pcm_at(sound, i);
        if (delta < 0)
            delta = -delta;
        if (delta > after_max)
            after_max = delta;
    }
    bool nonzero_after = false;
    for (uint64_t i = change_index; i < change_index + 32u; ++i) {
        if (qm_sound_bus_pcm_at(sound, i) != 0)
            nonzero_after = true;
    }
    assert(nonzero_after);
    assert(before_max > 0);
    assert(after_max <= 2 * before_max);
    qm_machine_destroy(machine);
}

/* The runtime rate arithmetic: one complete interior frame advances the OKI
 * native stream by 127 or 128 samples at divisor 132 and by 101 or 102 at
 * divisor 165, from floor(167,680 / (10 * divisor)) plus the at-most-one-sample
 * interpolation lead. The exact rational rates are 1,000,000/132 =
 * 7,575.75... Hz and 1,000,000/165 = 6,060.60... Hz, which differ from MAME's
 * floored 7,575 Hz and 6,060 Hz stream rates by less than the declared 0.01%.
 * The first boundary also fills the two-tap native history, so the advance is
 * measured between frame boundaries 1 and 2. */
static void oki_rate_case(void)
{
    static const struct {
        uint8_t pin;
        uint32_t low;
        uint32_t high;
        uint16_t divisor;
    } rates[] = {{1u, 127u, 128u, 132u}, {0u, 101u, 102u, 165u}};
    for (size_t r = 0; r < sizeof(rates) / sizeof(rates[0]); ++r) {
        uint8_t program[32];
        size_t pc = 0;
        pc = z80_ld_a_imm(program, pc, rates[r].pin);
        pc = z80_ld_mem_a(program, pc, 0xf006);
        pc = z80_ld_a_imm(program, pc, 0x80);
        pc = z80_ld_mem_a(program, pc, 0xf002);
        pc = z80_ld_a_imm(program, pc, 0x10);
        pc = z80_ld_mem_a(program, pc, 0xf002);
        pc = z80_halt(program, pc);
        assert(pc < sizeof(program));

        qm_machine *machine = four_voice_long_phrase_machine(program, pc);
        qm_frame frame = {0};
        assert(qm_machine_run_frame(machine, 0, &frame));
        uint64_t first = qm_machine_sound_bus_state(machine).oki_native_emitted;
        assert(qm_machine_run_frame(machine, 0, &frame));
        qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
        uint64_t advance = state.oki_native_emitted - first;
        assert(state.pin7 == rates[r].pin);
        assert(state.oki_divisor == rates[r].divisor);
        assert(advance >= rates[r].low && advance <= rates[r].high);
        qm_machine_destroy(machine);
    }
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
    authored_four_voice_case();
    four_voice_cumulative_case();
    pcm_slice_case();
    pcm_window_case();
    four_voice_split_case();
    open_bus_port_case();
    map_case();
    latch_case();
    read_twice_case();
    im1_case();
    timer_irq_case();
    fixture_timer_case();
    digest_replay_case();
    digest_sensitivity_case();
    four_voice_status_case();
    four_voice_status_end_case();
    four_voice_reset_case();
    four_voice_digest_case();
    four_voice_muted_case();
    oki_event_ring_case();
    four_voice_gain_case();
    retail_gain_case();
    mid_playback_pin7_case();
    oki_rate_case();
    return 0;
}
