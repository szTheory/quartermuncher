/* SPDX-License-Identifier: Apache-2.0 */
/* Device controls for the project-owned M6295-compatible core. No framework:
 * one assert-style case per behavior, called from main.
 *
 * The project reset is deliberately stronger than MAME's: MAME's device reset
 * clears only the playing flags, while this device clears every voice field,
 * the pending first half, the counters and the native index so a reset
 * contributes exactly zero. That divergence is exercised by reset_case. */
#include "qm_oki.h"
#include "qm_resampler.h"
#include "qm_sound_bus.h"

#include <assert.h>
#include <string.h>

/* Write one 8-byte phrase entry: big-endian 24-bit start and stop, bytes 6-7
 * unused. */
static void put_entry(uint8_t *image, unsigned sample, uint32_t start, uint32_t stop)
{
    size_t base = (size_t)sample * (size_t)QM_OKI_ENTRY_BYTES;
    image[base + 0u] = (uint8_t)((start >> 16) & 0xFFu);
    image[base + 1u] = (uint8_t)((start >> 8) & 0xFFu);
    image[base + 2u] = (uint8_t)(start & 0xFFu);
    image[base + 3u] = (uint8_t)((stop >> 16) & 0xFFu);
    image[base + 4u] = (uint8_t)((stop >> 8) & 0xFFu);
    image[base + 5u] = (uint8_t)(stop & 0xFFu);
    image[base + 6u] = 0;
    image[base + 7u] = 0;
}

/* Send one select first half followed by one start second half. */
static void start(qm_oki *oki, uint8_t sample, uint8_t mask, uint8_t volume)
{
    qm_oki_write(oki, (uint8_t)(0x80u | sample));
    qm_oki_write(oki, (uint8_t)(((unsigned)mask << 4u) | (volume & 0x0Fu)));
}

/* Build a 128-byte authored image: entry 0 is valid (start 40, stop 60) with
 * varied ADPCM data at bytes 40-60; every other entry is left zero. */
static void make_image(uint8_t *image, size_t length)
{
    memset(image, 0, length);
    put_entry(image, 0, 40, 60);
    for (size_t i = 40; i <= 60; ++i)
        image[i] = (uint8_t)((i & 4u) != 0u ? 0x99u : 0x11u);
}

/* The vertical slice: one command pair drives one valid phrase and one ADPCM
 * voice to a real status byte and non-zero audio, then the voice ends. */
static void tracer_case(void)
{
    uint8_t image[128];
    make_image(image, sizeof(image));

    qm_oki oki;
    qm_oki_reset(&oki, image, sizeof(image));
    assert(qm_oki_status(&oki) == 0xF0u);

    qm_oki_write(&oki, 0x80u); /* select sample 0 */
    qm_oki_write(&oki, 0x10u); /* voice mask 1, volume 0 */
    assert(oki.voice[0].playing);
    assert(qm_oki_status(&oki) == 0xF1u);

    bool nonzero = false;
    for (unsigned i = 0; i < 64; ++i) {
        if (qm_oki_sample(&oki) != 0)
            nonzero = true;
    }
    assert(nonzero);
    assert(!oki.voice[0].playing);
    assert(qm_oki_status(&oki) == 0xF0u);
}

/* Reset clears every field, stores the borrowed image, and contributes zero. */
static void reset_case(void)
{
    uint8_t image[128];
    make_image(image, sizeof(image));

    qm_oki oki;
    qm_oki_reset(&oki, image, sizeof(image));
    assert(oki.image == image);
    assert(oki.image_length == sizeof(image));
    assert(oki.pending == -1);
    assert(oki.pin7 == 1u);
    assert(oki.divisor == 132u);
    assert(qm_oki_divisor(&oki) == 132u);
    assert(qm_oki_status(&oki) == 0xF0u);
    for (unsigned v = 0; v < QM_OKI_VOICES; ++v) {
        assert(oki.voice[v].signal == 0);
        assert(oki.voice[v].step == 0u);
        assert(oki.voice[v].base == 0u);
        assert(oki.voice[v].sample == 0u);
        assert(oki.voice[v].count == 0u);
        assert(oki.voice[v].volume == 0u);
        assert(!oki.voice[v].playing);
    }
    for (unsigned i = 0; i < 64; ++i)
        assert(qm_oki_sample(&oki) == 0);

    /* After real activity, reset clears everything again. */
    start(&oki, 0, 1, 0);
    (void)qm_oki_sample(&oki);
    assert(oki.native_index > 0u);
    qm_oki_reset(&oki, image, sizeof(image));
    assert(oki.native_index == 0u);
    assert(oki.nonzero_samples == 0u);
    assert(oki.invalid_count == 0u);
    assert(oki.ignored_starts == 0u);
    assert(oki.pending == -1);
    assert(qm_oki_status(&oki) == 0xF0u);
    assert(!oki.voice[0].playing);
    assert(oki.voice[0].signal == 0);
    assert(oki.voice[0].step == 0u);
}

