/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_ffight.h"
#include "qm_video.h"

#include <stdlib.h>
#include <string.h>

/* Final Fight World, set 1; MAME revision 774a180df2b6ef9c53e48337792256817c50f768. */
const qm_ffight_spec qm_ffight_specs[QM_FFIGHT_COUNT] = {
    {"ff_36.11f", 0x20000, UINT32_C(0xf9a5ce83), "0756ae576a1f6d5b8b22f8630dca40ef38567ea6"},
    {"ff_42.11h", 0x20000, UINT32_C(0x65f11215), "5045a467f3e228c02b4a355b52f58263ffa90113"},
    {"ff_37.12f", 0x20000, UINT32_C(0xe1033784), "38f44434c8befd623953ae23d6e5ff4e201d6627"},
    {"ffe_43.12h", 0x20000, UINT32_C(0x995e968a), "de16873d1639ac1738be0937270b108a9914f263"},
    {"ff-32m.8h", 0x80000, UINT32_C(0xc747696e), "d3362dadded31ccb7eaf71ef282d698d18edd722"},
    {"ff-5m.7a", 0x80000, UINT32_C(0x9c284108), "7868f5801347340867720255f8380548ad1a65a7"},
    {"ff-7m.9a", 0x80000, UINT32_C(0xa7584dfb), "f7b00a3ca8cb85264ab293089f9f540a8292b49c"},
    {"ff-1m.3a", 0x80000, UINT32_C(0x0b605e44), "5ce16af72858a57aefbf6efed820c2c51935882a"},
    {"ff-3m.5a", 0x80000, UINT32_C(0x52291cd2), "df5f3d3aa96a7a33ff22f2a31382942c4c4f1111"},
    {"ff_09.12b", 0x10000, UINT32_C(0xb8367eb5), "ec3db29fdd6200e9a8f4f8073a7e34aef731354f"},
    {"ff_18.11c", 0x20000, UINT32_C(0x375c66e7), "36189e23209ce4ae5d9cbabd1574540d0591e7b3"},
    {"ff_19.12c", 0x20000, UINT32_C(0x1ef137f9), "974b5e72aa28b87ebfa7438efbdfeda769dedf5e"}
};

const uint8_t qm_ffight_bundle_header[QM_FFIGHT_BUNDLE_HEADER_SIZE] = {
    'Q', 'M', 'F', 'F', 1, 0, 0, 0
};

size_t qm_ffight_bundle_size(void)
{
    size_t size = QM_FFIGHT_BUNDLE_HEADER_SIZE;
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i)
        size += qm_ffight_specs[i].size;
    return size;
}

qm_ffight_result qm_machine_load_ffight_bundle(qm_machine *machine,
                                               const void *data, size_t size)
{
    if (!machine || !data)
        return QM_FFIGHT_ARGUMENT;
    if (size != qm_ffight_bundle_size())
        return QM_FFIGHT_SIZE;
    if (memcmp(data, qm_ffight_bundle_header, QM_FFIGHT_BUNDLE_HEADER_SIZE) != 0)
        return QM_FFIGHT_ARGUMENT;

    qm_ffight_member members[QM_FFIGHT_COUNT];
    const uint8_t *bytes = data;
    size_t offset = QM_FFIGHT_BUNDLE_HEADER_SIZE;
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i) {
        const qm_ffight_spec *spec = &qm_ffight_specs[i];
        members[i] = (qm_ffight_member){spec->name, bytes + offset, spec->size};
        offset += spec->size;
    }
    return qm_machine_load_ffight(machine, members, QM_FFIGHT_COUNT);
}

static uint32_t rotate_left(uint32_t value, unsigned count)
{
    return (value << count) | (value >> (32u - count));
}

static uint32_t read_be32(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3];
}

