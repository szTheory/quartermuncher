/* SPDX-License-Identifier: Apache-2.0 */
/* Device and resampler controls for the project-owned OPM core. No framework:
 * one assert-style case per behavior, called from main. */
#include "qm_resampler.h"
#include "qm_ym2151.h"

#include <assert.h>

static void write_reg(qm_ym2151 *ym, uint8_t reg, uint8_t data)
{
    qm_ym2151_write(ym, reg, false, 0);
    qm_ym2151_write(ym, data, true, 0);
}

/* Reset clears every register, the key mask, the carrier phase and the clock. */
static void reset_case(void)
{
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    write_reg(&ym, 0x20u, 0xC7u);
    write_reg(&ym, 0x08u, 0x08u);
    assert(ym.regs[0x20] == 0xC7u);
    assert(ym.keyed != 0u);
    (void)qm_ym2151_sample(&ym);
    assert(ym.native_index == 1);

    qm_ym2151_reset(&ym);
    for (unsigned i = 0; i < QM_YM2151_REGISTERS; ++i)
        assert(ym.regs[i] == 0u);
    assert(ym.address == 0u);
    assert(ym.keyed == 0u);
    assert(ym.phase == 0u);
    assert(ym.native_index == 0);
    assert(ym.busy_until_cycle == 0);
}

/* Every observed register range decodes into the bounded file; key-on masks
 * its channel and operator bits before touching the channel key state. */
static void register_surface_case(void)
{
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    for (unsigned reg = 0; reg < QM_YM2151_REGISTERS; ++reg) {
        uint8_t data = (uint8_t)(reg ^ 0x5Au);
        write_reg(&ym, (uint8_t)reg, data);
        assert(ym.regs[reg] == data);
    }

    /* Channel 7, all four operators keyed. */
    write_reg(&ym, 0x08u, 0xFFu);
    assert((ym.keyed & 0x80u) != 0u);
    /* Channel 0, no operators: only channel 0 changes. */
    write_reg(&ym, 0x08u, 0x00u);
    assert((ym.keyed & 0x01u) == 0u);
    assert((ym.keyed & 0x80u) != 0u);
}

/* A keyed voice produces non-zero native samples; the fresh device is silent
 * and reports an idle status and a low interrupt line. */
static void keyed_voice_case(void)
{
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    for (unsigned i = 0; i < 64; ++i)
        assert(qm_ym2151_sample(&ym) == 0);
    assert(qm_ym2151_status(&ym, 0) == 0u);
    assert(!qm_ym2151_irq(&ym));

    write_reg(&ym, 0x20u, 0xC7u); /* Connect both sides, algorithm 7. */
    write_reg(&ym, 0x28u, 0x4Au); /* Octave 4, key code 10. */
    write_reg(&ym, 0x60u, 32u);   /* Carrier level. */
    write_reg(&ym, 0x80u, 0x1Fu); /* Attack rate greater than zero. */
    write_reg(&ym, 0x08u, 0x08u); /* Channel 0, operator 0 keyed. */

    bool nonzero = false;
    for (unsigned i = 0; i < 128; ++i) {
        if (qm_ym2151_sample(&ym) != 0)
            nonzero = true;
    }
    assert(nonzero);
    assert(qm_ym2151_status(&ym, 0) == 0u);
    assert(!qm_ym2151_irq(&ym));
}

/* The declared ratio: one output sample advances one or two natives, and the
 * accumulator advances exactly 614400/715909 per output over a long run. */
static void resampler_ratio_case(void)
{
    qm_resampler resampler;
    qm_resampler_reset(&resampler);
    qm_resampler_step first = qm_resampler_advance(&resampler);
    assert(first.native_advance == 1u);
    assert(first.fraction == (uint32_t)(QM_RESAMPLE_STEP - QM_RESAMPLE_DEN));
    uint64_t total = first.native_advance;
    for (unsigned i = 0; i < 1000; ++i) {
        qm_resampler_step step = qm_resampler_advance(&resampler);
        assert(step.native_advance == 1u || step.native_advance == 2u);
        total += step.native_advance;
    }
    assert(total == (uint64_t)(1001u * QM_RESAMPLE_STEP / QM_RESAMPLE_DEN));
}

/* No point sampling: an interpolated sample between two distinct natives
 * differs from both. */
static void resampler_interpolation_case(void)
{
    qm_resampler resampler = {0};
    resampler.prev = 100;
    resampler.current = 200;
    resampler.phase = QM_RESAMPLE_DEN / 2u;
    int32_t mid = qm_resampler_interpolate(&resampler);
    assert(mid == 150);
    assert(mid != resampler.prev && mid != resampler.current);
}

int main(void)
{
    reset_case();
    register_surface_case();
    keyed_voice_case();
    resampler_ratio_case();
    resampler_interpolation_case();
    return 0;
}