/* The command machine is keyed on pending state: a bit-7 second half is still
 * a second half, and the stop path masks bits 3-6 only. */
static void command_case(void)
{
    uint8_t image[256];
    memset(image, 0, sizeof(image));
    put_entry(image, 0, 40, 60);
    put_entry(image, 0x1d, 240, 250); /* entry bytes 232-239 inside 256 */
    for (size_t i = 40; i <= 60; ++i)
        image[i] = 0x11;
    for (size_t i = 240; i <= 250; ++i)
        image[i] = 0x22;

    qm_oki oki;
    qm_oki_reset(&oki, image, sizeof(image));

    /* 0x9d 0x80: the second half has bit 7 set and starts voice 3 at volume 0. */
    qm_oki_write(&oki, 0x9Du);
    assert(oki.pending == 0x1D);
    qm_oki_write(&oki, 0x80u);
    assert(oki.pending == -1);
    assert(oki.voice[3].playing);
    assert(oki.voice[3].volume == 0u);
    assert(!oki.voice[0].playing);
    assert(qm_oki_status(&oki) == 0xF8u);

    /* A stop byte clears only the addressed voice: 0x20 is mask 4 -> voice 2. */
    qm_oki_reset(&oki, image, sizeof(image));
    start(&oki, 0, 1, 0);
    start(&oki, 0, 2, 0);
    start(&oki, 0, 4, 0);
    assert(qm_oki_status(&oki) == 0xF7u);
    qm_oki_write(&oki, 0x20u);
    assert(!oki.voice[2].playing);
    assert(oki.voice[0].playing);
    assert(oki.voice[1].playing);
    assert(qm_oki_status(&oki) == 0xF3u);

    /* An all-voice stop byte clears every playing voice. */
    qm_oki_write(&oki, 0x78u); /* stop mask 0xF */
    assert(qm_oki_status(&oki) == 0xF0u);
    for (unsigned v = 0; v < QM_OKI_VOICES; ++v)
        assert(!oki.voice[v].playing);
}

/* Four voices start independently with masks 1/2/4/8 and own their fields. */
static void four_voice_case(void)
{
    uint8_t image[128];
    memset(image, 0, sizeof(image));
    for (unsigned v = 0; v < QM_OKI_VOICES; ++v) {
        uint32_t begin = 40u + 16u * v;
        put_entry(image, v, begin, begin + 10u + v);
        for (uint32_t i = begin; i <= begin + 10u + v; ++i)
            image[i] = (uint8_t)(0x11u + v * 0x22u);
    }

    qm_oki oki;
    qm_oki_reset(&oki, image, sizeof(image));
    static const uint8_t volumes[QM_OKI_VOICES] = {0u, 2u, 3u, 4u};
    for (unsigned v = 0; v < QM_OKI_VOICES; ++v)
        start(&oki, (uint8_t)v, (uint8_t)(1u << v), volumes[v]);

    assert(qm_oki_status(&oki) == 0xFFu);
    for (unsigned v = 0; v < QM_OKI_VOICES; ++v) {
        assert(oki.voice[v].playing);
        assert(oki.voice[v].base == 40u + 16u * v);
        assert(oki.voice[v].count == 22u + 2u * v);
        assert(oki.voice[v].volume == volumes[v]);
        assert(oki.voice[v].signal == 0);
        assert(oki.voice[v].step == 0u);
    }

    /* Each voice advances and ends independently; status clears all bits. */
    for (unsigned i = 0; i < 32; ++i)
        (void)qm_oki_sample(&oki);
    assert(qm_oki_status(&oki) == 0xF0u);
    for (unsigned v = 0; v < QM_OKI_VOICES; ++v)
        assert(!oki.voice[v].playing);
}

/* Phrase entries are bounded against the explicit image length, and the
 * 0x3FFFF mask is applied before start < stop and stop < length. */
