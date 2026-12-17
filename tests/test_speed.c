/* SPDX-License-Identifier: Apache-2.0 */
/* A speed floor for the retail board on authored content: three scroll layers,
 * a full sprite list and a busy guest.
 *
 * The floor is about one and a half times real time. It claims to catch stalls
 * and quadratic work only: not smaller drift, and not build settings, since the
 * gate builds this test with its own optimisation level.
 *
 * It is a third of the slowest rate hosted runners printed on 2026-12-17,
 * rounded down to a multiple of ten: ubuntu-24.04 439, macos-15 349 and
 * windows-2025 296 frames per second. */
#include "qm_internal.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum {
    FLOOR_FPS = 90,
    TRIALS = 3,
    FRAMES = 200,
    COUNTER = 0xff0000,
    SCROLL1_MAP = 0x900000,
    SCROLL2_MAP = 0x904000,
    SCROLL3_MAP = 0x908000,
    OBJECTS = 0x910000,
    PALETTE = 0x914000,
    MAP_BYTES = 0x4000,
    SPRITES = 256,
    SPRITE_CODE = 0x0100,
    SCROLL1_CODE = 0x4400,
    SCROLL2_CODE = 0x3000,
    SCROLL3_CODE = 0x0980
};

/* The gate plants a call to this in a copy of the machine, to show that a slow
 * frame misses the floor. */
void qm_test_stall(void);

