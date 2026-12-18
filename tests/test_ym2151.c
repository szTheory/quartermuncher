/* SPDX-License-Identifier: Apache-2.0 */
/* Device and resampler controls for the project-owned OPM core. No framework:
 * one assert-style case per behavior, called from main. */
#include "qm_resampler.h"
#include "qm_ym2151.h"

#include <assert.h>
#include <string.h>

static void write_reg(qm_ym2151 *ym, uint8_t reg, uint8_t data)
{
    qm_ym2151_write(ym, reg, false, 0);
    qm_ym2151_write(ym, data, true, 0);
}

/* Key all four operators of channel 0 with one TL and one AR per operator. */
static void key_voice(qm_ym2151 *ym, uint8_t algorithm, uint8_t pan, uint8_t ar)
{
    qm_ym2151_reset(ym);
    write_reg(ym, 0x20u, (uint8_t)(pan | algorithm));
    write_reg(ym, 0x28u, 0x4Au); /* Octave 4, key code 10. */
    for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op) {
        write_reg(ym, (uint8_t)(0x60u + 8u * op), 32u);
        write_reg(ym, (uint8_t)(0x80u + 8u * op), ar);
        write_reg(ym, (uint8_t)(0xE0u + 8u * op), 0x0Fu); /* D1L 0, RR 15. */
    }
    write_reg(ym, 0x08u, 0x78u); /* Channel 0, all four operators. */
}

static bool has_signal(qm_ym2151 *ym, unsigned samples)
{
    bool nonzero = false;
    for (unsigned i = 0; i < samples; ++i) {
        if (qm_ym2151_sample(ym) != 0)
            nonzero = true;
    }
    return nonzero;
}

static int32_t peak(qm_ym2151 *ym, unsigned samples)
{
    int32_t peak_value = 0;
    for (unsigned i = 0; i < samples; ++i) {
        int32_t value = qm_ym2151_sample(ym);
        if (value < 0)
            value = -value;
        if (value > peak_value)
            peak_value = value;
    }
    return peak_value;
}

static void capture(qm_ym2151 *ym, int32_t *out, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        out[i] = qm_ym2151_sample(ym);
}

/* Reset clears every register, the key mask, the carrier phase, every operator
 * and channel field and the clock. */
static void reset_case(void)
{
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    write_reg(&ym, 0x10u, 0x24u);
    write_reg(&ym, 0x20u, 0xC7u);
    write_reg(&ym, 0x80u, 0x1Fu);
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
    for (unsigned channel = 0; channel < QM_YM2151_CHANNELS; ++channel) {
        assert(ym.channels[channel].algorithm == 0u);
        assert(ym.channels[channel].feedback == 0u);
        assert(ym.channels[channel].pan == 0u);
        assert(ym.channels[channel].keycode == 0u);
        assert(ym.channels[channel].keyed == 0u);
        assert(ym.channels[channel].fb_prev[0] == 0);
        for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op) {
            assert(ym.ops[channel][op].phase == 0u);
            assert(ym.ops[channel][op].step == 0u);
            assert(ym.ops[channel][op].env == 0u);
            assert(ym.ops[channel][op].tl_gain == 32767u);
            assert(ym.ops[channel][op].sustain == 32767u);
            assert(ym.ops[channel][op].stage == 0u);
            assert(!ym.ops[channel][op].keyed);
        }
    }
}

/* Every register in the observed ranges decodes into the bounded file, and a
 * key-on masks its channel and operator bits. */
static void register_surface_case(void)
{
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    for (unsigned reg = 0; reg < QM_YM2151_REGISTERS; ++reg) {
        uint8_t data = (uint8_t)(reg ^ 0x5Au);
        write_reg(&ym, (uint8_t)reg, data);
        assert(ym.regs[reg] == data);
    }
    /* The observed ranges are a subset of the checked file. */
    static const uint8_t observed[] = {
        0x08u, 0x0Fu, 0x10u, 0x11u, 0x12u, 0x13u, 0x14u,
        0x18u, 0x19u, 0x1Au, 0x1Bu
    };
    for (size_t i = 0; i < sizeof(observed); ++i)
        assert(ym.regs[observed[i]] == (uint8_t)(observed[i] ^ 0x5Au));

    /* Channel 7 with all four operators keyed: only channel 7 changes. */
    write_reg(&ym, 0x08u, 0xFFu);
    assert((ym.keyed & 0x80u) != 0u);
    assert(ym.channels[7].keyed != 0u);
    /* Channel 0 with no operators: channel 0 clears, channel 7 stays. */
    write_reg(&ym, 0x08u, 0x00u);
    assert((ym.keyed & 0x01u) == 0u);
    assert((ym.keyed & 0x80u) != 0u);
}

