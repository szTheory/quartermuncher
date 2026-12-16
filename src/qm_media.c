/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_internal.h"

#include <string.h>

enum { HEADER_BYTES = 8, ENTRY_BYTES = 8, MEMBER_COUNT = 7 };

qm_load_result qm_media_decode(qm_cartridge *cart, const uint8_t *data, size_t length)
{
    static const uint16_t expected_size[MEMBER_COUNT] = {512, 512, 1024, 8, 8, 8, 8};
    const uint8_t *member[MEMBER_COUNT];

    if (length < HEADER_BYTES)
        return QM_LOAD_SIZE;
    if (memcmp(data, "QMD0", 4) != 0 || data[7] != 0)
        return QM_LOAD_FORMAT;
    if (data[4] != 1)
        return QM_LOAD_VERSION;
    if (data[5] != 1)
        return QM_LOAD_PROFILE;
    if (data[6] != MEMBER_COUNT)
        return QM_LOAD_SIZE;

    size_t offset = HEADER_BYTES + MEMBER_COUNT * ENTRY_BYTES;
    if (length < offset)
        return QM_LOAD_SIZE;
    for (size_t i = 0; i < MEMBER_COUNT; ++i) {
        const uint8_t *entry = data + HEADER_BYTES + i * ENTRY_BYTES;
        if (entry[0] == 0 || entry[0] > MEMBER_COUNT)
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

    for (size_t i = 0; i < expected_size[0]; ++i) {
        cart->program[2 * i] = member[0][i];
        cart->program[2 * i + 1] = member[1][i];
    }
    for (size_t i = 0; i < expected_size[2]; i += 2) {
        cart->program[1024 + i] = member[2][i + 1];
        cart->program[1024 + i + 1] = member[2][i];
    }
    for (size_t lane = 0; lane < 4; ++lane) {
        for (size_t word = 0; word < 4; ++word) {
            size_t dest = 8 * word + 2 * lane;
            cart->graphics[dest] = member[3 + lane][2 * word];
            cart->graphics[dest + 1] = member[3 + lane][2 * word + 1];
        }
    }
    return QM_LOAD_OK;
}
