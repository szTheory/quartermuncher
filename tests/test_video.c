/* SPDX-License-Identifier: Apache-2.0 */
/* Authored tiles and sprites for the retail video path. All art and values are original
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
    WHITE = 0xffffff,
    YELLOW = 0xffff00,
    CYAN = 0x00ffff,
    MAGENTA = 0xff00ff,
    SPRITE_PALETTE = 2, /* Colour row of the authored sprites. */
    SPRITE_CODE = 0x100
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
    /* A retail board draws the sprite list in the sprite slot. The authored
     * diagnostic draws its single object only, over the layers. */
    static const uint8_t objects[] = {
        0, 64 + AT_X, 0, 16 + AT_Y, 0, 0, 0, 2,
        0, 64 + AT_X + 32, 0, 16 + AT_Y, 0, 0, 0, 2,
        0, 0, 0, 0, 0, 0, 0xff, 0
    };
    set(s, PALETTE_RAM + 2 * 32, 0xfff0);
    set(s, 0x80010a, PALETTE_RAM >> 8);
    set(s, 0x80016e, control(2, 1, 0, 0));
    memcpy(s->video.objects, objects, sizeof(objects));
    assert(at(s, AT_X, AT_Y) == YELLOW);
    assert(at(s, AT_X + 32, AT_Y) == YELLOW);
    s->video.authored_object = true;
    assert(at(s, AT_X, AT_Y) == YELLOW);
    assert(at(s, AT_X + 32, AT_Y) == WHITE);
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

static void entry(qm_video *video, unsigned index, unsigned x, unsigned y, unsigned code,
                  unsigned attr)
{
    const unsigned words[] = {x, y, code, attr};
    for (unsigned i = 0; i < 4; ++i) {
        video->objects[8 * index + 2 * i] = (uint8_t)(words[i] >> 8);
        video->objects[8 * index + 2 * i + 1] = (uint8_t)words[i];
    }
}

/* A sprite at a screen position, in the authored colour row. */
static void sprite(scene *s, unsigned index, unsigned x, unsigned y, unsigned code, unsigned attr)
{
    entry(&s->video, index, 64 + x, 16 + y, code, attr | SPRITE_PALETTE);
}

static void end_list(scene *s, unsigned index)
{
    entry(&s->video, index, 0, 0, 0, 0xff00);
}

/* Make a 16x16 tile pen 15 except for one pixel. */
static void sprite_pixel(scene *s, unsigned code, unsigned px, unsigned py, unsigned value)
{
    uint8_t *tile = s->graphics + 128 * (size_t)code;
    memset(tile, 0xff, 128);
    size_t offset = 8 * (size_t)py + (px >= 8 ? 4 : 0);
    for (unsigned plane = 0; plane < 4; ++plane)
        if ((value & (1u << plane)) == 0u)
            tile[offset + plane] = (uint8_t)(tile[offset + plane] & ~(0x80u >> (px % 8)));
}

/* Pens 1 to 6 of the authored colour row, and pen 1 of the next row. */
static const uint32_t pens[] = {0, YELLOW, CYAN, MAGENTA, RED, GREEN, BLUE};

static scene *make_sprite_scene(void)
{
    static const uint16_t words[] = {0, 0xfff0, 0xf0ff, 0xff0f, 0xff00, 0xf0f0, 0xf00f};
    scene *s = make_scene();
    for (unsigned pen = 1; pen <= 6; ++pen)
        set(s, PALETTE_RAM + 2 * (16 * SPRITE_PALETTE + pen), words[pen]);
    set(s, PALETTE_RAM + 2 * (16 * (SPRITE_PALETTE + 1) + 1), 0xf0f0);
    set(s, 0x80010a, PALETTE_RAM >> 8);
    return s;
}

static void test_sprite_draw(void)
{
    scene *s = make_sprite_scene();
    sprite_pixel(s, SPRITE_CODE, 1, 2, 1);
    sprite(s, 0, AT_X, AT_Y, SPRITE_CODE, 0);
    end_list(s, 1);
    assert(at(s, AT_X + 1, AT_Y + 2) == YELLOW);
    assert(at(s, AT_X, AT_Y + 2) == WHITE && at(s, AT_X + 1, AT_Y + 1) == WHITE);
    /* The colour row is the low five attribute bits. */
    entry(&s->video, 0, 64 + AT_X, 16 + AT_Y, SPRITE_CODE, SPRITE_PALETTE + 1);
    assert(at(s, AT_X + 1, AT_Y + 2) == GREEN);
    sprite(s, 0, AT_X, AT_Y, SPRITE_CODE, 0x20);
    assert(at(s, AT_X + 14, AT_Y + 2) == YELLOW && at(s, AT_X + 1, AT_Y + 2) == WHITE);
    sprite(s, 0, AT_X, AT_Y, SPRITE_CODE, 0x40);
    assert(at(s, AT_X + 1, AT_Y + 13) == YELLOW && at(s, AT_X + 1, AT_Y + 2) == WHITE);
    sprite(s, 0, AT_X, AT_Y, SPRITE_CODE, 0x60);
    assert(at(s, AT_X + 14, AT_Y + 13) == YELLOW);
    /* The right half of a row has its own plane bytes. */
    sprite_pixel(s, SPRITE_CODE, 15, 15, 2);
    sprite(s, 0, AT_X, AT_Y, SPRITE_CODE, 0);
    assert(at(s, AT_X + 15, AT_Y + 15) == CYAN);
    /* A layer in a later slot covers the sprite. */
    place(s, 1, layers[1].code, 0);
    set(s, 0x80016e, control(0, 2, 1, 3));
    assert(at(s, AT_X + 15, AT_Y + 15) == GREEN);
    free(s);
}

