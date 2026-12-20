/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_machine.h"
#include "phase1_fixture.h"
#include "qm_internal.h"

#include <assert.h>
#include <stdlib.h>

static uint16_t word(qm_machine *machine, uint32_t address)
{
    uint16_t value;
    assert(qm_machine_read_word(machine, address, &value));
    return value;
}

static void boot_witness(void)
{
    uint8_t *bytes = malloc(FIXTURE_BYTES);
    qm_machine *machine = qm_machine_create();
    assert(bytes && machine);
    fixture_build(bytes, false, false);

    assert(qm_machine_load(machine, bytes, FIXTURE_BYTES) == QM_LOAD_OK);
    memset(bytes, 0, FIXTURE_BYTES);
    free(bytes);
    assert(qm_machine_reset(machine));
    assert(word(machine, 0xff0010) == 0);
    assert(word(machine, 0xff0012) == 0);

    qm_run_result before = qm_machine_run_until(machine, 153599);
    assert(before.state == QM_RUN_WAITING && before.cycles == 153599);
    assert(word(machine, 0xff0010) == 0);
    assert(word(machine, 0xff0012) == 0);

    qm_run_result handler = qm_machine_run_until(machine, 153664);
    assert(handler.state == QM_RUN_RUNNING && handler.cycles == 153664);
    assert(word(machine, 0xff0010) == 0xa55a);
    assert(word(machine, 0xff0012) == 0);
    assert(word(machine, 0xfffefa) == 0x2000);
    assert(word(machine, 0xfffefc) == 0);
    assert(word(machine, 0xfffefe) == 0x0104);

    qm_run_result after = qm_machine_run_until(machine, 154000);
    assert(after.state == QM_RUN_WAITING && after.cycles == 154000);
    assert(word(machine, 0xff0010) == 0xa55a);
    assert(word(machine, 0xff0012) == 0x5aa5);
    qm_machine_destroy(machine);
}

static void lane_oracle(void)
{
    uint8_t bytes[FIXTURE_BYTES];
    qm_cartridge *mapped = malloc(sizeof(*mapped));
    assert(mapped);
    fixture_build(bytes, false, false);
    assert(qm_media_decode(mapped, bytes, sizeof(bytes)) == QM_LOAD_OK);
    static const uint8_t vectors[] = {0x00, 0xff, 0xff, 0x00, 0x00, 0x00, 0x01, 0x00};
    static const uint8_t handler_start[] = {0x33, 0xfc, 0xa5, 0x5a};
    static const uint8_t first_graphics[] = {0x80, 0x81, 0x88, 0x89, 0x90, 0x91, 0x98, 0x99};
    static const uint8_t last_graphics[] = {0x86, 0x87, 0x8e, 0x8f, 0x96, 0x97, 0x9e, 0x9f};
    assert(memcmp(mapped->program, vectors, sizeof(vectors)) == 0);
    assert(mapped->program[1022] == 0x12 && mapped->program[1023] == 0x34);
    assert(memcmp(mapped->program + 1024, handler_start, sizeof(handler_start)) == 0);
    assert(mapped->program[2046] == 0x56 && mapped->program[2047] == 0x78);
    assert(memcmp(mapped->graphics, first_graphics, sizeof(first_graphics)) == 0);
    assert(memcmp(mapped->graphics + 24, last_graphics, sizeof(last_graphics)) == 0);
    free(mapped);
}

static void rejected_cartridge(void)
{
    uint8_t bytes[FIXTURE_BYTES + 1];
    qm_machine *machine = qm_machine_create();
    assert(machine);
    fixture_build(bytes, false, false);
    bytes[FIXTURE_BYTES] = 0;
    assert(qm_machine_load(machine, bytes, FIXTURE_BYTES) == QM_LOAD_OK);
    assert(qm_machine_reset(machine));
    assert(qm_machine_run_until(machine, 154000).state == QM_RUN_WAITING);

    for (size_t size = 0; size < FIXTURE_BYTES; ++size)
        assert(qm_machine_load(machine, bytes, size) == QM_LOAD_SIZE);
    assert(qm_machine_load(machine, bytes, sizeof(bytes)) == QM_LOAD_SIZE);

    static const struct {
        size_t offset;
        uint8_t value;
        qm_load_result refusal;
    } cases[] = {
        {0, '?', QM_LOAD_FORMAT},
        {4, 2, QM_LOAD_VERSION},
        {4, 3, QM_LOAD_SIZE}, /* v3 needs the nine-member interactive layout. */
        {5, 2, QM_LOAD_PROFILE},
        {6, 6, QM_LOAD_SIZE},
        {7, 1, QM_LOAD_FORMAT},
        {8, 0, QM_LOAD_MEMBER},
        {8, 8, QM_LOAD_MEMBER},
        {8, 2, QM_LOAD_ORDER},
        {16, 1, QM_LOAD_ORDER},
        {9, 1, QM_LOAD_FORMAT},
        {12, 255, QM_LOAD_SIZE},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        size_t offset = cases[i].offset;
        uint8_t previous = bytes[offset];
        bytes[offset] = cases[i].value;
        assert(qm_machine_load(machine, bytes, FIXTURE_BYTES) == cases[i].refusal);
        bytes[offset] = previous;
    }
    assert(qm_machine_run_until(machine, 0).cycles == 154000);
    assert(word(machine, 0xff0012) == 0x5aa5);
    assert(qm_machine_reset(machine));
    assert(qm_machine_run_until(machine, 154000).state == QM_RUN_WAITING);
    assert(word(machine, 0xff0012) == 0x5aa5);
    qm_machine_destroy(machine);
}