static void phrase_case(void)
{
    uint8_t image[256];
    memset(image, 0, sizeof(image));
    put_entry(image, 0, 40, 40);  /* start == stop */
    put_entry(image, 1, 40, 60);  /* valid */
    put_entry(image, 2, 40, 300); /* stop beyond 256 */
    for (size_t i = 40; i <= 60; ++i)
        image[i] = 0x11;

    qm_oki oki;
    qm_oki_reset(&oki, image, sizeof(image));

    start(&oki, 0, 1, 0);
    assert(!oki.voice[0].playing);
    assert(oki.invalid_count == 1u);
    assert(oki.invalid_sample == 0u);
    assert(qm_oki_status(&oki) == 0xF0u);

    start(&oki, 2, 1, 0);
    assert(!oki.voice[0].playing);
    assert(oki.invalid_count == 2u);
    assert(oki.invalid_sample == 2u);

    /* base+6 beyond the explicit length is rejected before any read. */
    qm_oki_reset(&oki, image, 6u);
    start(&oki, 1, 1, 0);
    assert(!oki.voice[0].playing);
    assert(oki.invalid_count == 1u);
    assert(oki.invalid_sample == 1u);

    /* The mask admits a phrase whose raw stop exceeds 0x3FFFF but whose masked
     * stop is in range: raw 0x100050 masks to 0x50 (80). */
    memset(image, 0, sizeof(image));
    put_entry(image, 5, 64, 0x100050u);
    for (size_t i = 64; i <= 80; ++i)
        image[i] = 0x11;
    qm_oki_reset(&oki, image, sizeof(image));
    start(&oki, 5, 1, 0);
    assert(oki.voice[0].playing);
    assert(oki.voice[0].base == 64u);
    assert(oki.voice[0].count == 2u * (80u - 64u + 1u));
    assert(oki.invalid_count == 0u);
}

/* ADPCM reset, the hand-calculated first nibble, both clamps, the volume table
 * and end-of-sample behavior. */
static void adpcm_case(void)
{
    uint8_t hand[128];
    memset(hand, 0, sizeof(hand));
    put_entry(hand, 0, 40, 60);
    for (size_t i = 40; i <= 60; ++i)
        hand[i] = 0x11;

    qm_oki oki;
    qm_oki_reset(&oki, hand, sizeof(hand));
    start(&oki, 0, 1, 0);
    assert(oki.voice[0].signal == 0);
    assert(oki.voice[0].step == 0u);

    /* First nibble of 0x11 is 1: delta = step[0]/8 + step[0]/4 = 2 + 4 = 6;
     * bit 3 is clear, so signal becomes +6. The magnitude-1 shift is -1 and
     * clamps to step 0. */
    assert(qm_oki_sample(&oki) == 6);
    assert(oki.voice[0].signal == 6);
    assert(oki.voice[0].step == 0u);

    /* Volume indices 9-15 are exact zero at every sample. */
    qm_oki_reset(&oki, hand, sizeof(hand));
    start(&oki, 0, 1, 9u);
    for (unsigned i = 0; i < 16; ++i)
        assert(qm_oki_sample(&oki) == 0);

    /* The volume table is non-increasing over indices 0-8. */
    int32_t previous = 1 << 30;
    for (unsigned volume = 0; volume <= 8u; ++volume) {
        qm_oki_reset(&oki, hand, sizeof(hand));
        start(&oki, 0, 1, (uint8_t)volume);
        int32_t value = qm_oki_sample(&oki);
        if (value < 0)
            value = -value;
        assert(value <= previous);
        previous = value;
    }

    /* Strong positive nibbles drive the signal to its upper clamp. */
    uint8_t clamps[128];
    memset(clamps, 0, sizeof(clamps));
    put_entry(clamps, 0, 40, 120);
    for (size_t i = 40; i <= 120; ++i)
        clamps[i] = 0x77;
    qm_oki_reset(&oki, clamps, sizeof(clamps));
    start(&oki, 0, 1, 0);
    for (unsigned i = 0; i < 200 && oki.voice[0].playing; ++i)
        (void)qm_oki_sample(&oki);
    assert(oki.voice[0].signal == 2047);
    assert(oki.voice[0].step <= 48u);

    /* Strong negative nibbles drive the signal to its lower clamp. */
    for (size_t i = 40; i <= 120; ++i)
        clamps[i] = 0xFF;
    qm_oki_reset(&oki, clamps, sizeof(clamps));
    start(&oki, 0, 1, 0);
    for (unsigned i = 0; i < 200 && oki.voice[0].playing; ++i)
        (void)qm_oki_sample(&oki);
    assert(oki.voice[0].signal == -2048);
    assert(oki.voice[0].step <= 48u);

    /* A voice that reaches its nibble count stops without looping. */
    qm_oki_reset(&oki, hand, sizeof(hand));
    start(&oki, 0, 1, 0);
    uint32_t count = oki.voice[0].count;
    for (uint32_t i = 0; i < count; ++i)
        (void)qm_oki_sample(&oki);
    assert(!oki.voice[0].playing);
    assert(oki.voice[0].sample == count);
    assert(qm_oki_status(&oki) == 0xF0u);
    for (unsigned i = 0; i < 16; ++i)
        assert(qm_oki_sample(&oki) == 0);
    assert(!oki.voice[0].playing);
}

