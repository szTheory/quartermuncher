/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_internal.h"
#include "qm_machine.h"
#include "phase2_fixture.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

enum { CAPTURE_PCM = 806 };

typedef struct {
    int16_t pcm[CAPTURE_PCM];
    size_t count;
    uint32_t high;
    uint32_t low;
    uint32_t clear;
} observation;

static uint16_t state(qm_machine *machine, uint32_t address)
{
    uint16_t value;
    assert(qm_machine_read_word(machine, address, &value));
    return value;
}

static uint32_t pixel(const qm_frame *frame, unsigned x, unsigned y)
{
    return frame->pixels[y * QM_VIDEO_WIDTH + x];
}

static size_t first_signal(const int16_t *pcm, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (pcm[i] != 0)
            return i;
    }
    return count;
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

static observation run_scene(unsigned control)
{
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(control);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES - 1) == QM_LOAD_SIZE);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    assert(qm_machine_reset(machine));

    qm_frame frame;
    /* A start before a credit cannot enter the interactive state. */
    assert(qm_machine_run_frame(machine, QM_P1_START, &frame));
    assert(frame.cycles == 167680);
    assert(frame.pcm_count == 804 && first_signal(frame.pcm, frame.pcm_count) == frame.pcm_count);
    assert(state(machine, 0xff0020) == 0);
    assert(state(machine, 0xff0024) == 0);
    assert(qm_machine_run_frame(machine, QM_P1_COIN, &frame));
    assert(state(machine, 0xff0020) == 1);
    assert(qm_machine_run_frame(machine, QM_P1_COIN, &frame));
    assert(state(machine, 0xff0020) == 1);
    assert(first_signal(frame.pcm, frame.pcm_count) == frame.pcm_count);
    assert(qm_machine_run_frame(machine, QM_P1_START, &frame));
    assert(frame.cycles == 670720);
    assert(state(machine, 0xff0020) == 0);
    assert(state(machine, 0xff0024) == 1);
    if (control == 0) {
        assert(pixel(&frame, 176, 96) == 0x0000ffu);
        assert(pixel(&frame, 178, 96) == 0x00ff00u);
        assert(pixel(&frame, 180, 96) == 0);
    }

    observation result = {0};
    result.count = frame.pcm_count;
    assert(result.count <= CAPTURE_PCM);
    memcpy(result.pcm, frame.pcm, frame.pcm_count * sizeof(*frame.pcm));
    assert(qm_machine_run_frame(machine, QM_P1_RIGHT, &frame));
    result.high = pixel(&frame, 176, 96);
    result.low = pixel(&frame, 178, 96);
    result.clear = pixel(&frame, 180, 96);
    assert(qm_machine_run_frame(machine, 0, &frame));
    if (control == 0) {
        assert(pixel(&frame, 178, 96) == 0x00ff00u);
        assert(pixel(&frame, 200, 96) == 0xff0000u);
        assert(pixel(&frame, 216, 96) == 0);
    }
    for (unsigned i = 6; i < 12; ++i)
        assert(qm_machine_run_frame(machine, 0, &frame));
    assert(first_signal(frame.pcm, frame.pcm_count) == frame.pcm_count);
    assert(qm_machine_reset(machine));
    assert(qm_machine_run_frame(machine, 0, &frame));
    assert(state(machine, 0xff0024) == 0);
    assert(first_signal(frame.pcm, frame.pcm_count) == frame.pcm_count);
    qm_machine_destroy(machine);
    return result;
}

/* The four-voice scene on the qm_oki backend. The same input sequence as
 * run_scene drives the interactive state; the observation is frame 6, after all
 * four OKI voices have started and the retrigger loop is running. Each control
 * bit keeps the scene identical except for the source it disables. */
static observation run_four_voice_scene(unsigned control)
{
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(PHASE2_FOUR_VOICES | control);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    /* Select qm_oki before reset so the authored control runs the four-voice
     * device while every control-0 scene keeps the qm_sound backend. */
    qm_machine_set_oki_backend(machine, QM_SOUND_OKI_BACKEND_FOUR_VOICE);
    assert(qm_machine_reset(machine));

    static const uint32_t buttons[5] = {
        QM_P1_START, QM_P1_COIN, QM_P1_COIN, QM_P1_START, QM_P1_RIGHT
    };
    qm_frame frame = {0};
    observation result = {0};
    for (unsigned index = 0; index < 6; ++index) {
        uint32_t input = index < 5 ? buttons[index] : 0;
        assert(qm_machine_run_frame(machine, input, &frame));
        if (index == 5u) {
            result.count = frame.pcm_count;
            assert(result.count <= CAPTURE_PCM);
            memcpy(result.pcm, frame.pcm, frame.pcm_count * sizeof(*frame.pcm));
        }
    }
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    if ((control & PHASE2_NO_OKI) != 0u) {
        /* The no-OKI control consumes every select as pending but starts no
         * voice, so the OKI contribution is structurally zero. */
        assert(state.oki_playing_mask == 0u);
        assert(state.oki_nonzero == 0u);
    }
    qm_machine_destroy(machine);
    return result;
}

