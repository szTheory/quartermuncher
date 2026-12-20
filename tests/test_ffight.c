/* SPDX-License-Identifier: Apache-2.0 */
#include "phase2_fixture.h"
#include "qm_ffight.h"
#include "qm_video.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const size_t sizes[QM_FFIGHT_COUNT] = {
    0x20000, 0x20000, 0x20000, 0x20000, 0x80000,
    0x80000, 0x80000, 0x80000, 0x80000, 0x10000, 0x20000, 0x20000
};

/* Independent CRC32 and SHA-1 oracles for the original marker bytes below. */
static const struct {
    uint32_t crc32;
    const char *sha1;
} fixture_digests[QM_FFIGHT_COUNT] = {
    {UINT32_C(0x0bb37316), "f5c757dd10d1ec32323a35a29a611d72bcb41f53"},
    {UINT32_C(0xa70c68b5), "135fcb471f910c001498af5190909864d7f70945"},
    {UINT32_C(0x64a0ec0d), "b344fd6fea3b6967bb559e3cfaec41d3ad06286a"},
    {UINT32_C(0xae0c5cc4), "d8af47bbab43b572b65d1a80b0812bbc10e7d258"},
    {UINT32_C(0x623fd1f5), "502c13371ae556565ec00075e59ef250fd095f7a"},
    {UINT32_C(0x4988db2a), "a0450f221dc14b8352ceeb7c3ccd3a7d78671356"},
    {UINT32_C(0x87f3b29a), "9abaf2d6abcac087ab72cbd422ba59be5df56e85"},
    {UINT32_C(0x21677353), "f2b57e41bda4d4f646f7395840af775a7b435bf2"},
    {UINT32_C(0xb206f8eb), "40d7a224911c8dd1e36f2b6fb66307f834b1cada"},
    {UINT32_C(0x9586cd46), "4cce8b2f2c80c165cd2516c3647da349cef3de30"},
    {UINT32_C(0xb84d51fc), "00770227e1d405e39f3e4699fccf9d4eeecbf269"},
    {UINT32_C(0x72e1e135), "81af4076f0a5b25421e28033efb4ab38452a9d3b"}
};

/* The full-bundle sound fixture changes four members. The other eight reuse
 * fixture_digests; an all-zero entry means "use the shared digest". */
static const struct {
    uint32_t crc32;
    const char *sha1;
} sound_digests[QM_FFIGHT_COUNT] = {
    {UINT32_C(0x3fa81651), "25d99100cc4f1567fd2e45d72bcbd14756b246a8"},
    {UINT32_C(0xd98a9e83), "e905be928d8715691c6baea2585ff64f247ce491"},
    {0, NULL},
    {0, NULL},
    {0, NULL},
    {0, NULL},
    {0, NULL},
    {0, NULL},
    {0, NULL},
    {UINT32_C(0xdea100b8), "06d62b12921b988d0307fbde1aa66864ef1b7b70"},
    {UINT32_C(0x80f8f611), "71289ae4f2aeec2456a3c49c37a30900f7f3488e"},
    {0, NULL}
};

static void make_member(uint8_t *data, size_t index, size_t size)
{
    static const uint8_t vector_even[] = {0x00, 0x80, 0x00, 0x00};
    static const uint8_t vector_odd[] = {0xff, 0x00, 0x08, 0x00};
    static const uint8_t swapped_stop[] = {0x72, 0x4e, 0x00, 0x27};
    memset(data, (int)(index + 1), size);
    data[0] = (uint8_t)(0x20 + index);
    data[1] = (uint8_t)(0x40 + index);
    data[2] = (uint8_t)(0x60 + index);
    data[3] = (uint8_t)(0x80 + index);
    data[size - 2] = (uint8_t)(0xa0 + index);
    data[size - 1] = (uint8_t)(0xc0 + index);
    switch (index) {
    case 0:
        memcpy(data, vector_even, sizeof(vector_even));
        break;
    case 1:
        memcpy(data, vector_odd, sizeof(vector_odd));
        break;
    case 4:
        memcpy(data, swapped_stop, sizeof(swapped_stop));
        break;
    case 9:
        data[0x7fff] = 0x48;
        data[0x8000] = 0x84;
        break;
    }
}

static void test_mapping(const qm_cartridge *cart)
{
    static const uint8_t vector[] = {0, 0xff, 0x80, 0, 0, 8, 0, 0};
    static const uint8_t pair[] = {0x22, 0x23, 0x42, 0x43};
    static const uint8_t stop[] = {0x4e, 0x72, 0x27, 0x00};
    static const uint8_t gfx_start[] = {0x25, 0x45, 0x26, 0x46, 0x27, 0x47, 0x28, 0x48};
    static const uint8_t gfx_end[] = {0xa5, 0xc5, 0xa6, 0xc6, 0xa7, 0xc7, 0xa8, 0xc8};
    assert(cart->program_size == 0x100000);
    assert(memcmp(cart->program, vector, sizeof(vector)) == 0);
    assert(cart->program[0x3fffe] == 0xc0 && cart->program[0x3ffff] == 0xc1);
    assert(memcmp(cart->program + 0x40000, pair, sizeof(pair)) == 0);
    assert(cart->program[0x7fffe] == 0xc2 && cart->program[0x7ffff] == 0xc3);
    assert(memcmp(cart->program + 0x80000, stop, sizeof(stop)) == 0);
    assert(cart->program[0xffffe] == 0xc4 && cart->program[0xfffff] == 0xa4);
    assert(memcmp(cart->graphics, gfx_start, sizeof(gfx_start)) == 0);
    assert(memcmp(cart->graphics + 0x1ffff8, gfx_end, sizeof(gfx_end)) == 0);
    assert(cart->z80[0] == 0x29 && cart->z80[0x7fff] == 0x48);
    for (size_t i = 0x8000; i < 0x10000; ++i)
        assert(cart->z80[i] == 0);
    assert(cart->z80[0x10000] == 0x84 && cart->z80[0x17fff] == 0xc9);
    assert(cart->samples[0] == 0x2a && cart->samples[0x1ffff] == 0xca);
    assert(cart->samples[0x20000] == 0x2b && cart->samples[0x3ffff] == 0xcb);
}

