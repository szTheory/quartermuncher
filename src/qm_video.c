/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_video.h"

#include <string.h>

enum {
    CPS_A_BASE = 0x800100,
    CPS_B_BASE = 0x800140,
    OBJ_BASE = 0,
    SCROLL1_BASE = 1,
    PALETTE_BASE = 5,
    SCROLL1_X = 6,
    VIDEO_CONTROL = 0x22 / 2,
    LAYER_CONTROL = 0x2e / 2,
    PALETTE_CONTROL = 0x2a / 2,
    PALETTE_PAGES = QM_PALETTE_ENTRIES / 512,
    BACKGROUND_ENTRY = 0xbff,
    PEN_TRANSPARENT = 15,
    LEFT_BLANK = 64,
    TOP_BLANK = 16
};

static uint16_t word(const uint8_t *bytes)
{
    return (uint16_t)(((uint16_t)bytes[0] << 8) | bytes[1]);
}

static size_t ram_base(uint16_t reg, size_t align)
{
    return ((size_t)reg << 8) & (0x40000u - align);
}

/* Copy the enabled pages from consecutive source RAM. A disabled page skips
 * its source only after an earlier page has been copied. */
static void copy_palette(qm_video *video)
{
    size_t base = ram_base(video->cps_a[PALETTE_BASE], 0x400);
    size_t src = base;
    for (size_t page = 0; page < PALETTE_PAGES; ++page) {
        if ((video->cps_b[PALETTE_CONTROL] & (1u << page)) == 0) {
            if (src != base)
                src += 1024;
            continue;
        }
        if (src > sizeof(video->ram) - 1024)
            break;
        for (size_t i = 0; i < 512; ++i) {
            uint32_t color = word(video->ram + src + 2 * i);
            unsigned gain = 15u + 2u * (color >> 12);
            uint32_t red = ((color >> 8) & 15u) * 17u * gain / 45u;
            uint32_t green = ((color >> 4) & 15u) * 17u * gain / 45u;
            uint32_t blue = (color & 15u) * 17u * gain / 45u;
            video->palette[page * 512 + i] = (red << 16) | (green << 8) | blue;
        }
        src += 1024;
    }
}

static void record_ram_write(qm_video *video, size_t offset, uint16_t value, uint8_t size)
{
    video->recent_ram_writes[video->ram_writes % QM_RECENT_GFX_WRITES] =
        (qm_video_ram_write){offset, value, size};
    ++video->ram_writes;
}

bool qm_video_read_ram_word(const qm_video *video, uint32_t address, uint16_t *value)
{
    if ((address & 1u) != 0u ||
        address < QM_GFX_RAM_BASE || address >= QM_GFX_RAM_BASE + QM_GFX_RAM_BYTES)
        return false;
    *value = word(video->ram + (address - QM_GFX_RAM_BASE));
    return true;
}

bool qm_video_write(qm_video *video, uint32_t address, uint16_t value)
{
    if ((address & 1u) != 0u)
        return false;
    if (address >= QM_GFX_RAM_BASE && address < QM_GFX_RAM_BASE + QM_GFX_RAM_BYTES) {
        size_t offset = address - QM_GFX_RAM_BASE;
        video->ram[offset] = (uint8_t)(value >> 8);
        video->ram[offset + 1] = (uint8_t)value;
        record_ram_write(video, offset, value, 2);
        return true;
    }
    if (address >= CPS_A_BASE && address < CPS_B_BASE) {
        size_t index = (address - CPS_A_BASE) / 2;
        video->cps_a[index] = value;
        if (index == PALETTE_BASE)
            copy_palette(video);
    } else if (address >= CPS_B_BASE && address < CPS_B_BASE + 0x40) {
        video->cps_b[(address - CPS_B_BASE) / 2] = value;
    } else {
        return false;
    }
    ++video->register_writes;
    video->last_register_address = address;
    return true;
}

bool qm_video_write_ram_byte(qm_video *video, uint32_t address, uint8_t value)
{
    if (address < QM_GFX_RAM_BASE || address >= QM_GFX_RAM_BASE + QM_GFX_RAM_BYTES)
        return false;
    size_t offset = address - QM_GFX_RAM_BASE;
    video->ram[offset] = value;
    record_ram_write(video, offset, value, 1);
    return true;
}

void qm_video_latch(qm_video *video)
{
    size_t base = ram_base(video->cps_a[OBJ_BASE], QM_OBJECT_BYTES);
    if (base <= sizeof(video->ram) - sizeof(video->objects))
        memcpy(video->objects, video->ram + base, sizeof(video->objects));
    else
        memset(video->objects, 0xff, sizeof(video->objects));
}

static unsigned pen(const uint8_t *graphics, size_t extent, size_t offset, unsigned x)
{
    if (offset > extent || extent - offset < 4)
        return PEN_TRANSPARENT;
    unsigned result = 0;
    unsigned mask = 0x80u >> (x & 7u);
    for (unsigned plane = 0; plane < 4; ++plane) {
        if ((graphics[offset + plane] & mask) != 0u)
            result |= 1u << plane;
    }
    return result;
}

/* The three scroll layers of a CPS-B-04 board with the S224B mapper, as in
 * the pinned reference. Codes are compared in 64-byte mapper units. */
