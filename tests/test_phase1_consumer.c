/* SPDX-License-Identifier: Apache-2.0 */
#include "qm_machine.h"
#include "phase1_fixture.h"

#include <assert.h>
#include <stdlib.h>

int main(void)
{
    qm_machine *first = qm_machine_create();
    qm_machine *second = qm_machine_create();
    assert(first && second);
    assert(!qm_machine_reset(first));
    assert(qm_machine_run_until(first, 154000).state == QM_RUN_NO_MEDIA);

    uint8_t *content = malloc(FIXTURE_BYTES);
    assert(content);
    fixture_build(content, false, false);
    assert(qm_machine_load(first, content, FIXTURE_BYTES) == QM_LOAD_OK);
    fixture_build(content, true, false);
    assert(qm_machine_load(second, content, FIXTURE_BYTES) == QM_LOAD_OK);
    memset(content, 0, FIXTURE_BYTES);
    free(content);
    assert(qm_machine_run_until(first, 154000).state == QM_RUN_REQUIRES_RESET);
    assert(qm_machine_reset(first));
    assert(qm_machine_reset(second));

    assert(qm_machine_run_until(first, 154000).cycles == 154000);
    assert(qm_machine_run_until(second, 200).cycles == 200);
    uint16_t marker = 0;
    assert(qm_machine_read_word(first, 0xff0012, &marker) && marker == 0x5aa5);
    assert(qm_machine_read_word(second, 0xff0012, &marker) && marker == 0);
    assert(!qm_machine_read_word(second, 0xff0013, &marker));

    const uint8_t invalid[] = {0};
    assert(qm_machine_load(first, invalid, sizeof(invalid)) == QM_LOAD_SIZE);
    assert(qm_machine_run_until(first, 0).cycles == 154000);
    assert(qm_machine_read_word(first, 0xff0012, &marker) && marker == 0x5aa5);
    assert(qm_machine_reset(first));
    assert(qm_machine_run_until(first, 0).cycles == 0);
    assert(qm_machine_read_word(first, 0xff0012, &marker) && marker == 0);
    assert(qm_machine_run_until(second, 0).cycles == 200);
    assert(qm_machine_run_until(second, 154000).state == QM_RUN_WAITING);
    assert(qm_machine_read_word(second, 0xff0012, &marker) && marker == 0);
    assert(qm_machine_run_until(first, 154000).state == QM_RUN_WAITING);
    assert(qm_machine_read_word(first, 0xff0012, &marker) && marker == 0x5aa5);
    qm_machine_destroy(first);
    qm_machine_destroy(second);
    return 0;
}