static void test_refusals(qm_ffight_spec *specs, qm_ffight_member *members)
{
    const uint8_t *ordered[QM_FFIGHT_COUNT];
    assert(qm_ffight_validate(specs, members, QM_FFIGHT_COUNT - 1, ordered) == QM_FFIGHT_MISSING);
    qm_ffight_member saved = members[1];
    members[1] = members[0];
    assert(qm_ffight_validate(specs, members, QM_FFIGHT_COUNT, ordered) == QM_FFIGHT_DUPLICATE);
    members[1] = saved;
    members[1].name = "unknown";
    assert(qm_ffight_validate(specs, members, QM_FFIGHT_COUNT, ordered) == QM_FFIGHT_UNEXPECTED);
    members[1] = saved;
    --members[1].size;
    assert(qm_ffight_validate(specs, members, QM_FFIGHT_COUNT, ordered) == QM_FFIGHT_SIZE);
    members[1] = saved;
    ++members[1].size;
    assert(qm_ffight_validate(specs, members, QM_FFIGHT_COUNT, ordered) == QM_FFIGHT_SIZE);
    members[1] = saved;

    specs[0].crc32 ^= UINT32_C(1);
    assert(qm_ffight_validate(specs, members, QM_FFIGHT_COUNT, ordered) == QM_FFIGHT_DIGEST);
    specs[0].crc32 ^= UINT32_C(1);
    specs[0].sha1 = "0000000000000000000000000000000000000000";
    assert(qm_ffight_validate(specs, members, QM_FFIGHT_COUNT, ordered) == QM_FFIGHT_DIGEST);
    specs[0].sha1 = fixture_digests[0].sha1;
}

static void test_startup_devices(void)
{
    static const uint8_t program[] = {
        0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
        0x13, 0xfc, 0x00, 0xa5, 0x00, 0xff, 0xff, 0xfe, /* Seed both RAM lanes. */
        0x13, 0xfc, 0x00, 0x5a, 0x00, 0xff, 0xff, 0xff,
        0x42, 0x38, 0xff, 0xff,                         /* Clear the odd lane only. */
        0x13, 0xfc, 0x00, 0x64, 0x00, 0x90, 0x01, 0x01,
        0x42, 0x39, 0x00, 0x90, 0x01, 0x01,             /* Clear a graphics RAM byte. */
        0x4e, 0x70, 0x4e, 0x71,                         /* RESET, NOP. */
        0x13, 0xfc, 0x00, 0x04, 0x00, 0x80, 0x00, 0x32, /* Cabinet output mirror. */
        0x33, 0xfc, 0x53, 0x21, 0x00, 0x80, 0x01, 0x04, /* Authored CPS register value. */
        0x13, 0xfc, 0x00, 0xab, 0x00, 0x80, 0x00, 0x40  /* Unmapped byte write. */
    };
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, program, sizeof(program));
    cart->program_size = sizeof(program);
    cart->cps_startup = true;
    qm_machine_install_cart(machine, cart);
    const qm_video *video = qm_machine_video(machine);
    assert(qm_machine_reset(machine));

    uint16_t ram;
    assert(qm_machine_run_until(machine, 40).state == QM_RUN_RUNNING);
    assert(qm_machine_read_word(machine, 0xfffffe, &ram) && ram == 0xa55a);
    assert(qm_machine_run_until(machine, 76).state == QM_RUN_RUNNING);
    assert(qm_machine_read_word(machine, 0xfffffe, &ram) && ram == 0xa500);
    assert(video->ram[0x101] == 0x64);
    assert(qm_machine_run_until(machine, 271).state == QM_RUN_RUNNING);
    assert(video->ram[0x101] == 0 && video->register_writes == 0);
    assert(qm_machine_run_until(machine, 272).state == QM_RUN_RUNNING);
    assert(video->register_writes == 1 && video->last_register_address == 0x800104);
    assert(video->cps_a[2] == 0x5321);
    qm_run_result run = qm_machine_run_until(machine, 300);
    assert(run.state == QM_RUN_FAULT && run.fault.kind == QM_FAULT_BUS);
    assert(run.fault.cycle == 292 && run.fault.address == 0x800040);
    assert(qm_machine_reset(machine));
    assert(video->register_writes == 0 && video->cps_a[2] == 0);
    qm_machine_destroy(machine);
}

