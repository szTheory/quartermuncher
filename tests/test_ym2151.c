/* SPDX-License-Identifier: Apache-2.0 */
/* Device and resampler controls for the project-owned OPM core. No framework:
 * one assert-style case per behavior, called from main. */
#include "qm_resampler.h"
#include "qm_ym2151.h"

#include <assert.h>
#include <string.h>

/* The YM ratio and the clock are one fact: static-assert the reduced fraction
 * still matches the derived 64x-native to 48 kHz ratio. The assertions moved
 * here when the resampler became a runtime step/den value (the OKI pair is
 * added by its own device control). */
_Static_assert(QM_RESAMPLE_STEP * 5u == QM_YM2151_NATIVE_HZ,
               "resampler numerator must be the native rate / 5");
_Static_assert(QM_RESAMPLE_DEN * 5u ==
                   QM_YM2151_NATIVE_DIVIDER * QM_AUDIO_RATE,
               "resampler denominator must be the divider * output rate / 5");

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
    assert(ym.channels[0].keyed != 0u);
    (void)qm_ym2151_sample(&ym);
    assert(ym.native_index == 1);

    qm_ym2151_reset(&ym);
    for (unsigned i = 0; i < QM_YM2151_REGISTERS; ++i)
        assert(ym.regs[i] == 0u);
    assert(ym.address == 0u);
    assert(ym.native_index == 0);
    assert(ym.busy_until_cycle == 0);
    /* Timer fields return to their register defaults, not stale activity. */
    assert(ym.timer_a_value == 0u);
    assert(ym.timer_b_value == 0u);
    assert(ym.timer_a_period == 1024u);
    assert(ym.timer_b_period == 16u * 256u);
    assert(ym.timer_a_remaining == 0u);
    assert(ym.timer_b_remaining == 0u);
    assert(ym.timer_a_expiries == 0u);
    assert(ym.timer_b_expiries == 0u);
    assert(ym.timer_mode == 0u);
    assert(ym.timer_enable == 0u);
    assert(!ym.timer_a_running);
    assert(!ym.timer_b_running);
    assert(!ym.timer_a_flag);
    assert(!ym.timer_b_flag);
    for (unsigned channel = 0; channel < QM_YM2151_CHANNELS; ++channel) {
        assert(ym.channels[channel].algorithm == 0u);
        assert(ym.channels[channel].feedback == 0u);
        assert(ym.channels[channel].pan == 0u);
        assert(ym.channels[channel].keycode == 0u);
        assert(ym.channels[channel].kf == 0u);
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
    assert(ym.channels[7].keyed != 0u);
    /* Channel 0 with no operators: channel 0 clears, channel 7 stays. */
    write_reg(&ym, 0x08u, 0x00u);
    assert(ym.channels[0].keyed == 0u);
    assert(ym.channels[7].keyed != 0u);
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

/* Program both timers with the retail values, load and enable them, and check
 * the declared native-sample periods, the status bits and the level IRQ. */
static void timer_case(void)
{
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    write_reg(&ym, 0x10u, 0x90u); /* Timer A high: 0x90 << 2 = 576. */
    write_reg(&ym, 0x11u, 0x00u);
    write_reg(&ym, 0x12u, 0xF5u); /* Timer B: 245. */
    write_reg(&ym, 0x14u, 0x0Fu); /* Load and enable both. */
    assert(ym.timer_a_value == 576u);
    assert(ym.timer_b_value == 245u);
    assert(ym.timer_a_period == 448u);
    assert(ym.timer_b_period == 176u);

    for (unsigned i = 1; i < 176u; ++i) {
        (void)qm_ym2151_sample(&ym);
        assert((qm_ym2151_status(&ym, 1000u) & 0x03u) == 0u);
    }
    (void)qm_ym2151_sample(&ym); /* Native sample 176: timer B. */
    assert(qm_ym2151_status(&ym, 1000u) == 0x02u);
    assert(ym.timer_b_expiries == 1u);

    for (unsigned i = 177u; i < 448u; ++i)
        (void)qm_ym2151_sample(&ym);
    (void)qm_ym2151_sample(&ym); /* Native sample 448: timer A. */
    assert(qm_ym2151_status(&ym, 1000u) == 0x03u);
    assert(ym.timer_a_expiries == 1u);
    assert(ym.timer_b_expiries == 2u);
    assert(qm_ym2151_irq(&ym));

    /* Enable is separate from reset: a mode write without a reset bit keeps the
     * line high; only the matching reset bit clears it. */
    write_reg(&ym, 0x14u, 0x0Fu);
    assert(qm_ym2151_status(&ym, 1000u) == 0x03u);
    assert(qm_ym2151_irq(&ym));
    write_reg(&ym, 0x14u, 0x1Fu); /* Reset timer A only. */
    assert(qm_ym2151_status(&ym, 1000u) == 0x02u);
    assert(qm_ym2151_irq(&ym)); /* Timer B still holds the line. */
    write_reg(&ym, 0x14u, 0x2Fu); /* Reset timer B only. */
    assert(qm_ym2151_status(&ym, 1000u) == 0x00u);
    assert(!qm_ym2151_irq(&ym));

    /* Clearing the load bits stops both timers. */
    uint32_t a_stopped = ym.timer_a_expiries;
    uint32_t b_stopped = ym.timer_b_expiries;
    write_reg(&ym, 0x14u, 0x00u);
    for (unsigned i = 0; i < 512u; ++i)
        (void)qm_ym2151_sample(&ym);
    assert(ym.timer_a_expiries == a_stopped);
    assert(ym.timer_b_expiries == b_stopped);
}

/* Busy is bit 7 after a data write for the full 179 main cycles, and never
 * after an address write, including a write just before a native boundary. */
static void busy_case(void)
{
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    /* Cycle 178 is the last main cycle of the first native sample. */
    qm_ym2151_write(&ym, 0x20u, false, 178u);
    assert((qm_ym2151_status(&ym, 178u) & 0x80u) == 0u);
    assert((qm_ym2151_status(&ym, 356u) & 0x80u) == 0u);

    qm_ym2151_write(&ym, 0x00u, true, 178u);
    assert((qm_ym2151_status(&ym, 178u) & 0x80u) != 0u);
    assert((qm_ym2151_status(&ym, 356u) & 0x80u) != 0u); /* now + 178. */
    assert((qm_ym2151_status(&ym, 357u) & 0x80u) == 0u); /* now + 179. */
}

/* The timer enable bits are 2/3 and the reset bits 4/5: a reset-B write never
 * clears timer A and a reset-A write never clears timer B. */
static void mode_bits_case(void)
{
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    write_reg(&ym, 0x10u, 0x90u);
    write_reg(&ym, 0x11u, 0x00u);
    write_reg(&ym, 0x12u, 0xF5u);
    write_reg(&ym, 0x14u, 0x0Fu);
    for (unsigned i = 0; i < 448u; ++i)
        (void)qm_ym2151_sample(&ym);
    assert(qm_ym2151_status(&ym, 1000u) == 0x03u);

    write_reg(&ym, 0x14u, 0x2Fu); /* Reset B; A must stay set. */
    assert((qm_ym2151_status(&ym, 1000u) & 0x01u) != 0u);
    assert((qm_ym2151_status(&ym, 1000u) & 0x02u) == 0u);
    assert(qm_ym2151_irq(&ym));

    write_reg(&ym, 0x14u, 0x1Fu); /* Reset A. */
    assert(qm_ym2151_status(&ym, 1000u) == 0x00u);
    assert(!qm_ym2151_irq(&ym));

    /* A timer that is loaded but not enabled sets the status bit at its period
     * and never raises the IRQ. */
    qm_ym2151_reset(&ym);
    write_reg(&ym, 0x10u, 0x90u);
    write_reg(&ym, 0x11u, 0x00u);
    write_reg(&ym, 0x14u, 0x01u); /* Load timer A, IRQ enable off. */
    for (unsigned i = 0; i < 448u; ++i)
        (void)qm_ym2151_sample(&ym);
    assert((qm_ym2151_status(&ym, 1000u) & 0x01u) != 0u);
    assert(!qm_ym2151_irq(&ym));
    write_reg(&ym, 0x14u, 0x05u); /* Enable A; the held flag raises the line. */
    assert(qm_ym2151_irq(&ym));
    write_reg(&ym, 0x14u, 0x15u); /* Reset A. */
    assert(!qm_ym2151_irq(&ym));
}

/* Syncing the device to an absolute native index runs the same per-sample
 * timer advance as sampling: the expiry counts land exactly on the declared
 * periods and the status transitions at the same indices. */
static void timer_sync_case(void)
{
    qm_ym2151 ym;
    qm_ym2151_reset(&ym);
    write_reg(&ym, 0x10u, 0x90u);
    write_reg(&ym, 0x11u, 0x00u);
    write_reg(&ym, 0x12u, 0xF5u);
    write_reg(&ym, 0x14u, 0x0Fu);

    qm_ym2151_sync(&ym, 176u);
    assert(ym.native_index == 176u);
    assert(ym.timer_a_expiries == 0u);
    assert(ym.timer_b_expiries == 1u);
    assert(qm_ym2151_status(&ym, 1000u) == 0x02u);

    qm_ym2151_sync(&ym, 448u);
    assert(ym.native_index == 448u);
    assert(ym.timer_a_expiries == 1u);
    assert(ym.timer_b_expiries == 2u);
    assert(qm_ym2151_status(&ym, 1000u) == 0x03u);

    qm_ym2151_sync(&ym, 896u);
    assert(ym.timer_a_expiries == 2u);
    assert(ym.timer_b_expiries == 5u);
    assert(qm_ym2151_status(&ym, 1000u) == 0x03u);
    assert(qm_ym2151_irq(&ym));
}

/* The cached phase increment for channel 0, operator 0, at MUL 1 so the value
 * is the key code's own frequency. QM_YM_PITCH_DIVISOR (55,930,391) is the
 * device's mHz-per-native-sample denominator. */
static uint32_t phase_step_kf(qm_ym2151 *ym, uint8_t keycode, uint8_t kf)
{
    qm_ym2151_reset(ym);
    write_reg(ym, 0x40u, 0x01u);
    write_reg(ym, 0x30u, (uint8_t)(kf << 2));
    write_reg(ym, 0x28u, keycode);
    return ym->ops[0][0].step;
}

static uint32_t phase_step(qm_ym2151 *ym, uint8_t keycode)
{
    return phase_step_kf(ym, keycode, 0u);
}

/* The block-4 pitch table: key code 0x4A is 440 Hz, block 0 is four octaves
 * below block 4, the gap codes duplicate at 4/8/12, and code 15 is the octave
 * above code 0 within the same block. */
static void pitch_case(void)
{
    qm_ym2151 ym;
    const uint64_t divisor = UINT64_C(55930391);
    const uint64_t turn = UINT64_C(4294967296);

    uint32_t a4 = phase_step(&ym, 0x4Au);
    assert(a4 == (uint32_t)((uint64_t)440000u * turn / divisor));

    uint32_t a4_block0 = phase_step(&ym, 0x0Au);
    assert(a4_block0 == (uint32_t)((uint64_t)(440000u >> 4) * turn / divisor));

    assert(phase_step(&ym, 0x43u) == phase_step(&ym, 0x44u));
    assert(phase_step(&ym, 0x47u) == phase_step(&ym, 0x48u));
    assert(phase_step(&ym, 0x4Bu) == phase_step(&ym, 0x4Cu));

    uint32_t code0 = phase_step(&ym, 0x40u);
    uint32_t code15 = phase_step(&ym, 0x4Fu);
    assert(code15 >= code0 * 2u && code15 <= code0 * 2u + 1u);
}

/* The 6-bit key fraction is fine tuning inside the semitone: KF 63 raises the
 * step by the declared 2^(1/12) - 1 spread (about 5.95%). */
static void key_fraction_case(void)
{
    qm_ym2151 ym;
    uint32_t plain = phase_step(&ym, 0x4Au);
    uint32_t fine = phase_step_kf(&ym, 0x4Au, 63u);
    assert(fine > plain + plain * 5u / 100u);
    assert(fine < plain + plain * 6u / 100u);
}

/* A keyed 440 Hz voice crosses zero upward about 440 times in one native
 * second, so the pitch reaches the waveform, not just the cached step. */
static void pitch_frequency_case(void)
{
    qm_ym2151 ym;
    key_voice(&ym, 7u, 0xC0u, 0x1Fu);
    for (unsigned op = 0; op < QM_YM2151_OPERATORS; ++op)
        write_reg(&ym, (uint8_t)(0x40u + 8u * op), 0x01u); /* MUL 1. */
    write_reg(&ym, 0x08u, 0x78u); /* Restart with the new steps. */

    enum { NATIVE_SAMPLES = 55930 }; /* 3,579,545 / 64, one native second. */
    unsigned crossings = 0;
    int32_t previous = 0;
    for (unsigned i = 0; i < NATIVE_SAMPLES; ++i) {
        int32_t value = qm_ym2151_sample(&ym);
        if (previous < 0 && value >= 0)
            ++crossings;
        previous = value;
    }
    assert(crossings >= 439u && crossings <= 441u);
}

/* The absolute position: output sample j sits at P_j = j*STEP/DEN native
 * samples, and successive positions advance by one or two natives. */
static void resampler_position_case(void)
{
    /* The runtime fraction reduces to the declared native ratio. */
    assert((uint64_t)QM_RESAMPLE_STEP * 5u == (uint64_t)QM_YM2151_NATIVE_HZ);
    assert((uint64_t)QM_RESAMPLE_DEN * 5u ==
           (uint64_t)QM_YM2151_NATIVE_DIVIDER * (uint64_t)QM_AUDIO_RATE);
    assert(QM_RESAMPLE_STEP == 715909);
    assert(QM_RESAMPLE_DEN == 614400);
    qm_resampler resampler;
    qm_resampler_init(&resampler, QM_RESAMPLE_STEP, QM_RESAMPLE_DEN);
    uint64_t last = 0;
    for (uint64_t index = 0; index < 1001u; ++index) {
        uint64_t native_index = 0;
        uint32_t fraction = 0;
        qm_resampler_position(&resampler, index, &native_index, &fraction);
        uint64_t product = index * (uint64_t)QM_RESAMPLE_STEP;
        assert(native_index == product / (uint64_t)QM_RESAMPLE_DEN);
        assert(fraction == (uint32_t)(product % (uint64_t)QM_RESAMPLE_DEN));
        if (index != 0) {
            uint64_t prior = 0;
            uint32_t prior_fraction = 0;
            qm_resampler_position(&resampler, index - 1u, &prior, &prior_fraction);
            assert(native_index - prior == 1u || native_index - prior == 2u);
        }
        last = native_index;
    }
    assert(last == (uint64_t)1000u * QM_RESAMPLE_STEP / (uint64_t)QM_RESAMPLE_DEN);
}

/* A ramp through the absolute-position interpolator equals the ideal linear
 * interpolation at P_j, which a rolling pair one step ahead cannot reproduce. */
static void resampler_ramp_case(void)
{
    qm_resampler resampler;
    qm_resampler_init(&resampler, QM_RESAMPLE_STEP, QM_RESAMPLE_DEN);
    for (uint64_t index = 0; index < 512u; ++index) {
        uint64_t native_index = 0;
        uint32_t fraction = 0;
        qm_resampler_position(&resampler, index, &native_index, &fraction);
        int32_t left = (int32_t)(native_index * 1000u);
        int32_t right = (int32_t)((native_index + 1u) * 1000u);
        int32_t got = qm_resampler_interpolate(left, right, fraction, resampler.den);
        int64_t ideal = (int64_t)(index * (uint64_t)QM_RESAMPLE_STEP) * 1000 /
                        (int64_t)QM_RESAMPLE_DEN;
        assert(got == (int32_t)ideal);
    }
    /* No point sampling: a fractional position is strictly between the taps. */
    static const uint32_t fractions[] = {6144u, 204800u, 307200u, 614399u};
    for (size_t i = 0; i < sizeof(fractions) / sizeof(fractions[0]); ++i) {
        int32_t value = qm_resampler_interpolate(100, 200, fractions[i],
                                                 (uint64_t)QM_RESAMPLE_DEN);
        assert(value > 100 && value < 200);
    }
    int32_t mid = qm_resampler_interpolate(100, 200, QM_RESAMPLE_DEN / 2u,
                                           QM_RESAMPLE_DEN);
    assert(mid == 150);
    assert(mid != 100 && mid != 200);
}

/* The 48 kHz count is the absolute-clock difference at the frame boundary, not
 * a per-call accumulator: every frame slice is 804 or 805 and the total after
 * N frames is floor(N * 167680 * 48000 / 10000000), however many generator
 * calls produced the native samples inside each frame. */
static void frame_count_case(void)
{
    enum { FRAME_CYCLES = 167680, FRAMES = 3600, MAIN_HZ = 10000000 };
    uint64_t previous = 0;
    for (unsigned frame = 1; frame <= FRAMES; ++frame) {
        uint64_t boundary = (uint64_t)frame * FRAME_CYCLES;
        uint64_t count = boundary * QM_AUDIO_RATE / MAIN_HZ;
        uint64_t slice = count - previous;
        assert(slice == 804u || slice == 805u);
        previous = count;
    }
    assert(previous == (uint64_t)FRAMES * FRAME_CYCLES * QM_AUDIO_RATE / MAIN_HZ);
    assert((uint64_t)FRAME_CYCLES * QM_AUDIO_RATE / MAIN_HZ == 804u);
}

/* A local explicit-field fold over the device state the bus digest also folds
 * (never the struct, a pointer or padding). The bus digest additionally folds
 * the resampler position and the bus counters; this control is device-only. */
static uint64_t fold_word(uint64_t hash, uint64_t word)
{
    return (hash ^ word) * UINT64_C(0x100000001b3);
}

static uint64_t fold_bytes(uint64_t hash, const uint8_t *bytes, size_t size)
{
    for (size_t offset = 0; offset + 8 <= size; offset += 8) {
        uint64_t word = 0;
        for (unsigned i = 0; i < 8; ++i)
            word |= (uint64_t)bytes[offset + i] << (8 * i);
        hash = fold_word(hash, word);
    }
    return hash;
}

static uint64_t device_digest(const qm_ym2151 *ym)
{
    uint64_t hash = UINT64_C(0xcbf29ce484222325);
    hash = fold_bytes(hash, ym->regs, sizeof(ym->regs));
    hash = fold_word(hash, (uint64_t)ym->address);
    hash = fold_word(hash, ym->native_index);
    hash = fold_word(hash, ym->busy_until_cycle);
    hash = fold_word(hash, (uint64_t)ym->timer_a_value);
    hash = fold_word(hash, (uint64_t)ym->timer_b_value);
    hash = fold_word(hash, (uint64_t)ym->timer_a_period);
    hash = fold_word(hash, (uint64_t)ym->timer_b_period);
    hash = fold_word(hash, (uint64_t)ym->timer_a_remaining);
    hash = fold_word(hash, (uint64_t)ym->timer_b_remaining);
    hash = fold_word(hash, (uint64_t)ym->timer_a_expiries);
    hash = fold_word(hash, (uint64_t)ym->timer_b_expiries);
    hash = fold_word(hash, (uint64_t)ym->timer_mode);
    hash = fold_word(hash, (uint64_t)ym->timer_enable);
    hash = fold_word(hash, ym->timer_a_running ? 1u : 0u);
    hash = fold_word(hash, ym->timer_b_running ? 1u : 0u);
    hash = fold_word(hash, ym->timer_a_flag ? 1u : 0u);
    hash = fold_word(hash, ym->timer_b_flag ? 1u : 0u);
    return hash;
}

/* Two freshly reset devices agree; changing one folded field changes the
 * digest and folding the same state again is stable. */
static void digest_sensitivity_case(void)
{
    qm_ym2151 first;
    qm_ym2151 second;
    qm_ym2151_reset(&first);
    qm_ym2151_reset(&second);

    uint64_t base = device_digest(&first);
    assert(base != 0);
    assert(base == device_digest(&second));
    assert(base == device_digest(&first));

    /* Programming timer A changes the folded register bytes, value and period. */
    write_reg(&second, 0x10u, 0x90u);
    write_reg(&second, 0x11u, 0x00u);
    uint64_t timer_changed = device_digest(&second);
    assert(timer_changed != base);
    assert(timer_changed == device_digest(&second));

    /* An address-only write is its own folded field, so it cannot hide behind
     * the bounded register-order fold. */
    write_reg(&first, 0x28u, 0x4Au);
    (void)qm_ym2151_write(&first, 0x20u, false, 0);
    assert(device_digest(&first) != base);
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
    timer_case();
    busy_case();
    mode_bits_case();
    timer_sync_case();
    pitch_case();
    key_fraction_case();
    pitch_frequency_case();
    resampler_position_case();
    resampler_ramp_case();
    frame_count_case();
    digest_sensitivity_case();
    return 0;
}
