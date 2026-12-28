/* SPDX-License-Identifier: Apache-2.0 */
/* The project-owned four-voice M6295-compatible ADPCM device. It decodes the
 * command stream the retail sound program writes into the bounded 0xF002 port
 * and generates one integer native sample at a time from a borrowed sample
 * image with an explicit length. MAME 0.289 is the declared offline oracle for
 * the observed retail program: the command state machine, phrase entry layout,
 * ADPCM step table and volume table are reproduced from that cited source,
 * whose files are not vendored, linked or shipped. THIRD-PARTY-NOTICES.md
 * carries the attribution and licence for what is reproduced here.
 *
 * Declared model, scoped to the observed program: the "ignore a start on a
 * voice that is already playing" guard is MAME's fix for Got-cha and Steel
 * Force and is recorded here as a declared assumption about the hardware, with
 * a named test, not as verified silicon behavior. The project reset is
 * deliberately stronger than MAME's device reset, which clears only the playing
 * flags: this reset clears every voice, the pending first half, the ADPCM
 * signal and step, the counters and the native index, so "after a reset
 * contributes exactly zero" is structural rather than incidental.
 *
 * No floating point, no host layout: the phrase entry is assembled from three
 * big-endian bytes with shifts (never an unaligned cast), the image length is
 * the runtime borrow length (never a compile-time constant), and the ADPCM loop
 * uses only static integer tables. */
#include "qm_oki.h"

#include <string.h>

enum {
    QM_OKI_ADPCM_MAX_STEP = 48,
    QM_OKI_SIGNAL_MIN = -2048,
    QM_OKI_SIGNAL_MAX = 2047,
    QM_OKI_VOLUME_DIVISOR = 32
};

/* floor(16 * 1.1^step) for steps 0..48, the verified M6295 difference table. */
static const uint16_t step_table[49] = {
    16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
    73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724,
    796, 876, 963, 1060, 1166, 1282, 1411, 1552
};

