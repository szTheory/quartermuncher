/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_video.h"

#include <string.h>

enum {
    CPS_A_BASE = 0x800100,
    CPS_B_BASE = 0x800140,
    OBJ_BASE = 0,
    SCROLL_BASE = 1,
    PALETTE_BASE = 5,
    SCROLL_X = 6,
    SCROLL_Y = 7,
    LAYER_CONTROL = 0x2e / 2,
    PALETTE_CONTROL = 0x2a / 2,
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

static void copy_palette(qm_video *video)
{
    size_t src = ram_base(video->cps_a[PALETTE_BASE], 0x400);
    for (size_t page = 0; page < 2; ++page) {
        if ((video->cps_b[PALETTE_CONTROL] & (1u << page)) == 0)
            continue;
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

static uint32_t scroll_pixel(const qm_video *video, const uint8_t *graphics, size_t extent,
                             unsigned x, unsigned y, bool *priority)
{
    static const unsigned group_register[] = {0x26 / 2, 0x30 / 2, 0x28 / 2, 0x32 / 2};
    *priority = false;
    if ((video->cps_b[LAYER_CONTROL] & 2u) == 0u)
        return 0;
    x += video->cps_a[SCROLL_X];
    y += video->cps_a[SCROLL_Y];
    unsigned col = (x >> 3) & 63u;
    unsigned row = (y >> 3) & 63u;
    unsigned index = (row & 31u) + (col << 5) + ((row & 32u) << 6);
    size_t base = ram_base(video->cps_a[SCROLL_BASE], 0x4000);
    if (base > sizeof(video->ram) - 0x4000)
        return 0;
    const uint8_t *tile = video->ram + base + 4 * index;
    unsigned code = word(tile);
    if (code < 0x4400 || code > 0x4bff)
        return 0;
    unsigned attr = word(tile + 2);
    unsigned px = (attr & 0x20u) != 0u ? 7u - (x & 7u) : x & 7u;
    unsigned py = (attr & 0x40u) != 0u ? 7u - (y & 7u) : y & 7u;
    size_t offset = 64u * code + 8u * py + ((index & 32u) != 0u ? 4u : 0u);
    unsigned pixel = pen(graphics, extent, offset, px);
    if (pixel == PEN_TRANSPARENT)
        return 0;
    unsigned group = (attr >> 7) & 3u;
    *priority = (video->cps_b[group_register[group]] & (1u << pixel)) != 0u;
    return video->palette[512 + 16 * (attr & 31u) + pixel];
}

void qm_video_render(qm_video *video, const uint8_t *graphics, size_t extent)
{
    const uint8_t *object = video->objects;
    unsigned origin_x = word(object) & 511u;
    unsigned origin_y = word(object + 2) & 511u;
    unsigned code = word(object + 4);
    unsigned attr = word(object + 6);
    bool object_enabled = code <= 0x21ff && (attr & 0xff00u) == 0u;

    for (unsigned y = 0; y < QM_VIDEO_HEIGHT; ++y) {
        unsigned raster_y = y + TOP_BLANK;
        for (unsigned x = 0; x < QM_VIDEO_WIDTH; ++x) {
            unsigned raster_x = x + LEFT_BLANK;
            bool priority;
            uint32_t color = scroll_pixel(video, graphics, extent, raster_x, raster_y, &priority);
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