static void set_program_byte(uint8_t *bytes, unsigned address, uint8_t value)
{
    assert(address < 2048);
    size_t member_offset = address >= 1024 ? (address ^ 1u)
                         : 512 * (address & 1u) + address / 2;
    bytes[FIXTURE_PAYLOAD + member_offset] = value;
}

static void expect_fault(qm_machine *machine, qm_fault_kind kind, uint64_t cycle,
                         uint32_t pc, uint32_t address, uint16_t opcode)
{
    qm_run_result first = qm_machine_run_until(machine, 154000);
    qm_run_result second = qm_machine_run_until(machine, 200000);
    assert(first.state == QM_RUN_FAULT && second.state == QM_RUN_FAULT);
    assert(first.cycles == cycle && second.cycles == cycle);
    assert(first.fault.kind == kind && second.fault.kind == kind);
    assert(first.fault.cycle == cycle && second.fault.cycle == cycle);
    assert(first.fault.pc == pc && second.fault.pc == pc);
    assert(first.fault.address == address && second.fault.address == address);
    assert(first.fault.opcode == opcode && second.fault.opcode == opcode);
}

static void guest_controls(void)
{
    uint8_t bytes[FIXTURE_BYTES];
    qm_machine *machine = qm_machine_create();
    assert(machine);

    fixture_build(bytes, true, false);
    assert(qm_machine_load(machine, bytes, sizeof(bytes)) == QM_LOAD_OK);
    assert(qm_machine_reset(machine));
    qm_run_result masked = qm_machine_run_until(machine, 154000);
    assert(masked.state == QM_RUN_WAITING && masked.cycles == 154000);
    assert(word(machine, 0xff0010) == 0);
    assert(word(machine, 0xff0012) == 0);
    assert(qm_machine_run_until(machine, UINT64_MAX).cycles == 10154000);

    fixture_build(bytes, false, false);
    set_program_byte(bytes, 0x69, 1);
    assert(qm_machine_load(machine, bytes, sizeof(bytes)) == QM_LOAD_OK);
    assert(qm_machine_reset(machine));
    expect_fault(machine, QM_FAULT_VECTOR, 153644, 0x104, 0x10400, 0);
    assert(word(machine, 0xff0010) == 0);
    assert(word(machine, 0xff0012) == 0);

    fixture_build(bytes, false, false);
    set_program_byte(bytes, 0x408, 0xff);
    assert(qm_machine_load(machine, bytes, sizeof(bytes)) == QM_LOAD_OK);
    assert(qm_machine_reset(machine));
    expect_fault(machine, QM_FAULT_OPCODE, 153664, 0x408, 0x408, 0xff73);
    assert(word(machine, 0xff0010) == 0xa55a);
    assert(word(machine, 0xff0012) == 0);

    fixture_build(bytes, false, false);
    set_program_byte(bytes, 7, 1);
    assert(qm_machine_load(machine, bytes, sizeof(bytes)) == QM_LOAD_OK);
    assert(!qm_machine_reset(machine));
    expect_fault(machine, QM_FAULT_ALIGNMENT, 0, 0, 0x101, 0);

    fixture_build(bytes, false, false);
    set_program_byte(bytes, 0x407, 0x11); /* handler destination is misaligned */
    assert(qm_machine_load(machine, bytes, sizeof(bytes)) == QM_LOAD_OK);
    assert(qm_machine_reset(machine));
    expect_fault(machine, QM_FAULT_ALIGNMENT, 153664, 0x400, 0xff0011, 0x33fc);
    assert(word(machine, 0xff0010) == 0);
    qm_machine_destroy(machine);
}

static void split_and_repeat(void)
{
    uint8_t bytes[FIXTURE_BYTES];
    qm_machine *machine = qm_machine_create();
    assert(machine);
    fixture_build(bytes, false, true);
    assert(qm_machine_load(machine, bytes, sizeof(bytes)) == QM_LOAD_OK);
    assert(qm_machine_reset(machine));

    const uint64_t deadlines[] = {1, 3, 4, 153600, 153601, 153643, 153644, 153663};
    for (size_t i = 0; i < sizeof(deadlines) / sizeof(deadlines[0]); ++i)
        assert(qm_machine_run_until(machine, deadlines[i]).cycles == deadlines[i]);
    assert(word(machine, 0xff0010) == 0);
    assert(qm_machine_run_until(machine, 153664).cycles == 153664);
    assert(word(machine, 0xff0010) == 0xa55a);
    qm_run_result before = qm_machine_run_until(machine, 321279);
    assert(before.state == QM_RUN_WAITING && before.cycles == 321279);
    assert(word(machine, 0xff0012) == 0x5aa5);
    assert(word(machine, 0xff0014) == 0);
    assert(word(machine, 0xfffefe) == 0x0104);
    assert(qm_machine_run_until(machine, 321323).cycles == 321323);
    assert(word(machine, 0xfffefe) == 0x0104);
    assert(qm_machine_run_until(machine, 321324).cycles == 321324);
    assert(word(machine, 0xfffefe) == 0x0110);
    assert(word(machine, 0xff0014) == 0);
    qm_run_result partitioned = qm_machine_run_until(machine, 321680);
    assert(partitioned.state == QM_RUN_WAITING);
    assert(word(machine, 0xff0014) == 0xc33c);
    assert(qm_machine_reset(machine));
    qm_run_result uninterrupted = qm_machine_run_until(machine, 321680);
    assert(uninterrupted.cycles == partitioned.cycles && uninterrupted.state == partitioned.state);
    assert(word(machine, 0xff0010) == 0xa55a);
    assert(word(machine, 0xff0012) == 0x5aa5);
    assert(word(machine, 0xff0014) == 0xc33c);
    qm_machine_destroy(machine);
}

int main(void)
{
    boot_witness();
    lane_oracle();
    rejected_cartridge();
    guest_controls();
    split_and_repeat();
    return 0;
}
