/* SPDX-License-Identifier: Apache-2.0 */
/* Authored tiles for the retail scroll layers. All art and values are original
 * to this project. */
#include "qm_video.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum {
    GRAPHICS_BYTES = 0x200000,
    PALETTE_RAM = 0x90c000,
    /* Screen position of the authored tiles. */
    AT_X = 10,
    AT_Y = 20,
    RED = 0xff0000,
    GREEN = 0x00ff00,
    BLUE = 0x0000ff,
    WHITE = 0xffffff
};

typedef struct {
    unsigned size;        /* Tile width and height in pixels. */
    unsigned bytes;       /* Graphics bytes per tile. */
    unsigned stride;      /* Graphics bytes per pixel row. */
    uint16_t code, first, last;
    uint32_t map;         /* Graphics RAM address of the tile map. */
    uint32_t scroll;      /* CPS-A X scroll register; Y follows. */
    unsigned col, row, index;
    uint16_t enable;      /* Layer control bit. */
    uint32_t color;
} layer;

/* The indexes are worked out by hand from the board's scan orders. */
static const layer layers[] = {
    {8, 64, 8, 0x4400, 0x4400, 0x4bff, 0x900000, 0x80010c, 9, 35, 2339, 0x02, RED},
    {16, 128, 8, 0x3000, 0x3000, 0x3fff, 0x904000, 0x800110, 5, 50, 3154, 0x04, GREEN},
    {32, 512, 16, 0x0980, 0x0980, 0x0bff, 0x908000, 0x800114, 3, 21, 1053, 0x08, BLUE}
};

typedef struct {
    qm_video video;
    uint8_t graphics[GRAPHICS_BYTES];
} scene;

static void set(scene *s, uint32_t address, uint16_t value)
{
    assert(qm_video_write(&s->video, address, value));
}

/* Layer control with the named layers in slots back to front. */
static uint16_t control(unsigned a, unsigned b, unsigned c, unsigned d)
{
    return (uint16_t)((a << 6) | (b << 8) | (c << 10) | (d << 12) | 0x0eu);
}

/* Each scroll layer has its own palette page. Colour 1 of page N holds the
 * layer colour in every pen, and the background entry is white. */
static scene *make_scene(void)
{
    scene *s = calloc(1, sizeof(*s));
    assert(s);
    set(s, 0x800102, 0x9000);
    set(s, 0x800104, 0x9040);
    set(s, 0x800106, 0x9080);
    for (unsigned n = 0; n < 3; ++n) {
        static const uint16_t words[] = {0xff00, 0xf0f0, 0xf00f};
        for (unsigned pen = 0; pen < 16; ++pen)
            set(s, PALETTE_RAM + 0x400 * (n + 1) + 2 * (16 + pen), words[n]);
    }
    set(s, PALETTE_RAM + 0x400 * 5 + 2 * 0x1ff, 0xffff);
    set(s, 0x80016a, 0x003f);
    set(s, 0x80010a, PALETTE_RAM >> 8);
    set(s, 0x800122, 0x000e);
    set(s, 0x80016e, control(3, 2, 0, 1));
    return s;
}

/* Scroll so that the chosen map cell starts at (AT_X, AT_Y), and put a tile
 * with colour 1 there. */
static void place(scene *s, unsigned n, uint16_t code, uint16_t attr)
{
    const layer *l = &layers[n];
    set(s, l->scroll, (uint16_t)(l->col * l->size - (64u + AT_X)));
    set(s, l->scroll + 2, (uint16_t)(l->row * l->size - (16u + AT_Y)));
    set(s, l->map + 4 * l->index, code);
    set(s, l->map + 4 * l->index + 2, (uint16_t)(attr | 1u));
}

static uint32_t at(scene *s, unsigned x, unsigned y)
{
    qm_video_render(&s->video, s->graphics, GRAPHICS_BYTES);
    return s->video.pixels[y * QM_VIDEO_WIDTH + x];
}

/* One opaque pixel at (px, py) of the layer's tile; the rest is pen 15. */
static void one_pixel(scene *s, unsigned n, unsigned px, unsigned py)
{
    const layer *l = &layers[n];
    size_t tile = (size_t)l->code * l->bytes;
    /* An 8x8 tile in an odd group of 32 map cells uses its second half. */
    size_t half = l->size == 8 && (l->index & 32u) != 0u ? 4 : 0;
    memset(s->graphics + tile, 0xff, l->bytes);
    size_t offset = tile + (size_t)py * l->stride + half + 4 * (px / 8);
    unsigned mask = 0x80u >> (px % 8);
    /* Pen 5 keeps planes 0 and 2. */
    s->graphics[offset + 1] = (uint8_t)(s->graphics[offset + 1] & ~mask);
    s->graphics[offset + 3] = (uint8_t)(s->graphics[offset + 3] & ~mask);
}

static void test_layer_order(void)
{
    scene *s = make_scene();
    /* Zero graphics are pen 0, which is opaque. */
    place(s, 0, layers[0].code, 0);
    place(s, 1, layers[1].code, 0);
    assert(at(s, AT_X, AT_Y) == RED);
    set(s, 0x80016e, control(1, 2, 0, 0));
    assert(at(s, AT_X, AT_Y) == GREEN);
    set(s, 0x80016e, control(2, 1, 0, 0));
    assert(at(s, AT_X, AT_Y) == RED);
    set(s, 0x80016e, control(2, 0, 0, 1));
    assert(at(s, AT_X, AT_Y) == RED);
    /* Retail draws nothing in the sprite slot. The authored diagnostic draws
     * its single object over the layers. */
    static const uint8_t object[] = {0, 64 + AT_X, 0, 16 + AT_Y, 0, 0, 0, 2};
    memcpy(s->video.objects, object, sizeof(object));
    assert(at(s, AT_X, AT_Y) == RED);
    s->video.authored_object = true;
    assert(at(s, AT_X, AT_Y) == 0);
    free(s);
}