static double seconds(void)
{
    struct timespec now;
    int base = timespec_get(&now, TIME_UTC);
    assert(base == TIME_UTC);
    (void)base;
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

void qm_test_stall(void)
{
    double end = seconds() + 0.020;
    while (seconds() < end) {
    }
}

static void put(const qm_cpu_bus *bus, uint32_t address, uint16_t value)
{
    qm_bus_fault fault = bus->write(bus->context, QM_BUS_DATA, address, 2, value);
    assert(fault.kind == QM_FAULT_NONE);
    (void)fault;
}

/* The pen in every pixel of the left `width` columns of one tile row of eight
 * pixels, and the transparent pen 15 elsewhere. */
static void put_row(uint8_t *row, unsigned pen, unsigned width)
{
    uint8_t mask = (uint8_t)(0xff00u >> width);
    for (unsigned plane = 0; plane < 4; ++plane)
        row[plane] = (uint8_t)((pen & (1u << plane)) != 0u ? 0xff : ~mask);
}

/* The back layer is solid. Each layer above it, and the sprites in front, leave
 * part of their tiles clear so that all four colours reach the picture. */
static void draw_tiles(uint8_t *graphics)
{
    for (size_t at = 0; at < 64; at += 4) /* 8x8, both halves of each row. */
        put_row(graphics + SCROLL1_CODE * 64 + at, 1, at % 32 < 16 ? 4 : 0);
    for (size_t at = 0; at < 128; at += 4) /* 16x16: the left half. */
        put_row(graphics + SCROLL2_CODE * 128 + at, 2, at % 8 == 0 ? 8 : 0);
    for (size_t at = 0; at < 512; at += 4) /* 32x32: solid. */
        put_row(graphics + SCROLL3_CODE * 512 + at, 3, 8);
    for (size_t at = 0; at < 128; at += 4) /* The sprite: the left half. */
        put_row(graphics + SPRITE_CODE * 128 + at, 4, at % 8 == 0 ? 8 : 0);
}

static void draw_scene(const qm_cpu_bus *bus)
{
    static const uint16_t registers[][2] = {
        {0x100, OBJECTS >> 8}, {0x102, SCROLL1_MAP >> 8},
        {0x104, SCROLL2_MAP >> 8}, {0x106, SCROLL3_MAP >> 8},
        {0x122, 0x000c}, /* Video control: scroll2 and scroll3. */
        /* Back to front: scroll3, scroll2, scroll1, sprites; all enabled. */
        {0x16e, 0x06ce},
        {0x16a, 0x000f}  /* Four palette pages. */
    };
    for (size_t i = 0; i < sizeof(registers) / sizeof(registers[0]); ++i)
        put(bus, 0x800000u + registers[i][0], registers[i][1]);
    for (uint32_t at = 0; at < MAP_BYTES; at += 4) {
        put(bus, SCROLL1_MAP + at, SCROLL1_CODE);
        put(bus, SCROLL2_MAP + at, SCROLL2_CODE);
        put(bus, SCROLL3_MAP + at, SCROLL3_CODE);
    }
    for (uint32_t i = 0; i < SPRITES; ++i) {
        put(bus, OBJECTS + 8 * i, (uint16_t)(64 + 16 * (i % 24)));
        put(bus, OBJECTS + 8 * i + 2, (uint16_t)(16 + 16 * (i / 24)));
        put(bus, OBJECTS + 8 * i + 4, SPRITE_CODE);
        put(bus, OBJECTS + 8 * i + 6, 0);
    }
    /* Page n holds the colours of layer n; layer 0 is the sprites. */
    put(bus, PALETTE + 2 * 4, 0xffff);        /* Sprites, pen 4: white. */
    put(bus, PALETTE + 1024 + 2 * 1, 0xff00); /* Scroll1, pen 1: red. */
    put(bus, PALETTE + 2048 + 2 * 2, 0xf0f0); /* Scroll2, pen 2: green. */
    put(bus, PALETTE + 3072 + 2 * 3, 0xf00f); /* Scroll3, pen 3: blue. */
    put(bus, 0x80010a, PALETTE >> 8);         /* Copy the palette. */
}

/* Every layer is in the picture and the guest is running its loop. */
static void check_scene(qm_machine *machine)
{
    static const uint32_t colours[] = {0xffffff, 0xff0000, 0x00ff00, 0x0000ff};
    size_t count[4] = {0};
    uint16_t before = 0, after = 0;
    qm_frame frame;
    /* The sprite list is drawn one frame after it is copied. */
    for (unsigned i = 0; i < 3; ++i) {
        before = after;
        bool ran = qm_machine_run_frame(machine, 0, &frame) &&
                   qm_machine_read_word(machine, COUNTER, &after);
        assert(ran);
        (void)ran;
    }
    for (size_t i = 0; i < (size_t)QM_VIDEO_WIDTH * QM_VIDEO_HEIGHT; ++i)
        for (size_t c = 0; c < 4; ++c)
            count[c] += frame.pixels[i] == colours[c];
    for (size_t c = 0; c < 4; ++c)
        assert(count[c] > 4000);
    assert((uint16_t)(after - before) > 1000);
}

int main(void)
{
    static const uint16_t program[] = {
        0x00ff, 0x8000, 0x0000, 0x0008,  /* Stack and entry. */
        0x5279, 0x00ff, 0x0000,          /* ADDQ.W #1,COUNTER. */
        0x60f8                           /* Back to the add. */
    };
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    for (size_t i = 0; i < sizeof(program) / sizeof(program[0]); ++i) {
        cart->program[2 * i] = (uint8_t)(program[i] >> 8);
        cart->program[2 * i + 1] = (uint8_t)program[i];
    }
    cart->program_size = 0x100;
    cart->cps_startup = true;
    cart->cps_b_04 = true;
    draw_tiles(cart->graphics);
    qm_machine_install_cart(machine, cart);
    bool reset = qm_machine_reset(machine);
    assert(reset);
    (void)reset;
    qm_cpu_bus bus = qm_machine_bus(machine);
    draw_scene(&bus);
    check_scene(machine);

    double best_elapsed = 0, best_cpu = 0;
    for (unsigned trial = 0; trial < TRIALS; ++trial) {
        qm_frame frame;
        clock_t cpu_start = clock();
        double start = seconds();
        for (unsigned i = 0; i < FRAMES; ++i) {
            if (!qm_machine_run_frame(machine, 0, &frame)) {
                fputs("speed floor: the guest stopped\n", stderr);
                return EXIT_FAILURE;
            }
        }
        double elapsed = seconds() - start;
        double cpu = (double)(clock() - cpu_start) / CLOCKS_PER_SEC;
        if (trial == 0 || elapsed < best_elapsed) {
            best_elapsed = elapsed;
            best_cpu = cpu;
        }
    }
    qm_machine_destroy(machine);

    double fps = (double)FRAMES / best_elapsed;
    printf("speed floor: frames=%d best_fps=%.0f floor=%d elapsed_s=%.3f cpu_s=%.3f\n",
           FRAMES, fps, FLOOR_FPS, best_elapsed, best_cpu);
    if (fps < (double)FLOOR_FPS) {
        puts("speed floor missed");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