static void test_graphics_loop(void)
{
    static const uint8_t program[] = {
        0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
        0x45, 0xfa, 0x00, 0x1c,             /* LEA $26(PC-relative), A2. */
        0x43, 0xf9, 0x00, 0x90, 0x01, 0x00, /* LEA $900100, A1. */
        0x74, 0x80,                         /* MOVEQ #-128, D2. */
        0x34, 0x3c, 0x12, 0x34,             /* MOVE.W #$1234, D2. */
        0x76, 0xff,                         /* MOVEQ #-1, D3. */
        0x36, 0x3c, 0x00, 0x01,             /* MOVE.W #1, D3. */
        0x22, 0xc2,                         /* MOVE.L D2, (A1)+. */
        0x51, 0xcb, 0xff, 0xfc,             /* DBRA D3, $1e. */
        0x4e, 0xd2,                         /* JMP (A2). */
        0x4e, 0x72, 0x27, 0x00              /* STOP. */
    };
    static const uint8_t writes[] = {0xff, 0xff, 0x12, 0x34, 0xff, 0xff, 0x12, 0x34};
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, program, sizeof(program));
    cart->program_size = sizeof(program);
    cart->cps_startup = true;
    qm_machine_install_cart(machine, cart);
    const qm_video *video = qm_machine_video(machine);
    assert(qm_machine_reset(machine));

    assert(qm_machine_run_until(machine, 55).state == QM_RUN_RUNNING);
    assert(video->ram_writes == 0);
    assert(qm_machine_run_until(machine, 56).state == QM_RUN_RUNNING);
    assert(video->ram_writes == 2 && qm_video_ram_write_at(video, 1).offset == 0x102);
    assert(memcmp(video->ram + 0x100, writes, 4) == 0);
    assert(qm_machine_run_until(machine, 100).state == QM_RUN_RUNNING);
    assert(video->ram_writes == 4 && qm_video_ram_write_at(video, 3).offset == 0x106);
    assert(memcmp(video->ram + 0x100, writes, sizeof(writes)) == 0);
    qm_cpu_state cpu = qm_machine_cpu_state(machine);
    assert(cpu.pc == 0x26 && cpu.address[1] == 0x900108 && cpu.data[3] == UINT32_MAX);
    assert(qm_machine_run_until(machine, 104).state == QM_RUN_WAITING);
    assert(qm_machine_reset(machine));
    assert(video->ram_writes == 0 && video->ram[0x100] == 0);
    qm_machine_destroy(machine);
}

static void test_word_store_and_unsigned_branch(void)
{
    static const uint8_t program[] = {
        0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
        0x45, 0xf9, 0x00, 0x90, 0x01, 0x00, /* LEA $900100, A2. */
        0x47, 0xf9, 0x00, 0x90, 0x01, 0x04, /* LEA $900104, A3. */
        0x3a, 0x3c, 0x81, 0x23,             /* MOVE.W #$8123, D5. */
        0x34, 0xc5,                         /* MOVE.W D5, (A2)+. */
        0xb5, 0xcb,                         /* CMPA.L A3, A2. */
        0x63, 0xfa,                         /* BLS $18. */
        0x4e, 0x72, 0x27, 0x00              /* STOP. */
    };
    static const uint8_t writes[] = {0x81, 0x23, 0x81, 0x23, 0x81, 0x23};
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, program, sizeof(program));
    cart->program_size = sizeof(program);
    cart->cps_startup = true;
    qm_machine_install_cart(machine, cart);
    const qm_video *video = qm_machine_video(machine);
    assert(qm_machine_reset(machine));

    assert(qm_machine_run_until(machine, 39).state == QM_RUN_RUNNING);
    assert(video->ram_writes == 0);
    assert(qm_machine_run_until(machine, 40).state == QM_RUN_RUNNING);
    assert(video->ram_writes == 1 && qm_video_ram_write_at(video, 0).offset == 0x100);
    assert(memcmp(video->ram + 0x100, writes, 2) == 0);

    /* The first branch takes carry, the second takes zero, and the third falls through. */
    assert(qm_machine_run_until(machine, 56).state == QM_RUN_RUNNING);
    assert(qm_machine_cpu_state(machine).pc == 0x18);
    assert(qm_machine_run_until(machine, 80).state == QM_RUN_RUNNING);
    assert(qm_machine_cpu_state(machine).pc == 0x18);
    assert(video->ram_writes == 2);
    assert(qm_machine_run_until(machine, 102).state == QM_RUN_RUNNING);
    qm_cpu_state cpu = qm_machine_cpu_state(machine);
    assert(cpu.pc == 0x1e && cpu.address[2] == 0x900106 && cpu.address[3] == 0x900104);
    assert(cpu.data[5] == 0x8123);
    assert(video->ram_writes == 3 && qm_video_ram_write_at(video, 2).offset == 0x104);
    assert(memcmp(video->ram + 0x100, writes, sizeof(writes)) == 0);
    assert(video->ram[0xff] == 0 && video->ram[0x106] == 0);
    assert(qm_machine_run_until(machine, 106).state == QM_RUN_WAITING);
    qm_machine_destroy(machine);
}

