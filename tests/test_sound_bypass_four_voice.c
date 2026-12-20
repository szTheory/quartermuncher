/* SPDX-License-Identifier: Apache-2.0 */
/* Four-voice-only compile-time bypass control. This test never selects the
 * authored backend, so it exercises the four-voice QM_SOUND_BYPASS guard alone.
 * With the guard present and the bypass disabled (-DQM_SOUND_BYPASS=0) the
 * fixture's OKI voices reach the output; with it enabled (=1) every emitted
 * sample is forced to zero and the nonzero assertion aborts. */
#include "qm_internal.h"
#include "phase2_fixture.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
    enum { FRAMES = 8, BUTTONS = 5 };
    static const uint32_t buttons[BUTTONS] = {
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

    qm_frame frame = {0};
    uint64_t nonzero = 0;
    for (unsigned index = 0; index < FRAMES; ++index) {
        uint32_t input = index < BUTTONS ? buttons[index] : 0u;
        assert(qm_machine_run_frame(machine, input, &frame));
        for (size_t i = 0; i < frame.pcm_count; ++i) {
            if (frame.pcm[i] != 0)
                ++nonzero;
        }
    }
    printf("four-voice bypass control: nonzero=%llu\n",
           (unsigned long long)nonzero);
    assert(nonzero > 0);
    qm_machine_destroy(machine);
    return 0;
}
