/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_SOUND_H
#define QM_SOUND_H

#include "qm_machine.h"

enum { QM_SAMPLE_BYTES = 128 };

/* The authored single-voice OKI witness. It remains the bus backend for the
 * existing authored fixtures so their PCM and digests are unchanged; the new
 * four-voice authored control and retail content decode through qm_oki. Its
 * -2 reset is the ADPCM2/MSM9810 value, not the M6295's 0/0, so it must never
 * be copied into qm_oki. The FM device is project-owned in qm_ym2151; this
 * struct now carries only the OKI sample engine and its 48 kHz clock. */
typedef struct {
    uint32_t oki_clock;
    unsigned oki_nibble;
    unsigned oki_end;
    int oki_step;
    int oki_signal;
    uint8_t oki_sample;
    uint8_t oki_volume;
    bool oki_start_pending;
    bool oki_playing;
} qm_sound;

/* The authored OKI device: guest writes and one 48 kHz contribution per output
 * sample. The sound bus mixes the result and owns the only final clamp. */
void qm_sound_write_oki(qm_sound *sound, const uint8_t *samples, uint8_t value);
int32_t qm_sound_sample(qm_sound *sound, const uint8_t *samples);

#endif
