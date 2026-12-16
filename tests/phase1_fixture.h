/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_PHASE1_FIXTURE_H
#define QM_PHASE1_FIXTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum {
    FIXTURE_HEADER = 8,
    FIXTURE_DIRECTORY = 56,
    FIXTURE_PAYLOAD = FIXTURE_HEADER + FIXTURE_DIRECTORY,
    FIXTURE_BYTES = FIXTURE_PAYLOAD + 2048 + 32
};

static inline void fixture_long(uint8_t *destination, uint32_t value)
{
    destination[0] = (uint8_t)(value >> 24);
    destination[1] = (uint8_t)(value >> 16);
    destination[2] = (uint8_t)(value >> 8);
    destination[3] = (uint8_t)value;
}

static inline void fixture_build(uint8_t output[FIXTURE_BYTES], bool masked,
                                 bool repeat)
{
    uint8_t program[2048] = {0};
    static const uint8_t signature[] = {'Q', 'M', 'D', '0', 1, 1, 7, 0};
    static const uint32_t sizes[] = {512, 512, 1024, 8, 8, 8, 8};
    static const uint8_t single[] = {
        0x4e, 0x72, 0x20, 0x00,                   /* STOP #$2000 */
        0x33, 0xfc, 0x5a, 0xa5, 0x00, 0xff, 0x00, 0x12,
        0x4e, 0x72, 0x27, 0x00
    };
    static const uint8_t repeated[] = {
        0x4e, 0x72, 0x20, 0x00,
        0x33, 0xfc, 0xc3, 0x3c, 0x00, 0xff, 0x00, 0x14,
        0x4e, 0x72, 0x27, 0x00
    };
    static const uint8_t handler[] = {
        0x33, 0xfc, 0xa5, 0x5a, 0x00, 0xff, 0x00, 0x10,
        0x4e, 0x73, 0x00, 0x00
    };

    fixture_long(program, UINT32_C(0x00ffff00));
    fixture_long(program + 4, UINT32_C(0x100));
    fixture_long(program + 0x68, UINT32_C(0x400));
    memcpy(program + 0x100, single, sizeof(single));
    if (masked)
        program[0x102] = 0x27;
    if (repeat)
        memcpy(program + 0x10c, repeated, sizeof(repeated));
    memcpy(program + 0x400, handler, sizeof(handler));
    program[1022] = 0x12;
    program[1023] = 0x34;
    program[2046] = 0x56;
    program[2047] = 0x78;

    memset(output, 0, FIXTURE_BYTES);
    memcpy(output, signature, sizeof(signature));
    for (size_t i = 0; i < 7; ++i) {
        uint8_t *entry = output + FIXTURE_HEADER + i * 8;
        entry[0] = (uint8_t)(i + 1);
        fixture_long(entry + 4, sizes[i]);
    }
    for (size_t i = 0; i < 512; ++i) {
        output[FIXTURE_PAYLOAD + i] = program[2 * i];
        output[FIXTURE_PAYLOAD + 512 + i] = program[2 * i + 1];
    }
    for (size_t i = 1024; i < sizeof(program); i += 2) {
        output[FIXTURE_PAYLOAD + i] = program[i + 1];
        output[FIXTURE_PAYLOAD + i + 1] = program[i];
    }
    for (size_t i = 0; i < 32; ++i)
        output[FIXTURE_PAYLOAD + 2048 + i] = (uint8_t)(0x80 + i);
}

#endif