/* The old planted 0xFF fault is retired: the general core executes 0xFF as
 * RST 38h, so a valid control reads an unmapped address instead. The bus counts
 * one decode hole, returns 0xFF, and the guest stores it in RAM without a
 * fault. */
static void sound_bus_hole(void)
{
    /* A retail restart vector and a main CPU that stops immediately. */
    static const uint8_t idle[] = {
        0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
        0x4e, 0x72, 0x27, 0x00 /* STOP. */
    };
    /* LD A,(0xE000); LD (0xD000),A; HALT */
    static const uint8_t hole[] = {0x3a, 0x00, 0xe0, 0x32, 0x00, 0xd0, 0x76};
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, idle, sizeof(idle));
    cart->program_size = 0x100;
    cart->interactive = false;
    cart->cps_startup = true;
    memcpy(cart->z80, hole, sizeof(hole));
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));

    qm_frame frame = {0};
    assert(qm_machine_run_frame(machine, 0, &frame));
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.holes_read == 1);
    assert(state.holes_write == 0);
    assert(qm_sound_bus_read_ram(qm_machine_sound_bus(machine), 0xd000) == 0xff);
    qm_machine_destroy(machine);
}

/* The v3 program walks the real map through the authored fixture: fade latch,
 * fixed ROM, both bank entries, RAM read-back, a read/write decode hole and
 * pin 7, all observed through the same decode the retail program uses. */
static void real_map_scene(void)
{
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(0);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    memset(fixture, 0, PHASE2_BYTES);
    free(fixture);
    assert(qm_machine_reset(machine));

    qm_frame frame;
    assert(qm_machine_run_frame(machine, QM_P1_START, &frame));
    assert(qm_machine_run_frame(machine, QM_P1_COIN, &frame));
    assert(qm_machine_run_frame(machine, QM_P1_COIN, &frame));
    assert(qm_machine_run_frame(machine, QM_P1_START, &frame));

    qm_sound_bus *sound = qm_machine_sound_bus(machine);
    assert(sound);
    assert(qm_sound_bus_read_ram(sound, 0xd000) == 0x00); /* Fade latch, never written. */
    assert(qm_sound_bus_read_ram(sound, 0xd001) == 0x11); /* Fixed ROM 0x7FFF. */
    assert(qm_sound_bus_read_ram(sound, 0xd002) == 0x40); /* Bank 0 at 0x8000. */
    assert(qm_sound_bus_read_ram(sound, 0xd003) == 0x80); /* Bank 1 at 0x8000. */
    assert(qm_sound_bus_read_ram(sound, 0xd004) == 0xff); /* Hole read. */
    assert(qm_sound_bus_read_ram(sound, 0xd7fe) == 0x22); /* RAM read-back. */
    assert(qm_sound_bus_read_ram(sound, 0xd7ff) == 0x22);
    qm_sound_bus_state bus = qm_machine_sound_bus_state(machine);
    assert(bus.holes_read == 1);
    assert(bus.holes_write == 1);
    assert(bus.bank == 0);
    assert(bus.pin7 == 1);
    qm_machine_destroy(machine);
}

/* Only versions 1 and 3 are admitted; 2, any other version, a bad reserved
 * byte and a wrong member size each take their declared code. */
