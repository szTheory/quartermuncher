/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_OKI_H
#define QM_OKI_H

#include "qm_machine.h"

enum {
    QM_OKI_VOICES = 4,
    QM_OKI_NATIVE_HZ = 1000000,
    QM_OKI_DIVISOR_PIN7_HIGH = 132,
    QM_OKI_DIVISOR_PIN7_LOW = 165,
    QM_OKI_ENTRY_BYTES = 8,
    QM_OKI_ADDRESS_MASK = 0x3FFFF
};

/* One M6295 ADPCM voice. Every field is fixed-width integer state owned by the
 * device; the voice never stores a pointer, so all four voices live inside the
 * bounded instance. */
typedef struct {
    int32_t signal;    /* Current ADPCM output, clamped to [-2048, 2047]. */
    uint8_t step;      /* ADPCM step index, clamped to [0, 48]. */
    uint32_t base;     /* Byte offset of the phrase start in the borrowed image. */
    uint32_t sample;   /* Nibble cursor from base, in 4-bit samples. */
    uint32_t count;    /* Phrase length in nibbles (2 per byte); no looping. */
    uint8_t volume;    /* 4-bit command volume 0..15; 9..15 are exact silence. */
    bool playing;      /* True while the voice is producing native samples. */
} qm_oki_voice;

/* Instance-owned four-voice M6295-compatible device. The sample image is
 * borrowed with an explicit length (128 bytes authored, 0x40000 retail) and is
 * never copied or freed; the device re-sets the pointer on reset. */
typedef struct {
    qm_oki_voice voice[QM_OKI_VOICES];
    const uint8_t *image;  /* Borrowed sample image, or NULL when unattached. */
    size_t image_length;   /* Explicit image length in bytes. */
    int32_t pending;       /* Pending select sample number, -1 when none. */
    uint8_t pin7;          /* Pin 7 level; high selects divisor 132. */
    uint16_t divisor;      /* Native clock divisor: 132 (high) or 165 (low). */
    uint32_t invalid_count;   /* Invalid phrase starts observed. */
    uint8_t invalid_sample;   /* Sample number of the last invalid start. */
    uint32_t ignored_starts;  /* Starts ignored on an already-playing voice. */
    uint64_t nonzero_samples; /* Native samples whose four-voice sum was non-zero. */
    uint64_t native_index;    /* Native samples generated since reset. */
} qm_oki;

/* Reset is deliberately stronger than MAME's device reset: it clears every
 * voice, the pending first half, the ADPCM state, the counters and the native
 * index so a reset contributes exactly zero. */
void qm_oki_reset(qm_oki *oki, const uint8_t *image, size_t length);
/* Select pin 7: high divides the 1 MHz master by 132, low by 165. Voice ADPCM
 * state is untouched, so a mid-playback change never restarts a voice. */
void qm_oki_pin7(qm_oki *oki, bool high);
uint16_t qm_oki_divisor(const qm_oki *oki);
/* Feed one guest command byte. Decoding is keyed on pending state, not on bit
 * 7: with a first half pending the next byte is always the second half. */
void qm_oki_write(qm_oki *oki, uint8_t value);
/* Status byte: 0xF0 ORed with one bit per playing voice. */
uint8_t qm_oki_status(const qm_oki *oki);
/* Generate one native sample: advance each playing voice one nibble and mix
 * the four gained signals. Unused voices contribute exactly zero. */
int32_t qm_oki_sample(qm_oki *oki);

#endif
