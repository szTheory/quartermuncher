/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_internal.h"

#include <string.h>

enum { HEADER_BYTES = 8, ENTRY_BYTES = 8, MAX_MEMBERS = 9 };

qm_load_result qm_media_decode(qm_cartridge *cart, const uint8_t *data, size_t length)
{
    static const uint32_t reset_member[] = {512, 512, 1024, 8, 8, 8, 8};
    static const uint32_t interactive_member[] = {
        512, 512, 1024, QM_GRAPHICS_BYTES / 4, QM_GRAPHICS_BYTES / 4,
        QM_GRAPHICS_BYTES / 4, QM_GRAPHICS_BYTES / 4, QM_SOUND_ROM_BYTES, QM_SAMPLE_BYTES
    };
    const uint8_t *member[MAX_MEMBERS];

    if (length < HEADER_BYTES)
        return QM_LOAD_SIZE;
    if (memcmp(data, "QMD0", 4) != 0 || data[7] != 0)
        return QM_LOAD_FORMAT;
    if (data[4] != 1 && data[4] != 2)
        return QM_LOAD_VERSION;
    if (data[5] != 1)
        return QM_LOAD_PROFILE;
    bool interactive = data[4] == 2;
    size_t count = interactive ? MAX_MEMBERS : 7;
    const uint32_t *expected_size = interactive ? interactive_member : reset_member;
    if (data[6] != count)
        return QM_LOAD_SIZE;

    size_t offset = HEADER_BYTES + count * ENTRY_BYTES;
    if (length < offset)
        return QM_LOAD_SIZE;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *entry = data + HEADER_BYTES + i * ENTRY_BYTES;
        if (entry[0] == 0 || entry[0] > count)
            return QM_LOAD_MEMBER;
        if (entry[0] != i + 1)
            return QM_LOAD_ORDER;
        if (entry[1] != 0 || entry[2] != 0 || entry[3] != 0)
            return QM_LOAD_FORMAT;
        uint32_t size = ((uint32_t)entry[4] << 24) | ((uint32_t)entry[5] << 16)
                      | ((uint32_t)entry[6] << 8) | entry[7];
        if (size != expected_size[i] || (size_t)expected_size[i] > length - offset)
            return QM_LOAD_SIZE;
        member[i] = data + offset;
        offset += expected_size[i];
    }
    if (offset != length)
        return QM_LOAD_SIZE;
    if (!cart)
        return QM_LOAD_OK;

    for (size_t i = 0; i < expected_size[0]; ++i) {
        cart->program[2 * i] = member[0][i];
        cart->program[2 * i + 1] = member[1][i];
    }
    for (size_t i = 0; i < expected_size[2]; i += 2) {
        cart->program[1024 + i] = member[2][i + 1];
        cart->program[1024 + i + 1] = member[2][i];
    }
    for (size_t lane = 0; lane < 4; ++lane) {
        for (size_t word = 0; word < expected_size[3] / 2; ++word) {
            size_t dest = 8 * word + 2 * lane;
            cart->graphics[dest] = member[3 + lane][2 * word];
            cart->graphics[dest + 1] = member[3 + lane][2 * word + 1];
        }
    }
    if (interactive) {
        memcpy(cart->z80, member[7], sizeof(cart->z80));
        memcpy(cart->samples, member[8], sizeof(cart->samples));
    }
    cart->interactive = interactive;
    return QM_LOAD_OK;
}
