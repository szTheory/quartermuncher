/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_PHASE2_FIXTURE_H
#define QM_PHASE2_FIXTURE_H

#include "phase1_fixture.h"

#include <assert.h>
#include <stdlib.h>

enum {
    PHASE2_DIRECTORY_END = 80,
    PHASE2_GRAPHICS = 0x110080,
    PHASE2_LANE = PHASE2_GRAPHICS / 4,
    PHASE2_Z80 = PHASE2_DIRECTORY_END + 2048 + PHASE2_GRAPHICS,
    PHASE2_Z80_BYTES = 0x18000,
    PHASE2_SAMPLE = PHASE2_Z80 + PHASE2_Z80_BYTES,
    PHASE2_BYTES = PHASE2_SAMPLE + 128,
    PHASE2_NO_PRIORITY = 1u << 0,
    PHASE2_SWAP_LANES = 1u << 1,
    PHASE2_NO_LATCH = 1u << 2,
    PHASE2_NO_YM = 1u << 3,
    PHASE2_NO_OKI = 1u << 4,
    /* Programs and loads both OPM timers before key-on; member sizes and the
     * QMD0 v3 header are unchanged. */
    PHASE2_TIMERS = 1u << 5,
    /* Four independent OKI voices from five phrase entries inside the same
     * 128-byte sample member, plus an invalid entry that starts nothing. */
    PHASE2_FOUR_VOICES = 1u << 6
};

typedef struct {
    uint8_t bytes[2048];
    size_t pc;
} phase2_program;

static inline void p2_word(phase2_program *p, unsigned word)
{
    assert(p->pc + 2 <= sizeof(p->bytes));
    p->bytes[p->pc++] = (uint8_t)(word >> 8);
    p->bytes[p->pc++] = (uint8_t)word;
}

static inline void p2_addr(phase2_program *p, uint32_t address)
{
    p2_word(p, address >> 16);
    p2_word(p, address & 65535u);
}

static inline void p2_store(phase2_program *p, uint32_t address, unsigned value)
{
    p2_word(p, 0x33fc);
    p2_word(p, value);
    p2_addr(p, address);
}

static inline size_t p2_jump(phase2_program *p, unsigned condition)
{
    size_t branch = p->pc;
    p2_word(p, 0x6000u | (condition << 8));
    p2_word(p, 0);
    return branch;
}

static inline void p2_target(phase2_program *p, size_t branch, size_t target)
{
    assert(branch + 4 <= sizeof(p->bytes));
    int offset = (int)target - ((int)branch + 2);
    assert(offset >= -32768 && offset <= 32767);
    uint16_t word = (uint16_t)offset;
    p->bytes[branch + 2] = (uint8_t)(word >> 8);
    p->bytes[branch + 3] = (uint8_t)word;
}

static inline void p2_input(phase2_program *p, uint32_t address, unsigned mask)
{
    p2_word(p, 0x3039);
    p2_addr(p, address);
    p2_word(p, 0x0240);
    p2_word(p, mask);
}

static inline void p2_test(phase2_program *p, uint32_t address)
{
    p2_word(p, 0x4a79);
    p2_addr(p, address);
}

static inline void p2_code(phase2_program *p, unsigned control)
{
    fixture_long(p->bytes, 0x00ffff00);
    fixture_long(p->bytes + 4, 0x00000100);
    fixture_long(p->bytes + 0x68, 0x00000400);
    p->pc = 0x100;
    p2_store(p, 0x800100, 0x9000); /* object page */
    p2_store(p, 0x800102, 0x9040); /* scroll1 page */
    p2_store(p, 0x908002, 0xff00); /* sprite pen 1: red */
    p2_store(p, 0x908404, 0xf00f); /* scroll1 pen 2: blue */
    p2_store(p, 0x908406, 0xf0f0); /* scroll1 pen 3: green */
    p2_store(p, 0x80016a, 3);      /* copy object and scroll1 palette pages */
    p2_store(p, 0x80010a, 0x9080);
    p2_store(p, 0x80016e, 0x0042);
    p2_store(p, 0x800166, (control & PHASE2_NO_PRIORITY) != 0u ? 0 : 4);
    p2_store(p, 0x900002, 112);
    p2_store(p, 0x900004, 0x21ff);
    p2_store(p, 0x904f38, 0x4400); /* tile at raster column 30, row 14 */
    p2_store(p, 0x904f3c, 0x4400);
    p2_store(p, 0x904f40, 0x4400);
    size_t wait = p->pc;
    p2_word(p, 0x4e72);
    p2_word(p, 0x2000);
    p2_target(p, p2_jump(p, 0), wait);

    p->pc = 0x400;
    p2_input(p, 0x800018, 0x0100);
    size_t released = p2_jump(p, 6);
    p2_test(p, 0xff0022);
    size_t repeat = p2_jump(p, 6);
    p2_store(p, 0xff0022, 1);
    p2_store(p, 0xff0020, 1);
    size_t skip_release = p2_jump(p, 0);
    p2_target(p, released, p->pc);
    p2_store(p, 0xff0022, 0);
    p2_target(p, skip_release, p->pc);
    p2_target(p, repeat, p->pc);

    p2_test(p, 0xff0024);
    size_t already_playing = p2_jump(p, 6);
    p2_test(p, 0xff0020);
    size_t no_credit = p2_jump(p, 7);
    p2_input(p, 0x800018, 0x1000);
    size_t no_start = p2_jump(p, 6);
    p2_store(p, 0xff0020, 0);
    p2_store(p, 0xff0024, 1);
    p2_store(p, (control & PHASE2_NO_LATCH) != 0u ? 0xff0026u : 0x800180u, 1);

    p2_target(p, already_playing, p->pc);
    p2_input(p, 0x800000, 1);
    size_t no_right = p2_jump(p, 6);
    p2_store(p, 0x900000, 264);
    size_t placed = p2_jump(p, 0);
    p2_target(p, no_right, p->pc);
    p2_store(p, 0x900000, 240);
    p2_target(p, no_credit, p->pc);
    p2_target(p, no_start, p->pc);
    p2_target(p, placed, p->pc);
    p2_word(p, 0x4e73);
}