typedef struct {
    uint8_t log_size;   /* Tile width and height: 8, 16 or 32 pixels. */
    uint8_t row_low;    /* Map index: row low bits, column, row high bits. */
    uint8_t column_shift;
    uint8_t row_high;
    uint8_t code_shift; /* Tile code to mapper units. */
    uint16_t code_mask, first, last;
    uint16_t bytes;     /* Graphics bytes per tile. */
    uint8_t stride;     /* Graphics bytes per pixel row. */
    uint8_t enable;     /* Layer control bit. */
    uint8_t video_enable; /* Video control bit, or zero. */
} scroll_layer;

static const scroll_layer scroll_layers[] = {
    {3, 31, 5, 32, 0, 0xffff, 0x4400, 0x4bff, 64, 8, 0x02, 0},
    {4, 15, 4, 48, 1, 0xffff, 0x6000, 0x7fff, 128, 8, 0x04, 0x04},
    {5, 7, 3, 56, 3, 0x3fff, 0x4c00, 0x5fff, 512, 16, 0x08, 0x08}
};

/* Layer 1 to 3. Returns false where the layer leaves the pixel unchanged. */
static bool scroll_pixel(const qm_video *video, const uint8_t *graphics, size_t extent,
                         unsigned layer, unsigned x, unsigned y, uint32_t *color,
                         bool *priority)
{
    static const unsigned group_register[] = {0x26 / 2, 0x30 / 2, 0x28 / 2, 0x32 / 2};
    const scroll_layer *l = &scroll_layers[layer - 1];
    if ((video->cps_b[LAYER_CONTROL] & l->enable) == 0u ||
        (video->cps_a[VIDEO_CONTROL] & l->video_enable) != l->video_enable)
        return false;
    x += video->cps_a[SCROLL1_X + 2 * (layer - 1)];
    y += video->cps_a[SCROLL1_X + 2 * (layer - 1) + 1];
    unsigned col = (x >> l->log_size) & 63u;
    unsigned row = (y >> l->log_size) & 63u;
    unsigned index = (row & l->row_low) + (col << l->column_shift) + ((row & l->row_high) << 6);
    size_t base = ram_base(video->cps_a[SCROLL1_BASE + layer - 1], 0x4000);
    if (base > sizeof(video->ram) - 0x4000)
        return false;
    const uint8_t *tile = video->ram + base + 4 * index;
    uint32_t code = word(tile) & l->code_mask;
    uint32_t mapped = code << l->code_shift;
    if (mapped < l->first || mapped > l->last)
        return false;
    unsigned attr = word(tile + 2);
    unsigned last = (1u << l->log_size) - 1u;
    unsigned px = (attr & 0x20u) != 0u ? last - (x & last) : x & last;
    unsigned py = (attr & 0x40u) != 0u ? last - (y & last) : y & last;
    size_t offset = (size_t)code * l->bytes + (size_t)py * l->stride + 4u * (px >> 3);
    /* Odd groups of 32 cells use the second half of each 8x8 row. */
    if (layer == 1 && (index & 32u) != 0u)
        offset += 4;
    unsigned pixel = pen(graphics, extent, offset, px);
    if (pixel == PEN_TRANSPARENT)
        return false;
    unsigned group = (attr >> 7) & 3u;
    *priority = layer == 1 && (video->cps_b[group_register[group]] & (1u << pixel)) != 0u;
    *color = video->palette[512 * layer + 16 * (attr & 31u) + pixel];
    return true;
}

/* Layer control orders four slots from back to front: 0 is the sprite layer and
 * 1 to 3 are the scroll layers. Retail draws nothing for sprites: sprites, tile
 * priority masks, rowscroll, flip screen and stars are not implemented. No
 * sprite is listed in the reference attract window. */
void qm_video_render(qm_video *video, const uint8_t *graphics, size_t extent)
{
    const uint8_t *object = video->objects;
    unsigned origin_x = word(object) & 511u;
    unsigned origin_y = word(object + 2) & 511u;
    unsigned code = word(object + 4);
    unsigned attr = word(object + 6);
    bool object_enabled = video->authored_object && code <= 0x21ff && (attr & 0xff00u) == 0u;
    unsigned order = video->cps_b[LAYER_CONTROL];

    for (unsigned y = 0; y < QM_VIDEO_HEIGHT; ++y) {
        unsigned raster_y = y + TOP_BLANK;
        for (unsigned x = 0; x < QM_VIDEO_WIDTH; ++x) {
            unsigned raster_x = x + LEFT_BLANK;
            bool priority = false;
            uint32_t color = video->palette[BACKGROUND_ENTRY];
            for (unsigned slot = 0; slot < 4; ++slot) {
                unsigned layer = (order >> (6 + 2 * slot)) & 3u;
                if (layer != 0)
                    (void)scroll_pixel(video, graphics, extent, layer, raster_x, raster_y,
                                       &color, &priority);
            }
            /* The authored object is above the layers, except over scroll1
             * pens that its priority mask keeps in front. */
            unsigned sx = (raster_x - origin_x) & 511u;
            unsigned sy = (raster_y - origin_y) & 511u;
            if (object_enabled && !priority && sx < 16 && sy < 16) {
                if ((attr & 0x20u) != 0u)
                    sx = 15u - sx;
                if ((attr & 0x40u) != 0u)
                    sy = 15u - sy;
                size_t offset = 128u * code + 8u * sy + (sx >= 8 ? 4u : 0u);
                unsigned pixel = pen(graphics, extent, offset, sx);
                if (pixel != PEN_TRANSPARENT)
                    color = video->palette[16 * (attr & 31u) + pixel];
            }
            video->pixels[y * QM_VIDEO_WIDTH + x] = color;
        }
    }
}