/* Named declared assumption: a start addressed to an already-playing voice is
 * ignored, leaving its base, count, volume and cursor unchanged. */
static void ignore_start_case(void)
{
    uint8_t image[128];
    memset(image, 0, sizeof(image));
    put_entry(image, 0, 40, 60);
    put_entry(image, 1, 64, 96);
    for (size_t i = 40; i <= 96; ++i)
        image[i] = 0x11;

    qm_oki oki;
    qm_oki_reset(&oki, image, sizeof(image));
    start(&oki, 0, 1, 3u);
    assert(oki.voice[0].playing);
    uint32_t base = oki.voice[0].base;
    uint32_t count = oki.voice[0].count;
    uint8_t volume = oki.voice[0].volume;
    (void)qm_oki_sample(&oki);
    uint32_t cursor = oki.voice[0].sample;

    start(&oki, 1, 1, 0);
    assert(oki.ignored_starts == 1u);
    assert(oki.voice[0].playing);
    assert(oki.voice[0].base == base);
    assert(oki.voice[0].count == count);
    assert(oki.voice[0].volume == volume);
    assert(oki.voice[0].sample == cursor);
}

/* Pin 7 selects the native divisor without touching any voice field. */
static void pin7_case(void)
{
    uint8_t image[128];
    make_image(image, sizeof(image));

    qm_oki oki;
    qm_oki_reset(&oki, image, sizeof(image));
    assert(oki.pin7 == 1u);
    assert(qm_oki_divisor(&oki) == 132u);

    qm_oki_pin7(&oki, false);
    assert(oki.pin7 == 0u);
    assert(qm_oki_divisor(&oki) == 165u);

    qm_oki_pin7(&oki, true);
    assert(oki.pin7 == 1u);
    assert(qm_oki_divisor(&oki) == 132u);

    /* A pin change during playback preserves every voice field and the cursor. */
    start(&oki, 0, 1, 0);
    (void)qm_oki_sample(&oki);
    qm_oki_voice before = oki.voice[0];
    qm_oki_pin7(&oki, false);
    assert(oki.voice[0].signal == before.signal);
    assert(oki.voice[0].step == before.step);
    assert(oki.voice[0].base == before.base);
    assert(oki.voice[0].sample == before.sample);
    assert(oki.voice[0].count == before.count);
    assert(oki.voice[0].volume == before.volume);
    assert(oki.voice[0].playing == before.playing);
    assert(qm_oki_divisor(&oki) == 165u);

    /* Restoring pin 7 high mid-playback also leaves every field untouched. */
    qm_oki_pin7(&oki, true);
    assert(qm_oki_divisor(&oki) == 132u);
    assert(oki.voice[0].signal == before.signal);
    assert(oki.voice[0].step == before.step);
    assert(oki.voice[0].sample == before.sample);
    assert(oki.voice[0].playing == before.playing);
}

/* Both OKI ratios are the exact reduced fraction of (1,000,000 / divisor) to
 * 48 kHz: pin 7 high is 625/3960 (= 125/792) and low is 500/3960 (= 125/990).
 * The absolute position is index * step / den, with the fraction in 0..den-1,
 * over 1001 consecutive output indices for each divisor. */