static void sha1_block(uint32_t state[5], const uint8_t block[64])
{
    uint32_t words[80];
    for (size_t i = 0; i < 16; ++i)
        words[i] = read_be32(block + i * 4);
    for (size_t i = 16; i < 80; ++i)
        words[i] = rotate_left(words[i - 3] ^ words[i - 8] ^ words[i - 14] ^ words[i - 16], 1);

    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    for (size_t i = 0; i < 80; ++i) {
        uint32_t function;
        uint32_t constant;
        if (i < 20) {
            function = (b & c) | ((~b) & d);
            constant = UINT32_C(0x5a827999);
        } else if (i < 40) {
            function = b ^ c ^ d;
            constant = UINT32_C(0x6ed9eba1);
        } else if (i < 60) {
            function = (b & c) | (b & d) | (c & d);
            constant = UINT32_C(0x8f1bbcdc);
        } else {
            function = b ^ c ^ d;
            constant = UINT32_C(0xca62c1d6);
        }
        uint32_t temporary = rotate_left(a, 5) + function + e + constant + words[i];
        e = d;
        d = c;
        c = rotate_left(b, 30);
        b = a;
        a = temporary;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

static void sha1(const uint8_t *data, size_t length, uint8_t digest[20])
{
    uint32_t state[5] = {
        UINT32_C(0x67452301), UINT32_C(0xefcdab89), UINT32_C(0x98badcfe),
        UINT32_C(0x10325476), UINT32_C(0xc3d2e1f0)
    };
    size_t full_blocks = length / 64;
    for (size_t i = 0; i < full_blocks; ++i)
        sha1_block(state, data + i * 64);

    uint8_t tail[128] = {0};
    size_t remainder = length % 64;
    memcpy(tail, data + full_blocks * 64, remainder);
    tail[remainder] = 0x80;
    size_t tail_blocks = remainder < 56 ? 1 : 2;
    uint64_t bit_length = (uint64_t)length * UINT64_C(8);
    size_t length_offset = tail_blocks * 64 - 8;
    for (size_t i = 0; i < 8; ++i)
        tail[length_offset + i] = (uint8_t)(bit_length >> (56u - (unsigned)(i * 8)));
    for (size_t i = 0; i < tail_blocks; ++i)
        sha1_block(state, tail + i * 64);

    for (size_t i = 0; i < 5; ++i) {
        digest[i * 4] = (uint8_t)(state[i] >> 24);
        digest[i * 4 + 1] = (uint8_t)(state[i] >> 16);
        digest[i * 4 + 2] = (uint8_t)(state[i] >> 8);
        digest[i * 4 + 3] = (uint8_t)state[i];
    }
}

static uint32_t crc32(const uint8_t *data, size_t length)
{
    uint32_t crc = UINT32_C(0xffffffff);
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1u) ? UINT32_C(0xedb88320) : 0u);
    }
    return crc ^ UINT32_C(0xffffffff);
}

static int hex_value(char character)
{
    if (character >= '0' && character <= '9')
        return character - '0';
    if (character >= 'a' && character <= 'f')
        return character - 'a' + 10;
    if (character >= 'A' && character <= 'F')
        return character - 'A' + 10;
    return -1;
}

static bool valid_sha1_text(const char *text)
{
    if (!text || strlen(text) != 40)
        return false;
    for (size_t i = 0; i < 40; ++i) {
        if (hex_value(text[i]) < 0)
            return false;
    }
    return true;
}

static bool sha1_matches(const uint8_t *data, size_t length, const char *expected)
{
    uint8_t digest[20];
    sha1(data, length, digest);
    for (size_t i = 0; i < 20; ++i) {
        int high = hex_value(expected[i * 2]);
        int low = hex_value(expected[i * 2 + 1]);
        if (digest[i] != (uint8_t)((high << 4) | low))
            return false;
    }
    return true;
}

qm_ffight_result qm_ffight_validate(
    const qm_ffight_spec specs[QM_FFIGHT_COUNT],
    const qm_ffight_member *members, size_t count,
    const uint8_t *ordered[QM_FFIGHT_COUNT])
{
    const uint8_t *resolved[QM_FFIGHT_COUNT] = {0};
    bool seen[QM_FFIGHT_COUNT] = {false};
    size_t spec_index_for_member[QM_FFIGHT_COUNT];

    if (!ordered || !specs || (count > 0 && !members))
        return QM_FFIGHT_ARGUMENT;
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i)
        ordered[i] = NULL;
    if (count > QM_FFIGHT_COUNT)
        return QM_FFIGHT_UNEXPECTED;

    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i) {
        if (!specs[i].name || specs[i].name[0] == '\0' ||
            specs[i].size != qm_ffight_specs[i].size || !valid_sha1_text(specs[i].sha1))
            return QM_FFIGHT_ARGUMENT;
        for (size_t j = 0; j < i; ++j) {
            if (strcmp(specs[i].name, specs[j].name) == 0)
                return QM_FFIGHT_ARGUMENT;
        }
    }

    /* Resolve the complete name set before reading or hashing any member bytes. */
    for (size_t member_index = 0; member_index < count; ++member_index) {
        if (!members[member_index].name)
            return QM_FFIGHT_ARGUMENT;
        size_t spec_index = QM_FFIGHT_COUNT;
        for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i) {
            if (strcmp(members[member_index].name, specs[i].name) == 0) {
                spec_index = i;
                break;
            }
        }
        if (spec_index == QM_FFIGHT_COUNT)
            return QM_FFIGHT_UNEXPECTED;
        if (seen[spec_index])
            return QM_FFIGHT_DUPLICATE;
        seen[spec_index] = true;
        spec_index_for_member[member_index] = spec_index;
        resolved[spec_index] = members[member_index].data;
    }
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i) {
        if (!seen[i])
            return QM_FFIGHT_MISSING;
    }

    for (size_t member_index = 0; member_index < count; ++member_index) {
        size_t spec_index = spec_index_for_member[member_index];
        if (members[member_index].size != specs[spec_index].size)
            return QM_FFIGHT_SIZE;
        if (!members[member_index].data)
            return QM_FFIGHT_ARGUMENT;
    }

    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i) {
        if (crc32(resolved[i], specs[i].size) != specs[i].crc32 ||
            !sha1_matches(resolved[i], specs[i].size, specs[i].sha1))
            return QM_FFIGHT_DIGEST;
    }
    memcpy(ordered, resolved, sizeof(resolved));
    return QM_FFIGHT_OK;
}