static void test_multiple_register_transfer(void)
{
    static const uint8_t program[] = {
        0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x14,
        0x12, 0x34, 0xab, 0xcd,             /* D0 */
        0x98, 0x76, 0x54, 0x32,             /* D6 */
        0x00, 0xff, 0x20, 0x10,             /* A4 */
        0x76, 0x00,                         /* MOVEQ #0, D3 sets Z. */
        0x45, 0xf9, 0x00, 0x90, 0x01, 0x08, /* LEA $900108, A2. */
        0x43, 0xea, 0xff, 0xf8,             /* LEA (-8,A2), A1. */
        0x4c, 0xfa, 0x10, 0x41, 0xff, 0xe4, /* MOVEM.L (-28,PC), D0/D6/A4. */
        0x48, 0xd1, 0x10, 0x41,             /* MOVEM.L D0/D6/A4, (A1). */
        0x66, 0x04,                         /* BNE to the invalid opcode if Z changed. */
        0x4e, 0x72, 0x27, 0x00,             /* STOP. */
        0xff, 0xff
    };
    static const uint16_t words[] = {0x1234, 0xabcd, 0x9876, 0x5432, 0x00ff, 0x2010};
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, program, sizeof(program));
    cart->program_size = sizeof(program);
    cart->cps_startup = true;
    qm_machine_install_cart(machine, cart);
    const qm_video *video = qm_machine_video(machine);
    assert(qm_machine_reset(machine));

    assert(qm_machine_run_until(machine, 63).state == QM_RUN_RUNNING);
    assert(qm_machine_cpu_state(machine).data[0] == 0);
    assert(qm_machine_run_until(machine, 64).state == QM_RUN_RUNNING);
    qm_cpu_state cpu = qm_machine_cpu_state(machine);
    assert(cpu.pc == 0x26 && cpu.address[1] == 0x900100 && cpu.address[2] == 0x900108);
    assert(cpu.data[0] == 0x1234abcd && cpu.data[6] == 0x98765432 && cpu.address[4] == 0x00ff2010);
    assert(qm_machine_run_until(machine, 95).state == QM_RUN_RUNNING);
    assert(video->ram_writes == 0);
    assert(qm_machine_run_until(machine, 96).state == QM_RUN_RUNNING);
    assert(video->ram_writes == sizeof(words) / sizeof(words[0]));
    assert(qm_machine_cpu_state(machine).address[1] == 0x900100);
    for (size_t index = 0; index < sizeof(words) / sizeof(words[0]); ++index) {
        qm_video_ram_write write = qm_video_ram_write_at(video, index);
        assert(write.offset == 0x100 + 2 * index && write.size == 2 && write.value == words[index]);
        assert(video->ram[write.offset] == (uint8_t)(words[index] >> 8));
        assert(video->ram[write.offset + 1] == (uint8_t)words[index]);
    }
    assert(qm_machine_run_until(machine, 110).state == QM_RUN_WAITING);

    cart->program[0x25] = 0xe5; /* Make the source odd. */
    assert(qm_machine_reset(machine));
    qm_run_result run = qm_machine_run_until(machine, 100);
    assert(run.state == QM_RUN_FAULT && run.fault.kind == QM_FAULT_ALIGNMENT);
    assert(run.fault.cycle == 64 && run.fault.pc == 0x20 && run.fault.address == 9);
    assert(qm_machine_cpu_state(machine).data[0] == 0 && video->ram_writes == 0);

    cart->program[0x25] = 0xe4;
    cart->program[0x1f] = 0xf9; /* Make the destination odd. */
    assert(qm_machine_reset(machine));
    run = qm_machine_run_until(machine, 100);
    assert(run.state == QM_RUN_FAULT && run.fault.kind == QM_FAULT_ALIGNMENT);
    assert(run.fault.cycle == 96 && run.fault.pc == 0x26 && run.fault.address == 0x900101);
    assert(video->ram_writes == 0);
    qm_machine_destroy(machine);
}

static void test_cps_b_self_test(void)
{
    static const uint8_t program[] = {
        0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
        0x33, 0xfc, 0x55, 0x55, 0x00, 0x80, 0x01, 0x60, /* Seed backing register. */
        0x70, 0xff,                                     /* MOVEQ #-1,D0. */
        0x30, 0x3c, 0x00, 0x04,                         /* Seed low D0 for bypass. */
        0x30, 0x39, 0x00, 0x80, 0x01, 0x60,             /* MOVE.W $800160,D0. */
        0x02, 0x40, 0xff, 0xfe,                         /* ANDI.W #$fffe,D0. */
        0x0c, 0x40, 0x00, 0x04,                         /* CMPI.W #4,D0. */
        0x67, 0x02,                                     /* BEQ to the success PC. */
        0xff, 0xff,                                     /* Failed comparison. */
        0x4e, 0x71                                      /* First success instruction. */
    };
    static const uint8_t bypass[] = {0x30, 0x3c, 0x00, 0x04, 0x4e, 0x71};
    const uint32_t read_pc = 22;
    const uint32_t success_pc = 40;
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, program, sizeof(program));
    cart->program_size = sizeof(program);
    cart->cps_startup = true;
    cart->cps_b_04 = true;
    qm_machine_install_cart(machine, cart);
    const qm_video *video = qm_machine_video(machine);
    assert(qm_machine_reset(machine));
    assert(qm_machine_run_until(machine, 48).state == QM_RUN_RUNNING);
    qm_cpu_state cpu = qm_machine_cpu_state(machine);
    bool correct_move = cpu.pc == 28 && cpu.data[0] == 0xffff0004u && cpu.sr == 0x2700;

    assert(qm_machine_run_until(machine, 74).state == QM_RUN_RUNNING);
    cpu = qm_machine_cpu_state(machine);
    assert(cpu.pc == success_pc && cpu.data[0] == 0xffff0004u && cpu.sr == 0x2704);
    qm_cps_b_read read = qm_machine_cps_b_read(machine);
    assert(qm_ffight_cps_b_read_matches(read, read_pc));
    assert(correct_move);
    assert(video->register_writes == 1 && video->cps_b[0x10] == 0x5555);

    /* This wrong raw word would still pass the authored guest's masked comparison. */
    read.value = 0x0005;
    assert(!qm_ffight_cps_b_read_matches(read, read_pc));

    memcpy(cart->program + read_pc, bypass, sizeof(bypass));
    assert(qm_machine_reset(machine));
    assert(qm_machine_run_until(machine, 70).state == QM_RUN_RUNNING);
    qm_cpu_state bypassed = qm_machine_cpu_state(machine);
    assert(bypassed.pc == cpu.pc && bypassed.data[0] == cpu.data[0] && bypassed.sr == cpu.sr);
    assert(!qm_ffight_cps_b_read_matches(qm_machine_cps_b_read(machine), read_pc));

    memcpy(cart->program + read_pc, program + read_pc, sizeof(bypass));
    cart->cps_b_04 = false;
    assert(qm_machine_reset(machine));
    qm_run_result run = qm_machine_run_until(machine, 48);
    assert(run.state == QM_RUN_FAULT && run.fault.kind == QM_FAULT_BUS);
    assert(run.fault.pc == read_pc && run.fault.address == 0x800160);
    qm_machine_destroy(machine);
}