static void resampler_ratio_case(void)
{
    assert(QM_OKI_DIVISOR_PIN7_HIGH == 132);
    assert(QM_OKI_DIVISOR_PIN7_LOW == 165);
    assert(QM_SOUND_OKI_STEP_PIN7_HIGH == 625);
    assert(QM_SOUND_OKI_STEP_PIN7_LOW == 500);
    assert(QM_SOUND_OKI_RESAMPLE_DEN == 3960);
    /* 625/3960 = (1,000,000/132)/48,000 and 500/3960 = (1,000,000/165)/48,000,
     * cross-multiplied so the equality is exact integer arithmetic. */
    assert((uint64_t)QM_SOUND_OKI_STEP_PIN7_HIGH * (uint64_t)QM_AUDIO_RATE *
               (uint64_t)QM_OKI_DIVISOR_PIN7_HIGH ==
           (uint64_t)QM_OKI_NATIVE_HZ * (uint64_t)QM_SOUND_OKI_RESAMPLE_DEN);
    assert((uint64_t)QM_SOUND_OKI_STEP_PIN7_LOW * (uint64_t)QM_AUDIO_RATE *
               (uint64_t)QM_OKI_DIVISOR_PIN7_LOW ==
           (uint64_t)QM_OKI_NATIVE_HZ * (uint64_t)QM_SOUND_OKI_RESAMPLE_DEN);

    const uint64_t steps[2] = {(uint64_t)QM_SOUND_OKI_STEP_PIN7_HIGH,
                               (uint64_t)QM_SOUND_OKI_STEP_PIN7_LOW};
    for (unsigned r = 0; r < 2; ++r) {
        qm_resampler resampler;
        qm_resampler_init(&resampler, steps[r],
                          (uint64_t)QM_SOUND_OKI_RESAMPLE_DEN);
        uint64_t last = 0;
        for (uint64_t index = 0; index < 1001u; ++index) {
            uint64_t native_index = 0;
            uint32_t fraction = 0;
            qm_resampler_position(&resampler, index, &native_index, &fraction);
            uint64_t product = index * steps[r];
            assert(native_index ==
                   product / (uint64_t)QM_SOUND_OKI_RESAMPLE_DEN);
            assert(fraction ==
                   (uint32_t)(product % (uint64_t)QM_SOUND_OKI_RESAMPLE_DEN));
            assert(fraction < (uint32_t)QM_SOUND_OKI_RESAMPLE_DEN);
            last = native_index;
        }
        assert(last == (uint64_t)1000u * steps[r] /
                           (uint64_t)QM_SOUND_OKI_RESAMPLE_DEN);
    }
}

/* An anchor is phase-preserving: the position at the anchored index is
 * bit-for-bit what it already was, and every following index continues from it.
 * After a step change the next index advances by exactly the new step. */
static void resampler_anchor_case(void)
{
    const uint64_t den = (uint64_t)QM_SOUND_OKI_RESAMPLE_DEN;
    qm_resampler reference;
    qm_resampler anchored;
    qm_resampler_init(&reference, (uint64_t)QM_SOUND_OKI_STEP_PIN7_HIGH, den);
    qm_resampler_init(&anchored, (uint64_t)QM_SOUND_OKI_STEP_PIN7_HIGH, den);
    qm_resampler_anchor(&anchored, 350u);
    for (uint64_t index = 350u; index < 1001u; ++index) {
        uint64_t ref_native = 0;
        uint64_t anchored_native = 0;
        uint32_t ref_fraction = 0;
        uint32_t anchored_fraction = 0;
        qm_resampler_position(&reference, index, &ref_native, &ref_fraction);
        qm_resampler_position(&anchored, index, &anchored_native,
                              &anchored_fraction);
        assert(anchored_native == ref_native);
        assert(anchored_fraction == ref_fraction);
    }

    /* A rate change: anchor at index 500 under step 625, change only the step,
     * and the position at 500 is unchanged while 501 advances by 500. */
    qm_resampler rate;
    qm_resampler_init(&rate, (uint64_t)QM_SOUND_OKI_STEP_PIN7_HIGH, den);
    uint64_t at_anchor = 0;
    uint32_t at_anchor_fraction = 0;
    qm_resampler_position(&rate, 500u, &at_anchor, &at_anchor_fraction);
    qm_resampler_anchor(&rate, 500u);
    rate.step = (uint64_t)QM_SOUND_OKI_STEP_PIN7_LOW;
    uint64_t after_anchor = 0;
    uint32_t after_anchor_fraction = 0;
    qm_resampler_position(&rate, 500u, &after_anchor, &after_anchor_fraction);
    assert(after_anchor == at_anchor);
    assert(after_anchor_fraction == at_anchor_fraction);
    uint64_t next_native = 0;
    uint32_t next_fraction = 0;
    qm_resampler_position(&rate, 501u, &next_native, &next_fraction);
    assert(next_native * den + (uint64_t)next_fraction ==
           500u * (uint64_t)QM_SOUND_OKI_STEP_PIN7_HIGH +
               (uint64_t)QM_SOUND_OKI_STEP_PIN7_LOW);
}

