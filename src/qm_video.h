/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_VIDEO_H
#define QM_VIDEO_H

#include "qm_machine.h"

enum { QM_GFX_RAM_BYTES = 0x30000, QM_OBJECT_BYTES = 0x800 };

typedef struct {
    uint8_t ram[QM_GFX_RAM_BYTES];
    uint8_t objects[QM_OBJECT_BYTES];
    uint32_t palette[1024];
    uint16_t cps_a[32];
    uint16_t cps_b[32];
    uint64_t register_writes;
    uint32_t last_register_address;
    uint64_t ram_writes;
    size_t last_ram_offset;
    uint8_t last_ram_write_size;
    uint32_t pixels[QM_VIDEO_WIDTH * QM_VIDEO_HEIGHT];
} qm_video;

bool qm_video_write(qm_video *video, uint32_t address, uint16_t word);
bool qm_video_write_ram_byte(qm_video *video, uint32_t address, uint8_t value);
/* Internal, read-only device state for maintainer diagnostics. */
const qm_video *qm_machine_video(const qm_machine *machine);
void qm_video_latch(qm_video *video);
void qm_video_render(qm_video *video, const uint8_t *graphics, size_t graphics_size);

#endif