static void test_palette_ram_self_test(void)
{
    static const uint8_t program[] = {
        0x00, 0xff, 0x80, 0x00, 0x00, 0x00, 0x00, 0x08,
        0x33, 0xfc, 0x13, 0x57, 0x00, 0x91, 0x40, 0x20, /* Seed one RAM word. */
        0x41, 0xf9, 0x00, 0x91, 0x40, 0x20,             /* LEA $914020,A0. */
        0x70, 0x00,                                     /* MOVEQ #0,D0. */
        0x30, 0x3c, 0x24, 0x68,                         /* MOVE.W #$2468,D0. */
        0x34, 0x10,                                     /* MOVE.W (A0),D2. */
        0x30, 0x80,                                     /* MOVE.W D0,(A0). */
        0xb0, 0x50,                                     /* CMP.W (A0),D0. */
        0x4e, 0x71,                                     /* NOP. */
        0x66, 0x04,                                     /* BNE to failure. */
        0x30, 0xc2,                                     /* Restore (A0)+ from D2. */
        0x60, 0x02,                                     /* BRA to success. */
        0xff, 0xff,                                     /* Failed comparison. */
        0x4e, 0x72, 0x27, 0x00                          /* Success. */
    };
    static const uint8_t bypass[] = {0x0c, 0x40, 0x24, 0x68}; /* CMPI.W #$2468,D0. */
    static const uint16_t original[] = {0x1357};
    static const uint16_t trials[] = {0x2468};
    const qm_palette_test_spec spec = {
        .base = 0x914020, .words = 1, .original = original, .original_count = 1,
        .trials = trials, .trial_count = 1, .access_pc = {0x1c, 0x1e, 0x20, 0x26}
    };
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    memcpy(cart->program, program, sizeof(program));
    cart->program_size = sizeof(program);
    cart->cps_startup = true;
    qm_machine_install_cart(machine, cart);

    for (unsigned variant = 0; variant < 2; ++variant) {
        if (variant != 0)
            memcpy(cart->program + 0x20, bypass, sizeof(bypass));
        assert(qm_machine_reset(machine));
        qm_palette_test test = {.spec = &spec};
        qm_cpu_state cpu = qm_machine_cpu_state(machine);
        uint32_t previous_pc = cpu.pc;
        for (uint64_t deadline = 1; deadline <= 100 && cpu.pc != 0x2c; ++deadline) {
            assert(qm_machine_run_until(machine, deadline).state == QM_RUN_RUNNING);
            cpu = qm_machine_cpu_state(machine);
            if (cpu.pc == 0x1c && previous_pc != 0x1c)
                qm_machine_observe_graphics(machine, qm_ffight_palette_access, &test);
            if (cpu.pc == 0x24)
                qm_ffight_palette_compare(&test, cpu);
            previous_pc = cpu.pc;
        }
        qm_machine_observe_graphics(machine, NULL, NULL);
        /* Both paths reach the same success PC and restore RAM. */
        assert(cpu.pc == 0x2c && cpu.address[0] == 0x914022 && cpu.sr == 0x2700);
        uint16_t restored = 0;
        assert(qm_video_read_ram_word(qm_machine_video(machine), spec.base, &restored));
        assert(restored == original[0]);
        assert(qm_ffight_palette_complete(&test, machine) == (variant == 0));
    }
    qm_machine_destroy(machine);
}

static void put_word(uint8_t *program, size_t offset, uint16_t word)
{
    program[offset] = (uint8_t)(word >> 8);
    program[offset + 1] = (uint8_t)word;
}

static void put_words(uint8_t *program, size_t offset, const uint16_t *words, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        put_word(program, offset + 2 * i, words[i]);
}

/* Frame number `frames` since reset is silent, and the samples so far match the
 * elapsed machine time. */
static void expect_silence(const qm_frame *frame, uint64_t frames, uint64_t *samples)
{
    assert(frame->pcm_count == 804 || frame->pcm_count == 805);
    for (size_t i = 0; i < frame->pcm_count; ++i)
        assert(frame->pcm[i] == 0);
    *samples += frame->pcm_count;
    assert(*samples == frames * 167680 * QM_AUDIO_RATE / 10000000);
}

/* Frame number `frames` since reset is complete and paced, and the running
 * non-zero count and absolute peak include it. The caller owns the clip
 * assertion. */
static void expect_sound(const qm_frame *frame, uint64_t frames, uint64_t *samples,
                         uint64_t *nonzero, int *peak)
{
    assert(frame->pcm_count == 804 || frame->pcm_count == 805);
    for (size_t i = 0; i < frame->pcm_count; ++i) {
        int value = frame->pcm[i];
        if (value != 0)
            ++*nonzero;
        if (value < 0)
            value = -value;
        if (value > *peak)
            *peak = value;
    }
    *samples += frame->pcm_count;
    assert(*samples == frames * 167680 * QM_AUDIO_RATE / 10000000);
}