static void test_sprite_order_and_end(void)
{
    scene *s = make_sprite_scene();
    sprite_pixel(s, SPRITE_CODE, 0, 0, 1);
    sprite_pixel(s, SPRITE_CODE + 1, 0, 0, 2);
    /* The first entry is on top, and pen 15 leaves a later entry visible. */
    sprite(s, 0, AT_X, AT_Y, SPRITE_CODE, 0);
    sprite(s, 1, AT_X, AT_Y, SPRITE_CODE + 1, 0);
    end_list(s, 2);
    assert(at(s, AT_X, AT_Y) == YELLOW);
    sprite(s, 0, AT_X + 40, AT_Y, SPRITE_CODE, 0);
    assert(at(s, AT_X, AT_Y) == CYAN && at(s, AT_X + 40, AT_Y) == YELLOW);
    /* Nothing from the end marker on is drawn, itself included. */
    end_list(s, 0);
    assert(at(s, AT_X, AT_Y) == WHITE);
    sprite(s, 0, AT_X, AT_Y, SPRITE_CODE, 0xff00);
    assert(at(s, AT_X, AT_Y) == WHITE);
    /* Without a marker the list has 256 entries. */
    memset(s->video.objects, 0, sizeof(s->video.objects));
    sprite(s, 255, AT_X, AT_Y, SPRITE_CODE, 0);
    assert(at(s, AT_X, AT_Y) == YELLOW);
    free(s);
}

static void test_sprite_block(void)
{
    /* Two columns and three rows from code 0x10f: the column wraps in its low
     * four bits and each row adds 16. */
    static const unsigned codes[3][2] = {{0x10f, 0x100}, {0x11f, 0x110}, {0x12f, 0x120}};
    scene *s = make_sprite_scene();
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned column = 0; column < 2; ++column)
            sprite_pixel(s, codes[row][column], 0, 0, 1 + 2 * row + column);
    end_list(s, 1);
    for (unsigned flip = 0; flip < 4; ++flip) {
        bool flip_x = (flip & 1u) != 0u, flip_y = (flip & 2u) != 0u;
        sprite(s, 0, AT_X, AT_Y, 0x10f, 0x2100u | (flip_x ? 0x20u : 0) | (flip_y ? 0x40u : 0));
        for (unsigned row = 0; row < 3; ++row)
            for (unsigned column = 0; column < 2; ++column) {
                unsigned from_row = flip_y ? 2 - row : row;
                unsigned from_column = flip_x ? 1 - column : column;
                assert(at(s, AT_X + 16 * column + (flip_x ? 15 : 0),
                          AT_Y + 16 * row + (flip_y ? 15 : 0)) ==
                       pens[1 + 2 * from_row + from_column]);
            }
    }
    free(s);
}

static void test_sprite_code_range(void)
{
    scene *s = make_sprite_scene();
    sprite_pixel(s, 0x21ff, 0, 0, 1);
    sprite_pixel(s, 0x2200, 0, 0, 1);
    sprite_pixel(s, 0x220f, 0, 0, 2);
    end_list(s, 1);
    sprite(s, 0, AT_X, AT_Y, 0x21ff, 0);
    assert(at(s, AT_X, AT_Y) == YELLOW);
    /* The mapper applies to the base code, not to the other block tiles. */
    sprite(s, 0, AT_X, AT_Y, 0x21ff, 0x1000);
    assert(at(s, AT_X, AT_Y + 16) == CYAN);
    sprite(s, 0, AT_X, AT_Y, 0x2200, 0);
    assert(at(s, AT_X, AT_Y) == WHITE);
    sprite(s, 0, AT_X, AT_Y, 0x2200, 0x1000);
    assert(at(s, AT_X, AT_Y) == WHITE && at(s, AT_X, AT_Y + 16) == WHITE);
    free(s);
}