static inline void p2_gfx(uint8_t *fixture, size_t offset, uint8_t value, unsigned control)
{
    assert(offset < PHASE2_GRAPHICS);
    size_t lane = (offset & 7u) / 2;
    if ((control & PHASE2_SWAP_LANES) != 0u && lane < 2)
        lane ^= 1u;
    fixture[PHASE2_DIRECTORY_END + 2048 + lane * PHASE2_LANE
            + (offset / 8) * 2 + (offset & 1u)] = value;
}

static inline void p2_z80_write(uint8_t *sound, size_t *pc, unsigned address, uint8_t data)
{
    sound[(*pc)++] = 0x3e;
    sound[(*pc)++] = data;
    sound[(*pc)++] = 0x32;
    sound[(*pc)++] = (uint8_t)address;
    sound[(*pc)++] = (uint8_t)(address >> 8);
}

static inline void p2_z80_store_a(uint8_t *sound, size_t *pc, unsigned address)
{
    sound[(*pc)++] = 0x32;
    sound[(*pc)++] = (uint8_t)address;
    sound[(*pc)++] = (uint8_t)(address >> 8);
}

static inline void p2_z80_read(uint8_t *sound, size_t *pc, unsigned address)
{
    sound[(*pc)++] = 0x3a;
    sound[(*pc)++] = (uint8_t)address;
    sound[(*pc)++] = (uint8_t)(address >> 8);
}

static inline void p2_z80_ym(uint8_t *sound, size_t *pc, uint8_t reg, uint8_t data)
{
    p2_z80_write(sound, pc, 0xf000, reg);
    p2_z80_write(sound, pc, 0xf001, data);
}