void qm_ffight_assemble(qm_cartridge *cart,
                        const uint8_t *ordered[QM_FFIGHT_COUNT])
{
    const uint8_t *graphics_lanes[4] = {
        ordered[5], ordered[6], ordered[7], ordered[8]
    };
    qm_map_program_pair(cart->program, ordered[0], ordered[1], 0x20000);
    qm_map_program_pair(cart->program + 0x40000, ordered[2], ordered[3], 0x20000);
    qm_map_swapped_words(cart->program + 0x80000, ordered[4], 0x80000);
    qm_map_graphics_lanes(cart->graphics, graphics_lanes, 0x80000);

    memcpy(cart->z80, ordered[9], 0x8000); /* mutate: bundle-sound */
    memset(cart->z80 + 0x8000, 0, 0x8000);
    memcpy(cart->z80 + 0x10000, ordered[9] + 0x8000, 0x8000);
    memcpy(cart->samples, ordered[10], 0x20000);
    memcpy(cart->samples + 0x20000, ordered[11], 0x20000);
    cart->program_size = QM_FFIGHT_PROGRAM_BYTES;
    cart->interactive = false;
    cart->cps_startup = true;
    cart->cps_b_04 = true;
}

bool qm_ffight_cps_b_read_matches(qm_cps_b_read read, uint32_t pc)
{
    return read.count == 1 && read.pc == pc &&
           read.address == 0x800160u && read.value == 0x0004u;
}

void qm_ffight_palette_access(void *context, qm_graphics_access access)
{
    qm_palette_test *test = context;
    const qm_palette_test_spec *spec = test->spec;
    if (test->mismatch)
        return;
    size_t word = test->accesses / 4;
    size_t pass = word / spec->words;
    size_t step = test->accesses % 4;
    size_t index = word % spec->words;
    if (pass >= spec->trial_count || access.pc != spec->access_pc[step] ||
        access.address != spec->base + 2 * index || access.size != 2 ||
        access.write != (step % 2 != 0) ||
        (step == 3 && test->comparisons != word + 1)) {
        test->mismatch = true;
        return;
    }
    uint16_t expected = step == 0 || step == 3 ? spec->original[index % spec->original_count]
                                               : spec->trials[pass];
    if (access.value != expected)
        test->mismatch = true;
    else
        ++test->accesses;
}

void qm_ffight_palette_compare(qm_palette_test *test, qm_cpu_state cpu)
{
    const qm_palette_test_spec *spec = test->spec;
    size_t word = test->comparisons;
    if (test->mismatch || test->accesses != 4 * word + 3)
        return;
    size_t pass = word / spec->words;
    size_t index = word % spec->words;
    if (pass >= spec->trial_count || cpu.address[0] != spec->base + 2 * index ||
        cpu.data[0] != spec->trials[pass] || cpu.sr != 0x2704u) {
        test->mismatch = true;
        return;
    }
    ++test->comparisons;
}

bool qm_ffight_palette_complete(const qm_palette_test *test, const qm_machine *machine)
{
    const qm_palette_test_spec *spec = test->spec;
    if (test->mismatch || test->comparisons != spec->words * spec->trial_count ||
        test->accesses != 4 * test->comparisons)
        return false;
    const qm_video *video = qm_machine_video(machine);
    if (spec->base < QM_GFX_RAM_BASE || spec->base >= QM_GFX_RAM_BASE + QM_GFX_RAM_BYTES)
        return false;
    size_t offset = spec->base - QM_GFX_RAM_BASE;
    if ((offset & 1u) != 0u || spec->words > (sizeof(video->ram) - offset) / 2)
        return false;
    for (size_t index = 0; index < spec->words; ++index) {
        const uint8_t *bytes = video->ram + offset + 2 * index;
        uint16_t expected = spec->original[index % spec->original_count];
        if (bytes[0] != (uint8_t)(expected >> 8) || bytes[1] != (uint8_t)expected)
            return false;
    }
    return true;
}

qm_ffight_result qm_machine_load_ffight(qm_machine *machine,
                                        const qm_ffight_member *members,
                                        size_t count)
{
    const uint8_t *ordered[QM_FFIGHT_COUNT];
    if (!machine)
        return QM_FFIGHT_ARGUMENT;
    qm_ffight_result result = qm_ffight_validate(qm_ffight_specs, members, count, ordered);
    if (result != QM_FFIGHT_OK)
        return result;

    qm_cartridge *cart = calloc(1, sizeof(*cart));
    if (!cart)
        return QM_FFIGHT_MEMORY;
    qm_ffight_assemble(cart, ordered);
    qm_machine_install_cart(machine, cart);
    return QM_FFIGHT_OK;
}