static void test_sprite_edges(void)
{
    scene *s = make_sprite_scene();
    sprite_pixel(s, SPRITE_CODE, 0, 0, 1);
    sprite_pixel(s, SPRITE_CODE + 5, 0, 0, 2);
    end_list(s, 1);
    /* Positions use nine bits. */
    entry(&s->video, 0, 0x400 + 64 + AT_X, 0xfe00 + 16 + AT_Y, SPRITE_CODE, SPRITE_PALETTE);
    assert(at(s, AT_X, AT_Y) == YELLOW);
    /* Each block tile wraps on its own: column 5 of x=500 starts at 68. */
    entry(&s->video, 0, 500, 16 + AT_Y, SPRITE_CODE, 0x0500 | SPRITE_PALETTE);
    assert(at(s, 4, AT_Y) == CYAN);
    /* A tile is clipped at every side of the picture. */
    sprite_pixel(s, SPRITE_CODE, 8, 8, 1);
    entry(&s->video, 0, 64 - 8, 16 - 8, SPRITE_CODE, SPRITE_PALETTE);
    assert(at(s, 0, 0) == YELLOW);
    sprite_pixel(s, SPRITE_CODE, 0, 0, 1);
    sprite(s, 0, QM_VIDEO_WIDTH - 1, AT_Y, SPRITE_CODE, 0);
    assert(at(s, QM_VIDEO_WIDTH - 1, AT_Y) == YELLOW);
    sprite(s, 0, QM_VIDEO_WIDTH, AT_Y, SPRITE_CODE, 0);
    assert(at(s, 0, AT_Y + 1) == WHITE);
    free(s);
}

static void test_sprite_priority(void)
{
    static const uint32_t group_registers[] = {0x800166, 0x800170, 0x800168, 0x800172};
    for (unsigned n = 0; n < 3; ++n) {
        unsigned under = n + 1, other = n == 0 ? 2 : 1;
        for (unsigned group = 0; group < 4; ++group) {
            scene *s = make_sprite_scene();
            sprite_pixel(s, SPRITE_CODE, 0, 0, 1);
            sprite_pixel(s, SPRITE_CODE + 1, 0, 0, 2);
            sprite(s, 0, AT_X, AT_Y, SPRITE_CODE, 0);
            end_list(s, 1);
            /* The layer's zero graphics are pen 0. */
            place(s, n, layers[n].code, (uint16_t)(group << 7));
            set(s, 0x80016e, control(under, 0, 0, 0));
            assert(at(s, AT_X, AT_Y) == YELLOW);
            set(s, group_registers[group], 0x0001);
            assert(at(s, AT_X, AT_Y) == layers[n].color);
            /* A hidden first entry still blocks a later one. */
            sprite(s, 1, AT_X, AT_Y, SPRITE_CODE + 1, 0);
            end_list(s, 2);
            assert(at(s, AT_X, AT_Y) == layers[n].color);
            /* Only the layer directly under the sprites counts. */
            set(s, 0x80016e, control(under, other, 0, 0));
            assert(at(s, AT_X, AT_Y) == YELLOW);
            free(s);
        }
    }
    /* The mask covers pen 15 too, as in the reference: the pixel then shows
     * what is behind that layer. A disabled layer masks nothing. */
    scene *s = make_sprite_scene();
    sprite_pixel(s, SPRITE_CODE, 0, 0, 1);
    sprite(s, 0, AT_X, AT_Y, SPRITE_CODE, 0);
    end_list(s, 1);
    size_t tile = (size_t)layers[0].code * layers[0].bytes;
    memset(s->graphics + tile, 0xff, layers[0].bytes);
    place(s, 0, layers[0].code, 0);
    set(s, 0x80016e, control(1, 0, 0, 0));
    set(s, group_registers[0], 0x8000);
    assert(at(s, AT_X, AT_Y) == WHITE);
    set(s, 0x80016e, (uint16_t)(control(1, 0, 0, 0) & ~layers[0].enable));
    assert(at(s, AT_X, AT_Y) == YELLOW);
    free(s);
}

/* Untrusted tables: the largest blocks at the far corner, codes at the mapper
 * edge, no end marker and graphics that stop inside a tile. The exact heap
 * sizes let the sanitizers see any access outside them. */
static void test_sprite_hostile(void)
{
    static const unsigned codes[] = {0, 0x21ff, 0x2200, 0xffff};
    static const unsigned attrs[] = {0xef00, 0xfe20, 0xef40, 0xfe7f};
    static const size_t extents[] = {0, 3, 0x21ff * 128 + 5, 0x22ff * 128 + 127};
    qm_video *video = calloc(1, sizeof(*video));
    assert(video);
    for (unsigned i = 0; i < 256; ++i)
        entry(video, i, i % 2 != 0 ? 0xffff : 500 + i % 12, 505 + i % 7, codes[i % 4],
              attrs[(i / 4) % 4]);
    for (unsigned i = 0; i < 4; ++i) {
        uint8_t *graphics = calloc(extents[i] ? extents[i] : 1, 1);
        assert(graphics);
        qm_video_render(video, graphics, extents[i]);
        free(graphics);
    }
    free(video);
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
    test_sprite_draw();
    test_sprite_order_and_end();
    test_sprite_block();
    test_sprite_code_range();
    test_sprite_edges();
    test_sprite_priority();
    test_sprite_hostile();
    return EXIT_SUCCESS;
}