static void test_layer_draw(unsigned n)
{
    const layer *l = &layers[n];
    scene *s = make_scene();
    one_pixel(s, n, 1, 2);
    place(s, n, l->code, 0);
    assert(at(s, AT_X + 1, AT_Y + 2) == l->color);
    assert(at(s, AT_X, AT_Y + 2) == WHITE && at(s, AT_X + 1, AT_Y + 1) == WHITE);
    place(s, n, l->code, 0x20);
    assert(at(s, AT_X + l->size - 2, AT_Y + 2) == l->color && at(s, AT_X + 1, AT_Y + 2) == WHITE);
    place(s, n, l->code, 0x40);
    assert(at(s, AT_X + 1, AT_Y + l->size - 3) == l->color && at(s, AT_X + 1, AT_Y + 2) == WHITE);
    /* A pixel in the last group of eight columns and the last row. */
    one_pixel(s, n, l->size - 1, l->size - 1);
    place(s, n, l->code, 0);
    assert(at(s, AT_X + l->size - 1, AT_Y + l->size - 1) == l->color);
    /* Graphics past the supplied extent are transparent. */
    qm_video_render(&s->video, s->graphics, (size_t)l->code * l->bytes);
    assert(s->video.pixels[(AT_Y + l->size - 1) * QM_VIDEO_WIDTH + AT_X + l->size - 1] == WHITE);
    free(s);
}

static void test_layer_scroll3(void)
{
    scene *s = make_scene();
    test_layer_draw(2);
    /* The top two code bits are not part of a scroll3 tile number. */
    place(s, 2, 0x4980, 0);
    assert(at(s, AT_X, AT_Y) == BLUE);
    free(s);
}

static void test_layer_disabled(void)
{
    for (unsigned n = 0; n < 3; ++n) {
        scene *s = make_scene();
        place(s, n, layers[n].code, 0);
        assert(at(s, AT_X, AT_Y) == layers[n].color);
        set(s, 0x80016e, (uint16_t)(control(3, 2, 0, 1) & ~layers[n].enable));
        assert(at(s, AT_X, AT_Y) == WHITE);
        set(s, 0x80016e, control(3, 2, 0, 1));
        /* Video control also gates scroll2 (bit 2) and scroll3 (bit 3). */
        set(s, 0x800122, 0);
        assert(at(s, AT_X, AT_Y) == (n == 0 ? (uint32_t)RED : (uint32_t)WHITE));
        free(s);
    }
}

static void test_layer_range_refused(void)
{
    for (unsigned n = 0; n < 3; ++n) {
        const layer *l = &layers[n];
        scene *s = make_scene();
        const uint16_t codes[] = {(uint16_t)(l->first - 1), l->first, l->last,
                                  (uint16_t)(l->last + 1)};
        for (unsigned i = 0; i < 4; ++i) {
            place(s, n, codes[i], 0);
            assert(at(s, AT_X, AT_Y) == (i == 1 || i == 2 ? l->color : (uint32_t)WHITE));
        }
        free(s);
    }
}

static void test_palette_pages(void)
{
    scene *s = make_scene();
    assert(at(s, 0, 0) == WHITE);
    assert(s->video.palette[512 + 16] == RED && s->video.palette[1024 + 16] == GREEN);
    assert(s->video.palette[1536 + 16] == BLUE && s->video.palette[0xbff] == WHITE);
    free(s);

    s = make_scene();
    memset(s->video.palette, 0, sizeof(s->video.palette));
    set(s, 0x80016a, 0x001f); /* Page 5 disabled. */
    set(s, 0x80010a, PALETTE_RAM >> 8);
    assert(at(s, 0, 0) == 0);

    /* A disabled page before the first copy does not consume source RAM. */
    set(s, PALETTE_RAM, 0xff00);
    set(s, PALETTE_RAM + 0x800, 0xf00f);
    memset(s->video.palette, 0, sizeof(s->video.palette));
    set(s, 0x80016a, 0x0002);
    set(s, 0x80010a, PALETTE_RAM >> 8);
    assert(s->video.palette[512] == RED && s->video.palette[0] == 0);
    /* After a copy, a disabled page skips its source RAM. */
    memset(s->video.palette, 0, sizeof(s->video.palette));
    set(s, 0x80016a, 0x0005);
    set(s, 0x80010a, PALETTE_RAM >> 8);
    assert(s->video.palette[0] == RED && s->video.palette[1024] == BLUE);
    assert(s->video.palette[512] == 0);
    /* Copying stops at the end of graphics RAM. */
    set(s, 0x92fc00, 0xf0f0);
    memset(s->video.palette, 0, sizeof(s->video.palette));
    set(s, 0x80016a, 0x003f);
    set(s, 0x80010a, 0x92fc);
    assert(s->video.palette[0] == GREEN && s->video.palette[512] == 0);
    /* A map base past graphics RAM draws nothing. */
    set(s, 0x800102, 0x9300);
    assert(at(s, 0, 0) == 0);
    free(s);
}

int main(void)
{
    test_layer_order();
    test_layer_draw(0);
    test_layer_draw(1);
    test_layer_scroll3();
    test_layer_disabled();
    test_layer_range_refused();
    test_palette_pages();
    return EXIT_SUCCESS;
}
