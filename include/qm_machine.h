/* SPDX-License-Identifier: Apache-2.0 */
#ifndef QM_MACHINE_H
#define QM_MACHINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct qm_machine qm_machine;

typedef enum {
    QM_LOAD_OK,
    QM_LOAD_ARGUMENT,
    QM_LOAD_FORMAT,
    QM_LOAD_VERSION,
    QM_LOAD_PROFILE,
    QM_LOAD_MEMBER,
    QM_LOAD_ORDER,
    QM_LOAD_SIZE
} qm_load_result;

typedef enum {
    QM_RUN_NO_MEDIA,
    QM_RUN_REQUIRES_RESET,
    QM_RUN_RUNNING,
    QM_RUN_WAITING,
    QM_RUN_FAULT
} qm_run_state;

typedef enum {
    QM_FAULT_NONE,
    QM_FAULT_ALIGNMENT,
    QM_FAULT_BUS,
    QM_FAULT_VECTOR,
    QM_FAULT_FRAME,
    QM_FAULT_OPCODE,
    QM_FAULT_CPU_STATE
} qm_fault_kind;

typedef struct {
    qm_fault_kind kind;
    uint64_t cycle;
    uint32_t pc;
    uint32_t address;
    uint16_t opcode;
} qm_fault;

typedef struct {
    qm_run_state state;
    uint64_t cycles;
    qm_fault fault;
} qm_run_result;

qm_machine *qm_machine_create(void);
void qm_machine_destroy(qm_machine *machine);
qm_load_result qm_machine_load(qm_machine *machine, const void *data, size_t length);
bool qm_machine_reset(qm_machine *machine);
/* Run toward an absolute deadline in elapsed 68000 cycles since reset.
 * A call advances at most 10000000 cycles. The returned cycle count indicates
 * whether the deadline was reached. The state describes the guest, not why
 * this call returned. Deadlines already reached do not advance the guest. */
qm_run_result qm_machine_run_until(qm_machine *machine, uint64_t deadline);
bool qm_machine_read_word(const qm_machine *machine, uint32_t address, uint16_t *word);

#endif