static void test_retail_frame(void)
{
    enum { FRAME = 167680 };
    static const uint16_t vectors[] = {0x00ff, 0x8000, 0x0000, 0x0008};
    static const uint16_t setup[] = {
        0x33fc, 0x9040, 0x0080, 0x0102, /* Scroll1 map. */
        0x33fc, 0xf00f, 0x0090, 0x8404, /* Page 1, pen 2: blue. */
        0x33fc, 0x0003, 0x0080, 0x016a, /* Copy two palette pages. */
        0x33fc, 0x9080, 0x0080, 0x010a,
        0x33fc, 0x0042, 0x0080, 0x016e, /* Scroll1 enabled. */
        0x33fc, 0x4400, 0x0090, 0x4408, /* The tile at the top left. */
        0x4ef8, 0x0040                  /* JMP $40.W. */
    };
    static const uint16_t wait[] = {0x4e72, 0x2000, 0x4ef8, 0x0040};
    /* The vblank handler hides the layer after the frame was drawn. */
    static const uint16_t handler[] = {0x33fc, 0x0000, 0x0080, 0x016e, 0x4e73};
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    put_words(cart->program, 0, vectors, sizeof(vectors) / sizeof(vectors[0]));
    put_words(cart->program, 8, setup, sizeof(setup) / sizeof(setup[0]));
    put_words(cart->program, 0x40, wait, sizeof(wait) / sizeof(wait[0]));
    put_words(cart->program, 0x48, handler, sizeof(handler) / sizeof(handler[0]));
    put_word(cart->program, 0x6a, 0x0048);
    cart->program_size = 0x100;
    cart->cps_startup = true;
    for (size_t row = 0; row < 8; ++row)
        cart->graphics[0x110000 + 8 * row + 1] = 0xff;
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));

    assert(qm_machine_run_until(machine, 129).state == QM_RUN_RUNNING);
    assert(qm_machine_cpu_state(machine).pc == 0x38);
    assert(qm_machine_run_until(machine, 130).state == QM_RUN_RUNNING);
    assert(qm_machine_cpu_state(machine).pc == 0x40);

    /* A partial earlier run does not shift the frame boundary. */
    qm_frame frame;
    assert(qm_machine_run_frame(machine, 0, &frame));
    assert(frame.cycles == FRAME);
    uint64_t samples = 0;
    expect_silence(&frame, 1, &samples);
    assert(frame.pixels[0] == 0x0000ff && frame.pixels[7] == 0x0000ff && frame.pixels[8] == 0);
    assert(qm_machine_run_frame(machine, 0, &frame));
    assert(frame.cycles == 2 * FRAME && frame.pixels[0] == 0);
    expect_silence(&frame, 2, &samples);
    for (unsigned i = 3; i <= 120; ++i) {
        assert(qm_machine_run_frame(machine, 0, &frame));
        expect_silence(&frame, i, &samples);
    }
    assert(frame.cycles == 120u * FRAME && frame.cycles > 10000000);

    /* Reset drops the remainder: without it the next frame would have 805. */
    assert(qm_machine_reset(machine));
    assert(qm_machine_run_frame(machine, 0, &frame) && frame.pcm_count == 804);

    /* A mid-frame advance inside the next frame must not shift the slice: the
     * frame still ends on its boundary and the cumulative total is the absolute
     * clock difference (804 + 805), never a per-call count. */
    samples = (uint64_t)frame.pcm_count;
    qm_run_result mid = qm_machine_run_until(machine, FRAME + FRAME / 2);
    assert(mid.state == QM_RUN_RUNNING || mid.state == QM_RUN_WAITING);
    assert(mid.cycles == FRAME + FRAME / 2);
    assert(qm_machine_run_frame(machine, 0, &frame));
    expect_silence(&frame, 2, &samples);

    /* The word operand is sign-extended, out of this program. */
    put_word(cart->program, 0x3a, 0x8000);
    assert(qm_machine_reset(machine));
    assert(!qm_machine_run_frame(machine, 0, &frame));
    qm_run_result run = qm_machine_run_until(machine, 0);
    assert(run.state == QM_RUN_FAULT && run.fault.kind == QM_FAULT_BUS);
    assert(run.fault.pc == 0x38 && run.fault.address == 0xff8000 && run.cycles == 130);
    assert(!qm_machine_run_frame(machine, 0, &frame));
    assert(qm_machine_run_until(machine, 0).cycles == 130);

    /* A cartridge that is neither interactive nor startup has no frames. */
    put_word(cart->program, 0x3a, 0x0040);
    cart->cps_startup = false;
    assert(qm_machine_reset(machine));
    assert(!qm_machine_run_frame(machine, 0, &frame));
    assert(qm_machine_run_until(machine, 0).cycles == 0);
    qm_machine_destroy(machine);
}

/* A retail-shaped cartridge whose Z80 program starts one OKI voice is
 * non-silent, complete and clip-bounded. The zero-content cartridges remain the
 * silence negatives. */
static void test_retail_sound_frame(void)
{
    static const uint16_t vectors[] = {0x00ff, 0x8000, 0x0000, 0x0008};
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    put_words(cart->program, 0, vectors, sizeof(vectors) / sizeof(vectors[0]));
    put_word(cart->program, 8, 0x60fe); /* BRA.s *: a running retail guest. */
    cart->program_size = 0x100;
    cart->cps_startup = true;
    cart->interactive = false;
    /* Select sample 0, start voice 0 at volume 0, then halt. */
    size_t pc = 0;
    p2_z80_write(cart->z80, &pc, 0xf002, 0x80);
    p2_z80_write(cart->z80, &pc, 0xf002, 0x10);
    cart->z80[pc++] = 0x76;
    /* Entry 0: a 24-bit big-endian start of 16 and stop of 79, then non-zero
     * alternating nibbles across the phrase, mirroring the authored shape. */
    cart->samples[2] = 16;
    cart->samples[5] = 79;
    for (size_t i = 16; i < 80; ++i)
        cart->samples[i] = (i & 4u) != 0u ? 0x99 : 0x11;
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));

    qm_frame frame;
    uint64_t samples = 0;
    uint64_t nonzero = 0;
    int peak = 0;
    for (unsigned i = 1; i <= 30; ++i) {
        assert(qm_machine_run_frame(machine, 0, &frame));
        expect_sound(&frame, i, &samples, &nonzero, &peak);
    }
    assert(nonzero > 0);
    /* The authored phrase's OKI decode at the declared 0.30 OKI gain and the
     * M6295's 2048 native scale peaks at 230 counts, so a decode or scale
     * regression moves this value and fails the test. */
    assert(peak == 230);
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.clip_run_max <= 4u);
    printf("retail sound frame: nonzero=%llu peak=%d clip_run_max=%u\n",
           (unsigned long long)nonzero, peak, state.clip_run_max);
    qm_machine_destroy(machine);
}