/* No point sampling: a two-value ramp at a fractional position is strictly
 * between the taps under the OKI denominator. */
static void resampler_interpolate_case(void)
{
    const uint64_t den = (uint64_t)QM_SOUND_OKI_RESAMPLE_DEN;
    static const uint32_t fractions[] = {40u, 1320u, 1980u, 3959u};
    for (size_t i = 0; i < sizeof(fractions) / sizeof(fractions[0]); ++i) {
        int32_t value = qm_resampler_interpolate(100, 200, fractions[i], den);
        assert(value > 100 && value < 200);
    }
    assert(qm_resampler_interpolate(-500, 500, 1980u, den) == 0);
    assert(qm_resampler_interpolate(-500, 500, 1980u, den) > -500);
    assert(qm_resampler_interpolate(-500, 500, 1980u, den) < 500);
}

/* The volume table is non-increasing across all sixteen indices, and every
 * muted index (9 through 15) returns exactly zero on every call while the
 * voice's nibble cursor still advances. */
static void volume_zero_case(void)
{
    uint8_t image[128];
    make_image(image, sizeof(image));

    qm_oki oki;
    int32_t previous = 1 << 29;
    for (unsigned volume = 0; volume < 16u; ++volume) {
        qm_oki_reset(&oki, image, sizeof(image));
        start(&oki, 0, 1, (uint8_t)volume);
        int32_t value = qm_oki_sample(&oki);
        if (value < 0)
            value = -value;
        assert(value <= previous);
        previous = value;
    }
    assert(previous == 0);

    for (unsigned volume = 9u; volume < 16u; ++volume) {
        qm_oki_reset(&oki, image, sizeof(image));
        start(&oki, 0, 1, (uint8_t)volume);
        uint32_t cursor = oki.voice[0].sample;
        for (unsigned i = 0; i < 16u; ++i) {
            assert(qm_oki_sample(&oki) == 0);
            assert(oki.voice[0].sample > cursor);
            cursor = oki.voice[0].sample;
        }
        assert(oki.voice[0].playing);
    }
}

/* A level sweep from the quietest audible volume (8) down to full (0) is
 * monotonic: each step is at least as loud as the previous. */
static void volume_sweep_case(void)
{
    uint8_t image[128];
    make_image(image, sizeof(image));

    qm_oki oki;
    int32_t previous = -1;
    for (unsigned volume = 9u; volume-- > 0u;) {
        qm_oki_reset(&oki, image, sizeof(image));
        start(&oki, 0, 1, (uint8_t)volume);
        int32_t value = qm_oki_sample(&oki);
        if (value < 0)
            value = -value;
        assert(value >= previous);
        previous = value;
    }
    assert(previous > 0);
}

/* No point sampling: over consecutive output indices the native position from
 * the absolute ratio advances by zero or one, never by a fixed handful of
 * output samples, and both a hold and an advance occur. */
static void resampler_no_point_case(void)
{
    const uint64_t steps[2] = {(uint64_t)QM_SOUND_OKI_STEP_PIN7_HIGH,
                               (uint64_t)QM_SOUND_OKI_STEP_PIN7_LOW};
    for (unsigned r = 0; r < 2; ++r) {
        qm_resampler resampler;
        qm_resampler_init(&resampler, steps[r],
                          (uint64_t)QM_SOUND_OKI_RESAMPLE_DEN);
        uint64_t previous = 0;
        bool held = false;
        bool advanced = false;
        for (uint64_t index = 1; index <= 100u; ++index) {
            uint64_t native = 0;
            uint32_t fraction = 0;
            qm_resampler_position(&resampler, index, &native, &fraction);
            assert(native >= previous);
            assert(native - previous <= 1u);
            if (native == previous)
                held = true;
            if (native == previous + 1u)
                advanced = true;
            previous = native;
        }
        assert(held);
        assert(advanced);
    }
}

int main(void)
{
    tracer_case();
    reset_case();
    command_case();
    four_voice_case();
    phrase_case();
    adpcm_case();
    ignore_start_case();
    pin7_case();
    resampler_ratio_case();
    resampler_anchor_case();
    resampler_interpolate_case();
    volume_zero_case();
    volume_sweep_case();
    resampler_no_point_case();
    return 0;
}
