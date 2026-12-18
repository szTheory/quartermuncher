/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_SOUND_H
#define QM_SOUND_H

#include "qm_machine.h"

enum { QM_SOUND_ROM_BYTES = 256, QM_SAMPLE_BYTES = 128, QM_FRAME_PCM_CAPACITY = 806 };

typedef struct {
    uint32_t z80_clock;
    uint32_t pcm_clock;
    uint32_t ym_phase;
    uint32_t oki_clock;
    size_t pcm_count;
    unsigned z80_cycles_left;
    unsigned oki_nibble;
    unsigned oki_end;
    int oki_step;
    int oki_signal;
    int16_t pcm[QM_FRAME_PCM_CAPACITY];
    uint16_t z80_pc;
    uint16_t fault_address;
    uint8_t opcode;
    uint8_t a;
    uint8_t b;
    uint8_t c;
    uint8_t command;
    uint8_t ym_register;
    uint8_t ym_connect;
    uint8_t ym_key_code;
    uint8_t ym_level;
    uint8_t oki_sample;
    uint8_t oki_volume;
    bool z80_zero;
    bool z80_halted;
    bool fault;
    bool ym_keyed;
    bool oki_start_pending;
    bool oki_playing;
} qm_sound;

uint64_t qm_sound_advance(qm_sound *sound, const uint8_t *rom, const uint8_t *samples,
                          uint64_t cycles);
void qm_sound_command(qm_sound *sound, uint8_t command);

/* Device entry points. The sound bus forwards guest writes here and ticks one
 * sample per absolute-clock deadline. */
void qm_sound_write_ym(qm_sound *sound, uint8_t value, bool is_data);
void qm_sound_write_oki(qm_sound *sound, const uint8_t *samples, uint8_t value);
void qm_sound_tick(qm_sound *sound, const uint8_t *samples);

#endif