/* A frame shows the sprite table copied at the previous vblank. */
static void test_sprite_latch(void)
{
    enum { LEFT = 10, MOVED = 50, TOP = 20, GREEN = 0x00ff00 };
    static const uint16_t vectors[] = {0x00ff, 0x8000, 0x0000, 0x0008};
    static const uint16_t setup[] = {
        0x33fc, 0x9100, 0x0080, 0x0100, /* Object base. */
        0x33fc, 0xf0f0, 0x0090, 0x4002, /* Page 0, pen 1: green. */
        0x33fc, 0x0001, 0x0080, 0x016a, /* Copy one palette page. */
        0x33fc, 0x9040, 0x0080, 0x010a,
        0x33fc, 64 + LEFT, 0x0091, 0x0000, /* X. */
        0x33fc, 16 + TOP, 0x0091, 0x0002,  /* Y. */
        0x33fc, 0x0100, 0x0091, 0x0004,    /* Code. */
        0x33fc, 0xff00, 0x0091, 0x000e,    /* End marker in the next entry. */
        0x4ef8, 0x0100                     /* JMP $100.W. */
    };
    static const uint16_t wait[] = {0x4e72, 0x2000, 0x4ef8, 0x0100};
    /* The vblank handler moves the sprite after the frame was drawn. */
    static const uint16_t handler[] = {0x33fc, 64 + MOVED, 0x0091, 0x0000, 0x4e73};
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    put_words(cart->program, 0, vectors, sizeof(vectors) / sizeof(vectors[0]));
    put_words(cart->program, 8, setup, sizeof(setup) / sizeof(setup[0]));
    put_words(cart->program, 0x100, wait, sizeof(wait) / sizeof(wait[0]));
    put_words(cart->program, 0x108, handler, sizeof(handler) / sizeof(handler[0]));
    put_word(cart->program, 0x6a, 0x0108);
    cart->program_size = 0x200;
    cart->cps_startup = true;
    for (size_t row = 0; row < 16; ++row) {
        cart->graphics[128 * 0x100 + 8 * row] = 0xff;
        cart->graphics[128 * 0x100 + 8 * row + 4] = 0xff;
    }
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));

    const size_t at = TOP * QM_VIDEO_WIDTH + LEFT;
    const size_t moved = TOP * QM_VIDEO_WIDTH + MOVED;
    qm_frame frame;
    assert(qm_machine_run_frame(machine, 0, &frame));
    assert(frame.pixels[at] == 0 && frame.pixels[moved] == 0);
    assert(qm_machine_run_frame(machine, 0, &frame));
    assert(frame.pixels[at] == GREEN && frame.pixels[moved] == 0);
    assert(qm_machine_run_frame(machine, 0, &frame));
    assert(frame.pixels[at] == 0 && frame.pixels[moved] == GREEN);
    qm_machine_destroy(machine);
}

/* A retail cartridge never plays what a diagnostic left on the same machine. */
static void test_silence_after_diagnostic(void)
{
    static const uint16_t program[] = {0x00ff, 0x8000, 0x0000, 0x0008, 0x60fe};
    qm_machine *machine = qm_machine_create();
    uint8_t *fixture = phase2_fixture_make(0);
    assert(machine && fixture);
    assert(qm_machine_load(machine, fixture, PHASE2_BYTES) == QM_LOAD_OK);
    free(fixture);
    assert(qm_machine_reset(machine));
    qm_frame frame;
    assert(qm_machine_run_frame(machine, QM_P1_COIN, &frame));
    assert(qm_machine_run_frame(machine, QM_P1_START, &frame));
    bool sounded = false;
    for (size_t i = 0; i < frame.pcm_count; ++i)
        sounded = sounded || frame.pcm[i] != 0;
    assert(sounded);

    qm_cartridge *cart = calloc(1, sizeof(*cart));
    assert(cart);
    put_words(cart->program, 0, program, sizeof(program) / sizeof(program[0]));
    cart->program_size = 0x100;
    cart->cps_startup = true;
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));
    assert(qm_machine_run_frame(machine, 0, &frame));
    uint64_t samples = 0;
    expect_silence(&frame, 1, &samples);
    qm_machine_destroy(machine);
}

/* The authored twelve-member bundle runs through the same validate, assemble,
 * install, reset and sound-bus path the retail loader uses. This test checks
 * the Z80 image (its first bytes) and the sample phrase entry, so a split in
 * either fails here without private media; program, graphics and the rest of
 * the Z80 image are covered by test_mapping. The production digest table is
 * not consulted: authored specs are passed to the loader's own validation seam. */