static inline uint8_t *phase2_fixture_make(unsigned control)
{
    uint8_t *fixture = calloc(PHASE2_BYTES, 1);
    if (!fixture)
        return NULL;
    phase2_program p = {0};
    p2_code(&p, control);

    static const uint32_t sizes[] = {
        512, 512, 1024, PHASE2_LANE, PHASE2_LANE, PHASE2_LANE, PHASE2_LANE,
        PHASE2_Z80_BYTES, 128
    };
    const uint8_t magic[] = {'Q', 'M', 'D', '0', 3, 1, 9, 0};
    memcpy(fixture, magic, sizeof(magic));
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        fixture[8 + i * 8] = (uint8_t)(i + 1);
        fixture_long(fixture + 12 + i * 8, sizes[i]);
    }
    for (size_t i = 0; i < 512; ++i) {
        fixture[PHASE2_DIRECTORY_END + i] = p.bytes[i * 2];
        fixture[PHASE2_DIRECTORY_END + 512 + i] = p.bytes[i * 2 + 1];
    }
    for (size_t i = 1024; i < sizeof(p.bytes); ++i)
        fixture[PHASE2_DIRECTORY_END + i] = p.bytes[i ^ 1u];

    /* The sprite ends just before the first Scroll1 bank location. */
    for (size_t row = 0; row < 16; ++row) {
        size_t raster = 0x10ff80 + 8 * row;
        p2_gfx(fixture, raster, 0xff, control);
        p2_gfx(fixture, raster + 4, 0xff, control);
    }
    for (size_t row = 0; row < 8; ++row) {
        for (size_t group = 0; group < 2; ++group) {
            size_t raster = 0x110000 + 8 * row + 4 * group;
            p2_gfx(fixture, raster, 0x3f, control);
            p2_gfx(fixture, raster + 1, 0xff, control);
            p2_gfx(fixture, raster + 2, 0x0f, control);
            p2_gfx(fixture, raster + 3, 0x0f, control);
        }
    }

    uint8_t *sound = fixture + PHASE2_Z80;
    /* LD A,(F008); OR A; JR Z,-6 */
    const uint8_t poll[] = {0x3a, 0x08, 0xf0, 0xb7, 0x28, 0xfa};
    memcpy(sound, poll, sizeof(poll));
    size_t pc = sizeof(poll);
    /* The real map after the latch: fade latch, fixed-ROM marker, both bank
     * entries, RAM read-back, a read/write decode hole and pin 7. */
    p2_z80_read(sound, &pc, 0xf00a);
    p2_z80_store_a(sound, &pc, 0xd000);
    p2_z80_read(sound, &pc, 0x7fff);
    p2_z80_store_a(sound, &pc, 0xd001);
    p2_z80_read(sound, &pc, 0x8000);
    p2_z80_store_a(sound, &pc, 0xd002);
    p2_z80_write(sound, &pc, 0xf004, 1);
    p2_z80_read(sound, &pc, 0x8000);
    p2_z80_store_a(sound, &pc, 0xd003);
    p2_z80_write(sound, &pc, 0xf004, 0);
    p2_z80_write(sound, &pc, 0xd7ff, 0x22);
    p2_z80_read(sound, &pc, 0xd7ff);
    p2_z80_store_a(sound, &pc, 0xd7fe);
    p2_z80_read(sound, &pc, 0xe000);
    p2_z80_store_a(sound, &pc, 0xd004);
    p2_z80_store_a(sound, &pc, 0xe001);
    p2_z80_write(sound, &pc, 0xf006, 1);
    p2_z80_ym(sound, &pc, 0x20, 0xc7);
    p2_z80_ym(sound, &pc, 0x28, 0x4a);
    /* The real OPM needs a live envelope: AR 0 is no attack and stays silent.
     * One TL, KS/AR, D1R, D2R and D1L/RR write per operator of channel 0.
     * Member sizes and the QMD0 v3 header are unchanged. */
    p2_z80_ym(sound, &pc, 0x60, 32);
    p2_z80_ym(sound, &pc, 0x68, 32);
    p2_z80_ym(sound, &pc, 0x70, 32);
    p2_z80_ym(sound, &pc, 0x78, 32);
    p2_z80_ym(sound, &pc, 0x80, 0x1f);
    p2_z80_ym(sound, &pc, 0x88, 0x1f);
    p2_z80_ym(sound, &pc, 0x90, 0x1f);
    p2_z80_ym(sound, &pc, 0x98, 0x1f);
    p2_z80_ym(sound, &pc, 0xa0, 0x00);
    p2_z80_ym(sound, &pc, 0xa8, 0x00);
    p2_z80_ym(sound, &pc, 0xb0, 0x00);
    p2_z80_ym(sound, &pc, 0xb8, 0x00);
    p2_z80_ym(sound, &pc, 0xc0, 0x00);
    p2_z80_ym(sound, &pc, 0xc8, 0x00);
    p2_z80_ym(sound, &pc, 0xd0, 0x00);
    p2_z80_ym(sound, &pc, 0xd8, 0x00);
    p2_z80_ym(sound, &pc, 0xe0, 0x0f);
    p2_z80_ym(sound, &pc, 0xe8, 0x0f);
    p2_z80_ym(sound, &pc, 0xf0, 0x0f);
    p2_z80_ym(sound, &pc, 0xf8, 0x0f);
    if ((control & PHASE2_TIMERS) != 0u) {
        /* Timer A 576, timer B 245, then load and enable both. */
        p2_z80_ym(sound, &pc, 0x10, 0x90);
        p2_z80_ym(sound, &pc, 0x11, 0x00);
        p2_z80_ym(sound, &pc, 0x12, 0xf5);
        p2_z80_ym(sound, &pc, 0x14, 0x0f);
    }
    p2_z80_ym(sound, &pc, 0x08, (control & PHASE2_NO_YM) != 0u ? 0 : 0x78);
    if ((control & PHASE2_FOUR_VOICES) != 0u) {
        /* Four-voice scene: one invalid start on voice 3 (start == stop starts
         * nothing), then the four valid voices with masks 1/2/4/8. Each start
         * is a select first half followed by a second half gated to zero under
         * PHASE2_NO_OKI; because the select is pending, the zero byte is still
         * consumed as a second half and starts no voice. The status read after
         * each start stores the real 0xF0 | bits byte in RAM. */
        static const unsigned selects[4] = {0x80u, 0x81u, 0x82u, 0x83u};
        static const unsigned seconds[4] = {0x10u, 0x21u, 0x42u, 0x83u};
        static const unsigned stores[4] = {0xd010u, 0xd011u, 0xd012u, 0xd013u};
        p2_z80_write(sound, &pc, 0xf002, 0x84);
        p2_z80_write(sound, &pc, 0xf002,
                     (control & PHASE2_NO_OKI) != 0u ? 0u : 0x80u);
        for (unsigned v = 0; v < 4; ++v) {
            p2_z80_write(sound, &pc, 0xf002, (uint8_t)selects[v]);
            p2_z80_write(sound, &pc, 0xf002,
                         (control & PHASE2_NO_OKI) != 0u ? 0u : (uint8_t)seconds[v]);
            p2_z80_read(sound, &pc, 0xf002);
            p2_z80_store_a(sound, &pc, stores[v]);
        }
        /* Re-trigger loop: re-emit the four valid starts (status is not read
         * again), then a 33,462-T-state delay = 9.348 ms at 3,579,545 Hz. That
         * is shorter than the shortest phrase (voice 3: 40 bytes = 10.6 ms) and
         * shorter than one frame (16.768 ms), so no frame lies inside a gap and
         * the shared YM key-on is never turned off. */
        size_t loop = pc;
        for (unsigned v = 0; v < 4; ++v) {
            p2_z80_write(sound, &pc, 0xf002, (uint8_t)selects[v]);
            p2_z80_write(sound, &pc, 0xf002,
                         (control & PHASE2_NO_OKI) != 0u ? 0u : (uint8_t)seconds[v]);
        }
        static const uint8_t burst[] = {
            0x0e, 10,   /* LD C,10 */
            0x06, 0,    /* outer: LD B,0 */
            0x10, 0xfe, /* inner: DJNZ inner */
            0x0d,       /* DEC C */
            0x20, 0xf9  /* JR NZ,outer */
        };
        memcpy(sound + pc, burst, sizeof(burst));
        pc += sizeof(burst);
        size_t jump = pc;
        sound[pc++] = 0x18; /* JR loop */
        sound[pc++] = 0;
        sound[jump + 1] = (uint8_t)((int)loop - (int)(jump + 2));
    } else {
        p2_z80_write(sound, &pc, 0xf002, 0x81);
        p2_z80_write(sound, &pc, 0xf002, (control & PHASE2_NO_OKI) != 0u ? 0 : 0x10);
        static const uint8_t duration[] = {
            0x0e, 96,   /* LD C,96 */
            0x06, 0,    /* outer: LD B,0 */
            0x10, 0xfe, /* inner: DJNZ inner */
            0x0d,       /* DEC C */
            0x20, 0xf9  /* JR NZ,outer */
        };
        memcpy(sound + pc, duration, sizeof(duration));
        pc += sizeof(duration);
        p2_z80_ym(sound, &pc, 0x08, 0);
        sound[pc++] = 0x76; /* HALT */
    }

    /* Fixed-ROM marker, then one byte in each bank entry of the 0x18000 image. */
    sound[0x7fff] = 0x11;
    sound[0x10000] = 0x40;
    sound[0x14000] = 0x80;

    uint8_t *sample = fixture + PHASE2_SAMPLE;
    if ((control & PHASE2_FOUR_VOICES) != 0u) {
        /* Five 8-byte entries at bytes 0-39: four valid 24-bit big-endian
         * start/stop pairs sharing the data at 40-127, and entry 4 invalid
         * (start == stop). The distinct phrase lengths stagger the four voices. */
        static const uint32_t starts[5] = {40u, 56u, 72u, 88u, 40u};
        static const uint32_t stops[5] = {127u, 127u, 127u, 127u, 40u};
        for (unsigned entry = 0; entry < 5; ++entry) {
            size_t base = (size_t)entry * 8u;
            sample[base + 0u] = (uint8_t)((starts[entry] >> 16) & 0xFFu);
            sample[base + 1u] = (uint8_t)((starts[entry] >> 8) & 0xFFu);
            sample[base + 2u] = (uint8_t)(starts[entry] & 0xFFu);
            sample[base + 3u] = (uint8_t)((stops[entry] >> 16) & 0xFFu);
            sample[base + 4u] = (uint8_t)((stops[entry] >> 8) & 0xFFu);
            sample[base + 5u] = (uint8_t)(stops[entry] & 0xFFu);
        }
        for (size_t i = 40; i < 128; ++i)
            sample[i] = (i & 4u) != 0u ? 0x99 : 0x11;
    } else {
        sample[10] = 16;
        sample[13] = 79;
        for (size_t i = 16; i < 80; ++i)
            sample[i] = (i & 4u) != 0u ? 0x99 : 0x11;
    }
    return fixture;
}

#endif
