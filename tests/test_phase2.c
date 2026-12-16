/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_machine.h"
#include "phase2_fixture.h"

#include <assert.h>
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

static void sound_cpu_stop(void)
{
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(0);
    assert(machine && fixture);
    fixture[PHASE2_Z80] = 0xff;
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    free(fixture);
    assert(qm_machine_reset(machine));
    qm_frame frame;
    assert(!qm_machine_run_frame(machine, 0, &frame));
    qm_run_result fault = qm_machine_run_until(machine, 0);
    assert(fault.state == QM_RUN_FAULT && fault.fault.kind == QM_FAULT_SOUND);
    assert(fault.cycles == 3 && fault.fault.cycle == 3);
    assert(fault.fault.address == 0 && fault.fault.opcode == 0xff);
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
        assert(mixed.pcm[i] == ym.pcm[i] + oki.pcm[i]);
    sound_cpu_stop();
    return 0;
}
