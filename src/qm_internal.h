/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_INTERNAL_H
#define QM_INTERNAL_H

#include "qm_machine.h"
#include "qm_sound.h"

enum {
    QM_PROGRAM_BYTES = 2048,
    QM_GRAPHICS_BYTES = 0x110080
};

typedef struct {
    uint8_t program[QM_PROGRAM_BYTES];
    uint8_t graphics[QM_GRAPHICS_BYTES];
    uint8_t z80[QM_SOUND_ROM_BYTES];
    uint8_t samples[QM_SAMPLE_BYTES];
    bool interactive;
} qm_cartridge;

qm_load_result qm_media_decode(qm_cartridge *cart, const uint8_t *data, size_t length);

#endif