static void test_full_bundle_sound(void)
{
    static const uint8_t z80_program[] = {
        0x3e, 0x80,             /* LD A,0x80: select sample 0. */
        0x32, 0x02, 0xf0,       /* LD (0xF002),A. */
        0x3e, 0x10,             /* LD A,0x10: voice 0, volume 0. */
        0x32, 0x02, 0xf0,       /* LD (0xF002),A. */
        0x76                    /* HALT. */
    };
    qm_ffight_spec specs[QM_FFIGHT_COUNT];
    qm_ffight_member members[QM_FFIGHT_COUNT];
    uint8_t *buffers[QM_FFIGHT_COUNT];
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i) {
        assert(qm_ffight_specs[i].size == sizes[i]);
        buffers[i] = malloc(sizes[i]);
        assert(buffers[i]);
        make_member(buffers[i], i, sizes[i]);
        uint32_t crc32 = sound_digests[i].sha1 ? sound_digests[i].crc32
                                               : fixture_digests[i].crc32;
        const char *sha1 = sound_digests[i].sha1 ? sound_digests[i].sha1
                                                 : fixture_digests[i].sha1;
        specs[i] = (qm_ffight_spec){qm_ffight_specs[i].name, sizes[i], crc32, sha1};
        members[i] = (qm_ffight_member){qm_ffight_specs[i].name, buffers[i], sizes[i]};
    }
    /* BRA.s * at the reset PC 8: program[8..9] is member 0/1 offset 4. */
    buffers[0][4] = 0x60;
    buffers[1][4] = 0xfe;
    memcpy(buffers[9], z80_program, sizeof(z80_program));
    /* Sample 0 phrase: zero the entry, start 16, stop 79, then the data. */
    memset(buffers[10], 0, 8);
    buffers[10][2] = 16;
    buffers[10][5] = 79;
    for (size_t i = 16; i < 80; ++i)
        buffers[10][i] = (i & 4u) != 0u ? 0x99 : 0x11;

    const uint8_t *ordered[QM_FFIGHT_COUNT];
    assert(qm_ffight_validate(specs, members, QM_FFIGHT_COUNT, ordered) == QM_FFIGHT_OK);
    qm_cartridge *cart = calloc(1, sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    qm_ffight_assemble(cart, ordered);
    qm_machine_install_cart(machine, cart);
    assert(qm_machine_reset(machine));
    assert(memcmp(cart->z80, z80_program, sizeof(z80_program)) == 0);
    assert(cart->samples[2] == 16 && cart->samples[5] == 79);

    qm_frame frame;
    uint64_t samples = 0;
    uint64_t nonzero = 0;
    int peak = 0;
    for (unsigned i = 1; i <= 30; ++i) {
        assert(qm_machine_run_frame(machine, 0, &frame));
        expect_sound(&frame, i, &samples, &nonzero, &peak);
    }
    assert(nonzero > 0);
    assert(peak > 0 && peak <= INT16_MAX + 1);
    qm_sound_bus_state state = qm_machine_sound_bus_state(machine);
    assert(state.clip_run_max <= QM_SOUND_CLIP_RUN_LIMIT);
    assert(state.oki_writes == 2);
    assert(state.oki_first_cmd_frame == 1);
    assert(state.oki_nonzero > 0);
    printf("bundle sound: nonzero=%llu peak=%d clip_run_max=%u oki_writes=%u\n",
           (unsigned long long)nonzero, peak, state.clip_run_max, state.oki_writes);
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i)
        free(buffers[i]);
    qm_machine_destroy(machine);
}

int main(void)
{
    test_full_bundle_sound();
    test_retail_frame();
    test_retail_sound_frame();
    test_silence_after_diagnostic();
    test_sprite_latch();
    test_startup_devices();
    test_graphics_loop();
    test_word_store_and_unsigned_branch();
    test_multiple_register_transfer();
    test_cps_b_self_test();
    test_palette_ram_self_test();
    qm_ffight_spec specs[QM_FFIGHT_COUNT];
    qm_ffight_member members[QM_FFIGHT_COUNT];
    uint8_t *buffers[QM_FFIGHT_COUNT];
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i) {
        assert(qm_ffight_specs[i].size == sizes[i]);
        const char *name = qm_ffight_specs[i].name;
        buffers[i] = malloc(sizes[i]);
        assert(buffers[i]);
        make_member(buffers[i], i, sizes[i]);
        specs[i] = (qm_ffight_spec){name, sizes[i], fixture_digests[i].crc32,
                                  fixture_digests[i].sha1};
        /* Prove input order does not determine member identity. */
        members[QM_FFIGHT_COUNT - 1 - i] = (qm_ffight_member){name, buffers[i], sizes[i]};
    }
    test_refusals(specs, members);
    const uint8_t *ordered[QM_FFIGHT_COUNT];
    assert(qm_ffight_validate(specs, members, QM_FFIGHT_COUNT, ordered) == QM_FFIGHT_OK);
    qm_cartridge *cart = malloc(sizeof(*cart));
    qm_machine *machine = qm_machine_create();
    assert(cart && machine);
    qm_ffight_assemble(cart, ordered);
    qm_machine_install_cart(machine, cart);
    test_mapping(qm_machine_cartridge(machine));
    assert(qm_machine_reset(machine));
    qm_run_result before = qm_machine_run_until(machine, 20);
    assert(before.state == QM_RUN_WAITING && before.cycles == 20);

    /* Full-size authored bytes must still fail the real manifest. */
    assert(qm_machine_load_ffight(machine, members, QM_FFIGHT_COUNT) == QM_FFIGHT_DIGEST);
    assert(qm_machine_cartridge(machine) == cart);
    for (size_t i = 0; i < QM_FFIGHT_COUNT; ++i)
        free(buffers[i]);
    test_mapping(qm_machine_cartridge(machine));
    qm_run_result after = qm_machine_run_until(machine, 21);
    assert(after.state == QM_RUN_WAITING && after.cycles == 21);
    qm_machine_destroy(machine);
    return EXIT_SUCCESS;
}
