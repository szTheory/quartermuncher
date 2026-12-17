/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_VIDEO_H
#define QM_VIDEO_H

#include "qm_machine.h"

enum {
    QM_GFX_RAM_BYTES = 0x30000,
    QM_GFX_RAM_BASE = 0x900000,
    QM_OBJECT_BYTES = 0x800,
    /* Six pages of 512: sprites, scroll1 to scroll3 and two star pages. */
    QM_PALETTE_ENTRIES = 0xc00,
    /* Retain every word in one instruction's largest MOVEM.L store. */
    QM_RECENT_GFX_WRITES = 32
};

typedef struct {
    size_t offset;
    uint16_t value;
    uint8_t size;
} qm_video_ram_write;

typedef struct {
    uint8_t ram[QM_GFX_RAM_BYTES];
    uint8_t objects[QM_OBJECT_BYTES];
    uint32_t palette[QM_PALETTE_ENTRIES];
    uint16_t cps_a[32];
    uint16_t cps_b[32];
    /* Set at reset for the authored diagnostic's single object. */
    bool authored_object;
    uint64_t register_writes;
    uint32_t last_register_address;
    uint64_t ram_writes;
    qm_video_ram_write recent_ram_writes[QM_RECENT_GFX_WRITES];
    uint32_t pixels[QM_VIDEO_WIDTH * QM_VIDEO_HEIGHT];
    /* Retail sprites of the frame being drawn: palette entry per pixel. */
    uint16_t sprite[QM_VIDEO_WIDTH * QM_VIDEO_HEIGHT];
} qm_video;

bool qm_video_write(qm_video *video, uint32_t address, uint16_t word);
bool qm_video_read_ram_word(const qm_video *video, uint32_t address, uint16_t *value);
bool qm_video_write_ram_byte(qm_video *video, uint32_t address, uint8_t value);
/* The caller reads sequences in [ram_writes - retained count, ram_writes). */
static inline qm_video_ram_write qm_video_ram_write_at(const qm_video *video, uint64_t sequence)
{
    return video->recent_ram_writes[sequence % QM_RECENT_GFX_WRITES];
}
/* Internal, read-only device state for maintainer diagnostics. */
const qm_video *qm_machine_video(const qm_machine *machine);
void qm_video_latch(qm_video *video);
void qm_video_render(qm_video *video, const uint8_t *graphics, size_t graphics_size);

#endif
