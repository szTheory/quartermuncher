/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_machine.h"
#include "phase1_fixture.h"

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

int main(void)
{
    boot_witness();
    return 0;
}