/* Step index shift per 3-bit nibble magnitude. */
static const int8_t index_shift[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

/* Volume table divided by 32; indices 9..15 are exactly zero. */
static const uint8_t volume_table[16] = {
    32, 22, 16, 11, 8, 6, 4, 3, 2, 0, 0, 0, 0, 0, 0, 0
};

/* Record an invalid phrase and start nothing. The sample number is kept, not a
 * string or host output: the state is reported through the snapshot. */
static void invalid_entry(qm_oki *oki, uint8_t sample_number)
{
    ++oki->invalid_count;
    oki->invalid_sample = sample_number;
}

/* Start one voice from a phrase entry. The validation order is declared:
 * base+6 must fit the explicit image length before any read, then start and
 * stop are masked with 0x3FFFF, then start < stop and stop < image_length. */
static void start_voice(qm_oki *oki, unsigned voice_index, uint8_t sample_number,
                        uint8_t volume)
{
    qm_oki_voice *voice = &oki->voice[voice_index];

    /* Declared assumption: a start addressed to an already-playing voice is
     * ignored and counted, matching MAME's Got-cha/Steel Force fix. */
    if (voice->playing) {
        ++oki->ignored_starts;
        return; /* mutate: ignore-start */
    }

    size_t base = (size_t)sample_number * (size_t)QM_OKI_ENTRY_BYTES;
    if (oki->image == NULL || base + 6u > oki->image_length) {
        invalid_entry(oki, sample_number);
        return;
    }

    uint32_t start = ((uint32_t)oki->image[base] << 16) |
                     ((uint32_t)oki->image[base + 1u] << 8) |
                     (uint32_t)oki->image[base + 2u];
    uint32_t stop = ((uint32_t)oki->image[base + 3u] << 16) |
                    ((uint32_t)oki->image[base + 4u] << 8) |
                    (uint32_t)oki->image[base + 5u];
    start &= (uint32_t)QM_OKI_ADDRESS_MASK;
    stop &= (uint32_t)QM_OKI_ADDRESS_MASK;

    bool in_bounds = false;
    in_bounds = (start < stop) && ((size_t)stop < oki->image_length); /* mutate: phrase-bounds */
    if (!in_bounds) {
        invalid_entry(oki, sample_number);
        return;
    }

    voice->base = start;
    voice->sample = 0;
    voice->count = 2u * (stop - start + 1u);
    voice->volume = volume;
    voice->signal = 0;
    voice->step = 0;
    voice->playing = true;
}

/* Advance one voice by one nibble, then clamp its signal and step. */
static void clock_voice(qm_oki *oki, qm_oki_voice *voice)
{
    if (voice->sample >= voice->count) {
        voice->playing = false;
        return;
    }

    uint32_t byte_index = voice->base + voice->sample / 2u;
    uint8_t byte = oki->image[byte_index];
    unsigned nibble = (voice->sample & 1u) != 0u
                          ? (unsigned)(byte & 0x0Fu)
                          : (unsigned)(byte >> 4u);
    ++voice->sample;

    int32_t scale = (int32_t)step_table[voice->step];
    int32_t delta = scale / 8;
    if ((nibble & 1u) != 0u)
        delta += scale / 4;
    if ((nibble & 2u) != 0u)
        delta += scale / 2;
    if ((nibble & 4u) != 0u)
        delta += scale;

    int32_t signal = voice->signal + ((nibble & 8u) != 0u ? -delta : delta);
    if (signal > QM_OKI_SIGNAL_MAX)
        signal = QM_OKI_SIGNAL_MAX;
    if (signal < QM_OKI_SIGNAL_MIN)
        signal = QM_OKI_SIGNAL_MIN;
    voice->signal = signal;

    int32_t step = (int32_t)voice->step + (int32_t)index_shift[nibble & 7u];
    if (step > QM_OKI_ADPCM_MAX_STEP)
        step = QM_OKI_ADPCM_MAX_STEP;
    if (step < 0)
        step = 0;
    voice->step = (uint8_t)step;

    if (voice->sample >= voice->count)
        voice->playing = false;
}

void qm_oki_reset(qm_oki *oki, const uint8_t *image, size_t length)
{
    if (!oki)
        return;
    memset(oki, 0, sizeof(*oki));
    oki->image = image;
    oki->image_length = length;
    oki->pending = -1;
    oki->pin7 = 1;
    oki->divisor = (uint16_t)QM_OKI_DIVISOR_PIN7_HIGH;
}

void qm_oki_pin7(qm_oki *oki, bool high)
{
    if (!oki)
        return;
    oki->pin7 = high ? 1u : 0u;
    oki->divisor = high ? (uint16_t)QM_OKI_DIVISOR_PIN7_HIGH : (uint16_t)QM_OKI_DIVISOR_PIN7_LOW; /* mutate: pin7-divisor */
}

uint16_t qm_oki_divisor(const qm_oki *oki)
{
    return oki ? oki->divisor : (uint16_t)0u;
}

void qm_oki_write(qm_oki *oki, uint8_t value)
{
    if (!oki)
        return;

    if (oki->pending >= 0) {
        /* A pending first half consumes the next byte as its second half,
         * regardless of bit 7: voice mask is the high nibble, volume the low. */
        uint8_t mask = (uint8_t)(value >> 4u);
        uint8_t volume = (uint8_t)(value & 0x0Fu);
        for (unsigned v = 0; v < QM_OKI_VOICES; ++v) {
            if ((((unsigned)mask >> v) & 1u) != 0u)
                start_voice(oki, v, (uint8_t)oki->pending, volume);
        }
        oki->pending = -1;
    } else if ((value & 0x80u) != 0u) {
        oki->pending = (int32_t)(value & 0x7Fu);
    } else {
        /* Stop: bits 3-6 select voices; the low three bits are ignored. */
        uint8_t mask = (uint8_t)(value >> 3u);
        for (unsigned v = 0; v < QM_OKI_VOICES; ++v) {
            if ((((unsigned)mask >> v) & 1u) != 0u)
                oki->voice[v].playing = false;
        }
    }
}

uint8_t qm_oki_status(const qm_oki *oki)
{
    if (!oki)
        return 0;
    uint8_t status = 0xF0u;
    for (unsigned v = 0; v < QM_OKI_VOICES; ++v) {
        if (oki->voice[v].playing) {
            status = (uint8_t)(status | (uint8_t)(1u << v)); /* mutate: oki-status */
        }
    }
    return status;
}

int32_t qm_oki_sample(qm_oki *oki)
{
    if (!oki)
        return 0;

    int32_t mix = 0;
    for (unsigned v = 0; v < QM_OKI_VOICES; ++v) {
        qm_oki_voice *voice = &oki->voice[v];
        if (!voice->playing)
            continue;
        clock_voice(oki, voice);
        int32_t gain = (int32_t)volume_table[voice->volume];
        mix += voice->signal * gain / QM_OKI_VOLUME_DIVISOR;
    }
    ++oki->native_index;
    if (mix != 0)
        ++oki->nonzero_samples;
    return mix;
}