static void version_refusals(void)
{
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(0);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);

    uint8_t *copy = malloc(PHASE2_BYTES);
    assert(copy);
    memcpy(copy, fixture, PHASE2_BYTES);
    copy[4] = 2;
    assert(qm_machine_load(machine, copy, PHASE2_BYTES) == QM_LOAD_VERSION);
    copy[4] = 4;
    assert(qm_machine_load(machine, copy, PHASE2_BYTES) == QM_LOAD_VERSION);
    copy[4] = 3;
    copy[7] = 1;
    assert(qm_machine_load(machine, copy, PHASE2_BYTES) == QM_LOAD_FORMAT);
    copy[7] = 0;
    copy[8 + 6 * 8 + 4] ^= 0x01; /* Big-endian size of member 7. */
    assert(qm_machine_load(machine, copy, PHASE2_BYTES) == QM_LOAD_SIZE);
    free(copy);

    uint8_t phase1[FIXTURE_BYTES];
    fixture_build(phase1, false, false);
    assert(qm_machine_load(machine, phase1, FIXTURE_BYTES) == QM_LOAD_OK);
    free(fixture);
    qm_machine_destroy(machine);
}

int main(void)
{
    observation mixed = run_scene(0);
    observation replay = run_scene(0);
    observation priority = run_scene(PHASE2_NO_PRIORITY);
    observation lanes = run_scene(PHASE2_SWAP_LANES);
    observation muted = run_scene(PHASE2_NO_LATCH);
    observation ym = run_scene(PHASE2_NO_OKI);
    observation oki = run_scene(PHASE2_NO_YM);

    assert(mixed.high == 0x0000ffu && mixed.low == 0xff0000u && mixed.clear == 0xff0000u);
    assert(priority.high == 0xff0000u);
    assert(lanes.high != mixed.high && lanes.low != mixed.low);
    assert(mixed.count == replay.count && mixed.count == ym.count && mixed.count == oki.count);
    assert(memcmp(mixed.pcm, replay.pcm, mixed.count * sizeof(*mixed.pcm)) == 0);
    assert(first_signal(muted.pcm, muted.count) == muted.count);
    size_t ym_start = first_signal(ym.pcm, ym.count);
    size_t oki_start = first_signal(oki.pcm, oki.count);
    assert(ym_start >= 737 && ym_start < 780);
    assert(oki_start >= 737 && oki_start < 780);
    assert(ym_start != oki_start);
    for (size_t i = 0; i < mixed.count; ++i)
        assert(mixed.pcm[i] ==
               clamp_sample((int32_t)ym.pcm[i] + (int32_t)oki.pcm[i]));

    /* Four-voice final-clamp additive assertion. The bus applies each declared
     * Q15 gain and divides that term by 32768 with truncation toward zero before
     * the int64 sum, so the PHASE2_NO_OKI and PHASE2_NO_YM single-source runs
     * each capture their already-scaled term through the one final clamp. The
     * declared pair is the single source of truth and is checked here, never
     * re-applied to a captured PCM. */
    assert(QM_SOUND_YM_GAIN_Q15 + QM_SOUND_OKI_GAIN_Q15 == 32768);
    observation fv_mixed = run_four_voice_scene(0);
    observation fv_ym = run_four_voice_scene(PHASE2_NO_OKI);
    observation fv_oki = run_four_voice_scene(PHASE2_NO_YM);
    observation fv_silent = run_four_voice_scene(PHASE2_NO_OKI | PHASE2_NO_YM);
    assert(fv_mixed.count == fv_ym.count && fv_mixed.count == fv_oki.count &&
           fv_mixed.count == fv_silent.count);
    for (size_t i = 0; i < fv_silent.count; ++i)
        assert(fv_silent.pcm[i] == 0);
    uint32_t saturated = 0;
    for (size_t i = 0; i < fv_mixed.count; ++i) {
        bool ym_bound = fv_ym.pcm[i] == INT16_MAX || fv_ym.pcm[i] == INT16_MIN;
        bool oki_bound = fv_oki.pcm[i] == INT16_MAX || fv_oki.pcm[i] == INT16_MIN;
        if (ym_bound || oki_bound) {
            /* A saturated capture is not an exact addend: exclude it and count
             * it. Only two captures at the same bound pin the sum. */
            ++saturated;
            if (ym_bound && oki_bound && fv_ym.pcm[i] == fv_oki.pcm[i])
                assert(fv_mixed.pcm[i] == fv_ym.pcm[i]);
            continue;
        }
        assert(fv_mixed.pcm[i] ==
               clamp_sample((int32_t)fv_ym.pcm[i] + (int32_t)fv_oki.pcm[i]));
    }
    printf("four-voice additive: compared=%zu saturated=%u\n",
           fv_mixed.count - (size_t)saturated, saturated);
    assert(saturated < fv_mixed.count);

    sound_bus_hole();
    real_map_scene();
    version_refusals();
    return 0;
}