/* AR greater than zero attacks and sounds; AR equal to zero never leaves
 * silence. A released voice returns to silence. */
static void envelope_case(void)
{
    qm_ym2151 ym;
    key_voice(&ym, 7u, 0xC0u, 0x1Fu);
    assert(has_signal(&ym, 512));

    key_voice(&ym, 7u, 0xC0u, 0x00u);
    assert(!has_signal(&ym, 512));

    key_voice(&ym, 7u, 0xC0u, 0x1Fu);
    assert(has_signal(&ym, 64));
    write_reg(&ym, 0x08u, 0x00u); /* Release every operator. */
    (void)has_signal(&ym, 512);   /* Drain the release tail. */
    assert(!has_signal(&ym, 2048));
}

/* Every algorithm produces non-zero output for a keyed voice; feedback changes
 * the sample stream. */
static void algorithm_case(void)
{
    static const uint8_t algorithms[] = {0u, 2u, 5u, 7u};
    for (size_t i = 0; i < sizeof(algorithms); ++i) {
        qm_ym2151 ym;
        key_voice(&ym, algorithms[i], 0xC0u, 0x1Fu);
        assert(has_signal(&ym, 512));
    }

    int32_t plain[256];
    int32_t fed[256];
    qm_ym2151 without;
    qm_ym2151 with;
    key_voice(&without, 7u, 0xC0u, 0x1Fu);
    key_voice(&with, 7u, 0xC0u, 0x1Fu);
    write_reg(&with, 0x20u, (uint8_t)(0xC7u | (7u << 3))); /* Feedback depth 7. */
    capture(&without, plain, 256);
    capture(&with, fed, 256);
    assert(memcmp(plain, fed, sizeof(plain)) != 0);
}

/* Pan is the declared mono downmix of two side gains: both sides full, one
 * side half, neither silence. */
static void pan_case(void)
{
    qm_ym2151 ym;
    key_voice(&ym, 7u, 0xC0u, 0x1Fu);
    int32_t both = peak(&ym, 256);

    key_voice(&ym, 7u, 0x40u, 0x1Fu);
    int32_t left = peak(&ym, 256);
    key_voice(&ym, 7u, 0x80u, 0x1Fu);
    int32_t right = peak(&ym, 256);
    key_voice(&ym, 7u, 0x00u, 0x1Fu);
    int32_t none = peak(&ym, 256);

    assert(both > 0);
    assert(left > 0 && left < both);
    assert(left == right);
    assert(none == 0);
}

/* LFO and noise writes on this route are stored and inert: the same keyed
 * voice produces the same samples before and after each write. */
static void inert_modulation_case(void)
{
    static const uint8_t inert[] = {
        0x0Fu, 0x18u, 0x19u, 0x1Au, 0x1Bu,
        0x38u, 0x39u, 0x3Au, 0x3Bu, 0x3Cu, 0x3Du, 0x3Eu, 0x3Fu
    };
    int32_t plain[256];
    int32_t after[256];
    qm_ym2151 quiet;
    qm_ym2151 written;
    key_voice(&quiet, 7u, 0xC0u, 0x1Fu);
    key_voice(&written, 7u, 0xC0u, 0x1Fu);
    for (size_t i = 0; i < sizeof(inert); ++i) {
        write_reg(&written, inert[i], 0xFFu);
        assert(written.regs[inert[i]] == 0xFFu);
    }
    capture(&quiet, plain, 256);
    capture(&written, after, 256);
    assert(memcmp(plain, after, sizeof(plain)) == 0);
}

/* A fresh device reports an idle status and a low interrupt line. */
static void status_case(void)
{
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    assert(qm_ym2151_status(&ym, 0) == 0u);
    assert(qm_ym2151_status(&ym, 1000) == 0u);
    assert(!qm_ym2151_irq(&ym));
    for (unsigned i = 0; i < 64; ++i)
        assert(qm_ym2151_sample(&ym) == 0);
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
    envelope_case();
    algorithm_case();
    pan_case();
    inert_modulation_case();
    status_case();
    resampler_ratio_case();
    resampler_interpolation_case();
    return 0;
}
